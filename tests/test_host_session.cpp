// The session on the host's clock (app/perform): the wires from the device callback to the transport, the launcher
// and the pads the engine is told about. Two runs:
//
//   * offline — anchorClock() and advanceBlock() in this thread, so every frame is exact: a press mid-bar lands on the
//     bar line, a loop restarts at its own length as a Retrigger (decision 23), a stop slot stops on the line, and the
//     transport's frame count never disagrees with the block's start.
//   * on the real callback — a null output, the same pacing and block hand-off a device has: a press reaches the pad
//     output from the audio thread, on a 1/16 line, with nothing off the timeline.
//
// No engine, no window and no sound card: the pads are a recorder, which is exactly the seam the engine's scheduled
// pad start (docs/DECISIONS.md item 19) will fill in.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#include "host.h"
#include "perform.h"
#include "session.h"
#include "transport.h"

namespace {

int failures = 0;

void check(bool ok, const std::string& what) {
  std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
  if (!ok) failures++;
}

using tp::perform::PadEvent;
using tp::session::Launcher;

// Where the pads go in a test. The counters are atomic because the live section's recorder is written by the audio
// thread; `events` is only filled when `record` is set, which the offline section does on its own thread.
struct Recorder final : tp::perform::PadOutput {
  std::atomic<int> launches{0};
  std::atomic<int> retriggers{0};
  std::atomic<int> stops{0};
  std::atomic<int> stopped{0};
  std::atomic<long long> lastFrame{-1};
  bool record = false;                  // set before any audio runs
  std::vector<PadEvent> events;         // offline only

