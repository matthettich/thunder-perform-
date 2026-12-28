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
// The pad events are the one place the engine is told what to play. They go to a `PadOutput`, and the app's own is
// `EnginePads`: the scheduled pad start of docs/DECISIONS.md item 19 — a launch or a retrigger as
// thunder_live_note_on_x on its frame, a stop as thunder_live_stop_track — with the engine rendered in the host's own
// callback on the same frames. A test installs a recorder instead, which is what proves the timing end to end. A
// `Retrigger` restarts the pad the track already has; it is never a second `Launch` (decision 20).
//
// The audio host is the app's own (app/host): no engine call happens here. `engineFrame` and the session's frame are
// the same number — the count of frames the output has rendered since start() — which is the timeline the engine's
// `at` takes, and `frameMismatches()` counts any block where the two disagreed. A first play opens the engine after the
// device started, so the clock is anchored late: advanceBlock catches the transport up to the host's frame once, and
// `frameMismatches()` shows that one and only that one.
#ifndef TP_PERFORM_H
#define TP_PERFORM_H

#include <atomic>
#include <mutex>
#include <memory>
#include <functional>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "stems.h"

#include "host.h"
#include "cue.h"
#include "launcher.h"
#include "mixer.h"
#include "session.h"
#include "transport.h"

struct thunder_live;   // the engine's live host (thunder-plus/native/core/include/thunder/live.h)

namespace tp {
namespace perform {

// The engine's pad pool: a clip's index is its pad (thunder-plus/native/core/include/thunder/live.h,
// THUNDER_LIVE_PADS). A clip at or past this index has no pad, so it cannot be heard; the app says so instead of
// launching it into silence.
constexpr int kEnginePads = 256;

// One change the launcher decided on, at the frame it lands on. `frame` is a host frame: the count the audio output
// has rendered since start(), the same timeline the engine's `at` takes.
struct PadEvent {
  session::Launcher::EventKind kind = session::Launcher::EventKind::Launch;
  int track = 0;
  int clip = -1;
  int64_t frame = 0;
  int64_t offset = 0;   // where in the clip it starts: a legato launch, or a clip that goes on at another speed
  double rate = 1.0;    // how fast: a clip that follows the set's tempo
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

// The app's pad output: the engine's live host (thunder_live) at the device's rate, started by the launcher's events and
// rendered in the host's callback on the same frames.
//
//   Launch, Retrigger  ->  thunder_live_note_on_x(L, track, clip, ..., frame, offset)  (the clip's index is the engine's pad)
//   Stop               ->  thunder_live_stop_track(L, track, frame)
//   allPadsStopped()   ->  thunder_live_stop(L, THUNDER_LIVE_NOW)                    (control thread)
//
// open() is the only call that allocates (the engine's voices and mixer): it is a control-thread call, made when the
// clock is anchored to the device's rate. Every event after it is one command into the engine's ring — no allocation,
// no lock, no wait — and renderPads() is the engine's audio, mixed into the host's block.
//
// The engine's command ring has ONE producer, and here it is the audio thread: the pad events, and the stop that the UI
// asks for (allPadsStopped is a flag the audio thread empties at its next block, or a direct call when the audio is not
// running). The pads' own staging and publish are a different path — the control side stages, the audio side adopts one
// snapshot at a quantum's top — so a clip's audio may be loaded while the engine plays, as it is on the first play.
//
// A clip's audio reaches the engine through loadPads(): every clip's file becomes the pad with the clip's index
// (thunder_live_pad_set with the file's own rate, then one thunder_live_pads_publish). It is a UI-thread call that reads
// files, made when the engine opens and when a set is adopted. A clip whose file is missing plays nothing (the engine
// counts it in stats.notes_no_pad); its launch still lands on its frame.
class EnginePads final : public PadOutput, public PadRender {
 public:
  explicit EnginePads(HostCore& host);
  ~EnginePads() override;
  EnginePads(const EnginePads&) = delete;
  EnginePads& operator=(const EnginePads&) = delete;

