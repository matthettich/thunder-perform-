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

// The speed that brings a clip of `clipBpm` to the set's tempo, a held nudge included.
double followRate(const TimePoint& t, double clipBpm) {
  const double nudge = t.nudge > 0.0 ? t.nudge : 1.0;
  return clipBpm > 0.0 && t.bpm > 0.0 ? t.bpm * nudge / clipBpm : 1.0;
}

double beatAt(const TimePoint& t, int64_t frame) { return t.beat + (double)(frame - t.frame) / framesPerBeat(t); }

// The least time between two speed changes of a playing clip (each one is a short crossfade), and how close to its next
// restart it is not worth one.
constexpr int64_t kResyncFrames = 2048;

// The first line of a `grid` that is really after `beat`: a beat a rounding short of a line is on it.
double lineAfter(double beat, double grid) { return (std::floor(beat / grid + 1e-6) + 1.0) * grid; }

// Some pad of the track has the clip.
bool holds(const Set& set, int track, int clip) {
  for (int s = 0; s < set.sceneCount(); s++)
    if (set.clipAt(track, s) == clip) return true;
  return false;
}

int eventOrder(Launcher::EventKind k) {
  switch (k) {
    case Launcher::EventKind::Stop: return 0;
    case Launcher::EventKind::Retrigger:
    case Launcher::EventKind::Resync: return 1;
    case Launcher::EventKind::Launch: return 2;
  }
  return 2;
}

}  // namespace

Launcher::Launcher() {
  set_.reset();
  live_ = new Set(set_);
  reset();
}

Launcher::Launcher(const Set& set) : set_(set), live_(new Set(set)) { reset(); }

Launcher::~Launcher() {
  delete incoming_.exchange(nullptr, std::memory_order_acquire);
  for (auto& old : retired_) delete old.exchange(nullptr, std::memory_order_acquire);
  delete live_;
}

void Launcher::setSet(const Set& set) {
  set_ = set;
  delete incoming_.exchange(nullptr, std::memory_order_acquire);   // an edit of the old set
  *live_ = set;                                                     // the audio thread is stopped (see the header)
  reset();
}

void Launcher::updateSet(const Set& set) {
  set_ = set;
  // Freed first, so the audio thread always finds the slot empty when it hands its old copy back.
  for (auto& old : retired_) delete old.exchange(nullptr, std::memory_order_acquire);
  delete incoming_.exchange(new Set(set), std::memory_order_acq_rel);   // an edit the audio thread never took
}

void Launcher::place(Playing* p, const TimePoint& now) {
  const double end = p->originBeat + p->clipBeats;
  const int64_t endAt = now.frame + (int64_t)std::llround((end - now.beat) * framesPerBeat(now));
  p->originFrame = now.frame + (int64_t)std::llround((p->originBeat - now.beat) * framesPerBeat(now));
  if (p->loopAt >= 0) p->loopAt = endAt;
  else if (p->endFrame > 0) p->endFrame = endAt;
}

void Launcher::followRepeat(int t, const TimePoint& now) {
  Roll& roll = roll_[(size_t)t];
  Playing& p = playing_[(size_t)t];
  const double want = (double)repeatWant_[(size_t)t].load(std::memory_order_acquire);
  if (!p.active) {   // nothing to repeat yet: a clip that starts under a held button is taken up at its launch
    roll = Roll();
    return;
  }
  if (!(want > 0.0)) {
    if (roll.sounding) {   // back to where the clip would have been, now
      p.resync = true;
      p.resyncedAt = now.frame - kResyncFrames;
    }
    roll = Roll();
    return;
  }
  if (roll.beats == want) {
    // The beat jumped (a seek, a tempo tap): the next line is the next one from here. A line a frame ago is this one.
    if (roll.nextBeat < now.beat - 1.0 / framesPerBeat(now) || roll.nextBeat > now.beat + want + 1e-6) roll.nextBeat = lineAfter(now.beat, want);
    return;
  }
  const bool fresh = !(roll.beats > 0.0);
  roll.beats = want;
  roll.nextBeat = lineAfter(now.beat, want);
  if (!fresh) return;   // another size of the same part
  // The part is the grid step the finger came down in, so the first repeat is at most one step away.
  const Clip* clip = live_->clip(p.clip);
  const int64_t own = clip ? clip->lengthFrames(now.sampleRate) : 0;
  const double beat = roll.nextBeat - want;
  double from = p.clipBeats > 0.0 ? (beat - p.originBeat) / p.clipBeats
                                  : own > 0 ? (double)(frameFor(now, beat) - p.originFrame) / (double)own : 0.0;
  if (from < 0.0) from = p.looped ? from + 1.0 : 0.0;
  roll.from = std::min(1.0, std::max(0.0, from));
}

