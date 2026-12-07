// The phase 1 transport: the frame/beat positions the launcher quantizes against, a tempo change that keeps the
// musical position, nudge, and tap tempo. No device.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include "transport.h"

namespace {

int failures = 0;

void check(bool ok, const std::string& what) {
  std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
  if (!ok) failures++;
}

bool near(double a, double b, double eps = 1e-9) { return std::fabs(a - b) <= eps; }

}  // namespace

int main() {
  using namespace tp::session;

  // ---- frame and beat at 120 BPM
  {
    Transport t;
    t.init(48000, 120.0);
    check(!t.playing(), "a new transport is stopped");
    check(near(t.framesPerBeat(), 24000.0), "120 BPM at 48 kHz is 24000 frames a beat");

    t.start();
    check(t.playing(), "start starts it");
    t.advance(24000);
    check(t.frame() == 24000, "a beat is 24000 frames");
    check(near(t.beat(), 1.0), "the beat followed the frames");
    t.advance(12000);
    check(near(t.beat(), 1.5), "half a beat more");

    t.stop();
    const int64_t frameStopped = t.frame();
    const double beatStopped = t.beat();
    t.advance(48000);
    check(t.frame() == frameStopped + 48000, "the audio timeline keeps counting while stopped");
    check(near(t.beat(), beatStopped), "the musical position does not move while stopped");
    t.start();
    check(near(t.beat(), 0.0), "a start puts the musical grid back at zero");
    check(t.frame() == frameStopped + 48000, "the frame is not reset by start");
  }

  // ---- a tempo change keeps the beat where it is
  {
    Transport t;
    t.init(48000, 120.0);
    t.start();
    t.advance(12000);   // half a beat
    t.setBpm(60.0);
    check(near(t.beat(), 0.5), "the tempo change does not move the beat");
    check(near(t.framesPerBeat(), 48000.0), "60 BPM is 48000 frames a beat");
    t.advance(24000);
    check(near(t.beat(), 1.0), "half a beat at the new tempo");
    t.setBpm(1e9);
    check(near(t.bpm(), 400.0), "the tempo is clamped to 400");
    t.setBpm(-4.0);
    check(near(t.bpm(), 20.0), "and to 20");
  }

  // ---- nudge
  {
    Transport t;
    t.init(48000, 120.0);
    t.start();
    t.setNudge(2.0);
    check(near(t.framesPerBeat(), 12000.0), "nudge 2 doubles the tempo");
    t.advance(12000);
    check(near(t.beat(), 1.0), "nudge 2 reaches a beat in half the frames");
    t.setNudge(10.0);
    check(near(t.nudge(), 2.0), "nudge is capped at 2");
    t.setNudge(0.0);
    check(near(t.nudge(), 0.5), "nudge is floored at 0.5");
    t.setNudge(1.0);
    check(near(t.framesPerBeat(), 24000.0), "nudge 1 is the song's tempo");
  }

  // ---- tap tempo
  {
    Transport t;
    t.init(48000, 120.0);
    check(near(t.tap(0), 0.0), "one tap is not a tempo");
    check(near(t.tap(24000), 120.0), "two taps half a second apart are 120 BPM");
    check(near(t.tap(48000), 120.0), "three taps hold it");
    t.clearTaps();
    check(near(t.tap(0), 0.0), "clearing starts again");
    check(near(t.tap(30000), 96.0), "a 0.625 s tap is 96 BPM");
    // A gap longer than three seconds starts a new measurement rather than averaging across it.
    check(near(t.tap(300000), 0.0), "a long gap is a new measurement");
    // Jitter: the median of the intervals, not the mean, so one bad tap does not move it far.
    t.clearTaps();
    t.tap(0);
    t.tap(24000);
    t.tap(49000);
    const double jittered = t.tap(73000);
    check(jittered > 110.0 && jittered < 130.0, "jittered taps stay near 120");
  }

  // ---- ten minutes of small callbacks must not drift against one long block
  {
    Transport a, b;
    a.init(48000, 137.0);
    b.init(48000, 137.0);
    a.start();
    b.start();
    const int64_t total = 48000LL * 600;   // ten minutes
    a.advance(total);
    for (int64_t n = 0; n < total; n += 128) b.advance(std::min<int64_t>(128, total - n));
    check(near(a.beat(), b.beat(), 1e-9), "the beat does not drift over ten minutes of 128-frame blocks");
  }

  // ---- now()
  {
    Transport t;
    t.init(48000, 120.0);
    t.start();
    t.setNudge(1.01);
    t.advance(11881);   // half a beat at 120 x 1.01
    const TimePoint p = t.now();
    check(p.frame == 11881 && p.sampleRate == 48000 && p.playing, "now() carries the frame, rate and state");
    check(near(p.bpm, 120.0) && near(p.nudge, 1.01) && near(p.beat, 0.5, 1e-3),
          "now() carries the tempo, nudge and beat");
  }

  std::printf("\n%s (%d failures)\n", failures ? "FAILED" : "PASS", failures);
  return failures ? 1 : 0;
}
