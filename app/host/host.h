// The host core: one object per app that owns the audio output and the shared engine, and carries the bridge
// between the UI (the native ImGui window, driven by the platform shell on the UI thread) and the engine.
//
// Threads (docs/ARCHITECTURE.md): the audio thread runs the device callback (engine + meters, atomics only);
// the UI thread posts commands and drains events. Everything a UI sends is one line of JSON with a "t".
#ifndef TP_HOST_H
#define TP_HOST_H

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

struct thunder_core;

namespace tp {

class AudioOut;

struct HostOptions {
  int blockFrames = 256;    // the audio callback's block (the engine's max_block)
  int sampleRate = 0;       // 0: the device's own rate
  bool nullAudio = false;   // no device: CI, tests, a machine with no sound card
  std::string platform = "unknown";   // "android", "windows", "mac", "linux", "selftest"
  std::string enginePin = "unknown";  // the thunder-plus commit this build was made from
};

class HostCore {
 public:
  explicit HostCore(HostOptions options);
  ~HostCore();
  HostCore(const HostCore&) = delete;
  HostCore& operator=(const HostCore&) = delete;

  // Opens the output and creates the engine for its rate. Idempotent. On failure `error` says why.
  bool start(std::string* error);
  void stop();
  bool running() const { return running_.load(std::memory_order_acquire); }

  int sampleRate() const { return sampleRate_.load(std::memory_order_acquire); }
  int blockFrames() const { return block_; }
  const HostOptions& options() const { return options_; }

  // UI thread, a UI -> host message: one JSON object with a "t" (see docs/CORE-BRIDGE.md).
  // Returns the reply line ("" when the command needs no reply).
  std::string handle(const std::string& command);

  // UI thread, host -> UI: every event and reply since the last call, one JSON object per line.
  // Sends the `hello` line first (once), so the UI learns the host's platform, rate and version.
  std::string drain();

  // UI thread, ~30 Hz: the peak of the audio the engine has produced since the last read (linear).
  float takePeak();
  int64_t frames() const { return frames_.load(std::memory_order_relaxed); }

  // The headless proof that the engine's audio path works end to end: a null output is opened, the engine's
  // test tone is started, the audio is measured, the engine is stopped, and the silence after it is measured.
  // Used by every platform's `--selftest` and by tests/test_tone.cpp.
  struct ToneResult {
    bool ok = false;
    double rms = 0.0;          // while the tone plays
    double peak = 0.0;
    double silenceRms = 0.0;   // after stop: must be silence
    int64_t frames = 0;
    int sampleRate = 0;
    std::string error;
  };
  static ToneResult selfTest(double seconds = 1.0);

 private:
  static void audioCallback(float* interleaved, int frames, void* user);
  void onAudio(float* interleaved, int frames);
  void resetMeters();
  std::string enginePost(const std::string& json);
  std::string helloLine() const;

  HostOptions options_;
  std::unique_ptr<AudioOut> out_;
  thunder_core* core_ = nullptr;
  std::atomic<bool> running_{false};
  // The engine's test tone: set by test.play/test.stop, cleared when the audio stops. This is what `stats` reports
  // as "playing" — not `running_`, which only says the output is open.
  std::atomic<bool> playing_{false};
  std::atomic<int> sampleRate_{0};
  int block_ = 256;

  // audio thread -> UI (atomics only on the audio thread)
  std::atomic<int64_t> frames_{0};
  std::atomic<float> peak_{0.0f};
  std::atomic<double> sumSquares_{0.0};

  std::vector<float> left_, right_;   // the audio thread's scratch, sized before the device opens and never resized after

  // UI thread only
  std::mutex mu_;
  bool helloPending_ = true;
  std::vector<std::string> pending_;   // lines waiting for drain()
};

// The value of one string field in a bridge line, "" when the line has no such field (or it is not a string).
// The bridge's messages are flat objects with a "t", so this is a scan rather than a parser; it is the host's own
// scanner, shared with the UI so both read a line the same way (spaces after the colon are fine either way).
std::string jsonString(const std::string& line, const char* key);

// The `--selftest` report: the tone's result as the one line of JSON every desktop shell prints, and the write to
// `--report FILE`. Defined once here, in host.cpp, so Linux, Windows and Mac produce the same report.
std::string toneJson(const HostCore::ToneResult& result);
void writeReport(const std::string& path, const std::string& text);

// The desktop shells' headless run: measure the tone, print and (with `report`) write it, and return the process
// exit code. `seconds` and `report` are what the shell parsed from its own command line, which stays per-platform
// (Windows' argv is UTF-16).
int runSelfTest(double seconds, const std::string& report);

}  // namespace tp
#endif