void Launcher::adopt(const TimePoint& at) {
  Set* next = incoming_.exchange(nullptr, std::memory_order_acquire);
  if (!next) return;
  const int before = std::min(live_->trackCount(), kMaxTracks);
  Set* old = live_;
  live_ = next;   // `old` is read below and handed back last: from then on the pressing thread may free it
  const int now = std::min(live_->trackCount(), kMaxTracks);
  for (int t = now; t < before; t++) {   // a removed track: whatever it plays stops, whatever it had queued is gone
    if (playing_[t].active) {
      Event e;
      e.kind = EventKind::Stop;
      e.track = t;
      e.frame = at.frame;
      pushEvent(e);
    }
    playing_[t] = Playing();
    pending_[t] = Pending();
    held_[t] = false;
  }
  // A launch waiting for a clip the edit took off its track (CLEAR, or an undo) is called off: it would play with no pad
  // to show it. A stop it had taken the place of is still owed.
  // And a stop that was asked for because the clip was taken off is not owed once it is back.
  for (int t = 0; t < now; t++) {
    Pending& w = pending_[t];
    if (w.active && w.stop && w.forEdit && playing_[t].active && holds(*live_, t, playing_[t].clip)) w = Pending();
    if (!w.active || w.stop || !holds(*old, t, w.clip) || holds(*live_, t, w.clip)) continue;
    const bool owed = w.overStop && playing_[t].active, forEdit = w.overEdit;
    w = Pending();
    if (owed) oweStop(t, at, forEdit);
  }
  for (int t = 0; t < now; t++) {   // a playing clip takes its new loop flag at the end it is already heading for
    Playing& p = playing_[t];
    const Clip* clip = p.active ? live_->clip(p.clip) : nullptr;
    if (!clip) continue;
    if (clip->loop && p.endFrame > 0) {
      p.loopAt = p.endFrame;
      p.endFrame = 0;
    } else if (!clip->loop && p.loopAt >= 0) {
      p.endFrame = p.loopAt;
      p.loopAt = -1;
    }
    // It starts or stops following the tempo, its own tempo was corrected, or another part of the file is the clip now:
    // it goes on from the same place in the FILE, or from as far into the new part when that place is outside it.
    const Clip* was = old->clip(p.clip);
    const double beats = clip->syncedBeats();
    const int64_t own = clip->lengthFrames(at.sampleRate);
    const bool cut = was && was->frames == clip->frames && (was->start != clip->start || was->regionEnd() != clip->regionEnd());
    if ((beats == p.clipBeats && !cut) || own <= 0 || !at.playing) continue;
    const int64_t had = was ? was->lengthFrames(at.sampleRate) : own;
    double played = p.clipBeats > 0.0 ? (at.beat - p.originBeat) / p.clipBeats
                                      : (double)(at.frame - p.originFrame) / (double)std::max<int64_t>(1, had);
    if (cut) {
      const double place = (double)was->start + played * (double)was->regionFrames();
      played = (place - (double)clip->start) / (double)clip->regionFrames();
      played -= std::floor(played);
    }
    p.clipBeats = beats;
    if (beats > 0.0) {
      p.originBeat = at.beat - played * beats;
      place(&p, at);
    } else {
      p.originFrame = at.frame - (int64_t)std::llround(played * (double)own);
      if (p.loopAt >= 0) p.loopAt = p.originFrame + own;
      else if (p.endFrame > 0) p.endFrame = p.originFrame + own;
    }
    p.resync = true;
    p.resyncedAt = at.frame - kResyncFrames;   // at once: a person pressed a button
  }
  retired_[retired_[0].load(std::memory_order_acquire) ? 1 : 0].store(old, std::memory_order_release);
}

void Launcher::reset() {
  for (int t = 0; t < kMaxTracks; t++) {
    pending_[t] = Pending();
    playing_[t] = before_[t] = Playing();
    held_[t] = false;
    heldClip_[t] = -1;
    roll_[t] = Roll();
  }
  eventCount_ = 0;
  last_ = TimePoint();
  // The queue belongs to the set as much as the tracks do: a press made against the old set must not land on the new
  // one. This is the control thread, with the audio thread stopped (see setSet).
  head_.store(0, std::memory_order_relaxed);
  tail_.store(0, std::memory_order_relaxed);
  pressOwner_.store(0, std::memory_order_relaxed);
  publish();
}

bool Launcher::trackOk(int track) const { return track >= 0 && track < set_.trackCount(); }

double Launcher::gridFor(const Set& set, int clip) { return quantizeBeats(set.effectiveQuantize(clip)); }

double Launcher::boundaryFor(const Set& set, int clip, double beat) { return nextBoundary(beat, gridFor(set, clip)); }

int64_t Launcher::frameFor(const TimePoint& now, double beat) const {
  return now.frame + (int64_t)std::llround((beat - now.beat) * framesPerBeat(now));
}

// ---- the UI thread ------------------------------------------------------------------------------------------------

// A thread's own identity as a number, never 0 (which means "no one has pressed yet"). It is only ever compared with
// itself, so the hash does not have to be stable across runs.
size_t Launcher::threadKey() {
  const size_t key = std::hash<std::thread::id>()(std::this_thread::get_id());
  return key ? key : 1;
}

