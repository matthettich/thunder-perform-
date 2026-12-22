// Tempo and beat detection against material made here, so the true tempo, beats and downbeat are known exactly: click
// tracks, drum patterns (straight, swung, broken and syncopated), drums under a held pad, exactly trimmed loops and
// files with a gap in front, then the inputs that must not crash it. Each case prints what was found next to the
// truth. A tempo off by a factor of two is reported on its own "oct" line and counted apart: drums at 70 and 140, or
// 87 and 174, can be the same sound, and the editor's ×2 / ÷2 buttons fix it. Such a case must offer the true tempo as
// halfBpm or doubleBpm, and no more than one case in ten may be an octave off (the plan asks for 90% correct).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

#include "tempo.h"

namespace {

using tp::session::analyzeTempo;
using tp::session::TempoAnalysis;

int failures = 0;
int octaveErrors = 0;

void check(bool ok, const std::string& what) {
  std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
  if (!ok) failures++;
}

constexpr double kTau = 6.283185307179586476925;

// A repeatable noise source.
struct Noise {
  uint32_t s = 12345;
  float next() {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return (float)((double)s / 2147483648.0 - 1.0);
  }
};

enum Voice { Click, Kick, Snare, Hat, Perc };

void hit(std::vector<float>& out, int rate, int64_t at, Voice v, float amp, Noise& noise) {
  const double len = v == Kick ? 0.25 : (v == Snare ? 0.18 : (v == Perc ? 0.08 : 0.04));
  double phase = 0.0;
  float last = 0.0f;
  for (int64_t i = 0; i < (int64_t)(len * rate); i++) {
    if (at + i >= (int64_t)out.size()) return;
    const double t = (double)i / rate;
    double x = 0.0;
    const float n = noise.next();
    if (v == Kick) {
      phase += kTau * (45.0 + 110.0 * std::exp(-t / 0.03)) / rate;
      x = std::cos(phase) * std::exp(-t / 0.07);
    } else if (v == Snare) {
      x = 0.6 * n * std::exp(-t / 0.05) + 0.5 * std::cos(kTau * 190.0 * t) * std::exp(-t / 0.04);
    } else if (v == Hat) {
      x = 0.6 * (n - last) * std::exp(-t / 0.012);
    } else if (v == Perc) {
      x = std::cos(kTau * 820.0 * t) * std::exp(-t / 0.02);
    } else {
      x = std::cos(kTau * 1500.0 * t) * std::exp(-t / 0.008);
    }
    last = n;
    if (at + i >= 0) out[(size_t)(at + i)] += amp * (float)x;
  }
}

// One bar of sixteen steps per line; 'x' is a hit, 'o' a quiet one. Lines of several bars are written back to back.
struct Pattern {
  const char* kick;
  const char* snare;
  const char* hat;
  const char* perc;
};

struct Make {
  double bpm = 120.0;
  int rate = 44100;
  double seconds = 20.0;
  double gap = 0.0;      // silence in front
  double swing = 0.0;    // how far every second sixteenth is pushed back, as a share of a sixteenth
  bool pad = false;
  int exactBeats = 0;    // when set, the file is exactly this many beats long
};

std::vector<float> render(const Pattern& p, const Make& m) {
  const double beat = 60.0 / m.bpm * m.rate;
  const int64_t frames = m.exactBeats > 0 ? (int64_t)std::llround(beat * m.exactBeats)
                                          : (int64_t)std::llround((m.seconds + m.gap) * m.rate);
  std::vector<float> out((size_t)frames, 0.0f);
  Noise noise;
  const char* lines[4] = {p.kick, p.snare, p.hat, p.perc};
  const Voice voices[4] = {p.snare == nullptr && p.hat == nullptr && p.perc == nullptr ? Click : Kick, Snare, Hat, Perc};
  const float amps[4] = {0.8f, 0.5f, 0.25f, 0.3f};
  for (int step = 0;; step++) {
    double when = m.gap * m.rate + beat * 0.25 * step;
    if (step % 2 == 1) when += m.swing * beat * 0.25;
    const int64_t at = (int64_t)std::llround(when);
    if (at >= frames - (int64_t)(0.01 * m.rate)) break;
    for (int l = 0; l < 4; l++) {
      if (lines[l] == nullptr) continue;
      const std::string s = lines[l];
      const char c = s[(size_t)step % s.size()];
      if (c == 'x') hit(out, m.rate, at, voices[l], amps[l], noise);
      if (c == 'o') hit(out, m.rate, at, voices[l], amps[l] * 0.45f, noise);
    }
  }
  if (m.pad) {
    for (size_t i = 0; i < out.size(); i++) {
      const double t = (double)i / m.rate;
      const double swell = 0.7 + 0.3 * std::sin(kTau * 0.13 * t);
      out[i] += (float)(0.12 * swell *
                        (std::sin(kTau * 110.0 * t) + std::sin(kTau * 164.9 * t) + std::sin(kTau * 220.7 * t) +
                         std::sin(kTau * 329.0 * t)));
    }
  }
  return out;
}

const Pattern kClick = {"x...", nullptr, nullptr, nullptr};
const Pattern kFour = {"x...x...x...x...", "....x.......x...", "..x...x...x...x.", nullptr};
const Pattern kBack = {"x.......x.x.....", "....x.......x...", "x.o.x.o.x.o.x.o.", nullptr};
const Pattern kTwoStep = {"x.........x.....", "....x.......x...", "x.x.x.x.x.x.x.x.", nullptr};
const Pattern kBroken = {"x......x..x.....", "....x..o.o..x...", "x.xxx.x.x.xxx.x.", nullptr};
const Pattern kSync = {"x..x..x...x.....x.....x..x......", "....x.......x.......x.....o.x...", "xx.xx.x.xxx.x.xx",
                       "...x.....x....x..x....x.....x..."};
const Pattern kSparse = {"x.....x.........x.....x...x.....", "........x...............x.......",
                         "x...x...x...x...", ".....x.....x.....x.....x.....x.."};

enum Target { Exact, Straight };

struct Row {
  std::string name;
  double truth, found, confidence;
  std::string note;
};
std::vector<Row> rows;

// The share of true beats with a found beat within 20 ms.
double beatHit(const TempoAnalysis& a, const Make& m, int64_t frames) {
  const double beat = 60.0 / m.bpm * m.rate;
  int total = 0, hitCount = 0;
  for (double f = m.gap * m.rate; f < (double)frames - 0.5 * beat; f += beat) {
    total++;
    for (int64_t b : a.beatFrames) {
      if (std::fabs((double)b - f) < 0.02 * m.rate) {
        hitCount++;
        break;
      }
    }
  }
  return total > 0 ? (double)hitCount / total : 0.0;
}

void runCase(const std::string& name, const Pattern& p, const Make& m, Target target) {
  const std::vector<float> x = render(p, m);
  const TempoAnalysis a = analyzeTempo(x.data(), (int64_t)x.size(), m.rate);
  const double beats = beatHit(a, m, (int64_t)x.size());
  const double downbeatMs = 1000.0 * ((double)a.firstDownbeatFrame - m.gap * m.rate) / m.rate;
  const double bar = 4.0 * 60000.0 / m.bpm;
  const double inBar = std::fabs(downbeatMs - bar * std::floor(downbeatMs / bar + 0.5));

  bool octave = false;
  for (double mul : {0.5, 2.0})
    if (std::fabs(a.bpm - m.bpm * mul) / (m.bpm * mul) < 0.01) octave = true;
  const bool right = target == Exact ? std::fabs(a.bpm - m.bpm) <= 0.1 : std::fabs(a.bpm - m.bpm) / m.bpm <= 0.005;

  char note[160];
  std::snprintf(note, sizeof note, "beats %3.0f%%, downbeat off %.0f ms, loop %d%s%s", beats * 100.0, inBar, a.loopBeats,
                a.exactLoop ? " (exact)" : "", octave ? ", OCTAVE" : "");
  rows.push_back({name, m.bpm, a.bpm, a.confidence, note});
  if (octave) {
    octaveErrors++;
    std::printf("oct   %s: %.3f found for %.3f (%s)\n", name.c_str(), a.bpm, m.bpm, note);
    check(std::fabs(a.halfBpm - m.bpm) / m.bpm < 0.005 || std::fabs(a.doubleBpm - m.bpm) / m.bpm < 0.005,
          name + ": the true tempo is one of the ÷2 / ×2 offers");
    return;
  }
  char what[200];
  std::snprintf(what, sizeof what, "%s: tempo %.3f for %.3f (%s)", name.c_str(), a.bpm, m.bpm, note);
  check(right, what);
  if (!right) return;
  check(beats >= 0.9, name + ": at least 90% of the beats within 20 ms");
  check(inBar < 25.0, name + ": the downbeat is on a bar line");
}

std::string tag(const char* what, double bpm) {
  char b[64];
  std::snprintf(b, sizeof b, "%s %g", what, bpm);
  return b;
}

Make at(double bpm) {
  Make m;
  m.bpm = bpm;
  return m;
}

void tempoCases() {
  const double tempos[] = {70, 90, 93.7, 120, 128, 140, 174};
  for (double bpm : tempos) runCase(tag("click", bpm), kClick, at(bpm), Straight);
  for (double bpm : tempos) {
    Make m = at(bpm);
    m.gap = 0.37;
    runCase(tag("click after a gap", bpm), kClick, m, Straight);
  }
  for (double bpm : {90.0, 93.7, 120.0, 128.0, 140.0}) runCase(tag("four on the floor", bpm), kFour, at(bpm), Straight);
  for (double bpm : {70.0, 90.0, 93.7, 120.0, 140.0}) runCase(tag("backbeat", bpm), kBack, at(bpm), Straight);
  for (double bpm : {140.0, 174.0}) runCase(tag("two-step", bpm), kTwoStep, at(bpm), Straight);
  for (double bpm : {90.0, 93.7, 120.0, 128.0}) {
    Make m = at(bpm);
    m.swing = 0.3;
    runCase(tag("swung backbeat", bpm), kBack, m, Straight);
  }
  for (double bpm : {93.7, 120.0, 140.0, 174.0}) runCase(tag("broken", bpm), kBroken, at(bpm), Straight);
  for (double bpm : {90.0, 128.0, 140.0, 174.0}) runCase(tag("syncopated", bpm), kSync, at(bpm), Straight);
  for (double bpm : {93.7, 120.0, 140.0}) runCase(tag("sparse odd accents", bpm), kSparse, at(bpm), Straight);
  for (double bpm : {70.0, 93.7, 128.0}) {
    Make m = at(bpm);
    m.pad = true;
    m.gap = 0.21;
    runCase(tag("drums and pad", bpm), kBack, m, Straight);
  }

  struct Loop {
    const char* name;
    const Pattern* p;
    double bpm;
    int beats;
    double swing;
  };
  const Loop loops[] = {
      {"loop 1 beat click", &kClick, 120, 1, 0},     {"loop 2 beats", &kFour, 128, 2, 0},
      {"loop 4 beats", &kFour, 120, 4, 0},           {"loop 4 beats", &kBack, 93.7, 4, 0},
      {"loop 4 beats", &kBack, 174, 4, 0},           {"loop 8 beats", &kBack, 70, 8, 0},
      {"loop 8 beats", &kBack, 90, 8, 0},            {"loop 8 beats broken", &kBroken, 140, 8, 0},
      {"loop 8 beats swung", &kBack, 93.7, 8, 0.3},  {"loop 16 beats", &kFour, 128, 16, 0},
      {"loop 16 beats syncopated", &kSync, 174, 16, 0}, {"loop 16 beats sparse", &kSparse, 93.7, 16, 0},
      {"loop 32 beats", &kBroken, 120, 32, 0},       {"loop 64 beats", &kTwoStep, 174, 64, 0},
  };
  for (const Loop& l : loops) {
    Make m = at(l.bpm);
    m.exactBeats = l.beats;
    m.swing = l.swing;
    runCase(tag(l.name, l.bpm), *l.p, m, Exact);
  }

  for (int rate : {8000, 22050, 48000, 96000, 192000}) {
    Make m = at(128);
    m.rate = rate;
    runCase(tag("four on the floor at rate", rate), kFour, m, Straight);
  }
}

void hostileCases() {
  auto nothing = [](const TempoAnalysis& a) { return a.confidence == 0.0f && a.bpm == 0.0 && a.beatFrames.empty(); };
  std::vector<float> silence(44100 * 5, 0.0f);
  check(nothing(analyzeTempo(silence.data(), (int64_t)silence.size(), 44100)), "silence: nothing, confidence 0");
  check(nothing(analyzeTempo(nullptr, 1000, 44100)), "a null pointer: nothing");
  check(nothing(analyzeTempo(silence.data(), 0, 44100)), "no frames: nothing");
  check(nothing(analyzeTempo(silence.data(), -5, 44100)), "negative frames: nothing");
  std::vector<float> tiny(100, 0.5f);
  check(nothing(analyzeTempo(tiny.data(), (int64_t)tiny.size(), 44100)), "100 frames: nothing");
  const std::vector<float> ok = render(kFour, at(120));
  for (int rate : {0, -1, 7999, 192001, 1000000})
    check(nothing(analyzeTempo(ok.data(), (int64_t)ok.size(), rate)), "rate " + std::to_string(rate) + ": refused");

  std::vector<float> bad(44100 * 4, std::numeric_limits<float>::quiet_NaN());
  check(nothing(analyzeTempo(bad.data(), (int64_t)bad.size(), 44100)), "all NaN: nothing");
  std::vector<float> dirty = ok;
  for (size_t i = 0; i < dirty.size(); i += 997) dirty[i] = std::numeric_limits<float>::infinity();
  for (size_t i = 500; i < dirty.size(); i += 1009) dirty[i] = std::numeric_limits<float>::quiet_NaN();
  const TempoAnalysis d = analyzeTempo(dirty.data(), (int64_t)dirty.size(), 44100);
  check(std::fabs(d.bpm - 120.0) < 0.6 && std::isfinite(d.confidence), "stray NaN and inf are read as silence");

  std::vector<float> huge = ok;
  for (float& v : huge) v *= 1.0e30f;
  const TempoAnalysis h = analyzeTempo(huge.data(), (int64_t)huge.size(), 44100);
  check(std::isfinite(h.bpm) && std::isfinite(h.confidence), "absurdly loud input gives finite answers");

  Noise noise;
  std::vector<float> hiss(44100 * 15);
  for (float& v : hiss) v = 0.3f * noise.next();
  const TempoAnalysis n = analyzeTempo(hiss.data(), (int64_t)hiss.size(), 44100);
  std::printf("      white noise: bpm %.2f confidence %.2f\n", n.bpm, n.confidence);
  check(n.confidence < 0.35f, "white noise: low confidence");

  std::vector<float> tone(44100 * 15);
  for (size_t i = 0; i < tone.size(); i++) tone[i] = 0.5f * (float)std::sin(kTau * 220.0 * (double)i / 44100.0);
  const TempoAnalysis t = analyzeTempo(tone.data(), (int64_t)tone.size(), 44100);
  std::printf("      held tone: bpm %.2f confidence %.2f\n", t.bpm, t.confidence);
  check(t.confidence < 0.35f, "a held tone: low confidence");

  for (int64_t len : {1, 1000, 13000, 14000, 20000, 44100}) {
    std::vector<float> s((size_t)len);
    for (float& v : s) v = noise.next();
    const TempoAnalysis a = analyzeTempo(s.data(), len, 44100);
    bool inside = std::isfinite(a.bpm) && a.firstBeatFrame >= 0 && a.firstBeatFrame < len && a.firstDownbeatFrame >= 0 &&
                  a.firstDownbeatFrame < len;
    for (int64_t b : a.beatFrames) inside = inside && b >= 0 && b < len;
    check(inside, "a " + std::to_string((long long)len) + " frame burst of noise: every frame is inside the file");
  }
}

void longFile() {
  Make m = at(127.3);
  m.rate = 48000;
  m.seconds = 300.0;
  const std::vector<float> x = render(kFour, m);
  const auto t0 = std::chrono::steady_clock::now();
  const TempoAnalysis a = analyzeTempo(x.data(), (int64_t)x.size(), m.rate);
  const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  std::printf("      five minutes at 48 kHz: %.2f s, bpm %.4f for 127.3\n", s, a.bpm);
  check(std::fabs(a.bpm - 127.3) <= 0.1, "five minutes: tempo within 0.1 bpm");
  // The grid must not drift off the sound: compare the last found beat with the true one.
  const double beat = 60.0 / m.bpm * m.rate;
  const double last = a.beatFrames.empty() ? -1e9 : (double)a.beatFrames.back();
  const double drift = 1000.0 * (last - beat * std::floor(last / beat + 0.5)) / m.rate;
  std::printf("      last beat is %.2f ms from the truth\n", drift);
  check(std::fabs(drift) < 10.0, "five minutes: the last beat is still in place");
}

}  // namespace

int main() {
  tempoCases();
  hostileCases();
  longFile();
  check(octaveErrors * 10 <= (int)rows.size(), "octave errors in no more than one case in ten");

  std::printf("\n%-36s %9s %9s %6s  %s\n", "case", "true", "found", "conf", "");
  for (const Row& r : rows)
    std::printf("%-36s %9.3f %9.3f %6.2f  %s\n", r.name.c_str(), r.truth, r.found, r.confidence, r.note.c_str());
  std::printf("\n%d cases, %d octave errors, %d checks failed\n", (int)rows.size(), octaveErrors, failures);
  return failures ? 1 : 0;
}
