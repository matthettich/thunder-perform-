#include "host.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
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

HostCore::HostCore(HostOptions options) : options_(std::move(options)) {
  block_ = options_.blockFrames > 0 ? options_.blockFrames : 256;
  left_.assign(kScratch, 0.0f);
  right_.assign(kScratch, 0.0f);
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
  core_ = thunder_create(rate, std::max(block_, 1));
  if (!core_) {
    out_->close();
    out_.reset();
    if (error) *error = "the engine refused to start at " + std::to_string(rate) + " Hz";
    return false;
  }
  sampleRate_.store(rate, std::memory_order_release);
  frames_.store(0);
  playing_.store(false, std::memory_order_relaxed);   // a fresh engine: whatever played before is gone
  resetMeters();
  helloPending_ = true;
  running_.store(true, std::memory_order_release);
  return true;
}

void HostCore::stop() {
  std::lock_guard<std::mutex> lock(mu_);
  running_.store(false, std::memory_order_release);
  playing_.store(false, std::memory_order_relaxed);
  if (out_) {
    out_->close();   // stops the audio thread: no callback can be in flight after this
    out_.reset();
  }
  if (core_) {
    thunder_destroy(core_);
    core_ = nullptr;
  }
}

// THE AUDIO THREAD. No allocation, no locks, no I/O: the engine renders into the scratch pair, the host
// interleaves it into the device's buffer and keeps the meters (atomics).
void HostCore::audioCallback(float* interleaved, int frames, void* user) {
  static_cast<HostCore*>(user)->onAudio(interleaved, frames);
}

void HostCore::onAudio(float* interleaved, int frames) {
  if (!core_ || frames <= 0) {
    if (frames > 0) std::memset(interleaved, 0, sizeof(float) * 2 * (size_t)frames);
    return;
  }
  double ss = 0.0;
  float pk = 0.0f;
  for (int done = 0; done < frames;) {
    const int n = std::min(frames - done, kScratch);
    thunder_process(core_, left_.data(), right_.data(), n);
    for (int i = 0; i < n; i++) {
      const float l = left_[i], r = right_[i];
      interleaved[2 * (done + i)] = l;
      interleaved[2 * (done + i) + 1] = r;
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
}

void HostCore::resetMeters() {
  peak_.store(0.0f, std::memory_order_relaxed);
  sumSquares_.store(0.0, std::memory_order_relaxed);
}

float HostCore::takePeak() { return peak_.exchange(0.0f, std::memory_order_relaxed); }

std::string HostCore::helloLine() const {
  return "{\"t\":\"hello\",\"app\":\"thunder-perform\",\"phase\":0,\"platform\":\"" + jsonEscape(options_.platform) +
         "\",\"sr\":" + std::to_string(sampleRate_.load()) + ",\"block\":" + std::to_string(block_) +
         ",\"engine\":\"thunder_core\",\"enginePin\":\"" + jsonEscape(options_.enginePin) + "\"}";
}

std::string HostCore::enginePost(const std::string& json) {
  if (!core_) return "{\"t\":\"error\",\"message\":\"the engine is not running (send audio.start first)\"}";
  if (!thunder_post(core_, json.data(), (int)json.size())) {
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
    const int64_t rendered = frames();
    const double ss = sumSquares_.exchange(0.0, std::memory_order_relaxed);
    const double rms = rendered > 0 ? std::sqrt(ss / ((double)rendered * 2.0)) : 0.0;
    return "{\"t\":\"stats\",\"sr\":" + std::to_string(sampleRate()) + ",\"frames\":" + std::to_string(rendered) +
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
  for (const std::string& line : pending_) {
    out += line;
    out += '\n';
  }
  pending_.clear();
  if (core_) {
    char e[512];
    for (int i = 0; i < 256; i++) {
      const int n = thunder_poll(core_, e, (int)sizeof e);
      if (n <= 0) break;
      out.append(e, (size_t)n);
      out += '\n';
    }
  }
  return out;
}

// ---- the headless proof -------------------------------------------------------------------------------------------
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
  r.frames = host.frames();
  r.peak = host.takePeak();
  const double ss = host.sumSquares_.exchange(0.0, std::memory_order_relaxed);
  r.rms = r.frames > 0 ? std::sqrt(ss / ((double)r.frames * 2.0)) : 0.0;

  host.handle("{\"t\":\"test.stop\"}");
  std::this_thread::sleep_for(std::chrono::milliseconds(300));   // the click's tail (20 ms) and the last block
  host.resetMeters();
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  const double silenceFrames = (double)host.frames();
  const double silenceSs = host.sumSquares_.exchange(0.0, std::memory_order_relaxed);
  r.silenceRms = silenceFrames > 0 ? std::sqrt(silenceSs / (silenceFrames * 2.0)) : -1.0;
  host.stop();

  r.ok = r.frames > 0 && r.rms > 0.005 && r.peak > 0.02 && r.silenceRms >= 0.0 && r.silenceRms < 1e-6;
  if (!r.ok && r.error.empty()) r.error = "the engine did not play a tone (or did not stop)";
  return r;
}

// ---- the report the desktop shells print (and write to `--report FILE`) -------------------------------------------
std::string toneJson(const HostCore::ToneResult& r) {
  char b[512];
  std::snprintf(b, sizeof b,
                "{\"ok\":%s,\"rms\":%.6f,\"peak\":%.6f,\"silenceRms\":%.9f,\"frames\":%lld,\"sr\":%d,\"error\":\"%s\"}",
                r.ok ? "true" : "false", r.rms, r.peak, r.silenceRms, (long long)r.frames, r.sampleRate,
                r.error.c_str());
  return b;
}

void writeReport(const std::string& path, const std::string& text) {
  if (path.empty()) return;
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return;
  std::fwrite(text.data(), 1, text.size(), f);
  std::fclose(f);
}

std::string jsonString(const std::string& line, const char* key) {
  std::string value;
  return fieldString(line, key, &value) ? value : std::string();
}

int runSelfTest(double seconds, const std::string& report) {
  const HostCore::ToneResult result = HostCore::selfTest(seconds);
  const std::string json = toneJson(result);
  std::printf("SELFTEST %s\n%s\n", result.ok ? "PASS" : "FAIL", json.c_str());
  writeReport(report, json + "\n");
  return result.ok ? 0 : 1;
}

}  // namespace tp
