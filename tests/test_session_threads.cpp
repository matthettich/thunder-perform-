// The session core's thread contract, exercised by the two threads it will really have: a UI thread pressing cells
// (and asking for tempo changes) while the audio thread advances the transport and the launcher, with a third thread
// reading the state the grid draws. It checks what can be checked without a scheduler (the presses are taken, the
// events stay in frame order and inside the buffers); ThreadSanitizer is what checks the rest, and the build that runs
// it is the point of this test (README, "ThreadSanitizer": -DTP_TSAN=ON).
//
// No engine, no device, no window: the session is compiled on its own here, which is also why the sanitizer build can
// use this target without instrumenting the engine.
#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#include "launcher.h"
#include "session.h"
#include "transport.h"

namespace {

int failures = 0;

void check(bool ok, const std::string& what) {
  std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
  if (!ok) failures++;
}

using tp::session::Launcher;
using tp::session::Set;

// Eight tracks with a clip in two scenes, a stop slot and a third of the grid empty: enough for every press kind to
// be taken while the audio thread is running.
Set busySet() {
  Set set;
  set.reset();
  set.bpm = 128.0;
  set.quantize = tp::session::Quantize::Bar1;
  for (int track = 0; track < set.trackCount(); track++) {
    tp::session::Clip clip;
    clip.name = "clip " + std::to_string(track);
    clip.frames = 48000 + track * 1000;
    clip.rate = 48000;
    clip.mode = track == 3 ? tp::session::LaunchMode::Gate
                           : track == 4 ? tp::session::LaunchMode::Repeat
                                        : track == 5 ? tp::session::LaunchMode::Toggle
                                                     : tp::session::LaunchMode::Trigger;
    if (track == 4) clip.quantize = tp::session::Quantize::Quarter;
    set.addClip(track, 0, clip);
    if (track % 2 == 0) set.addClip(track, 1, clip);
  }
  set.setStopCell(6, 0);
  return set;
}

}  // namespace

