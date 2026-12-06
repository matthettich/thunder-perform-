// The phase 1 launch scheduler: what a press asks for, when it lands, and what the track is doing.
//
// It is deliberately engine-free and input-free. The grid (touch on the phone, a mouse on the desktop) and the
// engine's song publication both sit outside it: a press becomes requestLaunch(), the audio clock becomes
// advance(), and the events it returns carry the exact device frame each change lands on, so the engine can be told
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
  // authoritative), or -1 with `error` set.
  int64_t requestLaunch(int track, int scene, const TimePoint& now, std::string* error = nullptr);

  // Queue a stop (the track's stop button, or a stop slot in the grid).
  int64_t requestStop(int track, const TimePoint& now);

  // Launch a scene: every clip in the row, every stop slot stops its track, empty cells do nothing. `frames`, when
  // given, gets one estimate per track (-1 where nothing was queued).
  void requestScene(int scene, const TimePoint& now, std::vector<int64_t>* frames = nullptr);

  // The finger came up: a gate cancels a launch that has not landed, or stops at the next boundary; repeat stops
  // at the next boundary.
  void release(int track, const TimePoint& now);

  // The audio clock: give it the block's start and length; it returns every change due inside the block, in frame
  // order (a stop before a launch on the same frame). Nothing fires while the transport is stopped.
  std::vector<Event> advance(const TimePoint& blockStart, int frames);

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
  };
  struct Playing {
    bool active = false;
    int clip = -1;
    int64_t startFrame = 0;
    int64_t endFrame = 0;   // 0: no known end (no audio)
  };

  bool trackOk(int track) const;
  int64_t queueClip(int track, int index, const TimePoint& now, bool allowToggle, std::string* error);
  double gridFor(int clip) const;                 // the clip's quantize, in beats (0 = none)
  double boundaryFor(int clip, double beat) const;
  int64_t frameFor(const TimePoint& now, double beat) const;

  Set set_;
  std::vector<Pending> pending_;
  std::vector<Playing> playing_;
  std::vector<bool> held_;
  TimePoint last_;
};

}  // namespace session
}  // namespace tp
#endif
