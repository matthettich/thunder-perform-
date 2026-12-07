#include "launcher.h"

#include <algorithm>
#include <cmath>

namespace tp {
namespace session {
namespace {

constexpr double kEps = 1e-9;

double framesPerBeat(const TimePoint& t) {
  const double nudge = t.nudge > 0.0 ? t.nudge : 1.0;
  if (!(t.bpm > 0.0) || t.sampleRate <= 0) return 1.0;
  return (double)t.sampleRate * 60.0 / (t.bpm * nudge);
}

// The first grid line at or after `beat`. A press exactly on a line lands at once (the ceil of an exact multiple is
// that multiple); a press just after it (the usual case, a callback's worth of frames) waits for the next.
double nextBoundary(double beat, double grid) {
  if (!(grid > 0.0)) return beat;
  double n = std::ceil(beat / grid - kEps);
  if (n < 0.0) n = 0.0;
  return n * grid;
}

int eventOrder(Launcher::EventKind k) {
  switch (k) {
    case Launcher::EventKind::Stop: return 0;
    case Launcher::EventKind::Retrigger: return 1;
    case Launcher::EventKind::Launch: return 2;
  }
  return 2;
}

}  // namespace

Launcher::Launcher() {
  set_.reset();
  reset();
}

Launcher::Launcher(const Set& set) : set_(set) { reset(); }

void Launcher::setSet(const Set& set) {
  set_ = set;
  reset();
}

void Launcher::reset() {
  pending_.assign((size_t)set_.trackCount(), Pending());
  playing_.assign((size_t)set_.trackCount(), Playing());
  held_.assign((size_t)set_.trackCount(), false);
  before_.assign((size_t)set_.trackCount(), Playing());
  eventCount_ = 0;
  last_ = TimePoint();
}

bool Launcher::trackOk(int track) const { return track >= 0 && track < set_.trackCount(); }

double Launcher::gridFor(int clip) const { return quantizeBeats(set_.effectiveQuantize(clip)); }

double Launcher::boundaryFor(int clip, double beat) const { return nextBoundary(beat, gridFor(clip)); }

int64_t Launcher::frameFor(const TimePoint& now, double beat) const {
  return now.frame + (int64_t)std::llround((beat - now.beat) * framesPerBeat(now));
}

int64_t Launcher::queueClip(int track, int index, const TimePoint& now, bool press, std::string* error) {
  if (error) error->clear();
  const Clip* clip = set_.clip(index);
  if (!trackOk(track) || !clip) {
    if (error) *error = "the slot is empty (nothing to launch)";
    return -1;
  }
  last_ = now;

  // Toggle: the same press that started it stops it. The stop is queued on the set's grid, so the off lands on a
  // line like the on did. A scene launch does not toggle: it starts every clip in its row (press false).
  if (press && clip->mode == LaunchMode::Toggle && playing_[(size_t)track].active &&
      playing_[(size_t)track].clip == index &&
      !(pending_[(size_t)track].active && !pending_[(size_t)track].stop && pending_[(size_t)track].clip == index)) {
    const double at = nextBoundary(now.beat, quantizeBeats(set_.quantize));
    const int64_t frame = frameFor(now, at);
    pending_[(size_t)track] = Pending{true, true, at, frame, -1};
    return frame;
  }

  // Only a press holds a clip down. A scene launch has no finger on the cell, so its gate and repeat clips play once,
  // to their length, instead of looping until a release that can never come.
  if (press && (clip->mode == LaunchMode::Gate || clip->mode == LaunchMode::Repeat)) held_[(size_t)track] = true;

  const double at = boundaryFor(index, now.beat);
  const int64_t frame = frameFor(now, at);
  pending_[(size_t)track] = Pending{true, false, at, frame, index};
  return frame;
}

int64_t Launcher::requestLaunch(int track, int scene, const TimePoint& now, std::string* error) {
  if (error) error->clear();
  if (!trackOk(track) || !set_.inGrid(track, scene)) {
    if (error) *error = "the slot is outside the grid";
    return -1;
  }
  const Cell& c = set_.cell(track, scene);
  if (c.kind == CellKind::Stop) {
    if (error) *error = "that slot is a stop, not a clip (stop the track with requestStop)";
    return -1;
  }
  return queueClip(track, c.clip, now, true, error);
}

int64_t Launcher::requestStop(int track, const TimePoint& now) {
  if (!trackOk(track)) return -1;
  last_ = now;
  const double at = nextBoundary(now.beat, quantizeBeats(set_.quantize));
  const int64_t frame = frameFor(now, at);
  pending_[(size_t)track] = Pending{true, true, at, frame, -1};
  held_[(size_t)track] = false;
  return frame;
}

void Launcher::requestScene(int scene, const TimePoint& now, std::vector<int64_t>* frames) {
  if (scene < 0 || scene >= set_.sceneCount()) return;
  if (frames) frames->assign((size_t)set_.trackCount(), -1);
  for (int t = 0; t < set_.trackCount(); t++) {
    const Cell& c = set_.cell(t, scene);
    int64_t at = -1;
    // No press: nothing in the row is held down by the scene.
    if (c.kind == CellKind::Clip) at = queueClip(t, c.clip, now, false, nullptr);
    else if (c.kind == CellKind::Stop) at = requestStop(t, now);
    if (frames) (*frames)[(size_t)t] = at;
  }
}

void Launcher::release(int track, const TimePoint& now) {
  if (!trackOk(track)) return;
  held_[track] = false;
  last_ = now;

  const int index = (pending_[track].active && !pending_[track].stop) ? pending_[track].clip
                                                                     : (playing_[track].active ? playing_[track].clip : -1);
  const Clip* clip = set_.clip(index);
  if (!clip) return;

  if (clip->mode == LaunchMode::Gate) {
    // A gate released before its launch landed never starts at all.
    if (pending_[track].active && !pending_[track].stop) {
      pending_[track] = Pending();
      return;
    }
    if (playing_[track].active) {
      const double at = nextBoundary(now.beat, quantizeBeats(set_.quantize));
      pending_[track] = Pending{true, true, at, frameFor(now, at), -1};
    }
    return;
  }
  if (clip->mode == LaunchMode::Repeat) {
    // Hold-to-loop: a release before the first launch landed never starts, like a gate. Once it plays, the pending
    // entry is the next re-trigger, so a release queues the stop instead of cancelling that.
    if (pending_[track].active && !pending_[track].stop && !playing_[track].active) {
      pending_[track] = Pending();
      return;
    }
    if (playing_[track].active) {
      const double at = nextBoundary(now.beat, quantizeBeats(set_.quantize));
      pending_[track] = Pending{true, true, at, frameFor(now, at), -1};
    }
    return;
  }
  // Trigger and Toggle have no release behaviour: one press is one launch, one stop.
}

bool Launcher::push(const Event& e) {
  if (eventCount_ >= kMaxEvents) return false;
  events_[eventCount_++] = e;
  return true;
}

int Launcher::advance(const TimePoint& blockStart, int frames) {
  eventCount_ = 0;
  if (frames <= 0) return 0;

  // A transport that restarted (or seeked backwards) has a new musical grid; presses queued for the old one are
  // not carried into it.
  if (blockStart.beat + kEps < last_.beat) {
    for (Pending& p : pending_) p = Pending();
  }

  // A tempo change retimes every queued launch from its beat. Inside one tempo a launch is a fixed frame, so the
  // sample it lands on does not depend on how the blocks happen to fall.
  const bool retime = blockStart.bpm != last_.bpm || blockStart.nudge != last_.nudge ||
                      blockStart.sampleRate != last_.sampleRate;
  last_ = blockStart;
  if (retime) {
    for (Pending& p : pending_)
      if (p.active) p.atFrame = frameFor(blockStart, p.atBeat);
  }
  if (!blockStart.playing) return 0;

  // The state the one-shot pass below compares against. Copying the per-track structs, not a vector: before_ and the
  // event buffer are both sized once, in reset(), so this call allocates nothing.
  for (size_t t = 0; t < playing_.size(); t++) before_[t] = playing_[t];
  bool full = false;

  // 1. Everything queued, at the exact frame its beat falls on inside this block.
  for (int t = 0; t < set_.trackCount(); t++) {
    Pending& p = pending_[(size_t)t];
    // A repeat can owe more than one re-trigger in a long block; loop until the block's end.
    while (p.active) {
      int64_t offset = 0;
      if (p.atFrame > blockStart.frame) {
        const int64_t d = p.atFrame - blockStart.frame;
        if (d >= frames) break;
        offset = d;
      }
      const int64_t at = blockStart.frame + offset;

      if (p.stop) {
        Event e;
        e.kind = EventKind::Stop;
        e.track = t;
        e.frame = at;
        if (!push(e)) { full = true; break; }   // no room: the stop stays queued for the next block
        playing_[(size_t)t] = Playing();
        p = Pending();
        break;
      }

      const Clip* clip = set_.clip(p.clip);
      if (!clip) {
        p = Pending();
        break;
      }
      const int64_t length = clip->lengthFrames(blockStart.sampleRate);
      int64_t startOffset = 0;
      if (clip->legato && playing_[(size_t)t].active && length > 0) {
        int64_t played = at - playing_[(size_t)t].startFrame;
        if (played < 0) played = 0;
        startOffset = played % length;
      }

      Event e;
      e.kind = p.retrigger ? EventKind::Retrigger : EventKind::Launch;
      e.track = t;
      e.clip = p.clip;
      e.frame = at;
      e.offset = startOffset;
      if (!push(e)) { full = true; break; }

      playing_[(size_t)t].active = true;
      playing_[(size_t)t].clip = p.clip;
      playing_[(size_t)t].startFrame = at;
      playing_[(size_t)t].endFrame = length > 0 ? at + (length - startOffset) : 0;

      // Repeat: held down, re-trigger on the next grid line of the clip's own quantize.
      const double grid = gridFor(p.clip);
      if (clip->mode == LaunchMode::Repeat && held_[(size_t)t] && grid > 0.0) {
        p.atBeat = p.atBeat + grid;
        p.atFrame = frameFor(blockStart, p.atBeat);
        p.retrigger = true;   // the next one restarts a clip that is already playing
        continue;
      }
      p = Pending();
      break;
    }
    if (full) break;
  }

  // 2. A one-shot clip that reached its end inside this block. A launch at or before the end already replaced it,
  // so that end is not reported (the new clip owns the track from the same frame). A full buffer defers all of it.
  for (int t = 0; t < set_.trackCount() && !full; t++) {
    const Playing& old = before_[(size_t)t];
    if (!old.active || old.endFrame <= 0) continue;
    const int64_t end = old.endFrame;
    if (end < blockStart.frame || end >= blockStart.frame + frames) continue;
    const Playing& now = playing_[(size_t)t];
    if (!now.active) continue;                                            // a stop in this block covers it
    if (now.startFrame != old.startFrame && now.startFrame <= end) continue;   // replaced at or before the end
    Event e;
    e.kind = EventKind::Stop;
    e.track = t;
    e.frame = end;
    if (!push(e)) break;
    // Keep a clip that started after this end (the stop was the old clip's); clear when nothing replaced it.
    if (now.startFrame == old.startFrame) playing_[(size_t)t] = Playing();
  }

  // std::sort, not std::stable_sort: the latter asks the allocator for a temporary buffer, and events that compare
  // equal are interchangeable (the comparator already puts a stop before a launch on the same frame).
  std::sort(events_, events_ + eventCount_, [](const Event& a, const Event& b) {
    if (a.frame != b.frame) return a.frame < b.frame;
    return eventOrder(a.kind) < eventOrder(b.kind);
  });
  return eventCount_;
}

bool Launcher::playing(int track) const { return trackOk(track) && playing_[(size_t)track].active; }

int Launcher::playingClip(int track) const {
  return playing(track) ? playing_[(size_t)track].clip : -1;
}

int64_t Launcher::playingSince(int track) const {
  return playing(track) ? playing_[(size_t)track].startFrame : -1;
}

bool Launcher::queued(int track) const { return trackOk(track) && pending_[(size_t)track].active; }

int Launcher::queuedClip(int track) const {
  if (!queued(track) || pending_[(size_t)track].stop) return -1;
  return pending_[(size_t)track].clip;
}

int64_t Launcher::queuedFrame(int track) const {
  if (!queued(track)) return -1;
  return pending_[(size_t)track].atFrame;
}

}  // namespace session
}  // namespace tp