  // Control thread, with the audio stopped or before it starts: makes the engine at `sampleRate` (0: 48000) and
  // registers this as the host's pad renderer. True for the rate it already runs at. False (with `error`) when it
  // cannot be made, or when it runs at another rate (the audio has to stop first). A refused open is not fatal: every
  // pad event is then counted as refused and the grid stays silent.
  bool open(int sampleRate, std::string* error = nullptr);
  // Control thread, audio stopped: unregisters and frees the engine (the destructor does it too).
  void close();
  // The mixer whose faders the engine follows: read in the callback (it is atomics), and only what changed is sent
  // (thunder_live_mix_set). Set once, before open(); null leaves the engine's strips at their own defaults.
  void setMixer(const session::MixerState* mixer) { mixer_ = mixer; }
  bool ready() const { return live_ != nullptr; }
  int sampleRate() const { return rate_; }
  // The engine handle, for what the app loads into it (the pads of a clip, its kit). Control thread; null until open().
  thunder_live* engine() const { return live_; }

  // Control thread (a UI thread, never the audio thread: it reads files). Hands the set's clips to the engine's pad
  // pool: clip <i> becomes pad <i>, with its file's own rate, and one snapshot is published at the end
  // (thunder_live_pads_publish). A clip with no file — or one this set no longer has — has its pad removed, so a
  // swapped set never plays the previous clip's audio. False, with the first reason, when a file or the engine refused
  // a clip, or when a clip is past the engine's kEnginePads pads (it cannot be heard); the clips that did load still
  // play. A clip's plain sound comes before any clip's stems: a stem pad that leaves no room for one goes back to its one
  // file, unless `busy(pad)` says a track is playing or waiting for it.
  bool loadPads(const session::Set& set, const std::string& setFolder, std::string* error = nullptr,
                const std::function<bool(int)>& busy = {});
  // Reads and packs `clip`'s stem layers for pad `pad` on a worker thread, so that the loadPads() after it only hands
  // them over. True when there is nothing (more) to wait for; call again until then.
  bool prepareLayers(int pad, const session::Clip& clip, const std::string& setFolder);
  // Nobody wants what prepareLayers() is making or has made: it is let go.
  void dropPrepared();
  // Why loadPads() had no room for pad `pad`, and what to do about it; "" when that was not it.
  bool anyNoRoom() const {
    for (const std::string& why : noRoom_)
      if (!why.empty()) return true;
    return false;
  }
  std::string noRoom(int pad) const { return pad >= 0 && pad < kEnginePads ? noRoom_[pad] : std::string(); }
  // ---- stem clips (decision 61) ------------------------------------------------------------------------------------
  // A clip with layers is one layered pad (live.h). Its faders are kept here by clip and group id (0: REST), apart from
  // the set as the mixer's faders are, and are sent again whenever the pad is replaced.
  // Any thread, lock-free: the control thread hands it to the engine at its next followStems().
  void setStemFader(int clip, int id, const session::StemFader& fader);
  session::StemFader stemFader(int clip, int id) const;
  void followStems();                     // control thread: what changed, to thunder_live_pad_layer
  bool layered(int pad) const { return pad >= 0 && pad < kEnginePads && !layerIds_[pad].empty(); }
  // Why a stem clip plays as one file, "" when it does not or has no stems to play.
  std::string stemNote(int pad) const { return pad >= 0 && pad < kEnginePads ? stemNote_[pad] : std::string(); }
  // What could not be stretched to the tempo since this was last asked, "" when nothing.
  std::string takeStretchNote() { return std::exchange(stretchNote_, std::string()); }
  // Before open(): the engine's sample budget in bytes (a test's small one). 0: the platform's.
  void setPadBudget(uint64_t bytes) { padBudget_ = bytes; }

