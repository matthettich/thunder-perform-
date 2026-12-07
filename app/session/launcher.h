// The phase 1 launch scheduler: what a press asks for, when it lands, and what the track is doing.
//
// It is deliberately engine-free and input-free. The grid (touch on the phone, a mouse on the desktop) and the
// engine's song publication both sit outside it: a press becomes requestLaunch(), the audio clock becomes
// advance(), and the events it hands back carry the exact device frame each change lands on, so the engine can be told
// `at` that frame. That keeps the one hard promise of the plan — sample-accurate launches — testable without a
// device, a window or a finger.
//
// Time is the Transport's (frame, beat). A press is resolved to a frame when it is queued (so a launch is one fixed
// sample, not a beat recomputed every block); a tempo change before the boundary retimes the queued frame from its
// beat, so a nudge moves the frame and not the musical moment.
#ifndef TP_SESSION_LAUNCHER_H
#define TP_SESSION_LAUNCHER_H

#include <cstdint>
#include <string>
#include <vector>

#include "session.h"
#include "transport.h"

namespace tp {
namespace session {

class Launcher {
 public:
  // Launch starts a clip (a press, a scene); Retrigger restarts a repeat clip that is already playing and still held
  // down, so the host can restart the pad it has rather than take it for a new launch; Stop silences the track.
  enum class EventKind { Launch, Stop, Retrigger };

  struct Event {
    EventKind kind = EventKind::Launch;
    int track = 0;
    int clip = -1;
    int64_t frame = 0;    // the device frame the change lands on
    int64_t offset = 0;   // Launch: where in the clip it starts (legato; 0 without)
  };

  Launcher();
  explicit Launcher(const Set& set);

  // A copy, so a loaded or edited set can be handed over at any time. Queued launches and playing tracks are
  // cleared: a new set is a new performance.
  void setSet(const Set& set);
  const Set& set() const { return set_; }

  void reset();

  // Queue a clip (the grid's press). A clip that is already queued is replaced by this one. In Toggle mode, pressing
  // the playing clip queues a stop instead. Gate and Repeat remember that the finger is down.
  // Returns the frame the launch is due on (an estimate: the tempo may move before then; the returned Event is
  // authoritative), or -1 with `error` set. A stop cell is not a clip and is refused with a reason that says so: the
  // grid's stop slot belongs to requestStop().
  int64_t requestLaunch(int track, int scene, const TimePoint& now, std::string* error = nullptr);

  // Queue a stop (the track's stop button, or a stop slot in the grid).
  int64_t requestStop(int track, const TimePoint& now);

  // Launch a scene: every clip in the row, every stop slot stops its track, empty cells do nothing. A scene has no
  // finger on any cell, so a gate or repeat clip in the row plays once, to its length, held down by nobody. `frames`,
  // when given, gets one estimate per track (-1 where nothing was queued).
  void requestScene(int scene, const TimePoint& now, std::vector<int64_t>* frames = nullptr);

  // The finger came up: a gate or repeat cancels a launch that has not landed; one that is playing stops at the
  // next boundary.
  void release(int track, const TimePoint& now);

  // The audio clock: give it the block's start and length; it fills the launcher's own buffer with every change due
  // inside the block, in frame order (a stop before a launch on the same frame), and returns how many there are. Read
  // them with events(); the pointer stays valid until the next advance(). Nothing fires while the transport is
  // stopped. It allocates nothing, so it can run in the device's callback.
  int advance(const TimePoint& blockStart, int frames);
  const Event* events() const { return events_; }

  bool playing(int track) const;
  int playingClip(int track) const;   // -1 when the track is silent
  int64_t playingSince(int track) const;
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
    bool retrigger = false;   // a repeat's next re-trigger, not a fresh press: the event is a Retrigger
  };
  struct Playing {
    bool active = false;
    int clip = -1;
    int64_t startFrame = 0;
    int64_t endFrame = 0;   // 0: no known end (no audio)
  };

  // One block's events: a fixed buffer, sized for the worst the host's block shape can ask for. 32 tracks, each with
  // a re-trigger on every 1/16 at the fastest tempo the transport allows inside a 4096-frame block (five), plus the
  // clip's end stop, is 192. If a block ever needs more, the events that do not fit stay queued and land on the next
  // block rather than being dropped, so a repeat never loses its stop.
  static constexpr int kMaxEvents = 256;

  bool push(const Event& e);   // false when this block's buffer is full

  bool trackOk(int track) const;
  // `press` is true when a finger (or the mouse) is on that cell: only a press holds a gate or repeat down, and only
  // a press can toggle a playing clip off.
  int64_t queueClip(int track, int index, const TimePoint& now, bool press, std::string* error);
  double gridFor(int clip) const;                 // the clip's quantize, in beats (0 = none)
  double boundaryFor(int clip, double beat) const;
  int64_t frameFor(const TimePoint& now, double beat) const;

  Set set_;
  std::vector<Pending> pending_;
  std::vector<Playing> playing_;
  std::vector<bool> held_;
  std::vector<Playing> before_;   // playing_ as it was at the top of this block: the one-shot end pass needs it
  Event events_[kMaxEvents];
  int eventCount_ = 0;
  TimePoint last_;
};

}  // namespace session
}  // namespace tp
#endif
