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

// A per-block observer on the audio thread: the clock the session's transport and launcher run on. Called once per
// device callback, with the callback's first frame on the host's timeline and its length, after the engine has
// rendered and before the meters are published. It runs in the device callback, so it may not allocate, lock, wait,
// log or do I/O — the same rules as the engine itself (docs/ARCHITECTURE.md, "The threads").
//
// Installed before start() and replaced only with the audio stopped; the pointer crosses threads as an atomic, so a
// callback that is already in flight finishes against the old one.
class BlockSink {
 public:
  virtual ~BlockSink() = default;
  virtual void onBlock(int64_t blockStart, int frames) = 0;
};

// A second renderer in the same callback, on the same host frames: the engine's live host, whose pads the grid starts
// (`app/perform`, class EnginePads). It is called AFTER the test core has rendered, into the same two arrays, and ADDS
// to them. It runs in the device callback: no allocation, no lock, no wait, no logging. Installed before start() and
// removed with the audio stopped, like the block sink.
class PadRender {
 public:
  virtual ~PadRender() = default;
  virtual void renderPads(int64_t blockStart, int frames, float* left, float* right) = 0;
};

// The headphones' renderer, in the same callback: it WRITES `frames` frames of the cue. The same rules as PadRender's.
class CueRender {
 public:
  virtual ~CueRender() = default;
  virtual void renderCue(int frames, float* left, float* right) = 0;
};

// Where the cue goes. Split: left is the cue and right is the mix, both mono, for a splitter cable on a stereo output.
// Outs34: the mix stays on 1 / 2 and the cue is on 3 / 4.
enum class CueOut { None, Split, Outs34 };