  // The pads with audio the last loadPads() left in the engine.
  int loadedPads() const { return loaded_; }
  // Whether the engine has samples for `pad`, and whether the last loadPads() could not give it those of `path`.
  bool holds(int pad, const std::string& path) const { return pad >= 0 && pad < kEnginePads && hasAudio_[pad] && padPath_[pad] == path; }
  bool failed(int pad, const std::string& path) const { return pad >= 0 && pad < kEnginePads && !path.empty() && failedPath_[pad] == path; }
  // Control thread, while it plays: every clip that keeps its pitch gets samples made for `bpm`, on a worker thread.
  // Until they are in, it plays what it has at another speed. Does nothing for the clips that have them.
  void stretchFor(const session::Set& set, const std::string& setFolder, double bpm);
  // Puts the finished ones into the engine, and calls `ready(clip)` for each. True while some are still being made.
  bool takeStretched(const std::function<void(int)>& ready);
  // How much longer pad `pad`'s samples are than its clip's part of the file: 1 as recorded.
  double padScale(int pad) const { return padScale_[(size_t)pad].load(std::memory_order_acquire); }
  // Control thread, once a frame: the EQ and filter knobs, moved a step towards where they are and sent to the engine's
  // effect slots. (Not the audio thread's job as the faders are: these go through a ring of their own.)
  // `bpm` is for the delay, whose time is in beats.
  void followEq(double bpm = 120.0);
  bool hasEq() const { return hasEq_; }
  // Control thread, now and then: frees the sample buffers the engine has finished with, and empties the engine's event
  // ring, keeping each track's largest level. The ring holds about a second of 32 tracks.
  void collect();
  // ---- track levels (decision 73) --------------------------------------------------------------------------------
  // Before open(): false leaves the engine unwatched (what the tests compare against).
  void setTrackLevels(bool on) { wantLevels_ = on; }
  bool trackLevels() const { return levels_; }   // the engine took the subscription at open()
  // While it plays (any thread): the audio thread tells the engine at the start of its next block, and again after a
  // refusal. An engine opened with setTrackLevels(false) stays unwatched.
  void watchLevels(bool on) { watchWanted_.store(on, std::memory_order_release); }
  bool watchingLevels() const { return watching_.load(std::memory_order_acquire); }   // what the engine last took
  // The control thread's: the largest peak of `track` collect() has seen since it was last asked, linear, at the end of
  // the track's effects: before its fader (the window multiplies by MixerState::trackGain). 0 when nothing was posted.
  float takeTrackPeak(int track) {
    return track >= 0 && track < session::kMaxTracks ? std::exchange(peaks_[track], 0.0f) : 0.0f;
  }
  // Throws away what is waiting, and what the engine has not posted yet: it belongs to a set that is gone. The audio
  // thread starts the watch over at its next block, and with it the engine's window of peaks.
  void dropTrackPeaks();
  // Control thread, with the audio running: waits (at most kAdoptWaitMs) until the audio side has adopted the pads a
  // loadPads() published. The engine applies a quantum's commands BEFORE it adopts that quantum's pads, so a pad start
  // queued in the same quantum as the publish would play a pad the engine does not have yet. Two quanta are waited for:
  // one that was already in flight at the publish may not see them. Only a publish needs this (Perform calls it then).
  void waitPadsAdopted();

  // ---- PadOutput (the AUDIO thread) ------------------------------------------------------------------------------
  void padEvent(const PadEvent& event) override;
  void allPadsStopped() override;

  // ---- PadRender (the AUDIO thread) ------------------------------------------------------------------------------
  void renderPads(int64_t blockStart, int frames, float* left, float* right) override;

  // What the engine answered since open(): the starts and stops it took, and the events it refused (E_ARG: a clip that
  // is not a pad, a bad frame; E_BUSY: its command ring was full; or no engine at all).
  uint64_t starts() const { return starts_.load(std::memory_order_relaxed); }
  uint64_t stops() const { return stops_.load(std::memory_order_relaxed); }
  uint64_t refused() const { return refused_.load(std::memory_order_relaxed); }

