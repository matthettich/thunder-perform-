#include "host.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "audio.h"
#include "thunder/core.h"

namespace tp {
namespace {

constexpr int kScratch = 4096;   // the audio callback's own buffers: sized once, never grown on the audio thread

// ---- tiny JSON reading (the bridge's messages are flat objects: "key": value) --------------------------------------
// The engine's own event lines are produced by the core and forwarded untouched; only the UI's commands are parsed
// here, and only their few scalar fields, so no JSON library (and no allocation-heavy parser) is needed.
//
// The flatness is load-bearing, not a coincidence: findKey() matches a "key" anywhere in the line, including inside a
// string value. It is safe only because no line this scans ever holds a nested object that was not escaped first —
// engine.post's payload arrives as an escaped string (fieldString unescapes it) and is handed to the engine untouched.
const char* findKey(const std::string& s, const char* key) {
  const size_t n = std::strlen(key);
  for (size_t i = 0; i + n + 3 <= s.size(); i++) {
    if (s[i] == '"' && s.compare(i + 1, n, key) == 0 && s[i + 1 + n] == '"') {
      size_t j = i + 2 + n;
      while (j < s.size() && (s[j] == ' ' || s[j] == ':')) j++;
      return s.c_str() + j;
    }
  }
  return nullptr;
}

bool fieldString(const std::string& s, const char* key, std::string* out) {
  const char* p = findKey(s, key);
  if (!p || *p != '"') return false;
  p++;
  std::string r;
  while (*p && *p != '"') {
    if (*p == '\\' && p[1]) {
      p++;
      switch (*p) {
        case 'n': r += '\n'; break;
        case 't': r += '\t'; break;
        case 'r': r += '\r'; break;
        default: r += *p; break;
      }
      p++;
      continue;
    }
    r += *p++;
  }
  if (*p != '"') return false;
  *out = r;
  return true;
}

bool fieldNumber(const std::string& s, const char* key, double* out) {
  const char* p = findKey(s, key);
  if (!p) return false;
  char* end = nullptr;
  const double v = std::strtod(p, &end);
  if (end == p) return false;
  *out = v;
  return true;
}

std::string jsonEscape(const std::string& s) {
  std::string r;
  for (char c : s) {
    if (c == '"' || c == '\\') { r += '\\'; r += c; }
    else if (c == '\n') r += "\\n";
    else if ((unsigned char)c < 0x20) r += ' ';
    else r += c;
  }
  return r;
}

// C++17's atomic<double> has no fetch_add: a compare-exchange loop is the portable form (one audio thread adds,
// the UI thread reads). Only the meters use it.
void addAtomic(std::atomic<double>& a, double v) {
  double cur = a.load(std::memory_order_relaxed);
  while (!a.compare_exchange_weak(cur, cur + v, std::memory_order_relaxed)) {
  }
}

std::string num(double v) {
  char b[64];
  std::snprintf(b, sizeof b, "%.6g", v);
  return b;
}

}  // namespace

void routeOutputs(CueOut cue, const float* left, const float* right, const float* cueLeft, const float* cueRight, int frames,
                  int channels, float* out) {
  if (channels < 4 && cue == CueOut::Outs34) cue = CueOut::None;
  for (int i = 0; i < frames; i++, out += channels) {
    for (int c = 2; c < channels; c++) out[c] = 0.0f;
    if (cue == CueOut::Split) {
      out[0] = 0.5f * (cueLeft[i] + cueRight[i]);
      out[1] = 0.5f * (left[i] + right[i]);
      continue;
    }
    out[0] = left[i];
    out[1] = right[i];
    if (cue == CueOut::Outs34) {
      out[2] = cueLeft[i];
      out[3] = cueRight[i];
    }
  }
}

HostCore::HostCore(HostOptions options) : options_(std::move(options)) {
  block_ = options_.blockFrames > 0 ? options_.blockFrames : 256;
  left_.assign(kScratch, 0.0f);
  right_.assign(kScratch, 0.0f);
  cueLeft_.assign(kScratch, 0.0f);
  cueRight_.assign(kScratch, 0.0f);
}

HostCore::~HostCore() { stop(); }

bool HostCore::start(std::string* error) {
  std::lock_guard<std::mutex> lock(mu_);
  if (running_.load()) return true;
  if (!out_) out_ = options_.nullAudio ? makeNullAudioOut() : makeDeviceAudioOut();
  if (!out_) {
    if (error) *error = "this build has no audio backend for this platform (use --null-audio)";
    return false;
  }
  int rate = 0;
  if (!out_->open(options_.sampleRate, block_, &HostCore::audioCallback, this, &rate, error)) {
    out_.reset();
    return false;
  }
  if (rate <= 0) rate = 48000;
  thunder_core* core = thunder_create(rate, std::max(block_, 1));
  if (!core) {
    out_->close();
    out_.reset();
    if (error) *error = "the engine refused to start at " + std::to_string(rate) + " Hz";
    return false;
  }
  core_.store(core, std::memory_order_release);
  sampleRate_.store(rate, std::memory_order_release);
  frames_.store(0);
  playing_.store(false, std::memory_order_relaxed);   // a fresh engine: whatever played before is gone
  resetMeters();
  helloPending_ = true;
  running_.store(true, std::memory_order_release);
  return true;
}

bool HostCore::reopenOutput() {
  std::lock_guard<std::mutex> lock(mu_);
  if (!running_.load() || !out_) return false;
  out_->close();   // joins the audio thread: the engine is not touched by two
  if (brokenForTest_) return false;
  int rate = 0;
  std::string why;
  return out_->open(sampleRate_.load(), block_, &HostCore::audioCallback, this, &rate, &why);
}

void HostCore::closeOutputForTest(bool forGood) {
  std::lock_guard<std::mutex> lock(mu_);
  brokenForTest_ = forGood;
  if (out_) out_->close();
}

bool HostCore::revive() {
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (!running_.load() || !out_ || out_->alive()) return false;
  }
  return reopenOutput();
}

