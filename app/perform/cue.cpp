#include "cue.h"

#include <algorithm>
#include <cmath>
#include <thread>

#include "audiofile.h"
#include "stretch.h"

namespace tp {
namespace perform {

Cue::~Cue() {   // the audio is stopped (Perform's destructor does that first)
  delete next_.exchange(nullptr);
  delete retired_.exchange(nullptr);
  delete now_;
}

void Cue::start(int index, int track, const session::Clip& clip, const std::string& path, double bpm) {
  clip_ = index;
  const uint64_t ticket = ++ticket_;
  std::thread([ticket, index, track, clip, path, bpm, inbox = inbox_] {
    Read read;
    read.ticket = ticket;
    std::unique_ptr<Voice> v(new Voice());
    session::AudioFileInfo info;
    if (session::readAudioSamples(path, &v->left, &v->right, &info, &read.error)) {
      const bool mono = v->right.empty();
      const bool stretched = clip.stretched() && bpm > 0.0;
      prepareSamples(clip, &v->left, &v->right, !stretched);
      if (mono) for (float& s : v->left) s *= 0.70710678f;   // there is no pan law here to make up for
      v->clip = index;
      v->ticket = ticket;
      v->track = track;
      v->loop = clip.loop;
      v->clipBpm = clip.bpm;
      v->clipBeats = clip.syncedBeats();
      v->rate = (double)info.rate;
      const std::vector<session::WarpPoint> warp = clip.warpPoints();
      if (stretched)
        session::stretchSamples(&v->left, &v->right, info.rate, (int64_t)std::llround((double)v->left.size() * clip.bpm / bpm), clip.loop, &warp);
      if (!v->left.empty()) read.voice = std::move(v);
      else read.error = path + ": there is nothing in it";
    } else if (read.error.empty()) {
      read.error = path + ": it did not load";
    }
    std::lock_guard<std::mutex> hold(inbox->lock);
    inbox->done.push_back(std::move(read));
  }).detach();
}

void Cue::stop() {
  clip_ = -1;
  ticket_++;   // one that is still being read is not wanted any more
  publish(std::unique_ptr<Voice>(new Voice()));
}

void Cue::publish(std::unique_ptr<Voice> voice) {
  delete next_.exchange(voice.release(), std::memory_order_acq_rel);   // one the audio thread never took
}

void Cue::collect(std::string* error) {
  delete retired_.exchange(nullptr, std::memory_order_acquire);
  std::vector<Read> done;
  {
    std::lock_guard<std::mutex> hold(inbox_->lock);
    done.swap(inbox_->done);
  }
  for (Read& r : done) {
    if (r.ticket != ticket_) continue;
    if (r.voice) {
      publish(std::move(r.voice));
    } else {
      if (error) *error = r.error;
      stop();
    }
  }
  if (clip_ >= 0 && ended_.load(std::memory_order_acquire) == ticket_) stop();
}

void Cue::block(const session::TimePoint& now, int64_t origin) {
  // Another one is waiting: this one fades out first (renderCue), then it is handed back and the other taken.
  if (next_.load(std::memory_order_acquire) && (!now_ || now_->clip < 0 || fade_ <= 0.0f) && !retired_.load(std::memory_order_acquire)) {
    retired_.store(now_, std::memory_order_release);
    now_ = next_.exchange(nullptr, std::memory_order_acq_rel);
    at_ = 0.0;
    placed_ = false;
    fade_ = 0.0f;
    origin = -1;   // it was looked up for the one before: right from the next block on
  }
  if (!now_ || now_->clip < 0) return;
  const Voice& v = *now_;
  const double length = (double)v.left.size();
  const double sampleRate = now.sampleRate > 0 ? (double)now.sampleRate : 48000.0;
  const double nudge = now.nudge > 0.0 ? now.nudge : 1.0;
  const double beatFrames = now.bpm > 0.0 ? sampleRate * 60.0 / (now.bpm * nudge) : sampleRate * 0.5;
  const bool synced = v.clipBeats > 0.0;
  step_ = synced ? length / (v.clipBeats * beatFrames) : v.rate / sampleRate;

  double at = at_;
  if (now.playing && origin >= 0) at = (double)(now.frame - origin) * step_;
  else if (now.playing && synced && v.loop) at = now.beat / v.clipBeats * length;
  else return;
  if (v.loop) at -= std::floor(at / length) * length;
  // The same place to within a frame or two is left alone: a launch is on a whole frame, the beat is not.
  double apart = std::fabs(at - at_);
  if (v.loop) apart = std::min(apart, length - apart);
  if (!placed_ || apart > 2.0 * std::max(1.0, step_)) at_ = at;
  placed_ = true;
}

void Cue::renderCue(int frames, float* left, float* right) {
  const bool leaving = next_.load(std::memory_order_acquire) != nullptr;
  if (!now_ || now_->clip < 0) {
    std::fill(left, left + frames, 0.0f);
    std::fill(right, right + frames, 0.0f);
    return;
  }
  const Voice& v = *now_;
  const int64_t n = (int64_t)v.left.size();
  const float* l = v.left.data();
  const float* r = v.right.empty() ? l : v.right.data();
  const float knob = (float)level_.load(std::memory_order_relaxed) / 255.0f, level = knob * knob;
  const auto index = [&](int64_t i) -> int64_t {   // -1: outside a clip that does not loop
    if (i >= 0 && i < n) return i;
    if (!v.loop) return -1;
    i %= n;
    return i < 0 ? i + n : i;
  };
  for (int i = 0; i < frames; i++) {
    fade_ = leaving ? std::max(0.0f, fade_ - 1.0f / 200.0f) : std::min(1.0f, fade_ + 1.0f / 200.0f);
    if (v.loop) {
      while (at_ >= (double)n) at_ -= (double)n;
    } else if (at_ >= (double)n) {
      left[i] = right[i] = 0.0f;
      ended_.store(v.ticket, std::memory_order_release);
      fade_ = 0.0f;
      continue;
    }
    // Four points, a cubic between them; on a whole frame it is that frame.
    const int64_t whole = (int64_t)std::floor(at_);
    const float t = (float)(at_ - (double)whole);
    const int64_t k[4] = {index(whole - 1), index(whole), index(whole + 1), index(whole + 2)};
    const auto read = [&](const float* s) {
      const float a = k[0] < 0 ? 0.0f : s[k[0]], b = k[1] < 0 ? 0.0f : s[k[1]], c = k[2] < 0 ? 0.0f : s[k[2]], d = k[3] < 0 ? 0.0f : s[k[3]];
      return b + 0.5f * t * (c - a + t * (2.0f * a - 5.0f * b + 4.0f * c - d + t * (3.0f * (b - c) + d - a)));
    };
    left[i] = read(l) * level * fade_;
    right[i] = read(r) * level * fade_;
    at_ += step_;
  }
}

}  // namespace perform
}  // namespace tp
