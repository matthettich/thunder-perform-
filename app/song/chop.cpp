// See chop.h. Constants, rounding, order and number widths are the page's: doubles, and floats where it has a
// Float32Array. log and pow are V8's (rt/jsmath.h).
#include "chop.h"

#include <algorithm>
#include <cmath>

#include "rt/json.h"
#include "rt/jsmath.h"

namespace tp {
namespace {

using thunder::Json;

constexpr int kFrame = 256;       // H
constexpr int kLayers = 8;        // voiceFromJSON keeps the first 8
constexpr double kSampleRate = 48000;

// JavaScript's idea of true, as `L.on &&` reads it.
bool truthy(Json v) {
  if (v.isBool()) return v.asBool();
  if (v.isNum()) return v.asNum() != 0;
  if (v.isStr()) return !v.asStr().empty();
  return v.isArr() || v.isObj();
}

// How many samples smpUnB64 makes of a layer's b64: 16 bit, so half the bytes.
size_t sampleCount(std::string_view b64) {
  size_t chars = 0;
  for (char c : b64)
    if (c != '=' && c != ' ' && c != '\t' && c != '\r' && c != '\n' && c != '\f') chars++;
  return chars * 3 / 4 / 2;
}

}  // namespace

double loopSecs(std::string_view voiceJson, size_t frames, double sampleRate) {
  const double whole = static_cast<double>(frames) / sampleRate;
  thunder::JsonDoc doc;
  if (!doc.parse(voiceJson)) return whole;
  const Json v = doc.root(), layers = v.arr("layers");
  for (size_t i = 0; i < layers.size() && i < kLayers; i++) {
    const Json L = layers.at(i), sample = L.obj("sample");
    // A sample kept only by reference has no data in a file, as in a page that does not hold it.
    if (!truthy(L.get("on")) || L.str("type") != "sample") continue;
    const size_t length = sampleCount(sample.str("b64"));
    if (!length) continue;
    const double sr = sample.num("sr", 0) != 0 ? sample.num("sr", 0) : kSampleRate;
    const double rate = thunder::js_pow(2, (L.num("tune") + v.num("tune") + L.num("fine") / 100) / 12);
    return std::max(0.01, std::min(whole, static_cast<double>(length) * (1 - L.num("a")) / sr / rate +
                                              L.num("delay") / 1000));
  }
  return whole;
}

std::vector<double> findHits(const float* d, size_t frames, double sampleRate, double loop, int slices) {
  const size_t n = static_cast<size_t>(std::max(0, slices));
  const double rounded = thunder::js_round(loop * sampleRate);
  const size_t count = rounded < static_cast<double>(frames) ? static_cast<size_t>(std::max(0.0, rounded)) : frames;
  const size_t fr = count / kFrame;
  std::vector<float> e(fr);
  for (size_t k = 0; k < fr; k++) {
    double a = 0;
    for (size_t i = k * kFrame; i < k * kFrame + kFrame; i++) a += static_cast<double>(d[i]) * d[i];
    e[k] = static_cast<float>(thunder::js_log(1e-7 + a / kFrame));
  }
  struct Flux {
    size_t k;
    double r;
  };
  std::vector<Flux> flux;
  for (size_t k = 2; k < fr; k++) {
    const double r = static_cast<double>(e[k]) - std::max(e[k - 1], e[k - 2]);
    if (r > 0.6 && r >= (!flux.empty() && flux.back().k == k - 1 ? flux.back().r : 0))
      flux.push_back({k, r + e[k] * 0.05});
  }
  std::stable_sort(flux.begin(), flux.end(), [](const Flux& a, const Flux& b) { return a.r > b.r; });
  const double gap = loop / slices / 3;
  std::vector<double> pts{0};
  const auto apart = [&pts](double t, double by) {
    return std::all_of(pts.begin(), pts.end(), [t, by](double p) { return std::fabs(p - t) > by; });
  };
  for (const Flux& f : flux) {
    if (pts.size() >= n) break;
    const double t = static_cast<double>(f.k) * kFrame / sampleRate;
    if (apart(t, gap)) pts.push_back(t);
  }
  for (size_t k = 1; pts.size() < n && k < n * 4; k++) {   // not enough hits: fill on the grid
    const double t = loop * static_cast<double>(k) / slices;
    if (apart(t, gap / 2)) pts.push_back(t);
  }
  std::sort(pts.begin(), pts.end());
  if (pts.size() > n) pts.resize(n);
  return pts;
}

}  // namespace tp