void HostCore::stop() {
  std::lock_guard<std::mutex> lock(mu_);
  brokenForTest_ = false;
  running_.store(false, std::memory_order_release);
  playing_.store(false, std::memory_order_relaxed);
  if (out_) {
    out_->close();   // stops the audio thread: no callback can be in flight after this
    out_.reset();
  }
  if (thunder_core* core = core_.exchange(nullptr, std::memory_order_acq_rel)) thunder_destroy(core);
  // The counters describe a window that no longer exists: a stopped host has rendered no frames, and `stats` after
  // `audio.stop` must not keep reporting the last session's (review finding #16). `helloPending_` is re-armed by the
  // next start(), where a fresh hello belongs.
  frames_.store(0, std::memory_order_relaxed);
  sampleRate_.store(0, std::memory_order_release);
  channels_.store(0, std::memory_order_release);
  resetMeters();
}

// THE AUDIO THREAD. No allocation, no locks, no I/O: the engine renders into the scratch pair, the host
// interleaves it into the device's buffer and keeps the meters (atomics).
void HostCore::audioCallback(float* interleaved, int frames, int channels, void* user) {
  static_cast<HostCore*>(user)->onAudio(interleaved, frames, channels);
}

void HostCore::onAudio(float* interleaved, int frames, int channels) {
  channels_.store(channels, std::memory_order_release);
  // One acquire load for the whole callback: the engine cannot be swapped out from under it (stop() closes the output
  // first, which joins this thread), and reading it atomically is what makes that true by construction.
  thunder_core* core = core_.load(std::memory_order_acquire);
  if (!core || frames <= 0) {
    if (frames > 0) std::memset(interleaved, 0, sizeof(float) * (size_t)channels * (size_t)frames);
    return;
  }
  // The block's first frame on the host's timeline: what the session's clock and the engine's `at` both name. Read
  // before the counter moves, so a sink that advances a transport by `frames` stays on the same timeline as `frames()`.
  const int64_t blockStart = frames_.load(std::memory_order_relaxed);
  const auto began = std::chrono::steady_clock::now();   // what this callback costs (noteLoad)

  // The session's clock comes FIRST: a launch's pad start names a frame of this block, so the engine's own render of
  // this block has to know about it already (docs/ARCHITECTURE.md, "The session in the host"). Nothing here reads the
  // engine's output, so the sink does not care where in the callback it runs.
  if (BlockSink* sink = sink_.load(std::memory_order_acquire)) sink->onBlock(blockStart, frames);

  // The engine whose pads the grid starts: rendered on the same frames, added to the test core's output.
  PadRender* pads = padRender_.load(std::memory_order_acquire);
  CueRender* cue = cueRender_.load(std::memory_order_acquire);
  const CueOut cueOut = cueOut_.load(std::memory_order_acquire);
  double ss = 0.0;
  float pk = 0.0f;
  for (int done = 0; done < frames;) {
    const int n = std::min(frames - done, kScratch);
    thunder_process(core, left_.data(), right_.data(), n);
    if (pads) pads->renderPads(blockStart + done, n, left_.data(), right_.data());
    if (cue) cue->renderCue(n, cueLeft_.data(), cueRight_.data());   // silence when there is none; its clock runs on either way
    routeOutputs(cueOut, left_.data(), right_.data(), cueLeft_.data(), cueRight_.data(), n, channels,
                 interleaved + (size_t)done * (size_t)channels);
    for (int i = 0; i < n; i++) {
      const float l = left_[i], r = right_[i];   // the meters are the mix's, wherever it goes
      ss += (double)l * l + (double)r * r;
      const float a = std::fabs(l) > std::fabs(r) ? std::fabs(l) : std::fabs(r);
      if (a > pk) pk = a;
    }
    done += n;
  }
  addAtomic(sumSquares_, ss);
  float seen = peak_.load(std::memory_order_relaxed);
  while (pk > seen && !peak_.compare_exchange_weak(seen, pk, std::memory_order_relaxed)) {
  }
  frames_.fetch_add(frames, std::memory_order_relaxed);
  windowFrames_.fetch_add(frames, std::memory_order_relaxed);
  noteLoad(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - began).count(), frames);
}

