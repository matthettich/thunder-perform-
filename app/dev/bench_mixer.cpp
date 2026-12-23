// A developer tool: what the mixer costs on the audio thread. Eight tracks each loop a stereo clip through the app's
// pad output (app/perform) with no audio device, in blocks of 256 frames at 48 kHz, and only the work the device
// callback would do is timed: the launcher, the pad events and the engine's render. Printed as percent of one core
// of real time. The engine is whatever thunder-plus is checked out, so build twice to compare two pins.
#include <time.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "perform.h"

namespace {

constexpr int kTracks = 8, kBlock = 256, kRate = 48000;
constexpr int kClipFrames = 96000;   // one bar at 120 BPM

enum Case { Flat, EqFilter, AllStill, Sweep, kCases };
const char* kNames[kCases] = {"flat", "EQ + filter still", "EQ + filter + delay + reverb still", "EQ + filter swept"};

// A stereo 32-bit float WAV: a saw with some noise, a different pitch and noise for every track and side.
void writeClip(const std::filesystem::path& path, int track) {
  std::vector<float> data((size_t)kClipFrames * 2);
  uint32_t seed = 1u + (uint32_t)track;
  for (int i = 0; i < kClipFrames; i++)
    for (int c = 0; c < 2; c++) {
      seed = seed * 1664525u + 1013904223u;
      const double saw = std::fmod((double)i * (55.0 * (track + 1) + 0.5 * c) / kRate, 1.0) * 2.0 - 1.0;
      const double noise = (double)(seed >> 8) / 8388608.0 - 1.0;
      data[(size_t)(i * 2 + c)] = (float)(0.07 * saw + 0.03 * noise);
    }
  std::ofstream f(path, std::ios::binary);
  auto u32 = [&](uint32_t v) { f.write((const char*)&v, 4); };
  auto u16 = [&](uint16_t v) { f.write((const char*)&v, 2); };
  const uint32_t bytes = (uint32_t)(data.size() * 4);
  f << "RIFF"; u32(36 + bytes); f << "WAVEfmt "; u32(16); u16(3); u16(2); u32(kRate); u32(kRate * 8); u16(8); u16(32);
  f << "data"; u32(bytes); f.write((const char*)data.data(), bytes);
}

double threadSecs() {
  timespec t;
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
  return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}

// One run of one case: a new engine, 3 seconds of warm-up, then `seconds` of timed audio. Returns percent of a core.
double run(const tp::session::Set& set, const std::string& folder, Case which, double seconds) {
  tp::HostOptions o;
  o.nullAudio = true;
  o.platform = "bench";
  o.sampleRate = kRate;
  o.blockFrames = kBlock;
  tp::HostCore host(o);
  tp::session::MixerState mix;
  mix.load(set);
  tp::perform::EnginePads pads(host);
  pads.setMixer(&mix);
  std::string why;
  if (!pads.open(kRate, &why) || !pads.loadPads(set, folder, &why) || !pads.hasEq()) {
    std::fprintf(stderr, "the engine did not open: %s\n", why.c_str());
    std::exit(1);
  }
  if (which != Flat)
    for (int t = 0; t < kTracks; t++) {
      for (int b = 0; b < 3; b++) mix.setEq(t, b, 90);
      mix.setFilter(t, -450);
      if (which == AllStill) {
        mix.setSend(t, 0, 180);
        mix.setSend(t, 1, 180);
      }
    }

  tp::session::Launcher launcher(set);
  tp::session::TimePoint now;
  now.sampleRate = kRate;
  now.bpm = 120.0;
  now.playing = true;
  for (int t = 0; t < kTracks; t++) launcher.requestLaunch(t, 0, now);

  std::vector<float> l(kBlock), r(kBlock);
  const int64_t warm = 3 * kRate / kBlock, timed = (int64_t)(seconds * kRate / kBlock);
  double cpu = 0.0, energy = 0.0;
  for (int64_t n = 0; n < warm + timed; n++) {
    // The window's side, not timed: the knobs. Swept, every knob takes a small step each fourth block (21 ms), which
    // leaves room in the engine's ring of 16 for all eight tracks' commands before the next step.
    if (which == Sweep && n % 4 == 0) {
      const int k = (int)(n / 4);
      auto triangle = [](int x, int span) { x %= 2 * span; return x < span ? x : 2 * span - x; };
      for (int t = 0; t < kTracks; t++) {
        for (int b = 0; b < 3; b++) mix.setEq(t, b, 60 + triangle(k + 30 + 7 * t, 60));   // the EQ moves dry / wet
        mix.setFilter(t, -700 + 3 * triangle(k + 80 + 11 * t, 166));                     // the filter moves its cutoff
      }
    }
    pads.followEq(120.0);

    std::fill(l.begin(), l.end(), 0.0f);
    std::fill(r.begin(), r.end(), 0.0f);
    now.frame = n * kBlock;
    now.beat = (double)now.frame * now.bpm / (60.0 * kRate);
    const double before = threadSecs();
    const int events = launcher.advance(now, kBlock);
    for (int i = 0; i < events; i++) {
      const auto& e = launcher.events()[i];
      tp::perform::PadEvent p;
      p.kind = e.kind;
      p.track = e.track;
      p.clip = e.clip;
      p.frame = e.frame;
      p.offset = e.offset;
      p.rate = e.rate;
      pads.padEvent(p);
    }
    pads.renderPads(now.frame, kBlock, l.data(), r.data());
    const double after = threadSecs();
    if (n >= warm) {
      cpu += after - before;
      for (float v : l) energy += (double)v * v;
    }
  }
  if (pads.refused() != 0 || pads.starts() < (uint64_t)kTracks || !(energy > 0.0)) {
    std::fprintf(stderr, "the clips did not play (%llu starts, %llu refused)\n", (unsigned long long)pads.starts(),
                 (unsigned long long)pads.refused());
    std::exit(1);
  }
  return 100.0 * cpu / ((double)(timed * kBlock) / kRate);
}

}  // namespace

int main(int argc, char** argv) {
  const double seconds = argc > 1 ? std::atof(argv[1]) : 20.0;
  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "tp_bench_mixer";
  std::filesystem::create_directories(dir / "media");
  tp::session::Set set;
  set.reset(kTracks, 1);
  for (int t = 0; t < kTracks; t++) {
    const std::string file = "media/" + std::to_string(t) + ".wav";
    writeClip(dir / file, t);
    tp::session::Clip c;
    c.name = "t" + std::to_string(t);
    c.audio = file;
    c.frames = kClipFrames;
    c.rate = kRate;
    c.loop = true;
    set.addClip(t, 0, c);
  }
  // The five runs of each case are taken in turns, so a busy spell on the machine does not land on one case alone.
  std::vector<double> got[kCases];
  for (int i = 0; i < 5; i++)
    for (int c = 0; c < kCases; c++) got[c].push_back(run(set, dir.string(), (Case)c, seconds));
  std::printf("8 tracks, %d Hz, blocks of %d, %.0f s a run, median of 5 (min .. max), %% of one core\n", kRate, kBlock, seconds);
  for (int c = 0; c < kCases; c++) {
    std::sort(got[c].begin(), got[c].end());
    std::printf("%-36s %6.2f  (%.2f .. %.2f)\n", kNames[c], got[c][2], got[c][0], got[c][4]);
  }
  std::filesystem::remove_all(dir);
  return 0;
}