bool Launcher::pushPress(const Press& p) {
  if (pressOwner_.load(std::memory_order_relaxed) == 0) {
    size_t expected = 0;
    pressOwner_.compare_exchange_strong(expected, threadKey(), std::memory_order_relaxed);
  }
  const uint32_t tail = tail_.load(std::memory_order_relaxed);
  const uint32_t head = head_.load(std::memory_order_acquire);
  if (tail - head >= (uint32_t)kQueueCapacity) return false;
  press_[tail & (uint32_t)(kQueueCapacity - 1)] = p;
  tail_.store(tail + 1, std::memory_order_release);
  return true;
}

const Launcher::Press* Launcher::newestPress(int track) const {
  // Only the thread that presses may read the queue back (see the header): the entries between head and tail are its
  // own, the audio thread has not taken them yet, and this thread is the only writer that could recycle a slot.
  if (pressOwner_.load(std::memory_order_relaxed) != threadKey()) return nullptr;
  // The scan is at most one queue long, on a call the UI makes a few times a frame.
  uint32_t head = head_.load(std::memory_order_acquire);
  const uint32_t tail = tail_.load(std::memory_order_acquire);
  const Press* found = nullptr;
  for (; head != tail; head++) {
    const Press& p = press_[head & (uint32_t)(kQueueCapacity - 1)];
    if (p.kind == Press::Kind::Scene) {
      // A scene press is one entry for a whole row: it touches this track when the row has something for it.
      if (set_.cell(track, p.scene).kind == CellKind::Empty) continue;
    } else if (p.track != track) {
      continue;
    } else if (p.kind == Press::Kind::Release && p.clip >= 0) {
      // A lift only calls off a gate or a repeat, and only the one that is queued at that point. Any other says nothing.
      const Clip* clip = set_.clip(p.clip);
      if (clip && clip->mode != LaunchMode::Gate && clip->mode != LaunchMode::Repeat) continue;
      int due = view_[track].queuedClip.load(std::memory_order_acquire);
      if (found) {
        due = -1;
        if (found->kind == Press::Kind::Launch && !found->stopIntent) due = found->clip;
        if (found->kind == Press::Kind::Scene && set_.cell(track, found->scene).kind == CellKind::Clip) due = set_.cell(track, found->scene).clip;
      }
      if (due != p.clip) continue;
    }
    found = &p;
  }
  return found;
}

bool Launcher::toggleStops(int track, int clip) const {
  if (!trackOk(track)) return false;
  if (view_[track].playingClip.load(std::memory_order_acquire) != clip) return false;
  // The rule the audio thread applies: a stop pending for this track, or a launch of this same clip already queued,
  // means the press is an "on", not an "off".
  if (queued(track) && !queuedIsStop(track) && queuedClip(track) == clip) return false;
  return true;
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
  const Clip* clip = set_.clip(c.clip);
  if (c.kind != CellKind::Clip || !clip) {
    if (error) *error = "the slot is empty (nothing to launch)";
    return -1;
  }

  Press p;
  p.kind = Press::Kind::Launch;
  p.track = track;
  p.scene = scene;
  p.clip = c.clip;
  p.press = true;
  p.now = now;
  p.stopIntent = clip->mode == LaunchMode::Toggle && toggleStops(track, c.clip);
  p.estimate = frameFor(now, p.stopIntent ? nextBoundary(now.beat, quantizeBeats(set_.quantize))
                                         : boundaryFor(set_, c.clip, now.beat));
  if (!pushPress(p)) {
    if (error) *error = "the launcher's press queue is full (the audio thread is not draining it)";
    return -1;
  }
  return p.estimate;
}

int64_t Launcher::requestStop(int track, const TimePoint& now, bool forEdit) {
  if (!trackOk(track)) return -1;
  Press p;
  p.kind = Press::Kind::Stop;
  p.track = track;
  p.stopIntent = true;
  p.forEdit = forEdit;
  p.now = now;
  p.estimate = frameFor(now, nextBoundary(now.beat, quantizeBeats(set_.quantize)));
  if (!pushPress(p)) return -1;
  return p.estimate;
}

void Launcher::requestScene(int scene, const TimePoint& now, std::vector<int64_t>* frames) {
  if (scene < 0 || scene >= set_.sceneCount()) return;
  if (frames) {
    frames->assign((size_t)set_.trackCount(), -1);
    for (int t = 0; t < set_.trackCount(); t++) {
      const Cell& c = set_.cell(t, scene);
      int64_t at = -1;
      if (c.kind == CellKind::Clip && set_.clip(c.clip)) at = frameFor(now, boundaryFor(set_, c.clip, now.beat));
      else if (c.kind == CellKind::Stop) at = frameFor(now, nextBoundary(now.beat, quantizeBeats(set_.quantize)));
      (*frames)[(size_t)t] = at;
    }
  }
  Press p;
  p.kind = Press::Kind::Scene;
  p.scene = scene;
  p.now = now;
  // A scene is one press for the whole row; it has no finger on any cell (see applyScene).
  if (!pushPress(p) && frames) frames->assign((size_t)set_.trackCount(), -1);
}

void Launcher::release(int track, const TimePoint& now, int clip) {
  if (!trackOk(track)) return;
  Press p;
  p.kind = Press::Kind::Release;
  p.track = track;
  p.clip = clip;
  p.now = now;
  pushPress(p);   // a full queue means the audio thread has 256 presses of its own to get through first
}

