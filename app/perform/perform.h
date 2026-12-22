// The performance: the set, the transport and the launch scheduler, wired to the host's audio clock and to the
// engine's pad output. This is the layer the grid presses and the layer the engine hears (docs/ARCHITECTURE.md,
// "The session in the host").
//
// Threads, the same two the session core has (docs/ARCHITECTURE.md, "The session core across threads"):
//   * the AUDIO thread runs advanceBlock() once per device callback — the host's BlockSink. It takes the clock the
//     block started at, advances the transport by the block, advances the launcher, and hands every event to the
//     pad output at the frame it landed on. It allocates nothing, takes no lock and waits for nothing.
//   * the UI thread presses (press/release/stopTrack/launchScene), changes the tempo, and draws the state the
//     launcher published. A press is timestamped with transport.now(), so the boundary it aims at is the one the
//     person saw.
//   * a set is swapped on the control thread with the audio stopped (setSet/loadSet stop the device first), because
//     Launcher::setSet copies the set and clears the queue.
//
// The pad events are the one place the engine is told what to play. Today they go to a `PadOutput`, which is the
// scheduled pad start of docs/DECISIONS.md item 19: the engine's PR that has not landed yet, so the app runs
// `NullPads` and the grid's launches are exact but silent. A test installs a recorder instead, which is what proves
// the timing end to end. A `Retrigger` restarts the pad the track already has; it is never a second `Launch`
// (decision 20).
//
// The audio host is the app's own (app/host): no engine call happens here. `engineFrame` and the session's frame are
// the same number — the count of frames the output has rendered since start() — which is the timeline the engine's
// `at` takes, and `frameMismatches()` counts any block where the two disagreed (it must stay 0).
#ifndef TP_PERFORM_H
#define TP_PERFORM_H

#include <atomic>
#include <cstdint>
#include <string>

#include "host.h"
#include "launcher.h"
#include "mixer.h"
#include "session.h"
#include "transport.h"

namespace tp {
namespace perform {

// One change the launcher decided on, at the frame it lands on. `frame` is a host frame: the count the audio output
// has rendered since start(), the same timeline the engine's `at` takes.
struct PadEvent {
  session::Launcher::EventKind kind = session::Launcher::EventKind::Launch;
  int track = 0;
  int clip = -1;
  int64_t frame = 0;
  int64_t offset = 0;   // where in the clip a legato launch starts
};

// Where a pad event goes: the engine's scheduled pad start (docs/DECISIONS.md item 19), so that a clip is audible.
// padEvent() runs on the AUDIO thread and may not allocate, lock, wait, log or touch a file. allPadsStopped() runs on
// the control thread, with the transport stopped or the set swapped: whatever the engine has sounding must stop.
class PadOutput {
 public:
  virtual ~PadOutput() = default;
  virtual void padEvent(const PadEvent& event) = 0;
  virtual void allPadsStopped() {}
};

// Counts and records nothing: what the app runs until the engine's pad start lands.
class NullPads final : public PadOutput {
 public:
  void padEvent(const PadEvent&) override {}
};

class Perform final : private BlockSink {
 public:
  // `pads` may be null (NullPads). The host is not started here: call play(), or let the first press start it. The
  // sink is installed now and removed in the destructor, which stops the audio first.
  Perform(HostCore& host, session::Set set, PadOutput* pads = nullptr);
  ~Perform() override;
  Perform(const Perform&) = delete;
  Perform& operator=(const Perform&) = delete;

  // ---- the set -------------------------------------------------------------------------------------------------
  // The launcher's copy: the set the grid draws and the scheduler reads. One source of truth, and it is not written
  // while the audio thread runs.
  const session::Set& set() const { return launcher_.set(); }
  // Swaps the set: the audio stops, the launcher takes the copy, the transport is re-anchored at the set's tempo, the
  // mixer takes the new set's values (the set is the file, so a swap is where its mixer values win), and the audio
  // starts again if it was running. False (with a reason) when it could not be started again.
  bool setSet(const session::Set& set, std::string* error = nullptr);
  bool loadSet(const std::string& path, std::string* error = nullptr);
  // The set as a file, with the tempo the transport is at (a tempo change since the load belongs to the performance)
  // and the mixer's live values (decision 32: a fader is not an edit of the set, so saving is where it is written).
  bool saveSet(const std::string& path, std::string* error = nullptr) const;

