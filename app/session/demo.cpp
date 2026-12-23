#include "demo.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace tp {
namespace session {

namespace {

constexpr int kRate = 48000;
constexpr double kTurn = 6.283185307179586;

double hz(double note) { return 440.0 * std::pow(2.0, (note - 69.0) / 12.0); }

// A bar that goes round: what rings past its end is heard at its start, so the loop has no seam.
struct Bar {
  std::vector<double> at;
  double bpm = 120.0;
  std::vector<double> beats;   // where each beat is, in frames, for one that does not keep time; empty: it does
  uint32_t seed = 1;
  explicit Bar(double tempo = 120.0, int length = 4) : at((size_t)std::lround(length * 60.0 / tempo * kRate), 0.0), bpm(tempo) {}
  double place(double step) const {   // of a sixteenth, in frames
    if (beats.empty()) return step * 15.0 / bpm * kRate;
    const size_t beat = std::min(beats.size() - 2, (size_t)(step / 4.0));
    return beats[beat] + (step / 4.0 - (double)beat) * (beats[beat + 1] - beats[beat]);
  }
  double noise() {
    seed = seed * 1664525u + 1013904223u;
    return (double)seed / 2147483648.0 - 1.0;
  }
  template <typename F>
  void add(double step, double seconds, F voice) {
    const int size = (int)at.size(), from = (int)std::lround(place(step)), n = std::min(size, (int)(seconds * kRate));
    for (int i = 0; i < n; i++) {
      const double edge = std::min(1.0, std::min(i / 48.0, (n - i) / 480.0));   // no click at either end
      at[(size_t)((from + i) % size)] += edge * voice((double)i / kRate);
    }
  }
  void kick(double step) {
    add(step, 0.35, [](double t) { return 0.9 * std::sin(kTurn * (48.0 * t + 7.0 * (1.0 - std::exp(-t * 32.0)))) * std::exp(-t * 9.0); });
  }
  void hat(double step, double decay) {
    double last = 0.0;
    add(step, 0.2, [&, decay](double t) { const double n = noise(), high = n - last; last = n; return 0.13 * high * std::exp(-t * decay); });
  }
  void snare(double step) {
    double low = 0.0;
    add(step, 0.25, [&](double t) { low += 0.45 * (noise() - low); return (0.55 * low + 0.3 * std::sin(kTurn * 185.0 * t)) * std::exp(-t * 17.0); });
  }
  // Saws through a filter that closes: a bass, or with more of them a chord.
  void saw(double step, double seconds, double note, double level, double open, double close, double detune) {
    double p1 = 0.0, p2 = 0.37, a = 0.0, b = 0.0;
    const double f = hz(note) / kRate;
    add(step, seconds, [&, level, open, close, detune, f](double t) {
      p1 = std::fmod(p1 + f, 1.0);
      p2 = std::fmod(p2 + f * (1.0 + detune), 1.0);
      const double k = std::min(0.9, 0.012 + open * std::exp(-t * close));
      a += k * ((p1 + p2 - 1.0) - a);
      b += k * (a - b);
      return level * b;
    });
  }
  void chord(double step, double seconds, const std::vector<int>& notes, double level, double open, double close) {
    for (int n : notes) saw(step, seconds, n, level, open, close, 0.006);
  }
  // A voice of sorts: a buzz through two resonances, "ah" to "oh".
  void vowel(double step, double seconds, double note, double from, double to) {
    double phase = 0.0, y[2][2] = {};
    add(step, seconds, [&, seconds, note, from, to](double t) {
      phase = std::fmod(phase + hz(note + 0.25 * std::sin(kTurn * 5.5 * t)) / kRate, 1.0);
      const double x = phase - 0.5, m = from + (to - from) * t / seconds;
      double out = 0.0;
      for (int k = 0; k < 2; k++) {
        const double centre = k == 0 ? 450.0 + 350.0 * m : 900.0 + 500.0 * m, r = std::exp(-kTurn * 45.0 / kRate);
        const double v = x * (1.0 - r) * 2.0 + 2.0 * r * std::cos(kTurn * centre / kRate) * y[k][0] - r * r * y[k][1];
        y[k][1] = y[k][0];
        y[k][0] = v;
        out += v;
      }
      return out * std::min(1.0, 8.0 * (seconds - t));
    });
  }
};

// The loops, by track and scene. All in A minor, so any pad goes with any other.
Bar play(int track, int scene) {
  Bar b;
  b.seed = (uint32_t)(track * 31 + scene * 7 + 1);
  if (track == 0) {
    if (scene == 0) { b.kick(0); b.kick(8); for (int s = 2; s < 16; s += 4) b.hat(s, 40); }
    if (scene == 1) { for (int s = 0; s < 16; s += 4) b.kick(s), b.hat(s + 2, 22); for (int s = 0; s < 16; s++) b.hat(s, 70); b.snare(4); b.snare(12); }
    if (scene == 2) { for (double s : {0.0, 3.0, 10.0}) b.kick(s); for (double s : {4.0, 7.0, 12.0, 15.0}) b.snare(s); for (int s = 0; s < 16; s += 2) b.hat(s, 50); }
  } else if (track == 1) {
    if (scene == 0) { b.saw(0, 0.9, 33, 0.7, 0.03, 2, 0.002); b.saw(8, 0.9, 33, 0.7, 0.03, 2, 0.002); }
    if (scene == 1) { const int n[8] = {33, 33, 45, 33, 36, 33, 43, 40}; for (int i = 0; i < 8; i++) b.saw(i * 2, 0.22, n[i], 0.65, 0.18, 16, 0.003); }
    if (scene == 2) { b.saw(0, 0.5, 33, 0.7, 0.3, 6, 0.008); b.saw(6, 0.25, 31, 0.7, 0.3, 9, 0.008); b.saw(10, 0.6, 29, 0.7, 0.3, 6, 0.008); }
  } else if (track == 2) {
    if (scene == 0) b.chord(0, 1.95, {57, 60, 64, 67}, 0.2, 0.05, 0.6);
    if (scene == 1) for (double s : {2.0, 5.0, 10.0, 13.0}) b.chord(s, 0.18, {57, 60, 64, 67}, 0.26, 0.35, 14);
    if (scene == 2) { b.chord(0, 1.0, {53, 57, 60, 64}, 0.2, 0.12, 1.5); b.chord(8, 1.0, {55, 59, 62, 67}, 0.2, 0.12, 1.5); }
  } else {
    if (scene == 0) for (double s : {0.0, 3.0, 6.0, 11.0}) b.vowel(s, 0.16, 57, 1.0, 0.6);
    if (scene == 1) { b.vowel(0, 0.4, 64, 0.2, 1.0); b.vowel(4, 0.3, 62, 1.0, 0.4); b.vowel(8, 0.7, 60, 0.3, 1.0); }
    if (scene == 2) b.vowel(0, 1.8, 57, 1.0, 0.0);
  }
  return b;
}

// The fifth row, for trying things out: loops at other tempos, and a drummer who does not keep time.
struct Test {
  const char* name;
  double bpm;    // what the pad says; 0: that is to be found out
  bool stretch;
};
constexpr Test kTests[4] = {{"Break 90", 90.0, true}, {"Acid 140", 140.0, true}, {"Arp 174", 174.0, true}, {"Live Drums", 0.0, false}};

Bar playTest(int track) {
  Bar b(track == 3 ? 104.0 : kTests[track].bpm, track == 1 ? 4 : 8);
  b.seed = (uint32_t)(track + 77);
  if (track == 0) {
    for (double s : {0.0, 2.5, 10.0, 16.0, 19.0, 26.0}) b.kick(s);
    for (double s : {4.0, 12.0, 20.0, 28.0, 31.0}) b.snare(s);
    for (int s = 0; s < 32; s += 2) b.hat(s, s % 8 == 6 ? 20 : 55);
  } else if (track == 1) {
    const int n[16] = {33, 33, 45, 33, 36, 33, 33, 48, 33, 45, 33, 43, 33, 36, 40, 45};
    for (int s = 0; s < 16; s++) b.saw(s, 0.1, n[s], 0.65, 0.12 + 0.025 * s, 22, 0.001);
  } else if (track == 2) {
    const int n[8] = {57, 64, 69, 72, 76, 72, 69, 64};
    for (int s = 0; s < 32; s++) b.saw(s, 0.08, n[s % 8] + (s >= 16 && s % 8 > 3 ? -2 : 0), 0.5, 0.4, 25, 0.004);
  } else {
    // Eight beats between about 97 and 111 BPM, rushing and then dragging: WARP is to put them back on the grid.
    double sum = 0.0;
    std::vector<double> length;
    for (int k = 0; k < 8; k++) length.push_back(1.0 - 0.07 * std::sin(kTurn * k / 8.0)), sum += length.back();
    b.beats.push_back(0.0);
    for (double l : length) b.beats.push_back(b.beats.back() + l / sum * (double)b.at.size());
    for (int s = 0; s < 32; s += 8) b.kick(s), b.snare(s + 4);
    b.kick(14);
    for (int s = 0; s < 32; s += 2) b.hat(s, s % 4 ? 60 : 35);
  }
  return b;
}

std::string wav(const Bar& bar) {
  double peak = 1e-9;
  for (double v : bar.at) peak = std::max(peak, std::abs(v));
  const double gain = 0.5 / peak;   // four of them at once stay under full scale
  std::string out;
  const auto put = [&out](uint32_t v, int bytes) { for (int i = 0; i < bytes; i++) out.push_back((char)(v >> (8 * i) & 0xff)); };
  const uint32_t data = (uint32_t)bar.at.size() * 2;
  out += "RIFF"; put(36 + data, 4); out += "WAVEfmt "; put(16, 4);
  put(1, 2); put(1, 2); put(kRate, 4); put(kRate * 2, 4); put(2, 2); put(16, 2);
  out += "data"; put(data, 4);
  for (double v : bar.at) put((uint32_t)(int32_t)std::lround(v * gain * 32767.0), 2);
  return out;
}

}  // namespace

bool isSilentStarter(const Set& set) {
  const Set fresh = starterSet();
  if (set.clips.size() != fresh.clips.size()) return false;
  for (size_t i = 0; i < set.clips.size(); i++)
    if (!set.clips[i].audio.empty() || set.clips[i].name != fresh.clips[i].name) return false;
  return true;
}

bool addDemoSounds(Set* set, const std::string& folder, std::string* error) {
  if (!isSilentStarter(*set)) return true;
  std::error_code ec;
  std::filesystem::create_directories(folder, ec);   // a failure shows at the first file
  Set made = *set;
  const int row = made.sceneCount();   // the test loops go under what is there
  if (made.trackCount() >= 4 && row < kMaxScenes) {
    made.resizeGrid(made.trackCount(), row + 1);
    made.scenes[(size_t)row].name = "TEST";
    for (int t = 0; t < 4; t++) {
      Clip clip;
      clip.name = kTests[t].name;
      if (const Clip* above = made.clip(made.clipAt(t, 0))) clip.color = above->color;
      made.addClip(t, row, clip);
    }
  }
  for (int t = 0; t < 4 && t < made.trackCount(); t++)
    for (int s = 0; s < made.sceneCount(); s++) {
      Clip* clip = made.clip(made.clipAt(t, s));
      if (!clip || (s >= 3 && s != row)) continue;
      const Bar bar = s == row ? playTest(t) : play(t, s);
      std::string file = clip->name + ".wav";
      std::replace(file.begin(), file.end(), ' ', '-');
      const std::string path = folder + "/" + file;
      if (!std::filesystem::exists(path, ec) && !writeFileWhole(path, wav(bar), error)) return false;
      clip->audio = path;
      clip->frames = (int64_t)bar.at.size();
      clip->rate = kRate;
      clip->bpm = s == row ? kTests[t].bpm : 120.0;
      clip->sync = clip->bpm > 0.0;
      clip->keepPitch = s == row && kTests[t].stretch;
    }
  *set = std::move(made);
  return true;
}

}  // namespace session
}  // namespace tp
