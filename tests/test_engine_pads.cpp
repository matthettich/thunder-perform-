// The app's pad output on the engine (app/perform/live_pads, decision 19): a launch becomes the engine's scheduled pad
// start on the frame the launcher chose, a stop becomes the engine's stop_track, and the engine's audio comes back
// through the host's own audio callback. Two runs:
//
//   * offline — the class is driven block by block in this thread, so every frame is exact: a launch is silent up to
//     the frame it names and sounds on that frame, the legato offset starts inside the pad, a stop silences the track
//     48 ms later (the engine's kill), a clip with no pad audio is accepted and silent, and a clip that is not a pad is
//     refused and counted.
//   * on the null device — the performance with the app's own pads (no recorder passed): a pad is published into the
//     engine, a press on the grid is a sound measured at the host's output, and STOP is silence.
//
// The pad is the test's own: 24000 frames of a sine at 48 kHz whose first sample is not zero, so a start one frame off,
// or an offset taken at the wrong place, shows in the numbers.
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "audiofile.h"
#include "host.h"
#include "perform.h"
#include "session.h"
#include "thunder/live.h"

namespace {

int failures = 0;

void check(bool ok, const std::string& what) {
  std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
  if (!ok) failures++;
}

bool silent(const std::vector<float>& v, size_t from, size_t to) {
  for (size_t i = from; i < to && i < v.size(); i++) {
    if (std::fabs(v[i]) > 1e-12f) return false;   // the effect slots add the engine's dither, about 1e-17
  }
  return true;
}

// 440 Hz at 48 kHz, 24000 frames, phase 0.3 (so sample 0 and every 109th frame after it are not zero by accident).
std::vector<float> makeSignal() {
  std::vector<float> v(24000);
  for (size_t i = 0; i < v.size(); i++) v[i] = 0.5f * (float)std::sin(2.0 * 3.14159265358979323846 * 440.0 * (double)i / 48000.0 + 0.3);
  return v;
}

thunder_live_stats stats(thunder_live* L) {
  thunder_live_stats s;
  std::memset(&s, 0, sizeof s);
  s.size = (uint32_t)sizeof s;
  thunder_live_stats_get(L, &s);
  return s;
}

tp::HostOptions hostOptions() {
  tp::HostOptions o;
  o.nullAudio = true;
  o.platform = "test";
  o.enginePin = "test";
  o.sampleRate = 48000;
  o.blockFrames = 256;
  return o;
}

// How much of the output after a press's frame is measured: a press sounds on the frame it names, so 4800 frames
// (100 ms at 48 kHz, 19 blocks) is a wide margin that still stops short of a 24000-frame clip's loop restart.
constexpr int64_t kAudibleAfterPress = 4800;

// The peak at the host's output, measured over frames rather than a wall clock: it reads until the output has rendered
// `untilFrame` (a host frame), so a machine that keeps the audio thread waiting only makes the test slower, never
// silent. It reads the peak before it tests the frame because the callback publishes the peak before it counts the
// frames, so the read that sees the last frame already holds that frame's peak. The 10 s backstop turns a timeline
// that stopped advancing into a failure instead of a hang.
float peakByFrame(tp::HostCore& host, int64_t untilFrame) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  float peak = 0.0f;
  for (;;) {
    const float p = host.takePeak();
    if (p > peak) peak = p;
    if (host.frames() >= untilFrame || std::chrono::steady_clock::now() >= deadline) return peak;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
}

// The class on its own, with no device: every frame is the test's.
void offline() {
  const std::vector<float> sig = makeSignal();
  tp::HostCore host(hostOptions());   // the audio is never started: nothing renders but this thread
  tp::perform::EnginePads pads(host);
  std::string why;
  check(pads.open(48000, &why), "the pad engine starts at the device's rate" + (why.empty() ? std::string() : ": " + why));
  check(pads.ready() && pads.sampleRate() == 48000, "at 48000 Hz, and it is the host's pad renderer");
  thunder_live* L = pads.engine();
  check(L != nullptr, "the app can load a clip's audio into it");
  if (!L) return;
  check(thunder_live_pad_set(L, 0, sig.data(), nullptr, (int64_t)sig.size(), 48000) == 0, "pad 0 holds a signal");
  check(thunder_live_pads_publish(L) == 0, "and the engine takes the snapshot");

  std::vector<float> l(32768, 0.0f), r(32768, 0.0f);
  int64_t frame = 0;
  auto run = [&](int64_t until) {
    while (frame < until) {
      const int n = (int)std::min<int64_t>(until - frame, 128);
      pads.renderPads(frame, n, l.data() + frame, r.data() + frame);
      frame += n;
    }
  };

  // 1. A launch at 4800: the clip's index is the pad, the event's frame is the engine's `at`.
  tp::perform::PadEvent e;
  e.kind = tp::session::Launcher::EventKind::Launch;
  e.track = 0;
  e.clip = 0;
  e.frame = 4800;
  e.offset = 0;
  pads.padEvent(e);
  check(pads.starts() == 1 && pads.refused() == 0, "a launch is one pad start the engine took");
  run(8192);
  check(silent(l, 0, 4800) && silent(r, 0, 4800), "silent up to the frame the launch named");
  check(l[4800] != 0.0f && r[4800] != 0.0f, "and the pad sounds on that frame itself (" + std::to_string((double)l[4800]) + ")");
  check(l[4800] == r[4800], "a mono pad is centred");
  const double gain = (double)l[4800] / (double)sig[0];
  check(gain != 0.0 && std::fabs((double)l[4801] / (double)sig[1] - gain) < std::fabs(gain) * 1e-3 &&
            std::fabs((double)l[6000] / (double)sig[1200] - gain) < std::fabs(gain) * 1e-3,
        "and plays the pad's own samples in step (gain " + std::to_string(gain) + ")");

  // 2. A stop on 8192: the engine's stop_track, silent 48 ms later (the kill's 12 tc).
  e.kind = tp::session::Launcher::EventKind::Stop;
  e.frame = 8192;
  pads.padEvent(e);
  check(pads.stops() == 1 && pads.refused() == 0, "a stop is one stop_track the engine took");
  run(12000);
  check(l[8191] != 0.0f, "the pad was sounding when the stop was sent");
  check(silent(l, 8192 + 2304, 12000) && silent(r, 8192 + 2304, 12000), "and the track is silent 48 ms after it");

  // 3. A legato launch at 16000 with offset 4000: where in the pad the clip starts.
  e.kind = tp::session::Launcher::EventKind::Launch;
  e.frame = 16000;
  e.offset = 4000;
  pads.padEvent(e);
  check(pads.starts() == 2 && pads.refused() == 0, "a launch with a legato offset is a pad start too");
  run(20000);
  check(silent(l, 12000, 16000), "nothing sounds before the new launch");
  check(std::fabs((double)l[16200] / (double)sig[4200] - gain) < std::fabs(gain) * 1e-3,
        "and it starts 4000 frames into the pad (" + std::to_string((double)l[16200]) + " vs " + std::to_string((double)sig[4200]) + ")");

  // 4. AllPadsStopped (the performance's STOP): the flag stops the engine, the release is the same 48 ms.
  pads.allPadsStopped();
  run(24000);
  check(l[20000] != 0.0f, "the pad was sounding when the stop was asked for");
  // Measured here: stop_track's kill ends 48 ms (2304 frames) after its frame, and the engine's stop command ends the
  // same release 50 ms (2400 frames) after it. Both are silence, and the test says which.
  check(silent(l, 20000 + 2400, 24000) && silent(r, 20000 + 2400, 24000), "allPadsStopped is silence 50 ms later");
  check(pads.ready(), "and the engine stays open");

  // 5. A clip the engine has no audio for: accepted, silent, counted by the engine (a silent pad is not an error).
  const thunder_live_stats before = stats(L);
  e.kind = tp::session::Launcher::EventKind::Launch;
  e.clip = 9;
  e.frame = 26000;
  e.offset = 0;
  pads.padEvent(e);
  run(28000);
  const thunder_live_stats after = stats(L);
  check(pads.starts() == 3 && pads.refused() == 0, "a clip with no pad audio is a pad start the engine takes");
  check(silent(l, 24000, 28000), "and it is silent");
  check(after.notes_no_pad > before.notes_no_pad, "the engine counts it as a note on a pad with no audio");

  // 5b. A clip at another speed: at 1.5 times, the frame n of the output is the frame 1.5 n of the clip.
  e.clip = 0;
  e.frame = 28160;   // on the engine's own 128-frame step, as the app's blocks always are
  run(28160);
  e.rate = 1.5;
  pads.padEvent(e);
  run(30208);
  check(std::fabs((double)l[29160] / (double)sig[1500] - gain) < std::fabs(gain) * 2e-2, "a clip played at 1.5 times its speed is 1500 frames in after 1000 (" + std::to_string((double)l[29160]) + " for " + std::to_string((double)sig[1500] * gain) + ", from " + std::to_string((double)l[28160]) + ")");
  e.kind = tp::session::Launcher::EventKind::Stop;
  e.frame = 30208;
  pads.padEvent(e);
  run(32640);
  e.kind = tp::session::Launcher::EventKind::Launch;
  e.rate = 1.0;

  // 6. A clip that is not a pad (above 255): the engine refuses, and the refusal is counted, not lost.
  e.clip = 300;
  pads.padEvent(e);
  check(pads.refused() == 1 && pads.starts() == 4, "a clip that is not a pad is refused and counted");

  // 7. With the engine closed every event is refused, and nothing crashes.
  pads.close();
  check(!pads.ready(), "close frees the engine");
  pads.padEvent(e);
  check(pads.refused() == 2, "and an event with no engine is refused and counted");
  const int64_t closed = frame;
  run(32768);
  check(silent(l, (size_t)closed, 32768), "with nothing rendered");
}

// A WAV the test writes: `bits` of PCM (8, 16, 24 or 32) or float (32 or 64), mono or stereo with `right`, at
// 48000 Hz. The app's reader is what reads it back, so a file written here is exactly the shape an import produces.
void put16(std::vector<unsigned char>& v, unsigned x) {
  v.push_back((unsigned char)(x & 0xff));
  v.push_back((unsigned char)((x >> 8) & 0xff));
}
void put32(std::vector<unsigned char>& v, uint32_t x) {
  for (int i = 0; i < 4; i++) v.push_back((unsigned char)((x >> (8 * i)) & 0xff));
}
void writeWav(const std::string& path, const std::vector<float>& left, const std::vector<float>* right, bool floatSamples,
              int bits) {
  const int channels = right ? 2 : 1;
  const int bytes = bits / 8;
  const uint32_t dataBytes = (uint32_t)(left.size() * (size_t)channels * (size_t)bytes);
  std::vector<unsigned char> v;
  auto tag = [&v](const char* t) { v.insert(v.end(), t, t + 4); };
  tag("RIFF");
  put32(v, 36 + dataBytes);
  tag("WAVE");
  tag("fmt ");
  put32(v, 16);
  put16(v, floatSamples ? 3 : 1);
  put16(v, (unsigned)channels);
  put32(v, 48000);
  put32(v, 48000u * (uint32_t)channels * (uint32_t)bytes);
  put16(v, (unsigned)(channels * bytes));
  put16(v, (unsigned)bits);
  tag("data");
  put32(v, dataBytes);
  for (size_t i = 0; i < left.size(); i++) {
    const float frame[2] = {left[i], right ? (*right)[i] : 0.0f};
    for (int c = 0; c < channels; c++) {
      const double s = std::max(-1.0, std::min(1.0, (double)frame[c]));
      if (floatSamples && bits == 64) {
        const unsigned char* p = (const unsigned char*)&s;
        v.insert(v.end(), p, p + 8);
      } else if (floatSamples) {
        const float f = (float)s;
        const unsigned char* p = (const unsigned char*)&f;
        v.insert(v.end(), p, p + 4);
      } else if (bits == 8) {
        v.push_back((unsigned char)(int)std::lround(s * 127.0) + 128);   // 8-bit WAV is unsigned, 128 is silence
      } else if (bits == 16) {
        put16(v, (unsigned)(int32_t)std::lround(s * 32767.0) & 0xffffu);
      } else if (bits == 24) {
        const uint32_t x = (uint32_t)(int32_t)std::lround(s * 8388607.0);
        for (int k = 0; k < 3; k++) v.push_back((unsigned char)(x >> (8 * k)));
      } else {
        put32(v, (uint32_t)(int32_t)std::lround(s * 2147483647.0));
      }
    }
  }
  std::ofstream f(path, std::ios::binary);
  f.write((const char*)v.data(), (std::streamsize)v.size());
}

// The clip's file, all the way to the sound: the samples come back from the reader, the performance gives them to the
// engine when the engine opens, and a press on the grid of that set is a measured peak at the host's output.
void fromFiles() {
  const std::vector<float> sig = makeSignal();
  const std::filesystem::path dir = std::filesystem::path(std::filesystem::temp_directory_path()) / "tp_engine_pads";
  std::filesystem::create_directories(dir / "media");
  const std::string mono = (dir / "media" / "tone.wav").string();
  const std::string stereo = (dir / "media" / "stereo.wav").string();
  writeWav(mono, sig, nullptr, false, 16);
  writeWav(stereo, sig, &sig, true, 32);

  // 1. The reader: the file's own frames, rate and samples, scaled the way a WAV is.
  std::vector<float> l, r;
  tp::session::AudioFileInfo info;
  std::string why;
  check(tp::session::readAudioSamples(mono, &l, &r, &info, &why), "a 16-bit mono WAV reads" + (why.empty() ? std::string() : ": " + why));
  check(info.frames == (int64_t)sig.size() && info.rate == 48000 && info.channels == 1 && info.bits == 16, "it says its frames, rate and shape");
  check(r.empty(), "a mono file has no right channel");
  check(l.size() == sig.size() && std::fabs(l[1000] - sig[1000]) < 1e-4 && std::fabs(l[20000] - sig[20000]) < 1e-4,
        "and its samples come back in step");
  l.clear(); r.clear();
  check(tp::session::readAudioSamples(stereo, &l, &r, &info, &why), "a 32-bit float stereo WAV reads" + (why.empty() ? std::string() : ": " + why));
  check(info.channels == 2 && info.floatSamples && r.size() == sig.size(), "with both channels");
  check(std::fabs(l[500] - sig[500]) < 1e-6 && std::fabs(r[500] - sig[500]) < 1e-6, "and float samples exactly");
  l.clear(); r.clear();
  const bool noFile = !tp::session::readAudioSamples((dir / "media" / "nothing.wav").string(), &l, &r, &info, &why);
  check(noFile && !why.empty(), "a file that is not there is refused with a reason: " + why);

  // 1b. Every sample size the reader takes, one file each: 8, 24 and 32-bit PCM and 64-bit float, with the shape it
  // says and the sample that comes back (a tolerance per size: 8 bits is coarse by nature).
  struct Format {
    const char* name;
    int bits;
    bool floatSamples;
    double tolerance;
  };
  const Format formats[] = {
      {"8-bit PCM", 8, false, 0.01}, {"24-bit PCM", 24, false, 1e-6}, {"32-bit PCM", 32, false, 1e-6}, {"64-bit float", 64, true, 1e-9}};
  for (const Format& f : formats) {
    const std::string p = (dir / "media" / ("fmt-" + std::to_string(f.bits) + ".wav")).string();
    writeWav(p, sig, nullptr, f.floatSamples, f.bits);
    std::vector<float> a, b;
    tp::session::AudioFileInfo fi;
    const bool read = tp::session::readAudioSamples(p, &a, &b, &fi, &why);
    check(read, std::string(f.name) + " reads" + (why.empty() ? std::string() : ": " + why));
    check(fi.bits == f.bits && fi.floatSamples == f.floatSamples && fi.frames == (int64_t)sig.size() && b.empty(),
          std::string(f.name) + ": the shape it says (" + std::to_string(fi.bits) + " bits, " + std::to_string(fi.channels) + " channel)");
    check(a.size() == sig.size() && std::fabs(a[1000] - sig[1000]) <= f.tolerance && std::fabs(a[20000] - sig[20000]) <= f.tolerance,
          std::string(f.name) + ": its samples come back (" + std::to_string((double)a[1000]) + " vs " +
              std::to_string((double)sig[1000]) + ")");
  }

  // 2. A set whose clip is that file: the performance loads it into the engine, and a press is a sound.
  tp::HostOptions o = hostOptions();
  tp::HostCore host(o);
  tp::session::Set set;
  set.reset(2, 2);
  set.name = "from a file";
  set.bpm = 400.0;
  set.quantize = tp::session::Quantize::Sixteenth;
  tp::session::Clip clip;
  clip.name = "tone";
  clip.audio = "media/tone.wav";   // relative to the set's folder, as an import stores it
  clip.frames = (int64_t)sig.size();
  clip.rate = 48000;
  set.addClip(0, 0, clip);
  tp::session::Clip gone = clip;
  gone.name = "missing";
  gone.audio = "media/missing.wav";
  set.addClip(1, 0, gone);

  tp::perform::Perform perform(host, set);
  perform.setFolder(dir.string());
  // The app's own path: nothing is playing yet, so the press starts the audio and opens the engine.
  const int64_t at = perform.press(0, 0);
  check(at >= 0, "a press on the clip's pad starts the audio and is accepted");
  tp::perform::EnginePads* pads = perform.enginePads();
  check(pads != nullptr && pads->loadedPads() == 1, "the clip's file is one pad in the engine (" +
                                                       std::to_string(pads ? pads->loadedPads() : -1) + ")");
  check(perform.padError().find("missing.wav") != std::string::npos, "and the clip with no file is said: " + perform.padError());
  // The frames after the press's frame, not a wall-clock window a busy machine can steal.
  const float peak = peakByFrame(host, at + kAudibleAfterPress);
  check(peak > 0.0f, "and the clip's audio is at the host's output (peak " + std::to_string((double)peak) + ")");
  const thunder_live_stats st = stats(pads->engine());
  check(st.notes_played > 0 && st.notes_no_pad == 0, "played as a note on a pad with audio (" + std::to_string(st.notes_played) +
                                                       " played, " + std::to_string(st.notes_no_pad) + " with no pad)");
  // The first play opens the engine while the device runs, so the clock is anchored a few blocks after the host's
  // frame 0: that is caught up once. What must not happen is a second one, or a launch names a frame already passed.
  const uint64_t mismatches = perform.frameMismatches();
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  check(mismatches <= 1, "the clock is caught up once, not every block (" + std::to_string(mismatches) + ")");
  check(perform.frameMismatches() == mismatches, "and the host's frames and the transport's stay one timeline");

  perform.stop();
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  host.takePeak();
  float after = 0.0f;
  for (int i = 0; i < 50; i++) {
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    const float p = host.takePeak();
    if (p > after) after = p;
  }
  check(after < 1e-12f, "and STOP is silence (" + std::to_string((double)after) + ")");

  // 3. A pause (the app's own path, app/ui/ui.cpp): the host stops, the engine goes with it (it cannot change rate),
  // and the next play makes it again at the device's rate with the set's clips in it — so the clip is heard again.
  host.stop();
  perform.hostStopped();
  check(!pads->ready(), "a paused host frees the engine (it is made again at the next play's rate)");
  check(pads->loadedPads() == 0, "with no pads left in it (" + std::to_string(pads->loadedPads()) + ")");
  const uint64_t startsBefore = pads->starts();
  const int64_t again = perform.press(0, 0);
  check(again >= 0, "a press after the pause starts the audio again");
  check(pads->ready() && pads->sampleRate() == host.sampleRate(),
        "and the engine is back at the device's rate (" + std::to_string(pads->sampleRate()) + ")");
  check(pads->loadedPads() == 1, "with the clip loaded again (" + std::to_string(pads->loadedPads()) + " pad)");
  // The same frames as above: the press names the frame, and the clip's 24000-frame loop restart stays outside the
  // window, so the pad-start count below is exactly one.
  const float resumed = peakByFrame(host, again + kAudibleAfterPress);
  check(pads->starts() == startsBefore + 1, "the press after the pause is a pad start the engine took (" +
                                                std::to_string((long long)(pads->starts() - startsBefore)) + " of them)");
  check(resumed > 0.0f, "and it is heard again (peak " + std::to_string((double)resumed) + ")");
  host.stop();
  perform.hostStopped();
}

// The performance with the app's own pads, through the host's null device: a press is a sound.
void onTheHost() {
  const std::vector<float> sig = makeSignal();
  tp::HostCore host(hostOptions());
  tp::session::Set set;
  set.reset(2, 2);
  set.name = "pads";
  set.bpm = 400.0;
  set.quantize = tp::session::Quantize::Sixteenth;
  tp::session::Clip clip;
  clip.name = "a signal";
  clip.frames = (int64_t)sig.size();   // 0.5 s at 48 kHz
  clip.rate = 48000;
  set.addClip(0, 0, clip);

  tp::perform::Perform perform(host, set);   // no recorder: the app's own path
  tp::perform::EnginePads* pads = perform.enginePads();
  check(pads != nullptr, "the performance's pads are the engine, with no recorder passed");
  if (!pads) return;
  std::string why;
  check(pads->open(48000, &why), "the pad engine opens before the audio" + (why.empty() ? std::string() : ": " + why));
  // The clip's audio goes into the engine while the audio is stopped (the engine's command ring has one producer).
  check(thunder_live_pad_set(pads->engine(), 0, sig.data(), nullptr, (int64_t)sig.size(), 48000) == 0, "clip 0 is pad 0");
  check(thunder_live_pads_publish(pads->engine()) == 0, "and the engine takes the pad");

  check(perform.play(&why), "the audio starts" + (why.empty() ? std::string() : ": " + why));
  check(pads->sampleRate() == host.sampleRate(), "the engine runs at the device's rate");
  for (int i = 0; i < 200 && host.frames() == 0; i++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
  check(host.frames() > 0, "the callback runs");

  const int64_t at = perform.press(0, 0);
  check(at >= 0, "a press on the grid is accepted");
  // The same rule as above: the measurement follows the output's frames rather than the clock (a loaded machine renders
  // late, it does not render less).
  const float peak = peakByFrame(host, at + kAudibleAfterPress);
  check(pads->starts() == 1, "the press reached the engine as one pad start");
  check(pads->refused() == 0, "with nothing refused");
  check(peak > 0.0f, "and the pad is audible at the host's output (peak " + std::to_string((double)peak) + ")");
  // The first play anchors the clock while the device may already have rendered a block, and advanceBlock catches that
  // up once (perform.h). Which block that lands on is the device's timing, not the app's, so one is allowed here for
  // the same reason as in the pause check: a loaded machine only delays the anchor.
  const uint64_t mismatches = perform.frameMismatches();
  check(mismatches <= 1, "the clock is caught up once, not every block (" + std::to_string(mismatches) + ")");
  check(perform.trackPlaying(0), "the grid shows the track playing");

  perform.stop();
  std::this_thread::sleep_for(std::chrono::milliseconds(200));   // the 48 ms release, then the silent window
  host.takePeak();
  float after = 0.0f;
  for (int i = 0; i < 50; i++) {
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    const float p = host.takePeak();
    if (p > after) after = p;
  }
  check(after < 1e-12f, "STOP is silence at the output (" + std::to_string((double)after) + ")");
  host.stop();
  perform.hostStopped();
}

}  // namespace

// A clip past the engine's 256 pads: the performance says so, and a press on it says so instead of launching a clip
// that can never be heard.
void pastThePads() {
  tp::HostOptions o = hostOptions();
  tp::HostCore host(o);
  tp::session::Set set;
  set.reset(1, 1);
  set.name = "one too many";
  set.bpm = 400.0;
  set.quantize = tp::session::Quantize::Sixteenth;
  set.clips.resize((size_t)tp::perform::kEnginePads + 1);   // 257 clips: the last one is past the engine's pad pool
  set.clips.back().name = "one too many";
  set.clips.back().frames = 24000;
  set.clips.back().rate = 48000;
  tp::session::Cell cell;
  cell.kind = tp::session::CellKind::Clip;
  cell.clip = tp::perform::kEnginePads;
  set.setCell(0, 0, cell);

  tp::perform::Perform perform(host, set);
  std::string why;
  check(perform.play(&why), "the audio starts" + (why.empty() ? std::string() : ": " + why));
  check(perform.padError().find("256 pads") != std::string::npos && perform.padError().find("clip 256") != std::string::npos,
        "the clip past the pads is said: " + perform.padError());
  why.clear();
  const int64_t refused = perform.press(0, 0, &why);
  check(refused < 0 && why.find("256 pads") != std::string::npos,
        "and a press on it is refused (" + std::to_string(refused) + "): " + why);
  check(!perform.trackQueued(0), "nothing is queued for a clip that cannot be heard");
  host.stop();
  perform.hostStopped();
}

// The mixer band heard (decision 33): the faders, mute, solo, the crossfader and a clip's own gain, measured in the
// engine's output with no device. Each level is the ratio of two RMS readings of the same steady sine, so a wrong law,
// a wrong side or a value that never reached the engine shows as a number.
void mixerIsHeard() {
  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "tp_engine_mixer";
  std::filesystem::create_directories(dir / "media");
  std::vector<float> sig(96000);
  for (size_t i = 0; i < sig.size(); i++) sig[i] = 0.25f * (float)std::sin(2.0 * 3.14159265358979323846 * 441.0 * (double)i / 48000.0);
  writeWav((dir / "media" / "mono.wav").string(), sig, nullptr, true, 32);
  writeWav((dir / "media" / "stereo.wav").string(), sig, &sig, true, 32);

  tp::session::Set set;
  set.reset(2, 1);
  auto addClip = [&](int track, const char* file, double gainDb) {
    tp::session::Clip c;
    c.name = file;
    c.audio = std::string("media/") + file;
    c.frames = (int64_t)sig.size();
    c.rate = 48000;
    c.gainDb = gainDb;
    set.addClip(track, 0, c);
  };
  addClip(0, "mono.wav", 0.0);
  addClip(1, "stereo.wav", 0.0);

  struct Level { double l = 0.0, r = 0.0; };
  // One fresh engine per reading: `clips` say which tracks play, `set up` moves the faders before the launch, and
  // `during` moves them 9600 frames in (the reading starts another 9600 frames later, past the engine's 12 ms fade).
  auto level = [&](const tp::session::Set& from, bool first, bool second, const std::function<void(tp::session::MixerState&)>& before,
                   const std::function<void(tp::session::MixerState&)>& during) {
    tp::HostCore host(hostOptions());
    tp::session::MixerState mix;
    mix.load(from);
    if (before) before(mix);
    tp::perform::EnginePads pads(host);
    pads.setMixer(&mix);
    std::string why;
    const bool ok = pads.open(48000, &why) && pads.loadPads(from, dir.string(), &why);
    if (!ok) check(false, "the mixer test's engine opens with its clips: " + why);
    for (int t = 0; t < 2; t++) {
      if (!(t == 0 ? first : second)) continue;
      tp::perform::PadEvent e;
      e.kind = tp::session::Launcher::EventKind::Launch;
      e.track = t;
      e.clip = t;
      e.frame = 1024;
      pads.padEvent(e);
    }
    std::vector<float> l(38400, 0.0f), r(38400, 0.0f);
    for (int64_t f = 0; f < 38400; f += 128) {
      if (f == 9600 && during) during(mix);
      pads.renderPads(f, 128, l.data() + f, r.data() + f);
    }
    Level out;
    for (size_t i = 19200; i < 38400; i++) {
      out.l += (double)l[i] * l[i];
      out.r += (double)r[i] * r[i];
    }
    out.l = std::sqrt(out.l / 19200.0);
    out.r = std::sqrt(out.r / 19200.0);
    return out;
  };
  using Mix = tp::session::MixerState;
  auto close = [](double x, double want) { return std::fabs(x - want) <= 0.01 * std::max(want, 0.05); };
  auto say = [](const Level& v) { return " (" + std::to_string(v.l) + ", " + std::to_string(v.r) + ")"; };
  const double file = 0.25 / std::sqrt(2.0);   // the sine's own RMS

  const Level mono = level(set, true, false, nullptr, nullptr);
  const Level stereo = level(set, false, true, nullptr, nullptr);
  check(close(mono.l, file) && close(mono.r, file), "a mono clip plays at its file's level with the faders at 0 dB" + say(mono));
  check(close(stereo.l, file) && close(stereo.r, file), "and so does a stereo clip" + say(stereo));

  tp::session::Set quiet = set;
  quiet.clips[0].gainDb = -6.0;
  const Level gained = level(quiet, true, false, nullptr, nullptr);
  check(close(gained.l, file * std::pow(10.0, -6.0 / 20.0)), "a clip's own gain of -6 dB is heard" + say(gained));

  // A part of the file: 0.4 s of it is 19200 frames, played once from frame 1024. The second half of the reading window
  // (19200 .. 38400) then holds only its last 1024 frames.
  tp::session::Set part = set;
  part.clips[0].setRegion(24000, 43200);
  const Level cut = level(part, true, false, nullptr, nullptr);
  check(cut.l > 0.0 && std::fabs(cut.l - file * std::sqrt(1024.0 / 19200.0)) < file * 0.02, "only the clip's part of its file is played" + say(cut));

  const Level half = level(set, true, false, nullptr, [](Mix& m) { m.setVolume(0, 112); });
  check(close(half.l, file * 0.25), "a fader moved to 112 while the clip plays is -12 dB" + say(half));
  const Level up = level(set, true, false, nullptr, [](Mix& m) { m.setVolume(0, 255); });
  check(close(up.l, file * std::pow(10.0, 6.0 / 20.0)), "and at the top it is +6 dB" + say(up));
  const Level before = level(set, true, false, [](Mix& m) { m.setVolume(0, 112); }, nullptr);
  check(close(before.l, half.l), "a fader set before the first launch counts too" + say(before));

  const Level leftOnly = level(set, true, false, nullptr, [](Mix& m) { m.setPan(0, 0); });
  check(leftOnly.r < 1e-3 && leftOnly.l > file * 0.9, "pan at 0 is the left side only" + say(leftOnly));
  const Level rightOnly = level(set, true, false, nullptr, [](Mix& m) { m.setPan(0, 255); });
  check(rightOnly.l < 1e-3 && rightOnly.r > file * 0.9, "and at 255 the right side only" + say(rightOnly));

  const Level muted = level(set, true, false, nullptr, [](Mix& m) { m.setMute(0, true); });
  check(muted.l < 1e-4 && muted.r < 1e-4, "mute silences the track" + say(muted));
  const Level unmuted = level(set, true, false, [](Mix& m) { m.setMute(0, true); }, [](Mix& m) { m.setMute(0, false); });
  check(close(unmuted.l, file), "and unmute brings the playing clip back" + say(unmuted));
  const Level soloOther = level(set, true, false, nullptr, [](Mix& m) { m.setSolo(1, true); });
  check(soloOther.l < 1e-4, "a solo on the other track silences this one" + say(soloOther));
  const Level soloed = level(set, true, false, nullptr, [](Mix& m) { m.setSolo(0, true); });
  check(close(soloed.l, file), "and a solo on this one leaves it as it was" + say(soloed));

  auto sides = [](Mix& m) {
    m.setCrossfaderAssign(0, tp::session::CrossfaderAssign::A);
    m.setCrossfaderAssign(1, tp::session::CrossfaderAssign::B);
  };
  const Level atA = level(set, true, false, sides, [](Mix& m) { m.setCrossfader(0.0); });
  const Level aMid = level(set, true, false, sides, [](Mix& m) { m.setCrossfader(0.5); });
  const Level aAtB = level(set, true, false, sides, [](Mix& m) { m.setCrossfader(1.0); });
  const Level bAtB = level(set, false, true, sides, [](Mix& m) { m.setCrossfader(1.0); });
  check(close(atA.l, file) && aAtB.l < 1e-4, "the crossfader takes a side-A track from full to silence" + say(aAtB));
  check(close(aMid.l, file * std::sqrt(0.5)), "with an equal-power middle (-3 dB)" + say(aMid));
  check(close(bAtB.l, file), "and a side-B track is full at the B end" + say(bAtB));

  tp::session::Set down = set;
  down.masterVolume = 112;
  const Level master = level(down, true, false, nullptr, nullptr);
  check(close(master.l, file * 0.25), "the set's master volume is heard" + say(master));
}

// A clip that keeps its pitch, through the real path: file, worker, engine. A 441 Hz tone recorded at 90 BPM in a set at
// 120 stays at 441 Hz; by speed it would be 588.
void stretchIsHeard() {
  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "tp_engine_stretch";
  std::filesystem::create_directories(dir / "media");
  std::vector<float> sig(128000);   // 4 beats at 90
  for (size_t i = 0; i < sig.size(); i++) sig[i] = 0.25f * (float)std::sin(2.0 * 3.14159265358979323846 * 441.0 * (double)i / 48000.0);
  writeWav((dir / "media" / "tone.wav").string(), sig, &sig, true, 32);
  tp::session::Set set;
  set.reset(1, 1);
  tp::session::Clip c;
  c.name = "tone";
  c.audio = "media/tone.wav";
  c.frames = (int64_t)sig.size();
  c.bpm = 90.0;
  c.sync = c.keepPitch = true;
  set.addClip(0, 0, c);

  tp::HostCore host(hostOptions());
  tp::perform::EnginePads pads(host);
  std::string why;
  check(pads.open(48000, &why) && pads.loadPads(set, dir.string(), &why), "the stretch test's engine opens " + why);
  int made = 0;
  auto wait = [&] {
    for (int i = 0; i < 1000 && made == 0; i++) {
      pads.takeStretched([&](int) { made++; });
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  };
  pads.stretchFor(set, dir.string(), 120.0);
  wait();
  check(made == 1 && std::fabs(pads.padScale(0) - 0.75) < 1e-6, "samples for 120 BPM are made and three quarters as long");
  made = 0;
  pads.stretchFor(set, dir.string(), 120.0);
  check(!pads.takeStretched(nullptr), "and not made again for the same tempo");

  auto play = [&](int64_t at, int64_t offset, double rate) {
    tp::perform::PadEvent e;
    e.kind = tp::session::Launcher::EventKind::Launch;
    e.track = 0;
    e.clip = 0;
    e.frame = at;
    e.offset = offset;
    e.rate = rate;
    pads.padEvent(e);
    std::vector<float> l(128 * 400, 0.0f), r(128 * 400, 0.0f);
    for (int64_t f = 0; f < (int64_t)l.size(); f += 128) pads.renderPads(at + f, 128, l.data() + f, r.data() + f);
    return l;
  };
  auto tone = [](const std::vector<float>& x, double hz) {
    double re = 0.0, im = 0.0;
    for (size_t i = 4800; i < 24000; i++) {
      re += x[i] * std::cos(2.0 * 3.14159265358979323846 * hz * (double)i / 48000.0);
      im += x[i] * std::sin(2.0 * 3.14159265358979323846 * hz * (double)i / 48000.0);
    }
    return std::sqrt(re * re + im * im) * 2.0 / 19200.0;
  };
  {   // the engine takes new pads after the commands of the same step (waitPadsAdopted): one step goes by first
    std::vector<float> l(256), r(256);
    pads.renderPads(0, 256, l.data(), r.data());
  }
  const std::vector<float> kept = play(256, 0, 120.0 / 90.0);
  check(tone(kept, 441.0) > 0.2 && tone(kept, 588.0) < 0.02, "at 120 BPM the tone is still 441 Hz (" + std::to_string(tone(kept, 441.0)) + ")");
  // from three quarters in there is one beat left: 24000 frames at 120 BPM, then silence
  const std::vector<float> tail = play(256 + 51200, 96000, 120.0 / 90.0);
  double before = 0.0, after = 0.0;
  for (size_t i = 20000; i < 23500; i++) before = std::max(before, (double)std::fabs(tail[i]));
  for (size_t i = 24600; i < 50000; i++) after = std::max(after, (double)std::fabs(tail[i]));
  check(before > 0.2 && after < 1e-4, "a start inside it ends where the clip does (" + std::to_string(before) + ", " + std::to_string(after) + ")");
  set.clips[0].keepPitch = false;
  check(pads.loadPads(set, dir.string(), &why) && pads.padScale(0) == 1.0, "back to SPEED, it has the file's own samples again");
}

// The EQ and the filter, heard (decision 39). Three tones, one in each band, measured in the engine's output.
void eqIsHeard() {
  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "tp_engine_eq";
  std::filesystem::create_directories(dir / "media");
  const double hz[3] = {60.0, 800.0, 9000.0};
  std::vector<float> sig(192000);
  for (size_t i = 0; i < sig.size(); i++)
    for (double f : hz) sig[i] += 0.1f * (float)std::sin(2.0 * 3.14159265358979323846 * f * (double)i / 48000.0);
  writeWav((dir / "media" / "three.wav").string(), sig, &sig, true, 32);
  tp::session::Set set;
  set.reset(1, 1);
  tp::session::Clip c;
  c.name = "three";
  c.audio = "media/three.wav";
  c.frames = (int64_t)sig.size();
  set.addClip(0, 0, c);
  using Mix = tp::session::MixerState;
  std::vector<float> flat;
  // the level of each tone in dB with the knobs at `move`
  auto levels = [&](const std::function<void(Mix&)>& move, std::vector<float>* keep) {
    tp::HostCore host(hostOptions());
    Mix mix;
    mix.load(set);
    tp::perform::EnginePads pads(host);
    pads.setMixer(&mix);
    std::string why;
    if (!pads.open(48000, &why) || !pads.loadPads(set, dir.string(), &why) || !pads.hasEq()) check(false, "the EQ test's engine opens with its effects " + why);
    tp::perform::PadEvent e;
    e.kind = tp::session::Launcher::EventKind::Launch;
    e.track = 0;
    e.clip = 0;
    e.frame = 256;
    std::vector<float> l(96000, 0.0f), r(96000, 0.0f);
    for (int64_t f = 0; f < 96000; f += 128) {
      if (f == 128) pads.padEvent(e);
      if (f == 9600) move(mix);
      if (f % 768 == 0) pads.followEq();   // about a frame of the window
      pads.renderPads(f, 128, l.data() + f, r.data() + f);
    }
    if (keep) *keep = l;
    std::array<double, 3> out{};
    for (int k = 0; k < 3; k++) {
      double re = 0.0, im = 0.0;
      for (int i = 48000; i < 96000; i++) {
        re += l[(size_t)i] * std::cos(2.0 * 3.14159265358979323846 * hz[k] * i / 48000.0);
        im += l[(size_t)i] * std::sin(2.0 * 3.14159265358979323846 * hz[k] * i / 48000.0);
      }
      out[(size_t)k] = 20.0 * std::log10(std::sqrt(re * re + im * im) / 24000.0 / 0.1 + 1e-9);
    }
    return out;
  };
  auto say = [](const std::array<double, 3>& v) { return " (" + std::to_string(v[0]) + ", " + std::to_string(v[1]) + ", " + std::to_string(v[2]) + " dB)"; };
  const auto none = levels([](Mix&) {}, &flat);
  bool same = true;
  for (size_t i = 0; i < 90000; i++) same = same && std::fabs(flat[i + 256] - sig[i]) < 1e-4f;
  check(same, "flat, the EQ passes the clip untouched" + say(none));
  const auto low = levels([](Mix& m) { m.setEq(0, 0, 0); }, nullptr);
  check(low[0] < -40.0 && low[1] > -1.0 && low[2] > -0.5, "LOW at the bottom takes the bass out and leaves the rest" + say(low));
  const auto mid = levels([](Mix& m) { m.setEq(0, 1, 0); }, nullptr);
  check(mid[1] < -40.0 && mid[0] > -1.0 && mid[2] > -1.0, "MID takes the middle out" + say(mid));
  const auto high = levels([](Mix& m) { m.setEq(0, 2, 0); }, nullptr);
  check(high[2] < -40.0 && high[1] > -1.0 && high[0] > -0.5, "HIGH takes the top out" + say(high));
  const auto half = levels([](Mix& m) { m.setEq(0, 0, 180); }, nullptr);
  check(std::fabs(half[0] - 20.0 * std::log10(180.0 / 255.0 * 180.0 / 255.0)) < 1.0 && half[1] > -1.0, "part of the way down is part of the cut" + say(half));
  const auto lp = levels([](Mix& m) { m.setFilter(0, -500); }, nullptr);
  check(lp[2] < -40.0 && lp[0] > -1.0, "the filter to the left is a low-pass" + say(lp));
  const auto hp = levels([](Mix& m) { m.setFilter(0, 700); }, nullptr);
  check(hp[0] < -40.0 && hp[2] > -1.5, "and to the right a high-pass" + say(hp));
}

// Beat repeat, the launcher and the engine together: a clip of noise, so every place in it is its own.
void repeatIsHeard() {
  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "tp_engine_repeat";
  std::filesystem::create_directories(dir / "media");
  std::vector<float> sig(192000);
  uint32_t seed = 1;
  for (float& v : sig) v = 0.3f * ((float)((seed = seed * 1664525u + 1013904223u) >> 8) / 8388608.0f - 1.0f);
  writeWav((dir / "media" / "noise.wav").string(), sig, &sig, true, 32);
  tp::session::Set set;
  set.reset(1, 1);
  set.bpm = 120.0;
  tp::session::Clip c;
  c.name = "noise";
  c.audio = "media/noise.wav";
  c.loop = true;
  c.frames = (int64_t)sig.size();   // 8 beats
  set.addClip(0, 0, c);
  tp::HostCore host(hostOptions());
  tp::perform::EnginePads pads(host);
  std::string why;
  check(pads.open(48000, &why) && pads.loadPads(set, dir.string(), &why), "the repeat test's engine opens " + why);
  tp::session::Launcher launcher(set);
  tp::session::TimePoint t;
  t.sampleRate = 48000;
  t.bpm = 120.0;
  t.playing = true;
  launcher.requestLaunch(0, 0, t);
  std::vector<float> l(144000), r(144000);
  for (int64_t f = 0; f + 128 <= 144000; f += 128) {
    if (f == 128 * 200) launcher.setRepeat(0, 0.25);   // beat 1.07: the 1/16 from beat 1
    if (f == 128 * 600) launcher.setRepeat(0, 0.0);    // beat 3.2
    t.frame = f;
    t.beat = (double)f / 24000.0;
    // The first quantum only opens the pad: the launch at 0 is moved to the next one, and the clip with it.
    const int n = launcher.advance(t, 128);
    for (int i = 0; i < n; i++) {
      tp::perform::PadEvent e;
      e.kind = launcher.events()[i].kind;
      e.track = 0;
      e.clip = 0;
      e.frame = launcher.events()[i].frame;
      e.offset = launcher.events()[i].offset;
      if (f == 0) { e.frame = 128; e.offset = 128; }
      pads.padEvent(e);
    }
    pads.renderPads(f, 128, l.data() + f, r.data() + f);
  }
  // how far `out` from `at` is from the clip at `from`, after the engine's crossfade at a cut (it falls by half every 3 ms)
  auto off = [&](int64_t at, int64_t from, int64_t count) {
    float most = 0.0f;
    for (int64_t i = 2048; i < count; i++) most = std::max(most, std::fabs(l[(size_t)(at + i)] - sig[(size_t)(from + i)]));
    return most;
  };
  check(off(1000, 1000, 28900) < 1e-4f, "the clip plays as it is up to the first line of the repeat (" + std::to_string(off(1000, 1000, 28900)) + ")");
  float worst = 0.0f;
  for (int k = 0; k < 7; k++) worst = std::max(worst, off(30000 + k * 6000, 24000, 5900));
  check(worst < 1e-4f, "then the same 1/16 seven times (" + std::to_string(worst) + ")");
  check(off(76800, 76800, 60000) < 1e-4f, "and let go, it is where it would have been (" + std::to_string(off(76800, 76800, 60000)) + ")");
}

// The cue: in the headphones pair only, in time with the room, and each output mode puts it where it says.
void cueIsHeard() {
  const float l[2] = {0.5f, 0.1f}, r[2] = {0.3f, 0.2f}, cl[2] = {0.8f, 0.0f}, cr[2] = {0.4f, 0.0f};
  const auto near = [](float a, float b) { return std::fabs(a - b) < 1e-6f; };
  float out[12];
  tp::routeOutputs(tp::CueOut::None, l, r, cl, cr, 2, 2, out);
  check(near(out[0], 0.5f) && near(out[1], 0.3f) && near(out[3], 0.2f), "with no cue output the pair is the mix");
  tp::routeOutputs(tp::CueOut::Split, l, r, cl, cr, 2, 2, out);
  check(near(out[0], 0.6f) && near(out[1], 0.4f) && near(out[2], 0.0f) && near(out[3], 0.15f), "SPLIT is the cue on the left and the mix on the right");
  tp::routeOutputs(tp::CueOut::Outs34, l, r, cl, cr, 2, 6, out);
  check(near(out[0], 0.5f) && near(out[1], 0.3f) && near(out[2], 0.8f) && near(out[3], 0.4f) && out[4] == 0.0f && out[5] == 0.0f && near(out[6], 0.1f), "3 / 4 leaves the mix on 1 / 2 and the rest silent");
  tp::routeOutputs(tp::CueOut::Outs34, l, r, cl, cr, 2, 2, out);
  check(near(out[0], 0.5f) && near(out[1], 0.3f), "3 / 4 without a second pair is the plain mix");

  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "tp_cue";
  std::filesystem::create_directories(dir);
  std::vector<float> sig(96000);
  uint32_t seed = 5;
  for (float& v : sig) v = 0.3f * ((float)((seed = seed * 1664525u + 1013904223u) >> 8) / 8388608.0f - 1.0f);
  const std::string path = (dir / "noise.wav").string();
  writeWav(path, sig, nullptr, true, 32);   // mono: its level must be the file's here too
  tp::session::Clip c;
  c.frames = (int64_t)sig.size();   // 4 beats at 120
  c.bpm = 120.0;
  c.sync = true;
  c.loop = true;
  tp::session::TimePoint t;
  t.sampleRate = 48000;
  t.bpm = 120.0;
  t.playing = true;
  // `blocks` of 256 from the clock's place, after the file is in
  const auto run = [&](tp::perform::Cue& cue, int blocks, int64_t origin) {
    std::vector<float> a((size_t)blocks * 256), b(a.size());
    for (int i = 0; i < blocks; i++) {
      cue.block(t, origin);
      cue.renderCue(256, a.data() + i * 256, b.data() + i * 256);
      t.frame += 256;
      t.beat += 256.0 / (48000.0 * 60.0 / t.bpm);
    }
    return a;
  };
  const auto load = [&](tp::perform::Cue& cue) {
    std::string why;
    for (int i = 0; i < 400; i++) {
      cue.collect(&why);
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
      if (i > 60 && !why.empty()) break;
    }
    return why;
  };
  const auto worst = [&](const std::vector<float>& got, int64_t place, float gain) {
    float most = 0.0f;
    for (size_t i = 256; i < got.size(); i++) most = std::max(most, std::fabs(got[i] - gain * sig[(size_t)((place + (int64_t)i) % 96000)]));
    return most;
  };
  {
    tp::perform::Cue cue;
    cue.setLevel(255);
    t.frame = 256 * 1000;
    t.beat = (double)t.frame / 24000.0;
    check(worst(run(cue, 4, -1), 0, 0.0f) == 0.0f, "nothing cued is silence");
    cue.start(3, 0, c, path, 120.0);
    load(cue);
    const int64_t at = t.frame;
    const float off = worst(run(cue, 600, -1), at, 1.0f);
    check(off < 1e-3f, "a loop is where it would be had it gone round since beat 0, at its file's level (" + std::to_string(off) + ")");
    // its track plays it from another place: the cue goes there
    const int64_t origin = t.frame - 5000;
    run(cue, 1, origin);
    const int64_t from = t.frame - origin;
    const float moved = worst(run(cue, 300, origin), from, 1.0f);
    check(moved < 1e-3f, "and where its track is, when that plays it (" + std::to_string(moved) + ")");
    cue.stop();
    const std::vector<float> after = run(cue, 8, -1);
    float jump = 0.0f;
    for (size_t i = 256; i < after.size(); i++) jump = std::max(jump, std::fabs(after[i]));
    check(jump == 0.0f && cue.clip() < 0, "stopped, it is silent within a block");
  }
  {
    tp::perform::Cue cue;   // a one-shot, with the transport stopped
    t.playing = false;
    c.loop = false;
    c.sync = false;
    c.start = 0;
    c.end = 24000;
    cue.setLevel(255);
    cue.start(1, 0, c, path, 120.0);
    load(cue);
    const std::vector<float> got = run(cue, 120, -1);
    float off = 0.0f, tail = 0.0f;
    for (size_t i = 256; i < 23900; i++) off = std::max(off, std::fabs(got[i] - sig[i]));
    for (size_t i = 24000; i < got.size(); i++) tail = std::max(tail, std::fabs(got[i]));
    check(off < 1e-3f && tail == 0.0f, "a one-shot is heard with the grid stopped, once (" + std::to_string(off) + ")");
    std::string why;
    cue.collect(&why);
    check(cue.clip() < 0 && why.empty(), "and is over when it ends");
    cue.start(1, 0, c, (dir / "gone.wav").string(), 120.0);
    check(!load(cue).empty() && cue.clip() < 0, "a file that is not there says so");
    t.playing = true;
  }
}

// Delay and reverb on a track: added to the sound, in time, and ringing on when the clip has stopped.
void sendsAreHeard() {
  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "tp_engine_sends";
  std::filesystem::create_directories(dir / "media");
  std::vector<float> sig(4800, 0.0f);   // one short hit of 1 kHz
  for (size_t i = 0; i < 480; i++) sig[i] = 0.5f * (float)std::sin(2.0 * 3.14159265358979323846 * 1000.0 * (double)i / 48000.0) * (float)(480 - i) / 480.0f;
  writeWav((dir / "media" / "hit.wav").string(), sig, &sig, true, 32);
  tp::session::Set set;
  set.reset(1, 1);
  tp::session::Clip c;
  c.name = "hit";
  c.audio = "media/hit.wav";
  c.frames = (int64_t)sig.size();
  set.addClip(0, 0, c);
  using Mix = tp::session::MixerState;
  const auto render = [&](const std::function<void(Mix&)>& move, double bpm) {
    tp::HostCore host(hostOptions());
    Mix mix;
    mix.load(set);
    move(mix);
    tp::perform::EnginePads pads(host);
    pads.setMixer(&mix);
    std::string why;
    if (!pads.open(48000, &why) || !pads.loadPads(set, dir.string(), &why) || !pads.hasEq()) check(false, "the send test's engine opens " + why);
    std::vector<float> l(120064, 0.0f), r(l.size(), 0.0f);
    for (int64_t f = 0; f < (int64_t)l.size(); f += 128) {
      if (f == 12672) {   // on a quantum, after the knobs have settled
        tp::perform::PadEvent e;
        e.kind = tp::session::Launcher::EventKind::Launch;
        e.track = 0;
        e.clip = 0;
        e.frame = 12800;
        pads.padEvent(e);
      }
      if (f % 768 == 0) pads.followEq(bpm);
      pads.renderPads(f, 128, l.data() + f, r.data() + f);
    }
    for (size_t i = 0; i < l.size(); i++) l[i] = std::fabs(l[i]) + std::fabs(r[i]);
    return l;
  };
  const auto peak = [](const std::vector<float>& v, int64_t from, int64_t to) {
    float most = 0.0f;
    for (int64_t i = 12800 + from; i < 12800 + to; i++) most = std::max(most, v[(size_t)i]);
    return (double)most;
  };
  const std::vector<float> dry = render([](Mix&) {}, 120.0);
  check(peak(dry, 0, 480) > 0.9 && peak(dry, 5000, 100000) < 1e-6, "with both sends down the track is as it was");
  const std::vector<float> echo = render([](Mix& m) { m.setSend(0, 0, 255); m.setEcho(0, 2); }, 120.0);   // 1/8 at 120: 12000 frames
  check(std::fabs(peak(echo, 0, 480) - peak(dry, 0, 480)) < 0.01, "the delay leaves the sound itself alone");
  check(peak(echo, 12000, 12600) > 0.2 && peak(echo, 6000, 11900) < 0.01 && peak(echo, 24000, 24600) > 0.03 && peak(echo, 24000, 24600) < peak(echo, 12000, 12600),
        "and comes back on every 1/8, softer each time (" + std::to_string(peak(echo, 12000, 12600)) + ", " + std::to_string(peak(echo, 24000, 24600)) + ")");
  const std::vector<float> slow = render([](Mix& m) { m.setSend(0, 0, 255); m.setEcho(0, 2); }, 100.0);   // 14400
  check(peak(slow, 14400, 15000) > 0.2 && peak(slow, 11000, 14300) < 0.01, "at another tempo it is the same 1/8");
  const std::vector<float> room = render([](Mix& m) { m.setSend(0, 1, 255); }, 120.0);
  check(peak(room, 0, 480) > 0.7 * peak(dry, 0, 480) && peak(room, 0, 480) <= peak(dry, 0, 480) && peak(room, 6000, 12000) > 0.005 && peak(room, 90000, 100000) < peak(room, 6000, 12000) * 0.2,
        "the reverb is added after it and dies away (" + std::to_string(peak(room, 6000, 12000)) + ", " + std::to_string(peak(room, 90000, 100000)) + ")");
}

// A level a track (ENGINE-PROPOSALS.md part 3, decision 73): the engine's own records, read as the window reads them.
void trackLevelsAreHeard() {
  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "tp_engine_levels";
  std::filesystem::create_directories(dir / "media");
  std::vector<float> sig(96000);
  for (size_t i = 0; i < sig.size(); i++) sig[i] = 0.25f * (float)std::sin(2.0 * 3.14159265358979323846 * 441.0 * (double)i / 48000.0);
  writeWav((dir / "media" / "stereo.wav").string(), sig, &sig, true, 32);
  tp::session::Set set;
  set.reset(32, 1);
  tp::session::Clip c;
  c.name = "a sine";
  c.audio = "media/stereo.wav";
  c.frames = (int64_t)sig.size();
  c.rate = 48000;
  set.addClip(0, 0, c);

  struct Run {
    tp::HostCore host{hostOptions()};
    tp::session::MixerState mix;
    tp::perform::EnginePads pads{host};
    std::vector<float> l, r;
    int64_t frame = 0;
    float peak[32] = {};
    Run(const tp::session::Set& set, const std::string& folder, bool watch = true, int rate = 48000) {
      mix.load(set);
      pads.setMixer(&mix);
      pads.setTrackLevels(watch);
      std::string why;
      check(pads.open(rate, &why) && pads.loadPads(set, folder, &why), "levels: the engine opens " + why);
    }
    void launch(int track) {
      tp::perform::PadEvent e;
      e.track = track;
      e.clip = 0;
      e.frame = frame + 256;
      pads.padEvent(e);
    }
    // `frames` of audio, polled 60 times a second; `peak` is the most each track posted meanwhile.
    void run(int64_t frames) {
      std::fill(std::begin(peak), std::end(peak), 0.0f);
      for (const int64_t end = frame + frames; frame < end; frame += 128) {
        l.resize((size_t)frame + 128, 0.0f);
        r.resize((size_t)frame + 128, 0.0f);
        pads.renderPads(frame, 128, l.data() + frame, r.data() + frame);
        if (frame % 800 >= 128) continue;
        pads.collect();
        for (int t = 0; t < 32; t++) peak[t] = std::max(peak[t], pads.takeTrackPeak(t));
      }
    }
    float out(int64_t from) const {
      float most = 0.0f;
      for (size_t i = (size_t)from; i < l.size(); i++) most = std::max(most, std::fabs(l[i]));
      return most;
    }
    float others(int track) const {
      float most = 0.0f;
      for (int t = 0; t < 32; t++)
        if (t != track) most = std::max(most, peak[t]);
      return most;
    }
  };
  const std::string folder = dir.string();

  float unity = 0.0f;
  {
    Run a(set, folder);
    check(a.pads.trackLevels(), "levels: the subscription fits in the command ring after open()");
    a.launch(3);
    a.run(9600);
    unity = a.peak[3];
    check(std::fabs(unity - a.out(0)) < 0.01f * unity && unity > 0.1f,
          "levels: with the fader at 0 dB, track 4's level is what is heard (" + std::to_string(unity) + " for " + std::to_string(a.out(0)) + ")");
    check(a.others(3) < 1e-6f, "levels: and no other track has one");
  }
  for (int how = 0; how < 3; how++) {
    static const char* const kHow[3] = {"with its fader at 0", "muted", "crossfaded out"};
    Run a(set, folder);
    if (how == 0) a.mix.setVolume(3, 0);
    if (how == 1) a.mix.setMute(3, true);
    if (how == 2) {
      a.mix.setCrossfaderAssign(3, tp::session::CrossfaderAssign::A);
      a.mix.setCrossfader(1.0f);
    }
    a.launch(3);
    a.run(9600);
    check(a.out(0) < 1e-6f && std::fabs(a.peak[3] - unity) < 0.01f * unity,
          std::string("levels: ") + kHow[how] + " the track is silent and its level is there (" + std::to_string(a.peak[3]) + ")");
  }
  {
    Run a(set, folder);
    for (int band = 0; band < 3; band++) a.mix.setEq(3, band, 0);
    a.pads.followEq();
    a.launch(3);
    for (int i = 0; i < 40; i++) {
      a.pads.followEq();
      a.run(800);
    }
    const float heard = a.out(a.frame - 800);
    check(a.peak[3] < 0.8f * unity && std::fabs(a.peak[3] - heard) < 0.02f * unity,
          "levels: the level is after the EQ: with every band gone it falls, to what is heard (" + std::to_string(a.peak[3]) + " for " + std::to_string(heard) + ")");
  }
  {
    Run a(set, folder);
    a.mix.setSend(3, 1, 255);   // the reverb: its tail is part of the track
    a.pads.followEq();
    a.launch(3);
    a.run(9600);
    tp::perform::PadEvent stop;
    stop.kind = tp::session::Launcher::EventKind::Stop;
    stop.track = 3;
    stop.frame = a.frame;
    a.pads.padEvent(stop);
    a.run(4800);
    a.run(4800);
    check(a.peak[3] > 0.001f, "levels: a stopped clip's reverb still shows (" + std::to_string(a.peak[3]) + ")");
    a.run(48000 * 8);
    a.run(4800);
    check(a.peak[3] < 1e-4f, "levels: and past the tail there is nothing new (" + std::to_string(a.peak[3]) + ")");
    a.launch(3);
    a.run(4800);
    a.pads.allPadsStopped();
    a.run(48000 * 9);
    a.run(4800);
    check(a.peak[3] < 1e-4f, "levels: an engine that was stopped decays to nothing (" + std::to_string(a.peak[3]) + ")");
    a.launch(3);
    for (const int64_t end = a.frame + 4800; a.frame < end; a.frame += 128) {
      a.l.resize((size_t)a.frame + 128, 0.0f), a.r.resize((size_t)a.frame + 128, 0.0f);
      a.pads.renderPads(a.frame, 128, a.l.data() + a.frame, a.r.data() + a.frame);
    }
    a.pads.dropTrackPeaks();
    float left = 0.0f;
    for (int t = 0; t < 32; t++) left = std::max(left, a.pads.takeTrackPeak(t));
    check(left == 0.0f, "levels: what waits for a set that is gone is thrown away");
    // Another rate is another engine: it is watched again.
    a.pads.close();
    std::string why;
    check(a.pads.open(44100, &why) && a.pads.trackLevels() && a.pads.loadPads(set, folder, &why), "levels: an engine at another rate is watched " + why);
    a.frame = 0;
    a.launch(5);
    a.run(9600);
    check(a.peak[5] > 0.1f, "levels: and posts");
  }
  {
    Run with(set, folder), without(set, folder, false);
    check(!without.pads.trackLevels(), "levels: not asked for, the engine is not watched");
    float seen = 0.0f, unwatched = 0.0f;
    for (Run* a : {&with, &without}) {
      a->mix.setSend(1, 0, 180);
      a->mix.setSend(2, 1, 180);
      a->mix.setFilter(3, -400);
      a->pads.followEq();
      for (int t = 0; t < 8; t++) a->launch(t);
      a->run(48000);
      (a == &with ? seen : unwatched) = a->peak[1];
    }
    check(with.l.size() == without.l.size() && std::memcmp(with.l.data(), without.l.data(), with.l.size() * sizeof(float)) == 0 &&
              std::memcmp(with.r.data(), without.r.data(), with.r.size() * sizeof(float)) == 0 && with.out(0) > 0.1f && seen > 0.1f && unwatched == 0.0f,
          "levels: the output is bit-equal with and without the watch");
  }
  // A set swapped in: the peaks the engine has not posted yet go too. `drop` false is what only emptying the ring did.
  for (const bool drop : {false, true}) {
    Run a(set, folder);
    a.launch(3);
    a.run(9600);
    tp::perform::PadEvent stop;
    stop.kind = tp::session::Launcher::EventKind::Stop;
    stop.track = 3;
    stop.frame = a.frame;
    a.pads.padEvent(stop);
    a.run(1024);
    a.pads.collect();
    a.pads.takeTrackPeak(3);
    if (drop) a.pads.dropTrackPeaks();
    a.run(9600);
    check(drop ? a.peak[3] < 0.01f : a.peak[3] > 0.1f,
          std::string("levels: ") + (drop ? "dropped, no old peak comes after" : "the engine's window still holds an old peak") + " (" + std::to_string(a.peak[3]) + ")");
    if (!drop) continue;
    a.launch(3);
    a.run(9600);
    check(a.pads.watchingLevels() && std::fabs(a.peak[3] - unity) < 0.01f * unity, "levels: and the watch is on as before");
  }
  // Switched while it plays (the speed test): the audio side tells the engine at its next block.
  {
    Run a(set, folder), steady(set, folder);
    a.launch(3);
    steady.launch(3);
    a.run(9600);
    a.pads.watchLevels(false);
    check(a.pads.watchingLevels(), "levels: the switch waits for the audio thread");
    a.run(128);
    check(!a.pads.watchingLevels(), "levels: and is in from the next block");
    a.run(800);   // what was already in the ring
    a.run(9600);
    check(a.peak[3] == 0.0f && a.out(a.frame - 800) > 0.1f, "levels: off, no record comes and the track plays on");
    a.pads.watchLevels(true);
    a.run(9600);
    check(a.pads.watchingLevels() && std::fabs(a.peak[3] - unity) < 0.01f * unity, "levels: on again, they come again");
    steady.run(a.frame);
    check(a.l.size() == steady.l.size() && std::memcmp(a.l.data(), steady.l.data(), a.l.size() * sizeof(float)) == 0 &&
              std::memcmp(a.r.data(), steady.r.data(), a.r.size() * sizeof(float)) == 0,
          "levels: the output is bit-equal through the switching");
    // A full command ring refuses it: it is tried again with the next block.
    int filled = 0;
    while (filled < 5000 && thunder_live_mix_set(a.pads.engine(), 9, THUNDER_LIVE_MIX_VOL, 100.0, -1.0, THUNDER_LIVE_NOW) == THUNDER_LIVE_OK) filled++;
    a.pads.watchLevels(false);
    a.run(128);
    const bool waiting = a.pads.watchingLevels();
    a.run(128);
    check(filled < 5000 && waiting && !a.pads.watchingLevels(), "levels: refused by a full ring, the switch goes with a later block");
  }
  {
    Run a(set, folder, false);
    a.pads.watchLevels(false);
    a.pads.watchLevels(true);
    a.launch(3);
    a.run(4800);
    check(!a.pads.watchingLevels() && a.peak[3] == 0.0f, "levels: an engine opened unwatched stays so");
  }
  {
    Run a(set, folder);
    for (int t = 0; t < 32; t++) a.launch(t);
    a.run(48000);
    float least = 1.0f;
    for (int t = 0; t < 32; t++) least = std::min(least, a.peak[t]);
    a.run(48000 * 9);
    check(least > 0.1f && stats(a.pads.engine()).evt_dropped == 0,
          "levels: 32 tracks polled 60 times a second for 10 s drop no record (" + std::to_string(stats(a.pads.engine()).evt_dropped) + ")");
  }
}

int main() {
  offline();
  trackLevelsAreHeard();
  sendsAreHeard();
  cueIsHeard();
  repeatIsHeard();
  eqIsHeard();
  stretchIsHeard();
  mixerIsHeard();
  onTheHost();
  fromFiles();
  pastThePads();

  std::printf("\n%s (%d failures)\n", failures ? "FAILED" : "PASS", failures);
  return failures ? 1 : 0;
}