// ---- the audio thread ---------------------------------------------------------------------------------------------

void Launcher::drain(uint32_t tail, const TimePoint& blockStart, double ahead) {
  uint32_t head = head_.load(std::memory_order_relaxed);
  while (head != tail) {
    // The slots are handed back by advance(), once what became of them is published: the UI must find a press in the one
    // place or the other, never in neither.
    Press p = press_[head & (uint32_t)(kQueueCapacity - 1)];
    head++;
    // A press measured against a grid that is gone (the transport restarted, or seeked back, after it) is not carried into
    // the new one. A press may honestly be AHEAD of the block, though: the audio callback reads the clock, moves it on by
    // the block and then drains, so a finger that lands in between is stamped with the block's end.
    if (p.now.playing && p.now.beat > blockStart.beat + ahead + kEps) continue;
    if (!p.now.playing && blockStart.playing) p.now = blockStart;   // made while it stood still: it is for the grid that runs now
    switch (p.kind) {
      case Press::Kind::Launch:
        // The pad may hold another clip by now (an edit since the press): the press was for the one that was there.
        if (live_->inGrid(p.track, p.scene) && live_->clipAt(p.track, p.scene) == p.clip) applyLaunch(p.track, p.scene, p.now, p.press);
        break;
      case Press::Kind::Stop:
        // Not one an edit asked for and another has taken back since.
        if (p.forEdit && p.track >= 0 && p.track < kMaxTracks && playing_[p.track].active && holds(*live_, p.track, playing_[p.track].clip)) break;
        queueStop(p.track, p.now, p.forEdit);
        break;
      case Press::Kind::Scene: applyScene(p.scene, p.now); break;
      case Press::Kind::Release: applyRelease(p.track, p.now, p.clip); break;
    }
  }
}

void Launcher::publish() {
  const int n = std::min(live_->trackCount(), kMaxTracks);
  for (int t = 0; t < n; t++) {
    const Playing& playing = playing_[(size_t)t];
    const Pending& pending = pending_[(size_t)t];
    view_[t].playingClip.store(playing.active ? playing.clip : -1, std::memory_order_release);
    view_[t].playingSince.store(playing.active ? playing.startFrame : -1, std::memory_order_release);
    view_[t].playingOrigin.store(playing.active ? playing.originFrame : -1, std::memory_order_release);
    const bool queuedView = pending.active;
    view_[t].queuedActive.store(queuedView, std::memory_order_release);
    view_[t].queuedStop.store(queuedView && pending.stop, std::memory_order_release);
    view_[t].queuedClip.store(queuedView && !pending.stop ? pending.clip : -1, std::memory_order_release);
    view_[t].queuedFrame.store(queuedView ? pending.atFrame : -1, std::memory_order_release);
  }
  for (int t = n; t < kMaxTracks; t++) {
    view_[t].playingClip.store(-1, std::memory_order_release);
    view_[t].playingSince.store(-1, std::memory_order_release);
    view_[t].playingOrigin.store(-1, std::memory_order_release);
    view_[t].queuedActive.store(false, std::memory_order_release);
    view_[t].queuedStop.store(false, std::memory_order_release);
    view_[t].queuedClip.store(-1, std::memory_order_release);
    view_[t].queuedFrame.store(-1, std::memory_order_release);
  }
}

void Launcher::applyLaunch(int track, int scene, const TimePoint& now, bool press) {
  if (!(track >= 0 && track < live_->trackCount()) || !live_->inGrid(track, scene)) return;
  const Cell& c = live_->cell(track, scene);
  if (c.kind != CellKind::Clip) return;   // a stop cell is queueStop's, and requestLaunch refused it
  queueClip(track, c.clip, now, press);
}

void Launcher::queueClip(int track, int index, const TimePoint& now, bool press) {
  const Clip* clip = live_->clip(index);
  if (!(track >= 0 && track < live_->trackCount()) || !clip) return;

  // Toggle: the same press that started it stops it. The stop is queued on the set's grid, so the off lands on a
  // line like the on did. A scene launch does not toggle: it starts every clip in its row (press false).
  if (press && clip->mode == LaunchMode::Toggle && playing_[(size_t)track].active &&
      playing_[(size_t)track].clip == index &&
      !(pending_[(size_t)track].active && !pending_[(size_t)track].stop && pending_[(size_t)track].clip == index)) {
    queueStop(track, now);
    return;
  }

  // Only a press holds a clip down. A scene launch has no finger on the cell, so its gate and repeat clips play once,
  // to their length, instead of looping until a release that can never come.
  if (press && (clip->mode == LaunchMode::Gate || clip->mode == LaunchMode::Repeat)) {
    held_[(size_t)track] = true;
    heldClip_[(size_t)track] = index;
  }

  const double at = boundaryFor(*live_, index, now.beat);
  Pending& p = pending_[(size_t)track];
  const bool overStop = p.active && (p.stop || p.overStop);
  const bool overEdit = overStop && (p.stop ? p.forEdit : p.overEdit);
  p = Pending();
  p.active = true;
  p.atBeat = at;
  p.atFrame = frameFor(now, at);
  p.clip = index;
  p.overStop = overStop;
  p.overEdit = overEdit;
}

