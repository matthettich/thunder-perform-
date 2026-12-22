#include "transport.h"

#include <algorithm>
#include <cmath>

namespace tp {
namespace session {
namespace {

constexpr double kMinNudge = 0.5;
constexpr double kMaxNudge = 2.0;
// input::tap's rule: a tap more than three seconds after the last one is the start of a new measurement, not the
// next beat of this one. Seconds, not frames: the rule is the same at every rate (48 kHz included, which is where
// the number came from).
constexpr double kTapResetSeconds = 3.0;

double clampBpm(double bpm) {
  if (!std::isfinite(bpm)) return 120.0;
  return std::min(kMaxBpm, std::max(kMinBpm, bpm));
}

double clampNudge(double nudge) {
  if (!std::isfinite(nudge)) return 1.0;
  return std::min(kMaxNudge, std::max(kMinNudge, nudge));
}

}  // namespace

void Transport::init(int sampleRate, double bpm) {
  sampleRate_.store(sampleRate >= 1000 ? sampleRate : 48000, std::memory_order_relaxed);
  bpm_.store(clampBpm(bpm), std::memory_order_relaxed);
  nudge_.store(1.0, std::memory_order_relaxed);
  playing_.store(false, std::memory_order_relaxed);
  restart_.store(false, std::memory_order_relaxed);
  frame_.store(0, std::memory_order_relaxed);
  beat_.store(0.0, std::memory_order_relaxed);
  anchorFrame_ = 0;
  anchorBeat_ = 0.0;
  appliedBpm_ = clampBpm(bpm);
  appliedNudge_ = 1.0;
  taps_.clear();
}

void Transport::start() {
  if (playing_.load(std::memory_order_acquire)) return;
  playing_.store(true, std::memory_order_release);
  // The musical grid goes back to zero at the top of the next block, where the anchor is. Until then beat() answers
  // 0, because that is where the grid a launch would be measured against begins.
  restart_.store(true, std::memory_order_release);
}

void Transport::stop() { playing_.store(false, std::memory_order_release); }

void Transport::applyRequests() {
  const double bpm = bpm_.load(std::memory_order_acquire);
  const double nudge = nudge_.load(std::memory_order_acquire);
  if (restart_.exchange(false, std::memory_order_acq_rel)) {
    anchorFrame_ = frame_.load(std::memory_order_relaxed);
    anchorBeat_ = 0.0;
    beat_.store(0.0, std::memory_order_relaxed);
  } else if (bpm != appliedBpm_ || nudge != appliedNudge_) {
    // A tempo change keeps the musical position: the beat stays where it is and the frames before it are counted at
    // the tempo they were played at.
    anchorFrame_ = frame_.load(std::memory_order_relaxed);
    anchorBeat_ = beat_.load(std::memory_order_relaxed);
  }
  appliedBpm_ = bpm;
  appliedNudge_ = nudge;
}

void Transport::advance(int64_t frames) {
  if (frames <= 0) return;
  applyRequests();
  const int64_t frame = frame_.load(std::memory_order_relaxed) + frames;
  frame_.store(frame, std::memory_order_relaxed);
  if (!playing_.load(std::memory_order_acquire)) return;
  const double beat = anchorBeat_ + (double)(frame - anchorFrame_) / framesPerBeatAt(appliedBpm_, appliedNudge_);
  beat_.store(beat, std::memory_order_relaxed);
}

void Transport::setBpm(double bpm) { bpm_.store(clampBpm(bpm), std::memory_order_release); }

void Transport::setNudge(double factor) { nudge_.store(clampNudge(factor), std::memory_order_release); }

double Transport::tap(int64_t frame) {
  if (frame < 0) frame = 0;
  const int sampleRate = sampleRate_.load(std::memory_order_relaxed);
  if (!taps_.empty()) {
    const int64_t gap = frame - taps_.back();
    const double reset = kTapResetSeconds * (double)sampleRate;
    if (gap <= 0 || (double)gap > reset) taps_.clear();
  }
  taps_.push_back(frame);
  if (taps_.size() > (size_t)kMaxTaps) taps_.erase(taps_.begin());

  if (taps_.size() < 2) return 0.0;
  std::vector<double> bpm;
  bpm.reserve(taps_.size() - 1);
  for (size_t i = 1; i < taps_.size(); i++) {
    const double seconds = (double)(taps_[i] - taps_[i - 1]) / (double)sampleRate;
    if (seconds <= 0.0) continue;
    const double b = 60.0 / seconds;
    if (b >= 30.0 && b <= 300.0) bpm.push_back(b);
  }
  if (bpm.empty()) return 0.0;
  std::sort(bpm.begin(), bpm.end());
  const size_t n = bpm.size();
  const double median = (n % 2) ? bpm[n / 2] : (bpm[n / 2 - 1] + bpm[n / 2]) * 0.5;
  return clampBpm(median);
}

void Transport::clearTaps() { taps_.clear(); }

TimePoint Transport::now() const {
  TimePoint t;
  t.frame = frame();
  t.beat = beat();
  t.bpm = bpm();
  t.nudge = nudge();
  t.sampleRate = sampleRate_.load(std::memory_order_relaxed);
  t.playing = playing();
  return t;
}

double Transport::beat() const {
  // A start that has not been committed yet begins the grid at zero; a transient higher value from the old grid would
  // make a queued launch look like it belonged to a seek.
  if (restart_.load(std::memory_order_acquire)) return 0.0;
  return beat_.load(std::memory_order_acquire);
}

double Transport::framesPerBeat() const { return framesPerBeatAt(bpm(), nudge()); }

double Transport::framesPerBeatAt(double bpm, double nudge) const {
  const int sampleRate = sampleRate_.load(std::memory_order_relaxed);
  return (double)sampleRate * 60.0 / (bpm * nudge);
}

}  // namespace session
}  // namespace tp
