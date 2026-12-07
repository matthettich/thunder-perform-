// Phase 0's gate, headless: the shared engine renders its test tone through the host's audio path (the same
// callback a real device calls), the tone is audible in the numbers, and stopping it leaves silence.
#include <cstdio>

#include "host.h"

namespace {
int failures = 0;
void check(bool ok, const char* what) {
  if (!ok) {
    std::printf("FAIL: %s\n", what);
    failures++;
  }
}
}  // namespace

int main() {
  const tp::HostCore::ToneResult r = tp::HostCore::selfTest(1.0);
  std::printf("tone: rms=%.5f peak=%.5f silenceRms=%.9f frames=%lld sr=%d%s%s\n", r.rms, r.peak, r.silenceRms,
              (long long)r.frames, r.sampleRate, r.error.empty() ? "" : " error=", r.error.c_str());

  check(r.error.empty(), "the engine started and played");
  check(r.sampleRate >= 8000, "a real sample rate");
  check(r.frames > 4000, "the audio callback ran (about a second of frames)");
  check(r.rms > 0.005, "the tone is audible in the rendered audio");
  check(r.peak > 0.02, "the tone's peak is well above silence");
  check(r.silenceRms >= 0.0 && r.silenceRms < 1e-6, "stop leaves silence");

  std::printf(failures == 0 ? "PASS\n" : "%d FAILED\n", failures);
  return failures == 0 ? 0 : 1;
}
