// The UI <-> host contract (docs/CORE-BRIDGE.md): every command has a defined answer, an unknown command or a
// command before the engine runs says so instead of failing silently, the first drain carries `hello`, and the
// engine's own events (clock, pos) reach the page.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

#include "host.h"

namespace {
int failures = 0;
void check(bool ok, const char* what) {
  if (!ok) {
    std::printf("FAIL: %s\n", what);
    failures++;
  }
}
bool has(const std::string& hay, const char* needle) { return hay.find(needle) != std::string::npos; }

// The number after "key": in a reply (the bridge's lines are flat objects), or -1 when the field is absent.
double numberAfter(const std::string& line, const char* key) {
  const std::string pattern = std::string("\"") + key + "\":";
  const size_t at = line.find(pattern);
  if (at == std::string::npos) return -1.0;
  return std::strtod(line.c_str() + at + pattern.size(), nullptr);
}
}  // namespace

int main() {
  tp::HostOptions o;
  o.nullAudio = true;
  o.platform = "test";
  o.enginePin = "testpin";
  tp::HostCore host(o);

  // Before the engine runs: commands that need it say so; ping still works; stats reports zero.
  const std::string early = host.handle("{\"t\":\"test.play\"}");
  check(has(early, "\"t\":\"error\"") && has(early, "audio.start"), "test.play before start is refused with a reason");
  check(has(host.handle("{\"t\":\"ping\"}"), "\"t\":\"pong\""), "ping answers");
  check(has(host.handle("{\"t\":\"stats\"}"), "\"t\":\"stats\""), "stats answers");
  check(has(host.handle("{\"t\":\"nonsense\"}"), "unknown command"), "an unknown command is an error, not silence");
  check(has(host.handle("not json"), "\"t\":\"error\""), "a message without a t is an error");

  std::string err;
  check(host.start(&err), "the engine starts");
  check(host.running(), "running after start");
  check(host.sampleRate() >= 8000, "a real sample rate");

  // hello is the first line of the first drain, exactly once.
  const std::string first = host.drain();
  check(has(first, "\"t\":\"hello\""), "the first drain carries hello");
  check(has(first, "testpin"), "hello names the engine pin");
  check(has(host.drain(), "\"t\":\"hello\"") == false, "hello is sent once");

  // The engine renders in real time (the null output paces it), so frames grow.
  std::this_thread::sleep_for(std::chrono::milliseconds(120));
  const std::string stats = host.handle("{\"t\":\"stats\"}");
  check(has(stats, "\"frames\":"), "stats reports frames");
  check(host.frames() > 0, "the audio callback ran");

  // test.play is accepted and its ack names the command.
  const std::string ack = host.handle("{\"t\":\"test.play\",\"bpm\":140}");
  check(has(ack, "\"t\":\"ack\"") && has(ack, "test.play"), "test.play is acknowledged");
  check(has(host.handle("{\"t\":\"stats\"}"), "\"playing\":true"), "stats says the tone is playing, not just that audio is open");
  std::this_thread::sleep_for(std::chrono::milliseconds(150));
  check(has(host.drain(), "\"t\":\"clock\""), "the engine's clock events reach the page");
  // ---- the RMS belongs to the window it resets (review finding #2), not to the app's lifetime
  // The meter resets its sum of squares on every `stats`, so the denominator has to reset with it. Two equal windows
  // of a pattern that repeats every bar must report the same level; with a total-frames denominator the second one
  // comes out about 1/sqrt(2) of the first, and every later one smaller still.
  {
    host.handle("{\"t\":\"bpm\",\"bpm\":120}");   // the pattern's bar is 2 s at 120 BPM: one full bar per window
    std::this_thread::sleep_for(std::chrono::milliseconds(2000));
    const double first = numberAfter(host.handle("{\"t\":\"stats\"}"), "rms");
    std::this_thread::sleep_for(std::chrono::milliseconds(2000));
    const double second = numberAfter(host.handle("{\"t\":\"stats\"}"), "rms");
    check(first > 0.0 && second > 0.0, "the tone's RMS is audible in both windows");
    const std::string detail = "two windows of the same bar report the same RMS: " + std::to_string(first) + " then " +
                               std::to_string(second);
    check(std::fabs(second - first) <= first * 0.08, detail.c_str());
  }

  check(has(host.handle("{\"t\":\"test.stop\"}"), "test.stop"), "test.stop is acknowledged");

  // A bad bpm is not a crash: it is clamped to the engine's own range.
  check(has(host.handle("{\"t\":\"bpm\",\"bpm\":-5}"), "\"t\":\"ack\""), "an out-of-range tempo is still accepted");

  host.stop();
  check(!host.running(), "stopped");
  const std::string stopped = host.handle("{\"t\":\"stats\"}");
  check(stopped.find("\"playing\":false") != std::string::npos, "stats after audio.stop says the tone is not playing");
  // Finding #16: a stopped host has rendered no frames and has no rate; it must not keep reporting the last session's.
  const std::string stoppedDetail = "stats after audio.stop reports no frames, no rate and no level: " + stopped;
  check(numberAfter(stopped, "frames") == 0.0 && numberAfter(stopped, "sr") == 0.0 && numberAfter(stopped, "rms") == 0.0,
        stoppedDetail.c_str());

  std::printf(failures == 0 ? "PASS\n" : "%d FAILED\n", failures);
  return failures == 0 ? 0 : 1;
}