void HostCore::noteLoad(int64_t ns, int frames) {
  const int rate = sampleRate_.load(std::memory_order_relaxed);
  if (rate <= 0 || frames <= 0) return;
  const float share = (float)((double)ns * (double)rate / ((double)frames * 1e9));
  loadNs_.fetch_add(ns, std::memory_order_relaxed);
  loadFrames_.fetch_add(frames, std::memory_order_relaxed);
  if (share > 1.0f) loadLate_.fetch_add(1, std::memory_order_relaxed);
  float worst = loadWorst_.load(std::memory_order_relaxed);
  while (share > worst && !loadWorst_.compare_exchange_weak(worst, share, std::memory_order_relaxed)) {
  }
}

// (a block that lands between two exchanges is split over two reads: one block, far below what is shown)
HostCore::Load HostCore::takeLoad() {
  Load l;
  l.ns = loadNs_.exchange(0, std::memory_order_relaxed);
  l.frames = loadFrames_.exchange(0, std::memory_order_relaxed);
  l.late = loadLate_.exchange(0, std::memory_order_relaxed);
  l.worst = loadWorst_.exchange(0.0f, std::memory_order_relaxed);
  return l;
}

void HostCore::resetMeters() {
  peak_.store(0.0f, std::memory_order_relaxed);
  sumSquares_.store(0.0, std::memory_order_relaxed);
  windowFrames_.store(0, std::memory_order_relaxed);
  takeLoad();
}

void HostCore::takeWindow(double* sumSquares, int64_t* windowFrames) {
  // Both counters belong to one window and are exchanged in one go. A callback that lands between the two exchanges
  // puts its frames in the next window and its energy in this one, or the other way round: the worst error is one
  // callback's worth of frames, far below a meter's resolution, and the alternatives (a lock, or a 128-bit atomic for
  // a 96-bit window) are worse on the audio thread.
  *windowFrames = windowFrames_.exchange(0, std::memory_order_relaxed);
  *sumSquares = sumSquares_.exchange(0.0, std::memory_order_relaxed);
}

float HostCore::takePeak() { return peak_.exchange(0.0f, std::memory_order_relaxed); }

std::string HostCore::helloLine() const {
  return "{\"t\":\"hello\",\"app\":\"thunder-perform\",\"phase\":0,\"platform\":\"" + jsonEscape(options_.platform) +
         "\",\"sr\":" + std::to_string(sampleRate_.load()) + ",\"block\":" + std::to_string(block_) +
         ",\"engine\":\"thunder_core\",\"enginePin\":\"" + jsonEscape(options_.enginePin) + "\"}";
}