void Launcher::queueStop(int track, const TimePoint& now, bool forEdit) {
  if (!(track >= 0 && track < live_->trackCount())) return;
  const double at = nextBoundary(now.beat, quantizeBeats(live_->quantize));
  Pending& p = pending_[(size_t)track];
  if (forEdit && p.active && p.stop && !p.forEdit) return;   // a person's stop stays theirs
  // Another clip is due on the track: it ends this one when it starts. The stop is owed if that launch is called off.
  if (forEdit && p.active && !p.stop && !p.retrigger && holds(*live_, track, p.clip)) {
    if (!p.overStop) p.overStop = p.overEdit = true;
    return;
  }
  p = Pending();
  p.forEdit = forEdit;
  p.active = p.stop = true;
  p.atBeat = at;
  p.atFrame = frameFor(now, at);
  held_[(size_t)track] = false;
}

// One an edit asked for is not owed once the clip is on a pad again.
void Launcher::oweStop(int track, const TimePoint& now, bool forEdit) {
  if (forEdit && playing_[(size_t)track].active && holds(*live_, track, playing_[(size_t)track].clip)) return;
  queueStop(track, now, forEdit);
}

void Launcher::applyScene(int scene, const TimePoint& now) {
  if (scene < 0 || scene >= live_->sceneCount()) return;
  for (int t = 0; t < live_->trackCount(); t++) {
    const Cell& c = live_->cell(t, scene);
    // No press: nothing in the row is held down by the scene.
    if (c.kind == CellKind::Clip) queueClip(t, c.clip, now, false);
    else if (c.kind == CellKind::Stop) queueStop(t, now);
  }
}

void Launcher::applyRelease(int track, const TimePoint& now, int lifted) {
  if (!(track >= 0 && track < live_->trackCount())) return;
  if (lifted >= 0 && lifted != heldClip_[(size_t)track]) return;   // another pad has the track by now
  heldClip_[(size_t)track] = -1;
  held_[(size_t)track] = false;

  const int index = (pending_[(size_t)track].active && !pending_[(size_t)track].stop)
                        ? pending_[(size_t)track].clip
                        : (playing_[(size_t)track].active ? playing_[(size_t)track].clip : -1);
  const Clip* clip = live_->clip(index);
  if (!clip) return;

  // The launch is off; a stop it had taken the place of is not.
  const auto callOff = [&] {
    const bool owed = pending_[(size_t)track].overStop && playing_[(size_t)track].active;
    const bool forEdit = pending_[(size_t)track].overEdit;
    pending_[(size_t)track] = Pending();
    if (owed) oweStop(track, now, forEdit);
  };
  if (clip->mode == LaunchMode::Gate) {
    // A gate released before its launch landed never starts at all.
    if (pending_[(size_t)track].active && !pending_[(size_t)track].stop && !pending_[(size_t)track].retrigger) {
      callOff();
      return;
    }
    if (playing_[(size_t)track].active) queueStop(track, now);
    return;
  }
  if (clip->mode == LaunchMode::Repeat) {
    // Hold-to-loop: a release before the first launch landed never starts, like a gate. Once it plays, the pending
    // entry is the next re-trigger, so a release queues the stop instead of cancelling that.
    if (pending_[(size_t)track].active && !pending_[(size_t)track].stop && !playing_[(size_t)track].active) {
      callOff();
      return;
    }
    if (playing_[(size_t)track].active) queueStop(track, now);
    return;
  }
  // Trigger and Toggle have no release behaviour: one press is one launch, one stop.
}

bool Launcher::pushEvent(const Event& e) {
  if (eventCount_ >= kMaxEvents) return false;
  events_[eventCount_++] = e;
  return true;
}

