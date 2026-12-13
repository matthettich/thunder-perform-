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
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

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
    if (v[i] != 0.0f) return false;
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

  // 6. A clip that is not a pad (above 255): the engine refuses, and the refusal is counted, not lost.
  e.clip = 300;
  pads.padEvent(e);
  check(pads.refused() == 1 && pads.starts() == 3, "a clip that is not a pad is refused and counted");

  // 7. With the engine closed every event is refused, and nothing crashes.
  pads.close();
  check(!pads.ready(), "close frees the engine");
  pads.padEvent(e);
  check(pads.refused() == 2, "and an event with no engine is refused and counted");
  run(30000);
  check(silent(l, 28000, 30000), "with nothing rendered");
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
  float peak = 0.0f;
  for (int i = 0; i < 400 && peak == 0.0f; i++) {
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    const float p = host.takePeak();
    if (p > peak) peak = p;
  }
  check(pads->starts() == 1, "the press reached the engine as one pad start");
  check(pads->refused() == 0, "with nothing refused");
  check(peak > 0.0f, "and the pad is audible at the host's output (peak " + std::to_string((double)peak) + ")");
  check(perform.frameMismatches() == 0, "the host's frames and the transport's are one timeline");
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
  check(after == 0.0f, "STOP is silence at the output (" + std::to_string((double)after) + ")");
  host.stop();
  perform.hostStopped();
}

}  // namespace

int main() {
  offline();
  onTheHost();

  std::printf("\n%s (%d failures)\n", failures ? "FAILED" : "PASS", failures);
  return failures ? 1 : 0;
}