std::string HostCore::enginePost(const std::string& json) {
  // Serialised against start/stop/drain and against a second caller: the engine's command ring has one producer and
  // its event ring one consumer, and `mu_` is what makes that true even if the UI is ever split over two threads
  // (review finding #10). It is the UI thread's lock: the audio thread never takes it.
  std::lock_guard<std::mutex> lock(mu_);
  thunder_core* core = core_.load(std::memory_order_acquire);
  if (!core) return "{\"t\":\"error\",\"message\":\"the engine is not running (send audio.start first)\"}";
  if (!thunder_post(core, json.data(), (int)json.size())) {
    return "{\"t\":\"error\",\"message\":\"the engine refused the command: " + jsonEscape(json) + "\"}";
  }
  return std::string();
}

std::string HostCore::handle(const std::string& command) {
  std::string type;
  if (!fieldString(command, "t", &type)) return "{\"t\":\"error\",\"message\":\"a command needs a \\\"t\\\"\"}";

  // One engine command, forwarded as it is (the engine's own API, docs/CORE-BRIDGE.md).
  if (type == "engine.post") {
    std::string inner;
    if (!fieldString(command, "json", &inner)) return "{\"t\":\"error\",\"message\":\"engine.post needs a \\\"json\\\" string\"}";
    return enginePost(inner);
  }

  if (type == "audio.start") {
    std::string err;
    if (!start(&err)) return "{\"t\":\"error\",\"message\":\"" + jsonEscape(err) + "\"}";
    return "{\"t\":\"audio\",\"ok\":true,\"sr\":" + std::to_string(sampleRate()) + "}";
  }
  if (type == "audio.stop") {
    stop();
    return "{\"t\":\"audio\",\"ok\":false,\"sr\":0}";
  }
  if (type == "ping") {
    return "{\"t\":\"pong\",\"frames\":" + std::to_string(frames()) + ",\"running\":" + (running() ? "true" : "false") + "}";
  }
  if (type == "stats") {
    // The RMS is over the window whose energy we just exchanged, never over the app's lifetime: the two counters are
    // read and reset together (review finding #2).
    double ss = 0.0;
    int64_t window = 0;
    takeWindow(&ss, &window);
    const double rms = window > 0 ? std::sqrt(ss / ((double)window * 2.0)) : 0.0;
    return "{\"t\":\"stats\",\"sr\":" + std::to_string(sampleRate()) + ",\"frames\":" + std::to_string(frames()) +
           ",\"peak\":" + num(takePeak()) + ",\"rms\":" + num(rms) +
           ",\"playing\":" + (playing_.load(std::memory_order_relaxed) ? "true" : "false") + "}";
  }
  if (type == "test.play" || type == "test.stop" || type == "bpm") {
    if (!running()) return "{\"t\":\"error\",\"message\":\"the engine is not running (send audio.start first)\"}";
    std::string line;
    if (type == "test.stop") {
      line = "{\"t\":\"stop\"}";
    } else {
      double bpm = 120.0;
      fieldNumber(command, "bpm", &bpm);
      if (!(bpm >= 20.0 && bpm <= 400.0)) bpm = 120.0;
      line = "{\"t\":\"" + std::string(type == "bpm" ? "bpm" : "play") + "\",\"v\":" + num(bpm) + "}";
    }
    const std::string refused = enginePost(line);
    if (!refused.empty()) return refused;
    if (type == "test.play") playing_.store(true, std::memory_order_relaxed);
    else if (type == "test.stop") playing_.store(false, std::memory_order_relaxed);
    return "{\"t\":\"ack\",\"for\":\"" + jsonEscape(type) + "\"}";
  }
  return "{\"t\":\"error\",\"message\":\"unknown command: " + jsonEscape(type) + "\"}";
}

std::string HostCore::drain() {
  std::lock_guard<std::mutex> lock(mu_);
  std::string out;
  if (helloPending_) {
    out += helloLine();
    out += '\n';
    helloPending_ = false;
  }
  if (thunder_core* core = core_.load(std::memory_order_acquire)) {
    char e[512];
    for (int i = 0; i < 256; i++) {
      const int n = thunder_poll(core, e, (int)sizeof e);
      if (n <= 0) break;
      out.append(e, (size_t)n);
      out += '\n';
    }
  }
  return out;
}