int main() {
  Set set = busySet();
  Launcher launcher(set);
  tp::session::Transport transport;
  transport.init(48000, 128.0);
  transport.start();

  // The UI thread: presses made the way the grid makes them, each with the clock the UI had when the finger landed.
  std::atomic<bool> stop{false};
  std::atomic<bool> readerStop{false};
  std::atomic<int> presses{0};
  std::atomic<int> refused{0};
  std::atomic<long long> uiBlocks{0};
  std::atomic<long long> audioBlocks{0};
  std::atomic<long long> reads{0};
  std::atomic<bool> badEvent{false};
  std::atomic<bool> badOrder{false};
  std::atomic<int> maxEvents{0};

  std::thread ui([&] {
    unsigned seed = 12345;
    // The presses run until the audio thread has really run and the UI has really pressed: a UI that finished before
    // the first callback, or a callback that outran the UI on a busy single core, would test nothing at all. The count
    // of presses, not the loop index, is what ends it — the loop index is one ahead of the presses it has made, and
    // ending on it left exactly 1000 presses whenever the audio thread won the race.
    for (int i = 0; i < 2000000; i++) {
      if (audioBlocks.load(std::memory_order_relaxed) >= 5000 &&
          uiBlocks.load(std::memory_order_relaxed) >= 5000) break;
      seed = seed * 1103515245u + 12345u;
      const int track = (int)((seed >> 16) % 8u);
      const int scene = (int)((seed >> 20) % 3u);   // scene 2 is empty, so it also exercises the refusals
      const tp::session::TimePoint now = transport.now();
      switch ((seed >> 24) % 6u) {
        case 0:
        case 1: {
          const int64_t at = launcher.requestLaunch(track, scene, now);
          if (at < 0) refused++;
          else presses++;
          break;
        }
        case 2:
          if (launcher.requestStop(track, now) >= 0) presses++;
          else refused++;
          break;
        case 3:
          launcher.release(track, now);
          presses++;
          break;
        case 4:
          launcher.requestScene((int)((seed >> 8) % 3u), now, nullptr);
          presses++;
          break;
        default:
          // The transport's own requests: the tempo and nudge the UI can change mid-set.
          if ((seed >> 9) % 2u) transport.setBpm(120.0 + (double)((seed >> 4) % 40u));
          else transport.setNudge(1.0 + (double)((seed >> 4) % 3u) * 0.1);
          transport.tap(now.frame);
          break;
      }
      uiBlocks.fetch_add(1, std::memory_order_relaxed);
      if (i % 64 == 0) std::this_thread::yield();
    }
    stop.store(true, std::memory_order_release);
  });

  // A third thread reading what the grid draws: the accessors must be safe to call at any moment.
  std::thread reader([&] {
    long long n = 0;
    // It reads until the presses have stopped, not until the audio thread has: the UI can finish long before the reader
    // is scheduled even once, and a reader that never ran proves nothing.
    while (n <= 200 || !readerStop.load(std::memory_order_acquire)) {   // and at least enough times to mean something
      const tp::session::TimePoint now = transport.now();
      double bpm = transport.bpm();
      int playing = 0;
      for (int t = 0; t < 8; t++) {
        if (launcher.playing(t)) playing++;
        (void)launcher.queuedClip(t);
        (void)launcher.queuedFrame(t);
        (void)launcher.queued(t);
        (void)launcher.playingSince(t);
      }
      if (!(now.beat >= 0.0) || !(bpm >= 20.0 && bpm <= 400.0) || playing > 8) {
        badEvent.store(true, std::memory_order_relaxed);
      }
      n++;
      if (n % 256 == 0) std::this_thread::yield();
    }
    reads.store(n, std::memory_order_relaxed);
  });

  // The audio thread, here: one block at a time, exactly as the callback will drive the session. It runs until the UI
  // thread is done, which is what a device callback does for the length of the session.
  const int blockFrames = 128;
  // It then goes on for two bars: on a busy machine every press can fall between two bar lines, and what they queued has
  // to land for the event checks below to have anything to look at.
  for (int after = 0; after < 1600;) {
    if (stop.load(std::memory_order_acquire)) after++;
    tp::session::TimePoint now = transport.now();
    transport.advance(blockFrames);
    const int count = launcher.advance(now, blockFrames);
    if (count > maxEvents.load(std::memory_order_relaxed)) maxEvents.store(count, std::memory_order_relaxed);
    int64_t previous = -1;
    for (int i = 0; i < count; i++) {
      const Launcher::Event& e = launcher.events()[i];
      if (e.track < 0 || e.track >= 8 || e.frame < 0) badEvent.store(true, std::memory_order_relaxed);
      if (e.frame < previous) badOrder.store(true, std::memory_order_relaxed);
      previous = e.frame;
    }
    audioBlocks.fetch_add(1, std::memory_order_relaxed);
  }
  ui.join();
  readerStop.store(true, std::memory_order_release);
  reader.join();

  check(uiBlocks.load() > 1000, "the UI thread made thousands of presses while the audio thread ran");
  check(audioBlocks.load() > 1000, "the audio thread ran thousands of blocks");
  check(reads.load() > 100, "the reader thread read the state thousands of times");
  check(presses.load() > 0, "presses were accepted");
  check(refused.load() > 0, "and a press on an empty slot or past the grid was refused, not silently dropped");
  check(!badEvent.load(), "every event named a real track and a frame inside the set");
  check(!badOrder.load(), "every block's events were in frame order");
  check(maxEvents.load() > 0 && maxEvents.load() <= Launcher::kMaxEvents, "a block never overran the event buffer");

  // After the storm, the scheduler still behaves: a press is queued on the bar line it names and then lands exactly
  // there, with nothing else left in the way.
  {
    // Settled first: the storm can end with presses still in the queue (perhaps a full one) and a tempo or nudge the
    // audio side has not taken yet, which would refuse this press or move the frame it named.
    transport.setNudge(1.0);
    for (int block = 0; block < 4; block++) {
      const tp::session::TimePoint settle = transport.now();
      transport.advance(blockFrames);
      launcher.advance(settle, blockFrames);
    }
    tp::session::TimePoint now = transport.now();
    const int64_t at = launcher.requestLaunch(0, 0, now);
    bool landed = false;
    bool offBy = false;
    for (int block = 0; block < 2000 && !landed; block++) {
      now = transport.now();
      transport.advance(blockFrames);
      const int count = launcher.advance(now, blockFrames);
      for (int i = 0; i < count; i++) {
        const Launcher::Event& e = launcher.events()[i];
        if (e.kind == Launcher::EventKind::Launch && e.track == 0) {
          landed = true;
          if (e.frame != at) {
            offBy = true;
            std::printf("      named %lld, landed %lld\n", (long long)at, (long long)e.frame);
          }
        }
      }
    }
    check(at >= 0 && landed && !offBy, "a press after the storm still lands, on the frame it named");
  }

  std::printf("\n%s (%d failures)\n", failures ? "FAILED" : "PASS", failures);
  return failures ? 1 : 0;
}