// One block to the device's channels; those that carry nothing are silent. Outs34 on fewer than four is None.
void routeOutputs(CueOut cue, const float* left, const float* right, const float* cueLeft, const float* cueRight, int frames,
                  int channels, float* interleaved);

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
  // UI thread. Opens the output again under a running host: the engine, the frame count and what plays stay, at the rate
  // they were made for. revive() does it only for an output that has died. True when it was opened.
  bool reopenOutput();
  bool revive();
  // An output that asks for nothing any more, under a host that runs; `forGood`: nor can one be opened again until
  // mendOutputForTest().
  void closeOutputForTest(bool forGood = false);
  void mendOutputForTest() { brokenForTest_ = false; }
  bool running() const { return running_.load(std::memory_order_acquire); }

  int sampleRate() const { return sampleRate_.load(std::memory_order_acquire); }
  int blockFrames() const { return block_; }
  const HostOptions& options() const { return options_; }

  // The audio thread's per-block sink (see BlockSink). nullptr removes it. Call with the audio stopped when the sink
  // object is about to go away; a sink that outlives the host is the caller's business.
  void setBlockSink(BlockSink* sink) { sink_.store(sink, std::memory_order_release); }
  BlockSink* blockSink() const { return sink_.load(std::memory_order_acquire); }

  // The engine whose pads the grid starts (see PadRender). nullptr removes it. Call with the audio stopped when the
  // renderer object is about to go away: the callback never waits for one that is already inside renderPads().
  void setPadRender(PadRender* render) { padRender_.store(render, std::memory_order_release); }
  PadRender* padRender() const { return padRender_.load(std::memory_order_acquire); }

  void setCueRender(CueRender* render) { cueRender_.store(render, std::memory_order_release); }   // as setPadRender
  void setCueOut(CueOut out) { cueOut_.store(out, std::memory_order_release); }   // any time
  CueOut cueOut() const { return cueOut_.load(std::memory_order_acquire); }
  int outputChannels() const { return channels_.load(std::memory_order_acquire); }   // the device's, 0 before its first block

  // UI thread, a UI -> host message: one JSON object with a "t" (see docs/CORE-BRIDGE.md).
  // Returns the reply line ("" when the command needs no reply). One thread (the window's) is the contract: replies
  // and the event log are not ordered between callers. The calls that reach the engine are serialised by `mu_` as a
  // safety net, but `handle()` is not meant to be called from two threads at once.
  std::string handle(const std::string& command);

  // UI thread, host -> UI: every event and reply since the last call, one JSON object per line.
  // Sends the `hello` line first (once), so the UI learns the host's platform, rate and version.
  std::string drain();

  // UI thread, ~30 Hz: the peak of the audio the engine has produced since the last read (linear).
  float takePeak();
  int64_t frames() const { return frames_.load(std::memory_order_relaxed); }

  // What the audio callbacks cost since the last takeLoad(), read and reset (the phone's speed test). A block's own
  // time is its frames at the device's rate; `worst` is the largest share of it one block took, `late` the blocks that
  // took longer than it.
  struct Load {
    int64_t ns = 0, frames = 0, late = 0;
    double worst = 0.0;
  };
  Load takeLoad();
  // The callback's (atomics only); public so a test can check the sums.
  void noteLoad(int64_t ns, int frames);

  // The meter window: the sum of squares and the number of frames it was measured over, read and reset together, so
  // an RMS is `sqrt(sumSquares / (frames * 2))` over one window and not over the app's lifetime. Used by `stats` and
  // by the selftest's tone and silence measurements; public so a test can check the two counters belong together.
  void takeWindow(double* sumSquares, int64_t* frames);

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
  std::atomic<bool> brokenForTest_{false};
  static void audioCallback(float* interleaved, int frames, int channels, void* user);
  void onAudio(float* interleaved, int frames, int channels);
  void resetMeters();
  std::string enginePost(const std::string& json);
  std::string helloLine() const;

  HostOptions options_;
  std::unique_ptr<AudioOut> out_;
  // The engine pointer crosses threads: start() stores it (release), the audio callback loads it (acquire). An atomic
  // rather than a plain pointer so the first callback cannot read a half-published value, and the guarantee does not
  // rest on miniaudio's stop semantics (docs/ARCHITECTURE.md, "The threads"). Lock-free: asserted in host.cpp.
  std::atomic<thunder_core*> core_{nullptr};
  std::atomic<BlockSink*> sink_{nullptr};
  std::atomic<PadRender*> padRender_{nullptr};
  std::atomic<CueRender*> cueRender_{nullptr};
  std::atomic<CueOut> cueOut_{CueOut::None};
  std::atomic<int> channels_{0};
  std::atomic<bool> running_{false};
  // The engine's test tone: set by test.play/test.stop, cleared when the audio stops. This is what `stats` reports
  // as "playing" — not `running_`, which only says the output is open.
  std::atomic<bool> playing_{false};
  std::atomic<int> sampleRate_{0};
  int block_ = 256;

  // audio thread -> UI (atomics only on the audio thread)
  std::atomic<int64_t> frames_{0};          // since start(), for the UI and `ping`
  std::atomic<float> peak_{0.0f};
  std::atomic<double> sumSquares_{0.0};     // since the last takeWindow()
  std::atomic<int64_t> windowFrames_{0};    // frames in that same window: the RMS's denominator
  std::atomic<int64_t> loadNs_{0}, loadFrames_{0}, loadLate_{0};   // since the last takeLoad()
  std::atomic<float> loadWorst_{0.0f};

  std::vector<float> left_, right_, cueLeft_, cueRight_;   // the audio thread's scratch, sized before the device opens and never resized after

  // UI thread only
  std::mutex mu_;
  bool helloPending_ = true;
};

// The value of one string field in a bridge line, "" when the line has no such field (or it is not a string).
// The bridge's messages are flat objects with a "t", so this is a scan rather than a parser; it is the host's own
// scanner, shared with the UI so both read a line the same way (spaces after the colon are fine either way).
std::string jsonString(const std::string& line, const char* key);

// The `--selftest` report: the tone's result as the one line of JSON every desktop shell prints, and the write to
// `--report FILE`. Defined once here, in host.cpp, so Linux, Windows and Mac produce the same report. The error text
// is escaped, so a quote in the engine's refusal cannot break the JSON CI parses.
std::string toneJson(const HostCore::ToneResult& result);
// Writes the report. False when the file could not be written (or closed): a caller that was asked for a report has
// not done its job, and CI would otherwise read a missing or stale file and be none the wiser. An empty path is not
// a report request and succeeds.
bool writeReport(const std::string& path, const std::string& text);

// The desktop shells' headless run: measure the tone, print and (with `report`) write it, and return the process
// exit code. `seconds` and `report` are what the shell parsed from its own command line, which stays per-platform
// (Windows' argv is UTF-16).
int runSelfTest(double seconds, const std::string& report);

}  // namespace tp
#endif
