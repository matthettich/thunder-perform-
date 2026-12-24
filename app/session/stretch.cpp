#include "stretch.h"

#include <algorithm>
#include <cmath>

#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include "signalsmith-stretch.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace tp {
namespace session {

namespace {
// Where in the clip's own samples its output is, for places asked for in rising order. Outside 0 .. 1 a loop goes round,
// anything else goes on at the clip's average speed.
class Path {
 public:
  Path(const std::vector<WarpPoint>& points, double in, bool loop) : p_(points), in_(in), loop_(loop) {}
  double at(double out) {
    double round = std::floor(out);
    if (!loop_ && (out < 0.0 || out >= 1.0)) return out * in_;
    out -= round;
    if (i_ + 1 >= p_.size() || out < p_[i_].out) i_ = 0;
    while (i_ + 2 < p_.size() && out >= p_[i_ + 1].out) i_++;
    const WarpPoint &a = p_[i_], &b = p_[i_ + 1];
    return round * in_ + a.in + (out - a.out) * (b.in - a.in) / (b.out - a.out);
  }

 private:
  const std::vector<WarpPoint>& p_;
  double in_;
  bool loop_;
  size_t i_ = 0;
};

float sampleAt(const std::vector<float>& s, int64_t i, bool loop) {
  const int64_t n = (int64_t)s.size();
  if (loop) i = ((i % n) + n) % n;
  if (i < 0 || i >= n) return 0.0f;
  return std::isfinite(s[(size_t)i]) ? s[(size_t)i] : 0.0f;
}
}  // namespace

void warpSamples(std::vector<float>* left, std::vector<float>* right, const std::vector<WarpPoint>& warp, bool loop) {
  if (warp.size() < 2 || left->empty()) return;
  for (std::vector<float>* side : {left, right}) {
    if (!side || side->empty()) continue;
    const std::vector<float> from = *side;
    const double n = (double)from.size(), scale = n / warp.back().in;   // the file may be a frame off its header
    Path path(warp, warp.back().in, loop);
    for (size_t i = 0; i < side->size(); i++) {
      const double at = path.at((double)i / n) * scale, whole = std::floor(at);
      const float t = (float)(at - whole);
      const int64_t k = (int64_t)whole;
      const float a = sampleAt(from, k - 1, loop), b = sampleAt(from, k, loop), c = sampleAt(from, k + 1, loop), d = sampleAt(from, k + 2, loop);
      (*side)[i] = b + 0.5f * t * (c - a + t * (2.0f * a - 5.0f * b + 4.0f * c - d + t * (3.0f * (b - c) + d - a)));
    }
  }
}

bool stretchChannels(std::vector<std::vector<float>>* audio, int rate, int64_t outFrames, bool loop,
                     const std::vector<WarpPoint>* warp) {
  if (warp && warp->size() < 2) warp = nullptr;
  const int channels = (int)audio->size();
  if (channels < 1) return false;
  const int64_t in = (int64_t)audio->front().size();
  if (in < 1 || outFrames < 1 || rate < 1000 || outFrames > (int64_t)1 << 29) return false;
  for (const std::vector<float>& c : *audio)
    if ((int64_t)c.size() != in) return false;
  if (outFrames == in && !warp) return true;
  const double ratio = (double)outFrames / (double)in;
  if (!(ratio >= 0.125 && ratio <= 8.0)) return false;

  // A fixed seed: the same clip at the same tempo is the same samples every time.
  signalsmith::stretch::SignalsmithStretch<float> stretch(20261222);
  stretch.presetDefault(channels, (float)rate);

  // The stretcher needs sound before the first sample and after the last. A loop gets its own other end, anything else
  // gets silence. The lead is a whole number of frames on both sides, so the cut below falls exactly on the clip.
  const int64_t need = (int64_t)(stretch.blockSamples() + stretch.inputLatency() + stretch.outputLatency()) * 2;
  const int64_t leadOut = std::max<int64_t>(need, (int64_t)std::ceil((double)need * ratio));
  const int64_t leadIn = (int64_t)std::llround((double)leadOut / ratio);
  const int64_t totalIn = in + 2 * leadIn, totalOut = outFrames + 2 * leadOut;
  if (totalIn > (int64_t)1 << 30 || totalOut > (int64_t)1 << 30) return false;

  std::vector<std::vector<float>> source((size_t)channels), result((size_t)channels);
  if (warp) {
    // Fed a little at a time, each time as much of the clip as its path says. What comes out was worked on
    // outputLatency() ago, and that work needs what is inputLatency() further on: so the feeding runs ahead of both.
    Path path(*warp, (double)in, loop);
    const double ahead = (double)stretch.inputLatency(), behind = (double)stretch.outputLatency();
    const auto fedBy = [&](int64_t out) {
      return (int64_t)std::llround(path.at(((double)(out - leadOut) + behind) / (double)outFrames) + ahead);
    };
    constexpr int kStep = 128;
    const int64_t total = leadOut + outFrames;
    std::vector<std::vector<float>> give((size_t)channels), take((size_t)channels, std::vector<float>((size_t)kStep));
    for (std::vector<float>& r : result) r.reserve((size_t)(total + kStep));
    int64_t fed = fedBy(0);
    for (int64_t made = 0; made < total; made += kStep) {
      const int64_t upTo = std::max(fed, fedBy(made + kStep));
      for (int c = 0; c < channels; c++) {
        std::vector<float>& g = give[(size_t)c];
        g.resize((size_t)(upTo - fed));
        for (int64_t i = fed; i < upTo; i++) g[(size_t)(i - fed)] = sampleAt((*audio)[(size_t)c], i, loop);
      }
      stretch.process(give, (int)(upTo - fed), take, kStep);
      for (int c = 0; c < channels; c++) result[(size_t)c].insert(result[(size_t)c].end(), take[(size_t)c].begin(), take[(size_t)c].end());
      fed = upTo;
    }
  } else {
  for (int c = 0; c < channels; c++) {
    const std::vector<float>& from = (*audio)[(size_t)c];
    std::vector<float>& to = source[(size_t)c];
    to.assign((size_t)totalIn, 0.0f);
    for (int64_t i = 0; i < totalIn; i++) {
      int64_t at = i - leadIn;
      if (loop) at = ((at % in) + in) % in;
      if (at < 0 || at >= in) continue;
      const float v = from[(size_t)at];
      to[(size_t)i] = std::isfinite(v) ? v : 0.0f;
    }
    result[(size_t)c].assign((size_t)totalOut, 0.0f);
  }
  if (!stretch.exact(source, (int)totalIn, result, (int)totalOut)) return false;
  }
  // The stretcher's phases do not come round with the loop, so the end does not meet the start by itself. What it made
  // just BEFORE the start does: the last 20 ms fade over to that.
  const int64_t blend = loop ? std::min<int64_t>(outFrames / 4, rate / 50) : 0;
  for (int c = 0; c < channels; c++) {
    std::vector<float>& made = result[(size_t)c];
    for (int64_t i = 0; i < blend; i++) {
      const float w = (float)(i + 1) / (float)(blend + 1);
      float& end = made[(size_t)(leadOut + outFrames - blend + i)];
      end = end * (1.0f - w) + made[(size_t)(leadOut - blend + i)] * w;
    }
    std::vector<float>& to = (*audio)[(size_t)c];
    to.assign(result[(size_t)c].begin() + (std::ptrdiff_t)leadOut, result[(size_t)c].begin() + (std::ptrdiff_t)(leadOut + outFrames));
  }
  return true;
}

bool stretchLayers(std::vector<std::vector<float>>* audio, int rate, int64_t outFrames, bool loop,
                   const std::vector<WarpPoint>* warp) {
  // The stretcher takes each bin's phase from its loudest channel and turns the others with it. That is linear, so the
  // followers add up to the guide: 30 dB louder, it is the loudest wherever the layers do not all but cancel.
  constexpr float kGuide = 32.0f;
  if (audio->empty() || audio->size() % 2) return false;
  const size_t frames = audio->front().size();
  std::vector<std::vector<float>> all(2, std::vector<float>(frames, 0.0f));
  for (size_t c = 0; c < audio->size(); c++) {
    if ((*audio)[c].size() != frames) return false;
    for (size_t i = 0; i < frames; i++) all[c % 2][i] += (*audio)[c][i] * kGuide;
  }
  for (std::vector<float>& c : *audio) all.push_back(std::move(c));
  const bool done = stretchChannels(&all, rate, outFrames, loop, warp);
  for (size_t c = 0; c < audio->size(); c++) (*audio)[c] = std::move(all[c + 2]);   // as they were when not done
  return done;
}

bool stretchSamples(std::vector<float>* left, std::vector<float>* right, int rate, int64_t outFrames, bool loop,
                    const std::vector<WarpPoint>* warp) {
  const bool stereo = right && !right->empty();
  std::vector<std::vector<float>> audio(stereo ? 2 : 1);
  audio[0].swap(*left);
  if (stereo) audio[1].swap(*right);
  const bool done = stretchChannels(&audio, rate, outFrames, loop, warp);
  audio[0].swap(*left);   // unchanged when not done
  if (stereo) audio[1].swap(*right);
  return done;
}

}  // namespace session
}  // namespace tp