 private:
  // Frames one thunder_live_process call takes: a longer block is cut into these, with its own frames.
  static constexpr int kMaxBlock = 1024;

  // 16-bit layers on their way into the engine: left, right, left, right ...
  struct Layers {
    std::vector<std::vector<int16_t>> audio;
    std::vector<float> scale;   // one a layer
    std::vector<int> ids;       // ... and its group's id
    int64_t frames = 0;
    int rate = 48000;
  };
  // A stem clip's files as samples (float, the clip's gain not in them): the pad's part, warped by speed when `warp`.
  static bool readLayers(const session::Clip& clip, const std::string& setFolder, bool warp,
                         std::vector<std::vector<float>>* audio, int* rate, std::string* error);
  static std::unique_ptr<Layers> packLayers(const session::Clip& clip, std::vector<std::vector<float>>* audio, int rate);
  static void packLayer(const session::Clip& clip, size_t layer, std::vector<float>* left, std::vector<float>* right, Layers* out);
  // readLayers and packLayers, one layer at a time: only that one is ever held as float.
  static std::unique_ptr<Layers> readPacked(const session::Clip& clip, const std::string& setFolder, std::string* error,
                                            const std::atomic<bool>* stop = nullptr);
  int takeLayers(int pad, std::unique_ptr<Layers> layers);   // THUNDER_LIVE_OK or the engine's refusal
  int publish();   // thunder_live_pads_publish, and what it showed the audio side is noted
  bool shown_[kEnginePads] = {};     // the pad's buffer is in a published snapshot: only a running audio side lets it go
  std::string noRoom_[kEnginePads];
  void sendStems(int pad);

