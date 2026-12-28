// The phase 1 launch scheduler: what a press asks for, when it lands, and what the track is doing.
//
// It is deliberately engine-free and input-free. The grid (touch on the phone, a mouse on the desktop) and the
// engine's song publication both sit outside it: a press becomes requestLaunch(), the audio clock becomes
// advance(), and the events it hands back carry the exact device frame each change lands on, so the engine can be told
// `at` that frame. That keeps the one hard promise of the plan — sample-accurate launches — testable without a
// device, a window or a finger.
//
// Two threads, one way between them (docs/ARCHITECTURE.md, "The session core across threads"). The UI thread calls
// requestLaunch / requestStop / requestScene / release, which only write a bounded lock-free press queue; the audio
// thread calls advance(), which drains the queue at the top of its block and then schedules exactly as before.
// Everything the scheduler decides with lives on the audio thread. The UI reads it back from a small atomic view that
// advance() publishes, so a UI reading is at most one block old in value but never a race in memory. A press the UI
// has made but the audio thread has not drained yet is answered from the queue itself, so a pad lights up as queued
// on the press, not one block later.
//
// The set itself is read by both threads and written by neither while the audio thread runs: setSet() is a
// control-thread call for a stopped engine (the host stops the device, swaps the set, starts it again).
//
// Time is the Transport's (frame, beat). A press is resolved to a frame when the audio thread drains it, from the
// TimePoint the UI captured at the press (so a launch is one fixed sample, not a beat recomputed every block); a tempo
// change before the boundary retimes the queued frame from its beat, so a nudge moves the frame and not the musical
// moment.
#ifndef TP_SESSION_LAUNCHER_H
#define TP_SESSION_LAUNCHER_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "session.h"
#include "transport.h"

namespace tp {
namespace session {

class Launcher {
 public:
  // Launch starts a clip (a press, a scene); Retrigger restarts a clip that is already playing — a repeat's grid line
  // while its finger is down, or a loop at its own length (decision 23) — so the host can restart the pad it has
  // rather than take it for a new launch; Stop silences the track.
  // Resync is a clip that follows the set's tempo and is already playing: the tempo moved, so it goes on from where it is
  // at another speed.
  enum class EventKind { Launch, Stop, Retrigger, Resync };

  struct Event {
    EventKind kind = EventKind::Launch;
    int track = 0;
    int clip = -1;
    int64_t frame = 0;    // the device frame the change lands on
    int64_t offset = 0;   // where in the clip it starts, in the device's frames at the clip's own speed (legato, resync)
    double rate = 1.0;    // the speed to play it at: 1 is as recorded
  };

  // How many presses can wait for the audio thread. The audio thread drains every press at the top of a block, so
  // this is a whole block's worth of fingers — and of a whole row of them — several times over. A full queue refuses
  // the press (the request returns -1, or reports -1 per track) rather than waiting: the audio thread may never wait
  // for anything, and the UI may not block on it either.
  static constexpr int kQueueCapacity = 256;

  // One block's events: a fixed buffer, sized for the worst the host's block shape can ask for. 32 tracks, each with
  // a re-trigger on every 1/16 at the fastest tempo the transport allows inside a 4096-frame block (five), plus the
  // clip's end stop, is 192; a loop's restart spends the same re-trigger budget. If a block ever needs more, the
  // events that do not fit stay queued and land on the next
  // block rather than being dropped, so a repeat never loses its stop. advance() never returns more than this.
  static constexpr int kMaxEvents = 256;

  Launcher();
  explicit Launcher(const Set& set);
  ~Launcher();
  Launcher(const Launcher&) = delete;
  Launcher& operator=(const Launcher&) = delete;

  // A copy, so a loaded or edited set can be handed over at any time. Queued launches, playing tracks and any press
  // still waiting in the queue are cleared: a new set is a new performance. Control thread, with the audio thread
  // stopped (the host stops the device first).
  void setSet(const Set& set);
  // An EDIT of the open set while it plays: the audio thread adopts it at the top of its next block, before it takes any
  // press made after this call, and what is playing or queued goes on. A clip's index is its identity, so an edit may
  // change clips and add new ones but must not renumber them. A playing track the edit removed is stopped; a playing
  // clip follows its new loop flag, and its new length from its next restart. The pressing thread's call. It allocates
  // and frees here, never on the audio thread.
  void updateSet(const Set& set);
  // The samples of a clip that follows the tempo were made again: a playing one goes over to them now, from where it is.
  void requestResync(int clip) {
    if (clip >= 0 && clip < 256) resyncClips_[(size_t)clip / 64].fetch_or(1ull << (clip % 64), std::memory_order_release);
  }
  // Beat repeat, held down: the last `beats` of what the track plays, over and over on that grid (0.5 is every 1/8), until
  // it is set back to 0. The clip goes on underneath, silent, and is heard again from where it would have been. Any thread.
  void setRepeat(int track, double beats) {
    if (track >= 0 && track < kMaxTracks) repeatWant_[(size_t)track].store(beats > 0.0 ? (float)beats : 0.0f, std::memory_order_release);
  }
  double repeat(int track) const {
    return track >= 0 && track < kMaxTracks ? (double)repeatWant_[(size_t)track].load(std::memory_order_acquire) : 0.0;
  }
  // The pressing thread's copy: what the grid draws. The audio thread reads its own (`live_`).
  const Set& set() const { return set_; }

