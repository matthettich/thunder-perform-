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

bool stretchSamples(std::vector<float>* left, std::vector<float>* right, int rate, int64_t outFrames, bool loop) {
  const int64_t in = (int64_t)left->size();
  if (in < 1 || outFrames < 1 || rate < 1000 || outFrames > (int64_t)1 << 29) return false;
  const bool stereo = right && !right->empty();
  if (stereo && (int64_t)right->size() != in) return false;
  if (outFrames == in) return true;
  const double ratio = (double)outFrames / (double)in;
  if (!(ratio >= 0.125 && ratio <= 8.0)) return false;

  const int channels = stereo ? 2 : 1;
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
  for (int c = 0; c < channels; c++) {
    const std::vector<float>& from = c == 0 ? *left : *right;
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
    std::vector<float>& to = c == 0 ? *left : *right;
    to.assign(result[(size_t)c].begin() + (std::ptrdiff_t)leadOut, result[(size_t)c].begin() + (std::ptrdiff_t)(leadOut + outFrames));
  }
  return true;
}

}  // namespace session
}  // namespace tp