  HostCore& host_;
  uint64_t padBudget_ = 0;
  std::vector<int> layerIds_[kEnginePads];   // control thread; empty: not a layered pad
  std::string stemNote_[kEnginePads];        // why a stem clip plays as one file
  std::string stretchNote_;
  std::atomic<float> stemLevel_[kEnginePads][session::kStemIds];
  std::atomic<float> stemLow_[kEnginePads][session::kStemIds];
  std::atomic<float> stemHigh_[kEnginePads][session::kStemIds];
  std::atomic<bool> stemDirty_[kEnginePads] = {};
  thunder_live* live_ = nullptr;
  int rate_ = 0;
  void sendMixer(thunder_live* L);    // audio thread
  const session::MixerState* mixer_ = nullptr;
  // What the engine's strips were last told, per track (audio thread; reset by open() before the renderer is installed).
  struct SentStrip { double volume = -1.0; int pan = -1; int mute = -1; };
  SentStrip sent_[session::kMaxTracks];
  double sentMaster_ = -1.0;
  bool hasEq_ = false;
  // low, mid, high (gain 0 .. 1), the filter (-1 .. 1), delay and reverb (0 .. 1), as last sent
  static constexpr int kKnobs = 6;
  float eqNow_[session::kMaxTracks][kKnobs] = {};
  bool eqSent_[session::kMaxTracks][kKnobs] = {};
  double echoSecs_[session::kMaxTracks] = {};
  void drainEvents();   // control thread: the engine's one event consumer
  bool sendWatch(thunder_live* L, bool on);   // the ring's producer: open(), then the audio thread
  bool wantLevels_ = true, levels_ = false;
  std::atomic<bool> watchWanted_{true}, watching_{false}, rewatch_{false};
  float peaks_[session::kMaxTracks] = {};   // control thread
  std::atomic<bool> snapMixer_{true};   // the next values are set at once and not faded to (a new engine, a new set)
  std::atomic<int64_t> padFrames_[kEnginePads] = {};   // each pad's length in the device's frames: a legato start's end
  std::vector<float> left_, right_;   // the engine's own buffers, sized in open(): nothing is allocated after it
  std::string padKey_[kEnginePads];   // what each pad was made from (file, size, date, gain): the same key is not read again
  std::atomic<double> padScale_[kEnginePads];   // see padScale(); the audio thread turns a clip's speed into the pad's with it
  double padTried_[kEnginePads] = {};           // the last scale asked for, so one that cannot be made is not asked for again
  struct Made {
    int pad = 0;
    std::string key;      // the padKey it was made from: for a pad that is something else by now it is thrown away
    double scale = 1.0;
    int rate = 48000;
    std::vector<float> left, right;
    std::unique_ptr<Layers> layers;   // a layered pad: these and not left / right
    std::string failed;               // a layered pad that could not be stretched: its clip's name
  };
  struct Workshop {
    std::mutex lock;
    std::vector<Made> made;
    std::atomic<bool> stop{false};
    std::atomic<bool> busy{false};
    // prepareLayers(): what its thread made, under `lock`; `ready` names it (with no layers when they could not be read).
    std::string ready, wanted;   // `wanted`: what is being made is still asked for
    std::unique_ptr<Layers> prepared;
    std::atomic<bool> preparing{false};
  };
  std::shared_ptr<Workshop> workshop_ = std::make_shared<Workshop>();   // shared with the worker, which may outlive this
  std::string failedPath_[kEnginePads];       // the file loadPads() could not give the pad
  std::string padPath_[kEnginePads];          // the clip's file the pad's samples came from
  bool hasAudio_[kEnginePads] = {};   // the pads loadPads() gave samples to (a clip that lost its file must lose its pad)
  int loaded_ = 0;
  std::atomic<bool> stopAll_{false};  // the UI asked for it: the audio thread's next block stops the engine's voices
  std::atomic<uint64_t> starts_{0};
  std::atomic<uint64_t> stops_{0};
  std::atomic<uint64_t> refused_{0};
};

class Perform final : private BlockSink {
 public:
  // `pads` may be null: the performance then runs the engine's own pads (EnginePads), which is what the app does. The
  // host is not started here: call play(), or let the first press start it. The sink is installed now and removed in the
  // destructor, which stops the audio first.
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
  // An EDIT of the open set while it plays: the audio goes on, what is playing and queued goes on, the tempo and the
  // faders stay where they are (a new track's come from the set). New or changed clip files are read here, on the
  // calling thread, and are in the engine before the grid can launch them. An edit must not renumber clips: use
  // freeClip() for a new one. False, with a reason, when the set is not valid (nothing changed).
  bool editSet(const session::Set& set, std::string* error = nullptr);
  // The index a new clip may take in `set`: one no cell holds and no track is playing, or a new one at the end.
  int freeClip(const session::Set& set) const;
  bool loadSet(const std::string& path, std::string* error = nullptr);
  // The same set seen from another folder (its first save): `set` has its paths written for `folder`. The music goes on.
  bool moveTo(const session::Set& set, const std::string& folder, std::string* error = nullptr);
  // The set as a file, with the tempo the transport is at (a tempo change since the load belongs to the performance)
  // and the mixer's live values (decision 32: a fader is not an edit of the set, so saving is where it is written).
  bool saveSet(const std::string& path, std::string* error = nullptr) const;

  // ---- the mixer ------------------------------------------------------------------------------------------------
  // Beat repeat, held down (Launcher::setRepeat): in beats, 0 lets go.
  void setRepeat(int track, double beats) { launcher_.setRepeat(track, beats); }
  double repeat(int track) const { return launcher_.repeat(track); }

  // The cue (cue.h): the clip on a cell into the headphones, or out of them when it is there already. False with `error`
  // when the cell has no clip, or there is no output for it (HostCore::setCueOut).
  bool cue(int track, int scene, std::string* error = nullptr);
  void stopCue() { cue_.stop(); }
  int cuedClip() const { return cue_.clip(); }
  Cue& cuePlayer() { return cue_; }

