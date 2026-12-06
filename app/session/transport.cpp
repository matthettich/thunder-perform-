#include "transport.h"

#include <algorithm>
#include <cmath>

namespace tp {
namespace session {
namespace {

constexpr double kMinBpm = 20.0;
constexpr double kMaxBpm = 400.0;
constexpr double kMinNudge = 0.5;
constexpr double kMaxNudge = 2.0;
constexpr int64_t kTapResetFrames = 3 * 48000;   // input::tap's rule, in frames at any rate (see tap())

double clampBpm(double bpm) {
  if (!std::isfinite(bpm)) return 120.0;
  return std::min(kMaxBpm, std::max(kMinBpm, bpm));
}

}  // namespace

void Transport::init(int sampleRate, double bpm) {
  sampleRate_ = sampleRate >= 1000 ? sampleRate : 48000;
  bpm_ = clampBpm(bpm);
  nudge_ = 1.0;
  playing_ = false;
  frame_ = 0;
  beat_ = 0.0;
  anchorFrame_ = 0;
  anchorBeat_ = 0.0;
  taps_.clear();
}

void Transport::start() {
  if (playing_) return;
  playing_ = true;
  beat_ = 0.0;   // the musical grid starts here; the frame keeps counting the audio timeline
  anchorBeat_ = 0.0;
  anchorFrame_ = frame_;
}

void Transport::stop() {
  playing_ = false;
}

void Transport::advance(int64_t frames) {
  if (frames <= 0) return;
  frame_ += frames;
  if (playing_) beat_ = anchorBeat_ + (double)(frame_ - anchorFrame_) / framesPerBeat();
}

void Transport::setBpm(double bpm) {
  bpm_ = clampBpm(bpm);
  anchorFrame_ = frame_;
  anchorBeat_ = beat_;
}

void Transport::setNudge(double factor) {
  if (!std::isfinite(factor)) factor = 1.0;
  nudge_ = std::min(kMaxNudge, std::max(kMinNudge, factor));
  anchorFrame_ = frame_;
  anchorBeat_ = beat_;
}

double Transport::tap(int64_t frame) {
  if (frame < 0) frame = 0;
  if (!taps_.empty()) {
    const int64_t gap = frame - taps_.back();
    const double reset = (double)kTapResetFrames * (double)sampleRate_ / 48000.0;
    if (gap <= 0 || (double)gap > reset) taps_.clear();
  }
  taps_.push_back(frame);
  if (taps_.size() > (size_t)kMaxTaps) taps_.erase(taps_.begin());

  if (taps_.size() < 2) return 0.0;
  std::vector<double> bpm;
  bpm.reserve(taps_.size() - 1);
  for (size_t i = 1; i < taps_.size(); i++) {
    const double seconds = (double)(taps_[i] - taps_[i - 1]) / (double)sampleRate_;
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
  t.frame = frame_;
  t.beat = beat_;
  t.bpm = bpm_;
  t.nudge = nudge_;
  t.sampleRate = sampleRate_;
  t.playing = playing_;
  return t;
}

double Transport::framesPerBeat() const { return (double)sampleRate_ * 60.0 / (bpm_ * nudge_); }

}  // namespace session
}  // namespace tp