  // ---- the mixer ------------------------------------------------------------------------------------------------
  // The live mixer: volume, pan, mute, solo and crossfader side per track, plus the crossfader and its curve. The UI
  // writes it while the audio runs (a fader drag may not stop the device), and the gain rules live in it, so the UI
  // and a later engine read one answer (docs/DECISIONS.md item 28).
  session::MixerState& mixer() { return mixer_; }
  const session::MixerState& mixer() const { return mixer_; }

  // ---- transport -----------------------------------------------------------------------------------------------
  // Opens the audio (if it is not running) and starts the musical grid at zero.
  bool play(std::string* error = nullptr);
  // Anchors the clock to a rate and a tempo and starts the grid WITHOUT opening a device: the offline path, where the
  // caller drives advanceBlock() itself (tests today, the render pass of phase 6 later). play() is the app's path and
  // anchors to the device's rate. Returns the tempo it anchored at.
  void anchorClock(int sampleRate, double bpm);
  // Stops the grid and tells the pad output to stop whatever it has sounding.
  void stop();
  bool playing() const { return transport_.playing(); }
  double bpm() const { return transport_.bpm(); }          // a request: applied at the next block
  void setBpm(double bpm);
  double beat() const { return transport_.beat(); }        // quarter notes since the transport started
  int64_t frame() const { return transport_.frame(); }
  const session::Transport& transport() const { return transport_; }

  // The host stopped underneath us (Android pauses the activity): the clock restarts from zero at the next start,
  // so nothing that was queued against the old grid survives, and the engine has nothing sounding.
  void hostStopped();

  // ---- the grid's presses (UI thread) --------------------------------------------------------------------------
  // Presses a cell: a clip launches (and starts the transport if it was stopped), a stop cell stops the track. The
  // return is the frame the change is due on, as an estimate, or -1 with `error` set.
  int64_t press(int track, int scene, std::string* error = nullptr);
  // The finger came up: a gate or a repeat stops at its next line.
  void release(int track);
  // The track's stop button (or a stop cell's own press, which press() forwards here).
  int64_t stopTrack(int track);
  // The row's play button: every clip in the scene, every stop cell stops its track.
  void launchScene(int scene);

  // ---- the state the grid draws (any thread; queued* only from the pressing thread) ------------------------------
  bool trackPlaying(int track) const { return launcher_.playing(track); }
  int playingClip(int track) const { return launcher_.playingClip(track); }
  bool trackQueued(int track) const { return launcher_.queued(track); }
  int queuedClip(int track) const { return launcher_.queuedClip(track); }

  // ---- what the audio thread decided, drained by the UI ---------------------------------------------------------
  // Copies up to `capacity` events into `out` in frame order, oldest first; the rest wait for the next call. The UI
  // logs them today; the engine's pad start will be fed by the same events.
  int drainPadEvents(PadEvent* out, int capacity);
  uint64_t padEventsApplied() const { return padsApplied_.load(std::memory_order_relaxed); }
  uint64_t padEventsDropped() const { return padsDropped_.load(std::memory_order_relaxed); }

  // The AUDIO thread's block (the host's BlockSink calls it). Public so a test can drive the session with no device
  // and no clock of its own. `blockStart` is the callback's first host frame.
  void advanceBlock(int64_t blockStart, int frames);
  // Blocks whose `blockStart` disagreed with the transport's frame: it must stay 0 (they are one timeline).
  uint64_t frameMismatches() const { return frameMismatches_.load(std::memory_order_relaxed); }

  // The event ring: the audio thread writes, the UI reads. A power of two.
  static constexpr int kPadRing = 512;

 private:
  void onBlock(int64_t blockStart, int frames) override { advanceBlock(blockStart, frames); }
  void syncClock(double bpm);
  void pushPad(const PadEvent& event);   // audio thread
  session::TimePoint clockNow() const { return transport_.now(); }

  HostCore& host_;
  session::Transport transport_;
  session::Launcher launcher_;
  session::MixerState mixer_;
  PadOutput* pads_ = nullptr;
  NullPads nullPads_;

  // The clock is only meaningful while the transport has been anchored to the device's rate: hostStopped() clears
  // it, and nothing advances until the next play() re-anchors it.
  std::atomic<bool> clockReady_{false};
  double wantedBpm_ = 120.0;   // the tempo a start() anchors at (the set's, until the UI asks for another)

  // audio -> UI
  PadEvent padRing_[kPadRing];
  std::atomic<uint32_t> padHead_{0};   // the audio thread's write end
  std::atomic<uint32_t> padTail_{0};   // the UI's read end
  std::atomic<uint64_t> padsApplied_{0};
  std::atomic<uint64_t> padsDropped_{0};
  std::atomic<uint64_t> frameMismatches_{0};
};

}  // namespace perform
}  // namespace tp
#endif