  // The live mixer: volume, pan, mute, solo and crossfader side per track, plus the crossfader and its curve. The UI
  // writes it while the audio runs (a fader drag may not stop the device), and the gain rules live in it, so the UI
  // and a later engine read one answer (docs/DECISIONS.md item 28).
  session::MixerState& mixer() { return mixer_; }
  const session::MixerState& mixer() const { return mixer_; }

  // ---- stem clips (decision 61) ---------------------------------------------------------------------------------
  // The groups a clip asks for and its layers are part of the set (session::Clip, edited with editSet). The faders are
  // live like the mixer's: set here from any thread, lock-free, and written into the file by saveSet. A set swapped in,
  // or an edit that changes a clip's saved faders or song, brings in the set's own.
  void setStemFader(int clip, int id, const session::StemFader& fader) { enginePads_.setStemFader(clip, id, fader); }
  // Before an edit that gives `clip` its stem layers, `next` being the clip as it will be: false while they are still
  // being read on the side (EnginePads::prepareLayers), so that the window goes on.
  void dropPreparedStems() { enginePads_.dropPrepared(); }
  bool prepareStems(int clip, const session::Clip& next) {
    return pads_ != &enginePads_ || !enginePads_.ready() || enginePads_.prepareLayers(clip, next, mediaFolder_);
  }
  session::StemFader stemFader(int clip, int id) const { return enginePads_.stemFader(clip, id); }
  // The clip plays as layers (false while its stems are being made, or when they did not fit).
  bool layered(int clip) const { return enginePads_.layered(clip); }
  std::string stemNote(int clip) const { return enginePads_.stemNote(clip); }
  std::string takeStretchNote() { return enginePads_.takeStretchNote(); }
  // The open set with the stem faders where they are now, not where it was loaded with them: what an edit starts from
  // and what a save writes, so a copy of a clip takes the faders a person hears.
  session::Set liveSet() const;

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
  // A tap at `seconds` on any steady clock (the audio may not be running yet): the tempo the taps give, set at once, or
  // 0 while there are too few.
  double tapTempo(double seconds);
  void setNudge(double factor) { transport_.setNudge(factor); }   // while held: 1 is off
  double beat() const { return transport_.beat(); }        // quarter notes since the transport started
  int64_t frame() const { return transport_.frame(); }
  const session::Transport& transport() const { return transport_; }

  // The host stopped underneath us (Android pauses the activity): the clock restarts from zero at the next start,
  // so nothing that was queued against the old grid survives, and the engine has nothing sounding.
  void hostStopped();

  // ---- the grid's presses (UI thread) --------------------------------------------------------------------------
  // Presses a cell: a clip launches (and starts the transport if it was stopped), a stop cell stops the track. The
  // return is the frame the change is due on, as an estimate, or -1 with `error` set. A clip whose file is missing or did
  // not load is refused (deadClip), unless `coming`: its file is being made.
  int64_t press(int track, int scene, std::string* error = nullptr, bool coming = false);
  // Why a clip that has a file cannot be heard, or "" (also for a clip with no file: that is a pad not yet filled).
  std::string deadClip(int clip) const;
  // The finger came up: a gate or a repeat stops at its next line.
  void release(int track, int clip = -1);   // `clip`: the one the finger was on
  // The track's stop button (or a stop cell's own press, which press() forwards here).
  int64_t stopTrack(int track, bool forEdit = false);   // forEdit: see Launcher::requestStop
  // The row's play button: every clip in the scene, every stop cell stops its track.
  void launchScene(int scene);

  // ---- the state the grid draws (any thread; queued* only from the pressing thread) ------------------------------
  bool trackPlaying(int track) const { return launcher_.playing(track); }
  int playingClip(int track) const { return launcher_.playingClip(track); }
  bool trackQueued(int track) const { return launcher_.queued(track); }
  int queuedClip(int track) const { return launcher_.queuedClip(track); }
  // The frame the queued change lands on, as the audio thread last retimed it; -1 when none is known.
  int64_t queuedFrame(int track) const { return launcher_.queuedFrame(track); }
  // Where the playing clip is, 0 .. 1 of its length, or -1 when the track is silent or the clip has no length.
  double clipProgress(int track) const;

