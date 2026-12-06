// The Linux console harness. Linux is not a shipping target (the app is the phone, the Mac and Windows); this
// tool exists so the shared host and the engine's audio path can be built and exercised on a plain CI runner and
// on any Linux box, with no web view:
//
//   thunder_perform_dev --selftest [--seconds N] [--report FILE]   the phase 0 gate: the engine's test tone
//                                                                   through the host's audio path, then silence
//   thunder_perform_dev --demo [--seconds N]                       plays the tone and prints the engine's events
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <chrono>

#include "host.h"

#ifndef TP_APP_VERSION
#define TP_APP_VERSION "0.0.0"
#endif
#ifndef TP_ENGINE_PIN
#define TP_ENGINE_PIN "unknown"
#endif
#ifndef TP_APP_PLATFORM
#define TP_APP_PLATFORM "unknown"
#endif

namespace {

void writeReport(const std::string& path, const std::string& text) {
  FILE* f = std::fopen(path.c_str(), "wb");
  if (f) {
    std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
  }
}

std::string toneJson(const tp::HostCore::ToneResult& r) {
  char b[512];
  std::snprintf(b, sizeof b,
                "{\"ok\":%s,\"rms\":%.6f,\"peak\":%.6f,\"silenceRms\":%.9f,\"frames\":%lld,\"sr\":%d,\"error\":\"%s\"}",
                r.ok ? "true" : "false", r.rms, r.peak, r.silenceRms, (long long)r.frames, r.sampleRate, r.error.c_str());
  return b;
}

}  // namespace

int main(int argc, char** argv) {
  bool selftest = false, demo = false;
  double seconds = 1.0;
  std::string report;
  for (int i = 1; i < argc; i++) {
    const std::string a = argv[i];
    if (a == "--selftest") selftest = true;
    else if (a == "--demo") demo = true;
    else if (a == "--seconds" && i + 1 < argc) seconds = std::atof(argv[++i]);
    else if (a == "--report" && i + 1 < argc) report = argv[++i];
    else if (a == "--help" || a == "-h") {
      std::printf("usage: %s --selftest [--seconds N] [--report FILE] | --demo [--seconds N]\n", argv[0]);
      return 0;
    }
  }

  if (selftest || !demo) {
    const tp::HostCore::ToneResult r = tp::HostCore::selfTest(seconds);
    const std::string json = toneJson(r);
    std::printf("SELFTEST %s\n%s\n", r.ok ? "PASS" : "FAIL", json.c_str());
    if (!report.empty()) writeReport(report, json + "\n");
    return r.ok ? 0 : 1;
  }

  tp::HostOptions o;
  o.nullAudio = true;   // no ALSA backend is compiled into the Linux build
  o.platform = TP_APP_PLATFORM;
  o.enginePin = TP_ENGINE_PIN;
  tp::HostCore host(o);
  std::string err;
  if (!host.start(&err)) {
    std::fprintf(stderr, "audio did not start: %s\n", err.c_str());
    return 1;
  }
  std::printf("engine at %d Hz, block %d, app %s, engine pin %s\n", host.sampleRate(), host.blockFrames(), TP_APP_VERSION, TP_ENGINE_PIN);
  host.handle("{\"t\":\"test.play\",\"bpm\":120}");
  const int steps = (int)(seconds * 10);
  for (int i = 0; i < steps; i++) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    std::printf("%s", host.drain().c_str());
    std::fflush(stdout);
  }
  host.handle("{\"t\":\"test.stop\"}");
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  host.stop();
  return 0;
}