  void reset();

  // Queue a clip (the grid's press). A clip that is already queued is replaced by this one. In Toggle mode, pressing
  // the playing clip queues a stop instead. Gate and Repeat remember that the finger is down.
  // Returns the frame the launch is due on as an estimate (the tempo may move before then, and the audio thread
  // decides again from its own state; the returned Event is authoritative), or -1 with `error` set. A stop cell is
  // not a clip and is refused with a reason that says so: the grid's stop slot belongs to requestStop().
  int64_t requestLaunch(int track, int scene, const TimePoint& now, std::string* error = nullptr);

  // Queue a stop (the track's stop button, or a stop slot in the grid). `forEdit`: asked because an edit took the playing
  // clip off its track; an edit that puts it back before the stop lands (UNDO) calls that stop off.
  int64_t requestStop(int track, const TimePoint& now, bool forEdit = false);

  // Launch a scene: every clip in the row, every stop slot stops its track, empty cells do nothing. A scene has no
  // finger on any cell, so a gate or repeat clip in the row plays once, to its length, held down by nobody. `frames`,
  // when given, gets one estimate per track (-1 where nothing would be queued).
  void requestScene(int scene, const TimePoint& now, std::vector<int64_t>* frames = nullptr);

  // The finger came up: a gate or repeat cancels a launch that has not landed; one that is playing stops at the
  // next boundary.
  // `clip` is the one it was holding: lifted from a pad that another pad of the track has taken over from, it does nothing.
  // -1: whatever the track holds.
  void release(int track, const TimePoint& now, int clip = -1);

  // The audio clock: give it the block's start and length. It first applies every press the UI has queued, then fills
  // the launcher's own buffer with every change due inside the block, in frame order (a stop before a launch on the
  // same frame), and returns how many there are. Read them with events(); the pointer stays valid until the next
  // advance(). Nothing fires while the transport is stopped. It allocates nothing, takes no lock and waits for
  // nothing, so it can run in the device's callback.
  int advance(const TimePoint& blockStart, int frames);
  const Event* events() const { return events_; }

  // The last state advance() published. Any thread may call these; the value can be one block old.
  bool playing(int track) const;
  int playingClip(int track) const;   // -1 when the track is silent
  int64_t playingSince(int track) const;
  // The frame the playing clip's first sample falls on (before playingSince() after a legato launch), so a clip's
  // position is `now - playingOrigin()`. -1 when the track is silent.
  int64_t playingOrigin(int track) const;
  // True when the track has a change waiting: in the queue (a press the audio thread has not drained) or in the
  // scheduler (queued for a boundary). The release of a queued gate or repeat answers "not queued" at once: it cannot be
  // undone. A release that calls nothing off is not counted.
  bool queued(int track) const;
  int queuedClip(int track) const;    // -1 for a queued stop
  int64_t queuedFrame(int track) const;

 private:
  struct Pending {
    bool active = false;
    bool stop = false;
    double atBeat = 0.0;
    int64_t atFrame = 0;
    int clip = -1;
    bool overStop = false;    // it took the place of a queued stop: if it is called off, that stop is still owed
    bool retrigger = false;   // a repeat's next re-trigger, not a fresh press: the event is a Retrigger
    bool forEdit = false;     // a stop asked for because the clip was taken off the track (see requestStop)
    bool overEdit = false;    // ... and the stop owed by overStop is such a one
  };
  struct Playing {
    bool active = false;
    int clip = -1;
    int64_t startFrame = 0;    // the frame this pass sounded from
    int64_t originFrame = 0;   // where the clip's first sample falls: startFrame less a legato launch's offset
    int64_t endFrame = 0;      // a one-shot's end; 0: none known, or the clip loops
    // The frame a looping clip restarts on (decision 23), -1 when it does not. It is kept apart from the track's queue:
    // a clip waiting for its line must not take the loop away from the one still playing. It is anchored to the clip's
    // own length in frames, so a tempo change never moves it.
    int64_t loopAt = -1;
    // A clip that follows the tempo (Clip::sync): its length and place are in beats, and the frames above are worked out
    // from them again whenever the tempo moves. 0 beats: it plays at its own speed.
    double clipBeats = 0.0;
    double originBeat = 0.0;     // the beat its first sample falls on
    bool resync = false;         // the tempo moved since its speed was set
    bool looped = false;         // it has restarted: what came before its first sample is its own end
    int64_t resyncedAt = 0;      // when it last was: a dragged tempo slider must not restart the sound every block
  };