  // The engine the grid's pads start, or null when a shell or a test passed another PadOutput. Control thread: its
  // engine handle is where a clip's audio goes.
  // UI thread, once a frame: the engine's finished buffers, and the clips that keep their pitch (EnginePads::stretchFor)
  // once the tempo has stood still for a moment. A nudge is not a tempo: it bends the pitch, as on a deck.
  void collect();
  bool stretching() const { return stretching_; }
  EnginePads* enginePads() { return pads_ == &enginePads_ ? &enginePads_ : nullptr; }
  // EnginePads::takeTrackPeak (collect() gathers them).
  float takeTrackPeak(int track) { return enginePads_.takeTrackPeak(track); }
  void watchLevels(bool on) { enginePads_.watchLevels(on); }   // EnginePads::watchLevels

  // The folder the open set's stored audio paths resolve against ("" when it was not loaded from a file). Setting it
  // makes the set's clips load into the engine again, so a shell that opens a set with a folder sets it before play().
  void setFolder(std::string folder);
  // Why the last load of the set's clips into the engine failed, "" when all of them loaded. The grid runs either way.
  const std::string& padError() const { return padError_; }
  // Why the last cue could not be heard; asking takes it away.
  std::string takeCueError() { return std::exchange(cueError_, std::string()); }

  // ---- what the audio thread decided, drained by the UI ---------------------------------------------------------
  // Copies up to `capacity` events into `out` in frame order, oldest first; the rest wait for the next call. The UI
  // logs them today; the engine's pad start will be fed by the same events.
  int drainPadEvents(PadEvent* out, int capacity);
  uint64_t padEventsApplied() const { return padsApplied_.load(std::memory_order_relaxed); }
  uint64_t padEventsDropped() const { return padsDropped_.load(std::memory_order_relaxed); }

  // The AUDIO thread's block (the host's BlockSink calls it). Public so a test can drive the session with no device
  // and no clock of its own. `blockStart` is the callback's first host frame.
  void advanceBlock(int64_t blockStart, int frames);
  // Blocks whose `blockStart` disagreed with the transport's frame, which are one timeline: the first play catches a
  // late-anchored clock up once (see advanceBlock), and nothing else may add to it.
  uint64_t frameMismatches() const { return frameMismatches_.load(std::memory_order_relaxed); }

  // The event ring: the audio thread writes, the UI reads. A power of two.
  static constexpr int kPadRing = 512;

 private:
  void onBlock(int64_t blockStart, int frames) override { advanceBlock(blockStart, frames); }
  void syncClock(double bpm);
  bool loadEnginePads() { return loadEnginePads(launcher_.set()); }
  bool loadEnginePads(const session::Set& set);                 // control thread: the set's clips into the engine; true when it published them
  void pushPad(const PadEvent& event);   // audio thread
  void takeStemFaders(const session::Set& set, const session::Set* before);
  session::TimePoint clockNow() const { return transport_.now(); }

  HostCore& host_;
  session::Transport transport_;
  session::Launcher launcher_;
  session::MixerState mixer_;
  PadOutput* pads_ = nullptr;
  double stretchBpm_ = 0.0;       // the tempo the UI thread saw last, and since when
  double stretchSince_ = 0.0;
  bool stretching_ = false;
  EnginePads enginePads_;
  Cue cue_;
  std::string mediaFolder_;   // the set's media folder: a clip's file resolves against it
  std::string cueError_;
  std::string padError_;      // why the last loadEnginePads() failed ("" when it did not)
  bool padsStale_ = true;     // the set has not been loaded into the engine yet (or the engine was opened since)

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
