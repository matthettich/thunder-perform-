// Phase 6, P6: the chop data of sliced and synced instruments. The numbers in the tables come from the page's own
// loopSecs and findHits (node tools/chop-reference.mjs); the signals are made here as that script makes them.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "audiofile.h"
#include "chop.h"
#include "fit.h"
#include "render.h"
#include "songfile.h"

namespace fs = std::filesystem;

namespace {
int failures = 0;
void check(bool ok, const std::string& what) {
  if (!ok) {
    std::printf("FAIL: %s\n", what.c_str());
    failures++;
  }
}

constexpr double kRate = 48000;

struct Signal {
  const char* name;
  size_t length;
  double magnitude;
};
struct Hits {
  const char* signal;
  double loop;
  int slices;
  std::vector<double> points;
};
struct Loop {
  const char* voice;   // "*N": the base64 of N silent samples
  size_t frames;
  double seconds;
};

const Signal kSignals[] = {
    {"bursts", 96000, 2799.404855050792},
    {"uneven", 48000, 1237.5820124246277},
    {"sine", 48000, 13747.917636638385},
    {"silence", 48000, 0},
    {"tiny", 300, 112.81223516818136},
};

const Hits kHits[] = {
    {"bursts", 2, 4, {0, 0.496, 0.9973333333333333, 1.4986666666666666}},
    {"bursts", 2, 8, {0, 0.224, 0.496, 0.6346666666666667, 0.9973333333333333, 1.248, 1.4986666666666666,
     1.7493333333333334}},
    {"bursts", 1.4, 8, {0, 0.175, 0.224, 0.35, 0.496, 0.6346666666666667, 0.9973333333333333, 1.248}},
    {"bursts", 2, 16, {0, 0.125, 0.224, 0.25, 0.375, 0.496, 0.6346666666666667, 0.75, 0.875, 0.9973333333333333,
     1.125, 1.248, 1.375, 1.4986666666666666, 1.625, 1.7493333333333334}},
    {"bursts", 2, 64, {0, 0.03125, 0.0625, 0.09375, 0.125, 0.15625, 0.1875, 0.21875, 0.224, 0.25, 0.28125, 0.3125,
     0.34375, 0.375, 0.40625, 0.4375, 0.46875, 0.496, 0.53125, 0.5625, 0.59375, 0.625, 0.6346666666666667, 0.65625,
     0.6875, 0.71875, 0.75, 0.78125, 0.8125, 0.84375, 0.875, 0.90625, 0.9375, 0.96875, 0.9973333333333333, 1.03125,
     1.0625, 1.09375, 1.125, 1.15625, 1.1875, 1.21875, 1.248, 1.28125, 1.3125, 1.34375, 1.375, 1.40625, 1.4375,
     1.46875, 1.4986666666666666, 1.53125, 1.5625, 1.59375, 1.625, 1.65625, 1.6875, 1.71875, 1.7493333333333334,
     1.78125, 1.8125, 1.84375, 1.875, 1.90625}},
    {"uneven", 1, 4, {0, 0.25, 0.416, 0.8533333333333334}},
    {"uneven", 1, 8, {0, 0.058666666666666666, 0.125, 0.25, 0.375, 0.416, 0.5, 0.8533333333333334}},
    {"uneven", 0.7, 8, {0, 0.058666666666666666, 0.0875, 0.175, 0.26249999999999996, 0.35, 0.416, 0.4375}},
    {"uneven", 1, 16, {0, 0.058666666666666666, 0.125, 0.1875, 0.25, 0.3125, 0.375, 0.416, 0.4375, 0.5, 0.5625, 0.625,
     0.6875, 0.75, 0.8125, 0.8533333333333334}},
    {"uneven", 1, 64, {0, 0.015625, 0.03125, 0.046875, 0.058666666666666666, 0.0625, 0.078125, 0.09375, 0.109375,
     0.125, 0.140625, 0.15625, 0.171875, 0.1875, 0.203125, 0.21875, 0.234375, 0.25, 0.265625, 0.28125, 0.296875,
     0.3125, 0.328125, 0.34375, 0.359375, 0.375, 0.390625, 0.40625, 0.416, 0.421875, 0.4375, 0.453125, 0.46875,
     0.484375, 0.5, 0.515625, 0.53125, 0.546875, 0.5625, 0.578125, 0.59375, 0.609375, 0.625, 0.640625, 0.65625,
     0.671875, 0.6875, 0.703125, 0.71875, 0.734375, 0.75, 0.765625, 0.78125, 0.796875, 0.8125, 0.828125, 0.84375,
     0.8533333333333334, 0.859375, 0.875, 0.890625, 0.90625, 0.921875, 0.9375}},
    {"sine", 1, 4, {0, 0.37333333333333335, 0.624, 0.8746666666666667}},
    {"sine", 1, 8, {0, 0.12266666666666666, 0.25, 0.37333333333333335, 0.5, 0.624, 0.75, 0.8746666666666667}},
    {"sine", 0.7, 8, {0, 0.0875, 0.12266666666666666, 0.175, 0.26249999999999996, 0.35, 0.37333333333333335, 0.624}},
    {"silence", 1, 4, {0, 0.25, 0.5, 0.75}},
    {"silence", 1, 8, {0, 0.125, 0.25, 0.375, 0.5, 0.625, 0.75, 0.875}},
    {"silence", 0.7, 8, {0, 0.0875, 0.175, 0.26249999999999996, 0.35, 0.4375, 0.5249999999999999,
     0.6124999999999999}},
    {"tiny", 0.00625, 4, {0, 0.0015625, 0.003125, 0.004687500000000001}},
    {"tiny", 0.00625, 8, {0, 0.00078125, 0.0015625, 0.0023437500000000003, 0.003125, 0.00390625, 0.004687500000000001,
     0.0054687500000000005}},
    {"tiny", 0.0043749999999999995, 8, {0, 0.0005468749999999999, 0.0010937499999999999, 0.0016406249999999997,
     0.0021874999999999998, 0.002734375, 0.0032812499999999994, 0.0038281249999999995}},
};

const Loop kLoops[] = {
    {R"({"layers":[{"on":true,"type":"sine"}]})", 96000, 2},
    {R"({"layers":[{"on":true,"type":"sample","sample":{"sr":44100,"b64":"*22050"}}]})", 96000, 0.5},
    {R"({"tune":7,"layers":[{"on":false,"type":"sample"},{"on":true,"type":"sample","sample":{"sr":44100,"b64":"*30000"},"tune":-2,"fine":35,"a":0.25,"delay":12}]})", 96000, 0.3865714931744191},
    {R"({"layers":[{"on":true,"type":"sample","sample":{"sr":44100,"b64":"*10"},"a":0.5}]})", 96000, 0.01},
    {R"({"layers":[{"on":true,"type":"sample","sample":{"sr":44100,"b64":"*400000"}}]})", 96000, 2},
    {R"({"layers":[{"on":true,"type":"sample","sample":{"ref":"abc"}},{"on":true,"type":"sample","sample":{"sr":44100,"b64":"*1001"},"tune":12}]})", 96000, 0.011349206349206348},
};

// Decaying noise bursts from a fixed LCG, starting at the given samples.
std::vector<float> bursts(size_t length, const std::vector<size_t>& starts) {
  std::vector<float> d(length);
  uint32_t x = 1;
  double env = 0;
  size_t next = 0;
  for (size_t i = 0; i < length; i++) {
    if (next < starts.size() && i == starts[next]) env = next++ % 2 ? 0.5 : 0.9;
    x = x * 1664525u + 1013904223u;
    d[i] = static_cast<float>(((x >> 8) / 8388608.0 - 1) * env);
    env *= 0.999;
  }
  return d;
}

// A loop of a sine, made by its recurrence (no libm), swelling in steps.
std::vector<float> sine(size_t length) {
  std::vector<float> d(length);
  const double k = 1.9967;
  double a = 0, b = 0.0574;
  for (size_t i = 0; i < length; i++) {
    d[i] = static_cast<float>(a * (i % 12000 < 6000 ? 0.1 : 0.8));
    const double c = k * b - a;
    a = b;
    b = c;
  }
  return d;
}

void testHits() {
  const std::map<std::string, std::vector<float>> signals = {
      {"bursts", bursts(96000, {0, 11000, 24000, 30500, 48000, 60000, 72100, 84000})},
      {"uneven", bursts(48000, {3000, 4000, 20000, 41000})},
      {"sine", sine(48000)},
      {"silence", std::vector<float>(48000)},
      {"tiny", bursts(300, {0})}};
  for (const Signal& s : kSignals) {
    const std::vector<float>& d = signals.at(s.name);
    double sum = 0;
    for (float v : d) sum += std::fabs(v);
    check(d.size() == s.length && sum == s.magnitude, std::string(s.name) + " is the script's signal");
  }
  for (const Hits& h : kHits) {
    const std::vector<float>& d = signals.at(h.signal);
    const std::vector<double> got = tp::findHits(d.data(), d.size(), kRate, h.loop, h.slices);
    check(got == h.points, std::string(h.signal) + ", loop " + std::to_string(h.loop) + ", " +
                               std::to_string(h.slices) + " slices");
  }
}

void testLoops() {
  for (const Loop& l : kLoops) {
    std::string voice = l.voice;
    for (size_t at = voice.find('*'); at != std::string::npos; at = voice.find('*')) {
      size_t digits = 0;
      const size_t bytes = 2 * std::stoul(voice.substr(at + 1), &digits);
      std::string b64((bytes * 4 + 2) / 3, 'A');
      b64.resize((b64.size() + 3) / 4 * 4, '=');
      voice.replace(at, digits + 1, b64);
    }
    const double got = tp::loopSecs(voice, l.frames, kRate);
    check(std::fabs(got - l.seconds) < 1e-15, std::string("loop of ") + l.voice + ": " + std::to_string(got));
  }
}

// ---- A song with a sliced instrument, rendered ----------------------------------------------------------------------

// Four short tones, unevenly spaced, in one pad: at 0, 0.21, 0.65 and 0.82 s.
std::string tones() {
  std::string out = R"({"name":"Break","layers":[)";
  const int delays[] = {0, 210, 650, 820};
  for (int i = 0; i < 4; i++)
    out += std::string(i ? "," : "") + R"({"on":true,"type":"sine","level":1,"mode":"AHD","atk":0.5,"dec":60,"tune":)" +
           std::to_string(i * 5) + R"(,"delay":)" + std::to_string(delays[i]) + "}";
  return out + "]}";
}

// 16 steps of 1/8 s: the notes C, C#, D, D# every half second, one for each slice.
std::string project(const std::string& inst, const std::string& voice) {
  std::string phrase = "[";
  for (int i = 0; i < 16; i++)
    phrase += std::string(i ? "," : "") + "[" + std::to_string(i % 4 ? -1 : 60 + i / 4) + ",-1,-1,-1,-1," +
              (i % 4 ? "-1" : "0") + ",-1,-1,-1,-1,-1,-1]";
  return R"({"app":"thunder-project","v":1,"song":{"v":6,"bpm":120,"lpb":4,"song":[[0]],"chains":[[[0,0]]],)"
         R"("plen":[16],"phrases":[)" + phrase + R"(]],"insts":[)" + inst + R"(]},"kit":{"voices":[)" + voice + "]}}";
}

struct Rendered {
  std::vector<float> left;
  std::string warnings;
};

Rendered render(const std::string& text, const fs::path& path) {
  Rendered out;
  tp::SongFile file;
  std::string error;
  check(tp::readSong(text, &file, &error), "reads: " + error);
  const tp::RenderResult r = tp::renderSong(file, tp::RenderOptions(), path.string());
  check(r.ok, "renders: " + r.error);
  for (const std::string& w : r.warnings) out.warnings += "[" + w + "]";
  std::vector<float> right;
  tp::session::AudioFileInfo info;
  check(tp::session::readAudioSamples(path.string(), &out.left, &right, &info, &error), "reads back: " + error);
  return out;
}

// The peak of the 15 ms after each note.
std::vector<double> starts(const std::vector<float>& d) {
  std::vector<double> out;
  for (size_t note = 0; note < 4; note++) {
    double peak = 0;
    for (size_t i = note * 24000; i < note * 24000 + 720 && i < d.size(); i++) peak = std::fmax(peak, std::fabs(d[i]));
    out.push_back(peak);
  }
  return out;
}

void testRender(const fs::path& dir) {
  const std::string voice = tones();
  const Rendered sliced = render(project(R"({"pad":0,"slc":4,"smode":1})", voice), dir / "sliced.wav");
  const Rendered grid = render(project(R"({"pad":0,"slc":4})", voice), dir / "grid.wav");
  const Rendered whole = render(project(R"({"pad":0})", voice), dir / "whole.wav");
  // Warnings come from the render's own counts: notes left unchopped, and hits asked for and not supplied.
  check(sliced.warnings.empty(), "no chop is skipped: " + sliced.warnings);
  check(grid.warnings.empty(), "nor on the grid: " + grid.warnings);
  const std::vector<double> peaks = starts(sliced.left);
  for (size_t i = 0; i < peaks.size(); i++)
    check(peaks[i] > 0.05, "slice " + std::to_string(i) + " starts at its hit: " + std::to_string(peaks[i]));
  check(sliced.left != whole.left, "sliced differs from unsliced");
  check(sliced.left != grid.left, "hits differ from the grid");

  for (int sync = 1; sync <= 3; sync++) {
    const Rendered r = render(project(R"({"pad":0,"beats":2,"sync":)" + std::to_string(sync) + "}", voice),
                              dir / "sync.wav");
    check(r.warnings.empty() && r.left != whole.left,
          "sync " + std::to_string(sync) + " is followed: " + r.warnings);
  }
}

void testFit() {
  const auto issues = [](const std::string& inst, const std::string& voice) {
    tp::SongFile file;
    std::string error, out;
    check(tp::readSong(project(inst, voice), &file, &error), "reads: " + error);
    for (const tp::FitIssue& issue : tp::checkSong(file).issues) out += "[" + issue.code + "]";
    return out;
  };
  const std::string inst = R"({"pad":0,"slc":4,"sync":2})";
  check(issues(inst, tones()).empty(), "a chopped instrument is no issue: " + issues(inst, tones()));
  const std::string sample = R"({"layers":[{"on":true,"type":"sample","level":1,"sample":{"ref":"x"}}]})";
  check(issues(inst, sample) == "[sample-layer]", "on a sample the file lacks, the sample is: " + issues(inst, sample));
  const std::string sf = issues(inst, R"({"engine":"sf","sfFont":"mine"})");
  check(sf == "[font][chop]", "a SoundFont sound cannot be chopped: " + sf);
}

}  // namespace

int main() {
  const fs::path dir = fs::temp_directory_path() / "tp_test_song_chop";
  fs::create_directories(dir);
  testHits();
  testLoops();
  testRender(dir);
  testFit();
  fs::remove_all(dir);
  if (failures) std::printf("%d failures\n", failures);
  return failures ? 1 : 0;
}