  // A beat repeat on a track, the audio thread's own. The part it repeats starts at `from`, as a fraction of the clip.
  struct Roll {
    double beats = 0.0;      // the grid it repeats on; 0: none
    double from = 0.0;
    double nextBeat = 0.0;   // the line of the next repeat
    bool sounding = false;   // it has repeated: the track no longer sounds from the clip's own place
  };

  // One press, as the UI understood it when it made it. The audio thread resolves it again against the authoritative
  // state, so a stale UI view can only pick a different *estimate*, never a different launch. `stopIntent` is the
  // producer's answer to "is this a toggle's stop or a stop button"; `estimate` is the frame it told the UI.
  struct Press {
    enum class Kind : int { Launch, Stop, Release, Scene } kind = Kind::Launch;
    int track = -1;
    int scene = -1;
    int clip = -1;
    bool press = true;   // a finger is on that cell (a scene has none)
    bool stopIntent = false;
    bool forEdit = false;
    int64_t estimate = -1;
    TimePoint now;
  };

  // What advance() publishes for the UI: the scheduler's own state, one atomic each.
  struct View {
    std::atomic<int> playingClip{-1};
    std::atomic<int64_t> playingSince{-1};
    std::atomic<int64_t> playingOrigin{-1};
    std::atomic<bool> queuedActive{false};
    std::atomic<bool> queuedStop{false};
    std::atomic<int> queuedClip{-1};
    std::atomic<int64_t> queuedFrame{-1};
  };

  // The UI thread. False when the queue is full (the audio thread is not draining).
  bool pushPress(const Press& p);
  // What the pressing thread still has waiting for this track, if anything: the newest press in the queue that
  // touches it. Only the thread that presses may read the queue: its slots are recycled for the next press as soon as
  // the audio thread has taken them, and nothing orders another thread's read against that reuse (ThreadSanitizer
  // found exactly that when a second thread read the queue). Any other thread gets the published view instead, which
  // is a block old. In the app these are the same thread: the window presses and draws.
  const Press* newestPress(int track) const;
  static size_t threadKey();

  // The audio thread.
  void adopt(const TimePoint& now);   // takes an updateSet() that is waiting; a removed track's stop is at `now`
  void followRepeat(int track, const TimePoint& now);   // the button went down, up or to another size
  static void place(Playing* p, const TimePoint& now);   // the frames of a synced clip, from its beats
  void drain(uint32_t tail, const TimePoint& blockStart, double ahead);
  void publish();
  void applyLaunch(int track, int scene, const TimePoint& now, bool press);
  void queueClip(int track, int index, const TimePoint& now, bool press);
  void queueStop(int track, const TimePoint& now, bool forEdit = false);
  void oweStop(int track, const TimePoint& now, bool forEdit);   // the stop a launch that is called off had replaced
  void applyScene(int scene, const TimePoint& now);
  void applyRelease(int track, const TimePoint& now, int clip);

  bool trackOk(int track) const;
  static double gridFor(const Set& set, int clip);   // the clip's quantize, in beats (0 = none)
  static double boundaryFor(const Set& set, int clip, double beat);
  int64_t frameFor(const TimePoint& now, double beat) const;

  // The UI's view of whether a press on this clip would stop it (Toggle) rather than launch it.
  bool toggleStops(int track, int clip) const;
  bool queuedIsStop(int track) const;
  bool pushEvent(const Event& e);   // false when this block's buffer is full

  Set set_;                         // the pressing thread's
  Set* live_ = nullptr;             // the audio thread's own copy (never null)
  std::atomic<Set*> incoming_{nullptr};   // an edit waiting for the audio thread
  // The copies it gave back, freed by the next updateSet(). Two: it can take one more between that freeing and its hand-over.
  std::atomic<Set*> retired_[2] = {};
  // Fixed arrays: a set that grows while it plays must not allocate here.
  Pending pending_[kMaxTracks];
  Playing playing_[kMaxTracks];
  bool held_[kMaxTracks] = {};
  int heldClip_[kMaxTracks] = {};
  Roll roll_[kMaxTracks];
  std::atomic<float> repeatWant_[kMaxTracks] = {};
  Playing before_[kMaxTracks];      // playing_ as it was at the top of this block: the one-shot end pass needs it
  Event events_[kMaxEvents];
  int eventCount_ = 0;
  std::atomic<uint64_t> resyncClips_[4] = {};
  double expectedBeat_ = 0.0;   // where the last block ended: a block that starts elsewhere is a restarted transport
  TimePoint last_;        // the clock advance() last saw: a tempo change is read against it

  Press press_[kQueueCapacity];
  std::atomic<uint32_t> head_{0};   // the audio thread's read end
  std::atomic<uint32_t> tail_{0};   // the UI thread's write end
  std::atomic<size_t> pressOwner_{0};   // the thread that presses (0 until the first press): the only one that reads back
  View view_[kMaxTracks];
};

}  // namespace session
}  // namespace tp
#endif