int Launcher::advance(const TimePoint& blockStart, int frames) {
  eventCount_ = 0;
  if (frames <= 0) return 0;

  // 0. A transport that restarted (or seeked backwards) has a new musical grid. What was queued while the old one ran is
  //    not carried into it; what was queued while it stood still was waiting for this start, and is its first beat.
  //    A playing loop's restart is not in the queue, so it survives: it is anchored to the clip's own frames.
  if (blockStart.beat + kEps < last_.beat) {
    for (Pending& p : pending_) {
      if (!p.active) continue;
      if (last_.playing) {
        p = Pending();
      } else {
        p.atBeat = blockStart.beat;
        p.atFrame = blockStart.frame;
      }
    }
  }
  //    Then every press the UI has made since the last block, in the order it made them, each applied at the moment it
  //    was pressed (not at this block's start): the boundary it aims at is the one the person saw.
  //    The queue's end is read before an edit is looked for: a press made after updateSet() is then never applied to
  //    the set from before it.
  const uint32_t tail = tail_.load(std::memory_order_acquire);
  adopt(blockStart);
  // How far past this block's start a press may be stamped: twice the block, so a tempo change in it cannot fake a restart.
  drain(tail, blockStart, 2.0 * (double)frames / framesPerBeat(blockStart));

  // A clip that follows the tempo counts in beats, so when the beat jumps its own place jumps with it.
  if (blockStart.playing && last_.playing && std::fabs(blockStart.beat - expectedBeat_) > 1e-6) {
    for (Playing& p : playing_) p.originBeat += blockStart.beat - expectedBeat_;
  }
  expectedBeat_ = blockStart.beat + (blockStart.playing ? (double)frames / framesPerBeat(blockStart) : 0.0);

  // A tempo change retimes every queued launch from its beat. Inside one tempo a launch is a fixed frame, so the
  // sample it lands on does not depend on how the blocks happen to fall.
  const bool retime = blockStart.bpm != last_.bpm || blockStart.nudge != last_.nudge ||
                      blockStart.sampleRate != last_.sampleRate;
  last_ = blockStart;
  if (retime) {
    for (Pending& p : pending_)
      if (p.active) p.atFrame = frameFor(blockStart, p.atBeat);
    for (Playing& p : playing_) {
      const Clip* clip = p.active && p.clipBeats > 0.0 ? live_->clip(p.clip) : nullptr;
      if (!clip) continue;
      place(&p, blockStart);
      p.resync = true;
    }
  }
  if (!blockStart.playing) {
    // STOP silences everything (Perform::stop), so nothing is playing any more: the grid must not show a clip nobody
    // hears, and the next PLAY must not bring it back. A press that waits for that PLAY stays queued.
    for (Playing& p : playing_) p = Playing();
    for (Roll& r : roll_) r = Roll();
    publish();
    head_.store(tail, std::memory_order_release);
    return eventCount_;
  }

  uint64_t again[4];
  for (int i = 0; i < 4; i++) again[i] = resyncClips_[i].exchange(0, std::memory_order_acquire);
  for (Playing& p : playing_) {
    if (!p.active || p.clipBeats <= 0.0 || p.clip < 0 || p.clip >= 256 || !(again[p.clip / 64] >> (p.clip % 64) & 1)) continue;
    p.resync = true;
    p.resyncedAt = blockStart.frame - kResyncFrames;
  }

  // The state the one-shot pass below compares against. Copying the per-track structs, not a vector: before_ and the
  // event buffer are both sized once, in reset(), so this call allocates nothing.
  for (int t = 0; t < kMaxTracks; t++) before_[t] = playing_[t];
  bool full = false;

  // 1. Everything queued, at the exact frame its beat falls on inside this block.
  for (int t = 0; t < live_->trackCount(); t++) {
    Pending& p = pending_[(size_t)t];
    // A repeat or a very short loop can owe more than one restart in a long block; go on until the block's end.
    const int64_t blockEnd = blockStart.frame + frames;
    Roll& roll = roll_[(size_t)t];
    followRepeat(t, blockStart);
    if (Playing& now = playing_[(size_t)t]; now.active && now.resync && !roll.sounding && blockStart.frame - now.resyncedAt >= kResyncFrames) {
      const Clip* clip = live_->clip(now.clip);
      const int64_t own = clip ? clip->lengthFrames(blockStart.sampleRate) : 0;
      const int64_t next = std::max(now.loopAt, now.endFrame);
      const double played = own <= 0 ? 0.0
                            : now.clipBeats > 0.0 ? (blockStart.beat - now.originBeat) / now.clipBeats
                                                  : (double)(blockStart.frame - now.originFrame) / (double)own;
      // Close to its end it is left alone: the restart brings the new speed by itself.
      if (own > 0 && next - blockStart.frame > kResyncFrames / 2 && played >= 0.0 && played < 1.0) {
        Event e;
        e.kind = EventKind::Resync;
        e.track = t;
        e.clip = now.clip;
        e.frame = blockStart.frame;
        e.offset = std::min(own - 1, (int64_t)std::llround(played * (double)own));
        e.rate = now.clipBeats > 0.0 ? followRate(blockStart, clip->bpm) : 1.0;
        if (!pushEvent(e)) { full = true; break; }
        now.resync = false;
        now.resyncedAt = blockStart.frame;
      }
    }
    for (;;) {
      Playing& now = playing_[(size_t)t];
      const bool pressDue = p.active && p.atFrame < blockEnd;
      const bool loopDue = now.active && now.loopAt >= 0 && now.loopAt < blockEnd;
      const Clip* rolled = now.active && roll.beats > 0.0 ? live_->clip(now.clip) : nullptr;
      const int64_t rolledLength = rolled ? rolled->lengthFrames(blockStart.sampleRate) : 0;
      const int64_t rollAt = rolledLength > 0 ? std::max(blockStart.frame, frameFor(blockStart, roll.nextBeat)) : blockEnd;
      const bool rollDue = rollAt < blockEnd && !(now.endFrame > 0 && rollAt >= now.endFrame);   // a one-shot still ends
      if (!pressDue && !loopDue && !rollDue) break;

      // A repeat of the held part: before the loop's own restart on the same frame, after a press.
      if (rollDue && (!pressDue || rollAt < p.atFrame) && (!loopDue || rollAt <= now.loopAt)) {
        const double part = now.clipBeats > 0.0 ? roll.beats / now.clipBeats * (double)rolledLength : roll.beats * framesPerBeat(blockStart);
        const double from = std::min(roll.from * (double)rolledLength, (double)rolledLength - part);   // all of it fits
        Event e;
        e.kind = EventKind::Resync;
        e.track = t;
        e.clip = now.clip;
        e.frame = rollAt;
        e.offset = std::min(rolledLength - 1, (int64_t)std::llround(std::max(0.0, from)));
        if (now.clipBeats > 0.0) e.rate = followRate(blockStart, rolled->bpm);
        if (!pushEvent(e)) { full = true; break; }
        roll.nextBeat += roll.beats;
        roll.sounding = true;
        now.resync = false;
        continue;
      }

      if (loopDue && (!pressDue || now.loopAt < p.atFrame)) {
        // Decision 23: a loop restarts at its own end, `launch frame + n x length`, as a Retrigger on the pad the host
        // already has. On the same frame as a queued change, the change wins. Phase 1 does not warp, so a clip whose
        // length is not a whole number of beats drifts against the transport.
        const int64_t at = std::max(now.loopAt, blockStart.frame);
        const Clip* clip = live_->clip(now.clip);
        const int64_t length = clip ? clip->lengthFrames(blockStart.sampleRate) : 0;
        Event e;
        e.kind = length > 0 ? EventKind::Retrigger : EventKind::Stop;   // an edit took its audio away: it ends here
        e.track = t;
        e.clip = length > 0 ? now.clip : -1;
        e.frame = at;
        const double beats = clip ? clip->syncedBeats() : 0.0;
        if (beats > 0.0) e.rate = followRate(blockStart, clip->bpm);
        // Under a repeat the loop goes round in silence.
        if (!(roll.sounding && length > 0) && !pushEvent(e)) { full = true; break; }
        if (length > 0) {
          now.looped = true;
          now.startFrame = now.originFrame = at;
          now.loopAt = at + length;
          now.resync = false;
          now.resyncedAt = at;
          if (beats > 0.0) {
            // From beat to beat, so a loop stays on the grid however long it runs: no rounding is carried over.
            now.originBeat = now.clipBeats > 0.0 ? now.originBeat + now.clipBeats : beatAt(blockStart, at);
            now.loopAt = frameFor(blockStart, now.originBeat + beats);
            if (now.loopAt <= at) now.loopAt = at + 1;
          } else {
            now.originBeat = beatAt(blockStart, at);
          }
          now.clipBeats = beats;
        } else {
          now = Playing();
        }
        continue;
      }

      const int64_t at = std::max(p.atFrame, blockStart.frame);
      if (p.stop) {
        Event e;
        e.kind = EventKind::Stop;
        e.track = t;
        e.frame = at;
        if (!pushEvent(e)) { full = true; break; }   // no room: the stop stays queued for the next block
        now = Playing();
        roll = Roll();
        p = Pending();
        continue;
      }

      const Clip* clip = live_->clip(p.clip);
      if (!clip) {
        p = Pending();
        continue;
      }
      const int64_t length = clip->lengthFrames(blockStart.sampleRate);
      int64_t startOffset = 0;
      // Legato takes over the position of the clip it replaces, counted from where that clip's first sample falls: a
      // clip that itself came in by legato hands on its real position, not the time since its launch.
      if (clip->legato && now.active && length > 0) startOffset = std::max<int64_t>(0, at - now.originFrame) % length;
      // A clip that follows the tempo starts on a beat and its place is counted in beats; with legato, the beats since
      // the clip before it began.
      const double beats = length > 0 ? clip->syncedBeats() : 0.0;
      const double startBeat = at == p.atFrame ? p.atBeat : beatAt(blockStart, at);
      double offsetBeats = 0.0;
      if (beats > 0.0) {
        startOffset = 0;
        if (clip->legato && now.active) {
          offsetBeats = std::fmod(std::max(0.0, startBeat - now.originBeat), beats);
          startOffset = std::min(length - 1, (int64_t)std::llround(offsetBeats / beats * (double)length));
        }
      }

      Event e;
      e.kind = p.retrigger ? EventKind::Retrigger : EventKind::Launch;
      e.track = t;
      e.clip = p.clip;
      e.frame = at;
      e.offset = startOffset;
      if (beats > 0.0) e.rate = followRate(blockStart, clip->bpm);
      if (!pushEvent(e)) { full = true; break; }

      // A held Repeat is the exception to the loop flag: its own quantize grid governs while the finger is down, so
      // a loop end falling between two of those lines is not reported separately (decision 23).
      const double grid = gridFor(*live_, p.clip);
      const bool gridRepeats = clip->mode == LaunchMode::Repeat && held_[(size_t)t] && grid > 0.0;
      const bool loops = clip->loop && length > 0 && !gridRepeats;

      now.active = true;
      now.clip = p.clip;
      now.startFrame = at;
      now.originFrame = at - startOffset;
      now.loopAt = loops ? now.originFrame + length : -1;
      // A loop's end is its next restart, never a stop, so step 2's one-shot pass must not see one here.
      now.endFrame = length > 0 && !loops ? now.originFrame + length : 0;
      now.clipBeats = beats;
      now.originBeat = startBeat - (beats > 0.0 ? offsetBeats : (double)startOffset / framesPerBeat(blockStart));
      now.resync = false;
      now.resyncedAt = at;
      now.looped = false;
      if (beats > 0.0) place(&now, blockStart);
      if (roll.beats > 0.0 || repeatWant_[(size_t)t].load(std::memory_order_acquire) > 0.0f) {   // a held repeat takes the new clip
        roll.beats = (double)repeatWant_[(size_t)t].load(std::memory_order_acquire);
        roll.from = length > 0 ? (double)startOffset / (double)length : 0.0;
        roll.nextBeat = roll.beats > 0.0 ? lineAfter(startBeat, roll.beats) : 0.0;
        roll.sounding = false;
      }

      if (gridRepeats) {
        p.atBeat = p.atBeat + grid;
        p.atFrame = frameFor(blockStart, p.atBeat);
        p.retrigger = true;   // the next one restarts a clip that is already playing
        continue;
      }
      p = Pending();
    }
    if (full) break;
  }

  // 2. A one-shot clip that reached its end inside this block. A launch at or before the end already replaced it,
  // so that end is not reported (the new clip owns the track from the same frame). A full buffer defers all of it.
  for (int t = 0; t < live_->trackCount() && !full; t++) {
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
    if (!pushEvent(e)) break;
    // Keep a clip that started after this end (the stop was the old clip's); clear when nothing replaced it.
    if (now.startFrame == old.startFrame) playing_[(size_t)t] = Playing();
  }

  // And one that began in this block and is already over (a click shorter than a block), or whose end found no room.
  for (int t = 0; t < live_->trackCount() && !full; t++) {
    Playing& now = playing_[(size_t)t];
    if (!now.active || now.endFrame <= 0 || now.endFrame >= blockStart.frame + frames) continue;
    Event e;
    e.kind = EventKind::Stop;
    e.track = t;
    e.frame = std::max(now.endFrame, blockStart.frame);
    if (!pushEvent(e)) break;
    now = Playing();
  }

  // std::sort, not std::stable_sort: the latter asks the allocator for a temporary buffer, and events that compare
  // equal are interchangeable (the comparator already puts a stop before a launch on the same frame).
  std::sort(events_, events_ + eventCount_, [](const Event& a, const Event& b) {
    if (a.frame != b.frame) return a.frame < b.frame;
    return eventOrder(a.kind) < eventOrder(b.kind);
  });
  publish();
  head_.store(tail, std::memory_order_release);
  return eventCount_;
}

