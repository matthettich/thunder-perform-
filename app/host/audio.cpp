// miniaudio (MIT-0 / public domain, vendored by the engine submodule at io/vendor/miniaudio) is the device layer
// on every platform, exactly as in Thunder Plus's own native hosts: AAudio on Android, WASAPI on Windows,
// CoreAudio on the Mac. One implementation file, one backend compiled in per platform.
#include "audio.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <thread>
#include <vector>

#ifndef TP_MINIAUDIO_NO_BACKEND
#define MA_IMPLEMENTATION
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_ENABLE_ONLY_SPECIFIC_BACKENDS
#if defined(__ANDROID__)
#define MA_ENABLE_AAUDIO
#elif defined(_WIN32)
#define MA_ENABLE_WASAPI
#elif defined(__APPLE__)
#define MA_ENABLE_COREAUDIO
#else
#define TP_MINIAUDIO_NO_BACKEND 1
#endif
#endif

#if !defined(TP_MINIAUDIO_NO_BACKEND)
#include "miniaudio.h"
#endif

namespace tp {
namespace {

// ---- null output: a real-time pacing thread, no device ------------------------------------------------------------------
class NullAudioOut final : public AudioOut {
 public:
  ~NullAudioOut() override { close(); }

  bool open(int sampleRate, int blockFrames, Callback cb, void* user, int* outRate, std::string* error) override {
    if (running_) {
      // A second open used to return false with no message, so the host reported "this build has no audio backend"
      // (review finding #15).
      if (error) *error = "the null audio output is already open";
      return false;
    }
    rate_ = sampleRate > 0 ? sampleRate : 48000;
    block_ = blockFrames > 0 ? blockFrames : 256;
    cb_ = cb;
    user_ = user;
    buf_.assign((size_t)block_ * 2, 0.0f);
    running_ = true;
    thread_ = std::thread([this] { loop(); });
    if (outRate) *outRate = rate_;
    return true;
  }

  void close() override {
    running_ = false;
    if (thread_.joinable()) thread_.join();
    cb_ = nullptr;
    user_ = nullptr;
  }

 private:
  // The whole point: the engine is called at the device's pace, on one thread, with no allocation in the loop.
  void loop() {
    using clock = std::chrono::steady_clock;
    const auto start = clock::now();
    int64_t done = 0;
    while (running_) {
      if (cb_) cb_(buf_.data(), block_, 2, user_);
      done += block_;
      const auto due = start + std::chrono::nanoseconds((int64_t)((double)done / (double)rate_ * 1e9));
      // A null clock keeps its own time: if this thread is descheduled for a while it renders the blocks it missed as
      // fast as it can rather than pretending the gap did not happen (a real device would have dropped them). That is
      // the honest choice for a backend used by CI and headless tests; it is not a load assumption for the app.
      std::this_thread::sleep_until(due);
    }
  }

  int rate_ = 48000, block_ = 256;
  Callback cb_ = nullptr;
  void* user_ = nullptr;
  std::vector<float> buf_;
  std::atomic<bool> running_{false};
  std::thread thread_;
};

#if !defined(TP_MINIAUDIO_NO_BACKEND)
// ---- the device, through miniaudio -------------------------------------------------------------------------------------
class DeviceAudioOut final : public AudioOut {
 public:
  ~DeviceAudioOut() override { close(); }

  bool open(int sampleRate, int blockFrames, Callback cb, void* user, int* outRate, std::string* error) override {
    if (open_) {
      if (error) *error = "the output is already open";
      return false;
    }
    cb_ = cb;
    user_ = user;
    ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
    cfg.playback.format = ma_format_f32;
    // On a desktop, every output the device has: the cue goes to 3 / 4 of an interface. The phone asks for stereo, which
    // is what Android mixes to whatever is plugged in.
#if defined(__ANDROID__)
    cfg.playback.channels = 2;
#else
    cfg.playback.channels = 0;
#endif
    cfg.sampleRate = sampleRate > 0 ? (ma_uint32)sampleRate : 0;   // 0: the device's own rate
    cfg.periodSizeInFrames = blockFrames > 0 ? (ma_uint32)blockFrames : 0;
    cfg.dataCallback = &DeviceAudioOut::data;
    cfg.pUserData = this;
    cfg.performanceProfile = ma_performance_profile_low_latency;
#if defined(__ANDROID__)
    cfg.aaudio.usage = ma_aaudio_usage_media;
#endif
    ma_result r = ma_device_init(nullptr, &cfg, &dev_);
    if (r != MA_SUCCESS) {
      if (error) *error = std::string("ma_device_init failed: ") + ma_result_description(r);
      return false;
    }
    if (dev_.playback.channels < 2) {   // a mono device: let miniaudio fold the pair down
      ma_device_uninit(&dev_);
      cfg.playback.channels = 2;
      r = ma_device_init(nullptr, &cfg, &dev_);
      if (r != MA_SUCCESS) {
        if (error) *error = std::string("ma_device_init failed: ") + ma_result_description(r);
        return false;
      }
    }
    open_ = true;
    r = ma_device_start(&dev_);
    if (r != MA_SUCCESS) {
      if (error) *error = std::string("ma_device_start failed: ") + ma_result_description(r);
      ma_device_uninit(&dev_);
      open_ = false;
      return false;
    }
    if (outRate) *outRate = (int)dev_.sampleRate;
    return true;
  }

  // miniaudio opens a disconnected AAudio stream again by itself; when that fails it stops the device.
  bool alive() const override { return open_ && ma_device_get_state(&dev_) != ma_device_state_stopped; }

  void close() override {
    if (!open_) return;
    ma_device_uninit(&dev_);   // stops the callback
    open_ = false;
  }

 private:
  // THE AUDIO THREAD: one call into the host (which calls thunder_process and measures the peak).
  static void data(ma_device* d, void* out, const void*, ma_uint32 frames) {
    DeviceAudioOut* self = static_cast<DeviceAudioOut*>(d->pUserData);
    if (self->cb_) self->cb_(static_cast<float*>(out), (int)frames, (int)d->playback.channels, self->user_);
  }

  ma_device dev_{};
  bool open_ = false;
  Callback cb_ = nullptr;
  void* user_ = nullptr;
};
#endif

}  // namespace

std::unique_ptr<AudioOut> makeNullAudioOut() { return std::unique_ptr<AudioOut>(new NullAudioOut()); }

std::unique_ptr<AudioOut> makeDeviceAudioOut() {
#if defined(TP_MINIAUDIO_NO_BACKEND)
  return nullptr;
#else
  return std::unique_ptr<AudioOut>(new DeviceAudioOut());
#endif
}

}  // namespace tp