// ---- the headless proof -------------------------------------------------------------------------------------------
// The engine pointer is read on the audio thread: that only works without a lock if the atomic is lock-free, on every
// target this app has. If a port ever breaks that, this line is where the build says so.
static_assert(std::atomic<thunder_core*>::is_always_lock_free && std::atomic<BlockSink*>::is_always_lock_free &&
                  std::atomic<PadRender*>::is_always_lock_free,
              "the audio thread reads the engine and the renderer pointers without a lock");

HostCore::ToneResult HostCore::selfTest(double seconds) {
  ToneResult r;
  if (seconds < 0.2) seconds = 0.2;
  HostOptions o;
  o.nullAudio = true;   // the same callback, a real-time clock, no sound card: what CI has
  o.platform = "selftest";
  HostCore host(o);
  std::string err;
  if (!host.start(&err)) {
    r.error = err;
    return r;
  }
  r.sampleRate = host.sampleRate();
  host.resetMeters();
  const std::string ack = host.handle("{\"t\":\"test.play\",\"bpm\":120}");
  if (jsonString(ack, "t") == "error") {
    r.error = ack;
    host.stop();
    return r;
  }
  std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
  double ss = 0.0;
  int64_t windowed = 0;
  host.takeWindow(&ss, &windowed);   // the tone's own window, not all the frames since start
  r.frames = windowed;
  r.peak = host.takePeak();
  r.rms = windowed > 0 ? std::sqrt(ss / ((double)windowed * 2.0)) : 0.0;

  host.handle("{\"t\":\"test.stop\"}");
  std::this_thread::sleep_for(std::chrono::milliseconds(300));   // the click's tail (20 ms) and the last block
  host.resetMeters();
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  host.takeWindow(&ss, &windowed);
  // The denominator is the silence window (review finding #3): dividing by the frames since start would understate a
  // non-silent tail by roughly silence_frames / total_frames, and the gate that is supposed to catch it would pass.
  r.silenceRms = windowed > 0 ? std::sqrt(ss / ((double)windowed * 2.0)) : -1.0;
  host.stop();

  r.ok = r.frames > 0 && r.rms > 0.005 && r.peak > 0.02 && r.silenceRms >= 0.0 && r.silenceRms < 1e-6;
  if (!r.ok && r.error.empty()) r.error = "the engine did not play a tone (or did not stop)";
  return r;
}

// ---- the report the desktop shells print (and write to `--report FILE`) -------------------------------------------
std::string toneJson(const HostCore::ToneResult& r) {
  char numbers[192];
  std::snprintf(numbers, sizeof numbers, "\"ok\":%s,\"rms\":%.6f,\"peak\":%.6f,\"silenceRms\":%.9f,\"frames\":%lld,\"sr\":%d",
                r.ok ? "true" : "false", r.rms, r.peak, r.silenceRms, (long long)r.frames, r.sampleRate);
  // The error is the engine's own text and can hold quotes (an ack, a refusal), so it is escaped like every other
  // string the host emits (review finding #4). Built as a string, not with one snprintf, so an escaped error can never
  // be cut off mid-escape into invalid JSON.
  return std::string("{") + numbers + ",\"error\":\"" + jsonEscape(r.error) + "\"}";
}

bool writeReport(const std::string& path, const std::string& text) {
  if (path.empty()) return true;   // no report was asked for
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return false;
  const bool written = std::fwrite(text.data(), 1, text.size(), f) == text.size();
  const bool closed = std::fclose(f) == 0;   // a full disk shows up here, not in fwrite
  return written && closed;
}

std::string jsonString(const std::string& line, const char* key) {
  std::string value;
  return fieldString(line, key, &value) ? value : std::string();
}

int runSelfTest(double seconds, const std::string& report) {
  const HostCore::ToneResult result = HostCore::selfTest(seconds);
  const std::string json = toneJson(result);
  std::printf("SELFTEST %s\n%s\n", result.ok ? "PASS" : "FAIL", json.c_str());
  const bool wrote = writeReport(report, json + "\n");
  if (!wrote) std::fprintf(stderr, "SELFTEST: could not write the report to %s\n", report.c_str());
  return result.ok && wrote ? 0 : 1;
}

}  // namespace tp