// ---- what the UI reads back ----------------------------------------------------------------------------------------

bool Launcher::playing(int track) const {
  // Any thread, the audio thread too: the view alone, never the pressing thread's set. A track the set has not got is -1 there.
  return track >= 0 && track < kMaxTracks && view_[track].playingClip.load(std::memory_order_acquire) >= 0;
}

int Launcher::playingClip(int track) const {
  return playing(track) ? view_[track].playingClip.load(std::memory_order_acquire) : -1;
}

int64_t Launcher::playingSince(int track) const {
  return playing(track) ? view_[track].playingSince.load(std::memory_order_acquire) : -1;
}

int64_t Launcher::playingOrigin(int track) const {
  return playing(track) ? view_[track].playingOrigin.load(std::memory_order_acquire) : -1;
}

bool Launcher::queuedIsStop(int track) const {
  if (!trackOk(track)) return false;
  if (const Press* p = newestPress(track)) return p->stopIntent;
  return view_[track].queuedStop.load(std::memory_order_acquire);
}

bool Launcher::queued(int track) const {
  if (!trackOk(track)) return false;
  // A press still in the queue is the newest word on the track; a release ends it at once, since a release cannot be
  // taken back. Otherwise the scheduler's own state, one block old.
  if (const Press* p = newestPress(track)) return p->kind != Press::Kind::Release;
  return view_[track].queuedActive.load(std::memory_order_acquire);
}

int Launcher::queuedClip(int track) const {
  if (!queued(track)) return -1;
  if (const Press* p = newestPress(track)) {
    if (p->kind == Press::Kind::Release) return -1;
    if (p->stopIntent) return -1;
    if (p->kind == Press::Kind::Scene) {
      const Cell& c = set_.cell(track, p->scene);
      return c.kind == CellKind::Clip ? c.clip : -1;
    }
    return p->clip;
  }
  return view_[track].queuedClip.load(std::memory_order_acquire);
}

int64_t Launcher::queuedFrame(int track) const {
  if (!queued(track)) return -1;
  if (const Press* p = newestPress(track)) {
    // A scene's frame is per track and comes back from requestScene; one entry cannot carry eight of them.
    return p->kind == Press::Kind::Scene ? -1 : p->estimate;
  }
  return view_[track].queuedFrame.load(std::memory_order_acquire);
}

}  // namespace session
}  // namespace tp