  void padEvent(const PadEvent& e) override {
    lastFrame.store(e.frame, std::memory_order_relaxed);
    if (e.kind == Launcher::EventKind::Launch) launches.fetch_add(1, std::memory_order_relaxed);
    else if (e.kind == Launcher::EventKind::Retrigger) retriggers.fetch_add(1, std::memory_order_relaxed);
    else stops.fetch_add(1, std::memory_order_relaxed);
    if (record) events.push_back(e);
  }
  void allPadsStopped() override { stopped.fetch_add(1, std::memory_order_relaxed); }
};

// Two tracks, two scenes: a one-bar clip in scene 0 of each track, a stop slot under track 1, and an empty cell under
// track 0 (the grid's three cell kinds in four cells).
tp::session::Set testSet(double bpm, tp::session::Quantize quantize) {
  tp::session::Set set;
  set.reset(2, 2);
  set.name = "test";
  set.bpm = bpm;
  set.quantize = quantize;
  for (int t = 0; t < 2; t++) {
    tp::session::Clip clip;
    clip.name = "clip " + std::to_string(t);
    clip.frames = 96000;   // one bar at 120 BPM and 48 kHz
    clip.rate = 48000;
    set.addClip(t, 0, clip);
  }
  set.setStopCell(1, 1);
  return set;
}

const PadEvent* find(const std::vector<PadEvent>& events, Launcher::EventKind kind, int track, long long from) {
  for (size_t i = 0; i < events.size(); i++) {
    const PadEvent& e = events[i];
    if (e.kind == kind && e.track == track && (long long)e.frame >= from) return &e;
  }
  return nullptr;
}

void offline(tp::HostCore& host) {
  Recorder pads;
  pads.record = true;
  tp::perform::Perform perform(host, testSet(120.0, tp::session::Quantize::Bar1), &pads);
  perform.anchorClock(48000, 120.0);
  check(perform.playing(), "the offline clock starts the grid");

  const int block = 128;
  auto run = [&](int64_t until) {
    while (perform.frame() < until) perform.advanceBlock(perform.frame(), block);
  };

  run(48000);   // half a bar: 2 beats at 120 BPM (24000 frames a beat)
  check(perform.frame() == 48000, "the transport counts the blocks it was given");

  const int64_t at = perform.press(0, 0);
  check(at == 96000, "a press mid-bar is due on the next bar line: 96000 (was " + std::to_string(at) + ")");
  check(perform.trackQueued(0), "the pad reads queued on the press itself, not a block later");
  check(!perform.trackPlaying(0), "and it is not playing before its boundary");

  run(96000 + block);   // just past the line
  const PadEvent* launch = find(pads.events, Launcher::EventKind::Launch, 0, 0);
  check(launch != nullptr, "the launch reached the pad output");
  check(launch && launch->frame == 96000, "on the bar line, exactly: " +
                                               std::to_string(launch ? (long long)launch->frame : -1LL));
  check(launch && launch->clip == 0, "the event names the clip the cell holds");
  check(perform.trackPlaying(0) && perform.playingClip(0) == 0, "and the track is playing it");

  // Decision 23: the clip is 96000 frames, so it restarts at 192000 and 288000 — its own length, not a bar line.
  run(192000 + block);
  const PadEvent* again = find(pads.events, Launcher::EventKind::Retrigger, 0, 100000);
  check(again != nullptr, "a loop restarts at its own length");
  check(again && again->frame == 192000, "as a Retrigger on frame 192000 (not a second Launch)");
  check(again && again->kind != Launcher::EventKind::Launch, "and it is never reported as a new launch");

  // Track 1: a launch, then the stop slot on the next bar line. At 192128 frames the clock is at beat 8.005, so the
  // next bar is beat 12 (frame 288000), and the stop after it is beat 16 (frame 384000).
  const int64_t at2 = perform.press(1, 0);
  check(at2 == 288000, "track 1's press is due on the next bar line: " + std::to_string(at2));
  run(288000 + block);
  check(perform.playingClip(1) == 1, "track 1 is playing its clip (clip index 1)");

  const int64_t stoppedAt = perform.press(1, 1);   // the stop slot
  check(stoppedAt == 384000, "the stop slot is due on the bar after that: " + std::to_string(stoppedAt));
  run(384000 + block);
  const PadEvent* stop = find(pads.events, Launcher::EventKind::Stop, 1, 300000);
  check(stop != nullptr && stop->frame == 384000, "the stop reached the pad output on that frame");
  check(!perform.trackPlaying(1), "and the track is silent");

  check(perform.frameMismatches() == 0, "the transport's frame and the block's start are one timeline");

  // The ring the UI drains carries the same events, oldest first.
  std::vector<PadEvent> drained(64);
  const int n = perform.drainPadEvents(drained.data(), (int)drained.size());
  check(n == (int)pads.events.size(), "the UI drains every event the audio thread decided");
  bool ordered = true;
  for (int i = 1; i < n; i++) ordered = ordered && drained[(size_t)i].frame >= drained[(size_t)i - 1].frame;
  check(ordered, "in frame order");
  check(perform.padEventsDropped() == 0, "nothing was dropped");

  // An empty cell is refused with a reason, not silently.
  std::string why;
  check(perform.press(0, 1, &why) < 0 && !why.empty(), "an empty cell is refused with a reason: " + why);

  // A host that restarts under the session (a device reopened, a resume that skipped hostStopped()) counts its frames
  // from zero again. The clock has to follow, or every launch from then on is scheduled for a frame that has passed.
  {
    const uint64_t before = perform.frameMismatches();
    perform.advanceBlock(0, block);   // as if the output had just been reopened
    check(perform.frameMismatches() == before + 1, "a block that does not follow the clock is counted");
    check(perform.frame() == block, "and the clock restarts from zero with the host, one block in");
    check(perform.playing(), "playing again, because it was playing before the restart");
    perform.advanceBlock(perform.frame(), block);
    check(perform.frame() == 2 * block, "the block after it follows the clock again");
  }

  const int stoppedBefore = pads.stopped.load();
  perform.stop();
  check(!perform.playing(), "STOP stops the grid");
  check(pads.stopped.load() > stoppedBefore, "and tells the pads to stop what they have sounding");
  const size_t before = pads.events.size();
  run(perform.frame() + 10 * block);
  check(pads.events.size() == before, "nothing fires while the grid is stopped");
}

void live(tp::HostCore& host) {
  Recorder pads;
  tp::session::Set set = testSet(400.0, tp::session::Quantize::Sixteenth);
  tp::perform::Perform perform(host, set, &pads);
  std::string err;
  check(perform.play(&err), "the null device starts" + (err.empty() ? std::string() : ": " + err));
  for (int i = 0; i < 200 && host.frames() == 0; i++) std::this_thread::sleep_for(std::chrono::milliseconds(5));
  check(host.frames() > 0, "the callback runs");

  const int64_t at = perform.press(0, 0);
  check(at >= 0, "a press on the running clock is accepted");
  for (int i = 0; i < 400 && pads.launches.load() == 0; i++) std::this_thread::sleep_for(std::chrono::milliseconds(2));
  check(pads.launches.load() > 0, "the pad event came back from the real callback");

  // 400 BPM at 48 kHz is 7200 frames a beat, so a 1/16 line is 1800 frames: the launch is on one of them.
  const long long frame = pads.lastFrame.load();
  check(frame >= 0 && frame % 1800 == 0, "the launch landed on a 1/16 line: " + std::to_string(frame));
  check(perform.frameMismatches() == 0, "the host's frame count and the transport's are the same timeline");
  check(perform.trackPlaying(0), "the grid shows the track playing");

  perform.stop();
  check(pads.stopped.load() > 0, "STOP reached the pads");
  host.stop();   // the destructor would stop it too; this is the app's own path
  perform.hostStopped();
}

}  // namespace

int main() {
  tp::HostOptions options;
  options.nullAudio = true;
  options.platform = "test";
  options.enginePin = "test";
  tp::HostCore host(options);

  offline(host);
  live(host);

  std::printf("\n%s (%d failures)\n", failures ? "FAILED" : "PASS", failures);
  return failures ? 1 : 0;
}
