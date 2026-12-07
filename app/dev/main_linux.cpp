// The Linux console harness. Linux is not a shipping target (the app is the phone, the Mac and Windows); this
// tool exists so the shared host and the engine's audio path can be built and exercised on a plain CI runner and
// on any Linux box, with no web view:
//
//   thunder_perform_dev --selftest [--seconds N] [--report FILE]   the phase 0 gate: the engine's test tone
//                                                                   through the host's audio path, then silence
//   thunder_perform_dev --demo [--seconds N]                       plays the tone and prints the engine's events
//   thunder_perform_dev --set FILE.tpset                           loads a set and prints what it found (or why not);
//                                                                   the same Perform::loadSet the shells' --set uses
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <string>
#include <thread>
#include <chrono>

#include "host.h"
#include "perform.h"
#include "session.h"

#ifndef TP_APP_VERSION
#define TP_APP_VERSION "0.0.0"
#endif
#ifndef TP_ENGINE_PIN
#define TP_ENGINE_PIN "unknown"
#endif
#ifndef TP_APP_PLATFORM
#define TP_APP_PLATFORM "unknown"
#endif

int main(int argc, char** argv) {
  bool selftest = false, demo = false;
  double seconds = 1.0;
  std::string report;
  std::string setPath;
  for (int i = 1; i < argc; i++) {
    const std::string a = argv[i];
    if (a == "--selftest") selftest = true;
    else if (a == "--demo") demo = true;
    else if (a == "--set" && i + 1 < argc) setPath = argv[++i];
    else if (a == "--seconds" && i + 1 < argc) seconds = std::atof(argv[++i]);
    else if (a == "--report" && i + 1 < argc) report = argv[++i];
    else if (a == "--help" || a == "-h") {
      std::printf("usage: %s --selftest [--seconds N] [--report FILE] | --demo [--seconds N] | --set FILE.tpset\n",
                  argv[0]);
      return 0;
    }
  }

  // The set check: the same load the shells' --set does, without a window — useful on a headless box and in scripts.
  if (!setPath.empty()) {
    tp::HostOptions o;
    o.nullAudio = true;
    o.platform = TP_APP_PLATFORM;
    o.enginePin = TP_ENGINE_PIN;
    tp::HostCore host(o);
    tp::perform::Perform perform(host, tp::session::starterSet());
    std::string why;
    if (!perform.loadSet(setPath, &why)) {
      std::fprintf(stderr, "%s: %s\n", setPath.c_str(), why.c_str());
      return 1;
    }
    const tp::session::Set& set = perform.set();
    std::printf("loaded %s: %s, %d tracks x %d scenes, %zu clips, %d BPM\n", setPath.c_str(), set.name.c_str(),
                set.trackCount(), set.sceneCount(), set.clips.size(), (int)std::lround(set.bpm));
    return 0;
  }

  if (selftest || !demo) return tp::runSelfTest(seconds, report);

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
