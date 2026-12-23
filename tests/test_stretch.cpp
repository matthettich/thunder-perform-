// The stretch (decision 38): the length is exact, the pitch stays, hits stay on their beats, a loop's seam does not
// click, and the same input gives the same output.
#include "stretch.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>

namespace {
int failures = 0;
void check(bool ok, const std::string& what) {
  std::printf("%s %s\n", ok ? "ok   " : "FAIL ", what.c_str());
  if (!ok) failures++;
}
constexpr double kTau = 6.283185307179586;

// The level of `hz` in `x` between two frames.
double toneAt(const std::vector<float>& x, double hz, size_t from, size_t to) {
  double re = 0.0, im = 0.0;
  for (size_t i = from; i < to; i++) {
    re += x[i] * std::cos(kTau * hz * (double)i / 48000.0);
    im += x[i] * std::sin(kTau * hz * (double)i / 48000.0);
  }
  return 2.0 * std::sqrt(re * re + im * im) / (double)(to - from);
}
}  // namespace

int main() {
  using tp::session::stretchSamples;
  // a steady 440 Hz, a whole number of cycles long, as a loop
  std::vector<float> sine(96000);
  for (size_t i = 0; i < sine.size(); i++) sine[i] = 0.5f * (float)std::sin(kTau * 440.0 * (double)i / 48000.0);
  for (double ratio : {0.5, 0.75, 1.3333, 2.0}) {
    std::vector<float> x = sine, none;
    const int64_t want = (int64_t)std::llround(96000.0 * ratio);
    check(stretchSamples(&x, &none, 48000, want, true) && (int64_t)x.size() == want, "x" + std::to_string(ratio) + ": the length is exact");
    const double level = toneAt(x, 440.0, 0, x.size()), wrong = toneAt(x, 440.0 / ratio, 0, x.size());
    check(level > 0.44 && level < 0.55 && wrong < 0.03, "  its pitch is still 440 Hz (" + std::to_string(level) + ", " + std::to_string(wrong) + ")");
    double inside = 0.0;
    for (size_t i = 1; i < x.size(); i++) inside = std::max(inside, (double)std::fabs(x[i] - x[i - 1]));
    const double seam = std::fabs(x.front() - x.back());
    check(seam <= inside * 1.5, "  and the loop's seam does not click (" + std::to_string(seam) + " against " + std::to_string(inside) + ")");
  }

  // hits: a click on each of 8 beats has to be on its beat after the stretch
  {
    std::vector<float> hits(192000, 0.0f), right;
    for (int b = 0; b < 8; b++)
      for (int i = 0; i < 1200; i++) hits[(size_t)(b * 24000 + i)] = 0.8f * std::exp(-(float)i / 150.0f) * (float)std::sin(0.4 * i);
    right = hits;
    const int64_t want = 256000;   // 120 to 90 BPM: a beat is 32000 frames
    check(stretchSamples(&hits, &right, 48000, want, true), "a stereo drum loop goes from 120 to 90");
    double worst = 0.0;
    for (int b = 0; b < 8; b++) {   // the loudest place within half a beat of where the hit belongs
      double best = 0.0;
      int64_t at = 0;
      for (int64_t i = b * 32000 - 16000; i < b * 32000 + 16000; i++) {
        const double v = std::fabs(hits[(size_t)((i + want) % want)]);
        if (v > best) { best = v; at = i; }
      }
      worst = std::max(worst, std::fabs((double)(at - b * 32000)) / 48.0);
    }
    check(worst < 12.0, "every hit is within 12 ms of its beat (" + std::to_string(worst) + " ms)");
    double apart = 0.0;
    for (size_t i = 0; i < hits.size(); i++) apart = std::max(apart, (double)std::fabs(hits[i] - right[i]));
    check(apart < 1e-3, "both sides are treated alike (" + std::to_string(apart) + ")");
  }

  // refusals, tiny clips, bad samples
  {
    std::vector<float> none, right, tiny(300, 0.1f), bad(48000, 0.1f);
    check(!stretchSamples(&none, &right, 48000, 100, true), "no samples: refused");
    check(!stretchSamples(&bad, &right, 48000, 48000 * 9, true) && bad.size() == 48000, "more than 8 times: refused, nothing changed");
    check(stretchSamples(&tiny, &right, 48000, 451, true) && tiny.size() == 451, "a clip far shorter than the stretcher's own window works");
    bad[100] = std::nanf("");
    bool finite = stretchSamples(&bad, &right, 48000, 60000, false);
    for (float v : bad) finite = finite && std::isfinite(v);
    check(finite, "a bad sample does not spread");
  }
  {
    std::vector<float> a = sine, b = sine, none;
    stretchSamples(&a, &none, 48000, 80000, true);
    stretchSamples(&b, &none, 48000, 80000, true);
    check(a == b, "the same input gives the same output");
    std::vector<float> l(48000 * 16), r(48000 * 16);
    for (size_t i = 0; i < l.size(); i++) l[i] = r[i] = sine[i % sine.size()];
    const auto t0 = std::chrono::steady_clock::now();
    stretchSamples(&l, &r, 48000, 48000 * 20, true);
    std::printf("      16 s of stereo to 20 s: %.2f s\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
  }
  // ---- warp: a drummer who drifts between 112 and 128 BPM, a click on every beat and a steady 440 Hz under it
  {
    tp::session::Clip c;
    c.rate = 48000;
    std::vector<int64_t> beats;
    double at = 4800.0;
    for (int i = 0; i <= 40; i++) {
      beats.push_back((int64_t)std::llround(at));
      c.warp.push_back({beats.back(), (double)i});
      at += 48000.0 * 60.0 / (120.0 + 8.0 * std::sin(kTau * (double)i / 17.0));
    }
    c.frames = beats.back() + 9600;
    const auto song = [&](bool clicks, bool tone) {
      std::vector<float> x((size_t)c.frames, 0.0f);
      if (tone) for (size_t i = 0; i < x.size(); i++) x[i] = 0.3f * (float)std::sin(kTau * 440.0 * (double)i / 48000.0);
      if (clicks) for (int64_t b : beats) for (int i = 0; i < 240; i++) x[(size_t)(b + i)] += 0.8f * (float)std::exp(-i / 40.0) * (float)std::cos(kTau * 3000.0 * i / 48000.0);
      return x;
    };
    c.setRegion(beats[4], beats[36]);   // 32 beats
    check(std::fabs(c.beats() - 32.0) < 1e-9 && c.bpm > 112.0 && c.bpm < 128.0, "a warped part's tempo is its average, and it is whole beats long");
    check(std::fabs(c.frameAt(c.beatAt(123456.0)) - 123456.0) < 1e-3, "frame to beat and back");
    const auto part = [&](std::vector<float> x) { return std::vector<float>(x.begin() + c.start, x.begin() + c.regionEnd()); };
    // how far each beat's click is from where a steady tempo has it, in frames
    const auto worst = [&](const std::vector<float>& x) {
      double most = 0.0;
      const double beat = (double)x.size() / 32.0;
      for (int k = 1; k < 32; k++) {
        const int64_t want = (int64_t)std::llround(k * beat);
        int64_t best = want + 3000;
        float peak = 0.0f;
        for (int64_t i = want - 3000; i < want + 3000; i++) if (std::fabs(x[(size_t)i]) > peak) peak = std::fabs(x[(size_t)i]), best = i;
        most = std::max(most, std::fabs((double)(best - want)));
      }
      return most;
    };
    std::vector<float> none, x = part(song(true, false));
    const double before = worst(x);
    tp::session::warpSamples(&x, &none, c.warpPoints(), true);
    check((int64_t)x.size() == c.regionFrames() && worst(x) <= 3.0 && before > 1000.0, "warped by speed, every beat is on the grid (" + std::to_string(before) + " frames off before, " + std::to_string(worst(x)) + " after)");
    for (double ratio : {1.0, 0.8, 1.3}) {
      const std::vector<tp::session::WarpPoint> points = c.warpPoints();
      std::vector<float> y = part(song(true, false)), tone = part(song(false, true));
      const int64_t want = (int64_t)std::llround((double)y.size() * ratio);
      check(stretchSamples(&y, &none, 48000, want, true, &points) && (int64_t)y.size() == want, "x" + std::to_string(ratio) + " warped and stretched at once: the length is exact");
      check(worst(y) < 150.0, "  and every beat is on the grid (" + std::to_string(worst(y)) + " frames)");
      stretchSamples(&tone, &none, 48000, want, true, &points);
      double least = 1.0;
      for (size_t i = 0; i + 24000 <= tone.size(); i += 24000) least = std::min(least, toneAt(tone, 440.0, i, i + 12000));
      check(least > 0.24, "  with its pitch steady (" + std::to_string(least) + " of 0.3)");
    }
  }
  std::printf(failures ? "FAILED (%d)\n" : "PASS\n", failures);
  return failures ? 1 : 0;
}
