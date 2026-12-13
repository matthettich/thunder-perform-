// The app's pad output: see perform.h for the contract. This is the one place a `PadEvent` becomes an engine call, and
// the engine's audio is rendered by the host's callback on the same frames (HostCore::setPadRender).
//
// The engine is the live host of the engine submodule (thunder-plus/native/core/include/thunder/live.h,
// thunder_live_*). A clip is a pad: the launcher's clip index is the pad index, so `thunder_live_pad_start(track, clip,
// frame, offset)` is exactly the event. Nothing here resamples, re-times or re-orders an event: the launcher already
// decided the frame, and the engine takes a host frame.
#include <algorithm>
#include <cstring>

#include "perform.h"
#include "thunder/live.h"

namespace tp {
namespace perform {

EnginePads::EnginePads(HostCore& host) : host_(host) {}

EnginePads::~EnginePads() { close(); }

bool EnginePads::open(int sampleRate, std::string* error) {
  const int rate = sampleRate > 0 ? sampleRate : 48000;
  if (live_) {
    if (rate == rate_) return true;
    if (error) *error = "the pad engine runs at " + std::to_string(rate_) + " Hz: stop the audio before another rate";
    return false;
  }
  thunder_live_opts o;
  std::memset(&o, 0, sizeof o);
  o.size = (uint32_t)sizeof o;
  o.sample_rate = (double)rate;
  o.max_block = kMaxBlock;
  o.flags = 0;   // no MIDI, no effects and no master chain: a pad start needs the pads and the voices only
  char why[256];
  why[0] = 0;
  thunder_live* made = thunder_live_create(&o, why, sizeof why);
  if (!made) {
    if (error) *error = why[0] ? why : "the engine did not start";
    return false;
  }
  // The engine's own buffers: sized here, so renderPads() never allocates (it is the device callback).
  left_.assign((size_t)kMaxBlock, 0.0f);
  right_.assign((size_t)kMaxBlock, 0.0f);
  live_ = made;
  rate_ = rate;
  host_.setPadRender(this);   // the callback renders it from its next block on
  return true;
}

void EnginePads::close() {
  host_.setPadRender(nullptr);   // the caller guarantees the audio is stopped (see perform.h)
  if (live_) thunder_live_destroy(live_);
  live_ = nullptr;
  rate_ = 0;
  left_.clear();
  right_.clear();
}

void EnginePads::padEvent(const PadEvent& event) {
  // The device callback. One command into the engine's ring: no parse, no buffer, no lock, no wait.
  thunder_live* L = live_;
  if (!L) {
    refused_.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  const bool stop = event.kind == session::Launcher::EventKind::Stop;
  const int rc = stop ? thunder_live_stop_track(L, event.track, event.frame)
                      : thunder_live_pad_start(L, event.track, event.clip, event.frame, event.offset);
  if (rc == THUNDER_LIVE_OK) {
    (stop ? stops_ : starts_).fetch_add(1, std::memory_order_relaxed);
  } else {
    // E_ARG: a track outside 0 .. 31, a clip that is not a pad (0 .. 255), a frame above 2^62. E_BUSY: the ring is
    // full. Both change nothing in the engine, and both are counted here rather than dropped in silence.
    refused_.fetch_add(1, std::memory_order_relaxed);
  }
}

void EnginePads::allPadsStopped() {
  // The control thread, with the transport stopped or the set swapped: whatever the engine has sounding must stop.
  // The engine's command ring has one producer and here it is the audio thread (padEvent), so a running audio thread
  // is asked with a flag and stops the engine at its next block. With the audio stopped this thread is the only caller.
  stopAll_.store(true, std::memory_order_release);
  if (host_.running()) return;
  if (live_ && thunder_live_stop(live_, THUNDER_LIVE_NOW) != THUNDER_LIVE_OK) {
    refused_.fetch_add(1, std::memory_order_relaxed);
  }
  stopAll_.store(false, std::memory_order_release);
}

void EnginePads::renderPads(int64_t blockStart, int frames, float* left, float* right) {
  // The device callback. `blockStart` is the host frame of `left[0]`, the same timeline the events name. The engine
  // writes, so it renders into its own buffers and the result is added: the host's block already holds the test core.
  thunder_live* L = live_;
  if (!L || frames <= 0) return;
  if (stopAll_.exchange(false, std::memory_order_acq_rel)) thunder_live_stop(L, THUNDER_LIVE_NOW);
  for (int done = 0; done < frames;) {
    const int n = std::min(frames - done, kMaxBlock);
    thunder_live_process(L, left_.data(), right_.data(), n, blockStart + done, 0);
    for (int i = 0; i < n; i++) {
      left[done + i] += left_[(size_t)i];
      right[done + i] += right_[(size_t)i];
    }
    done += n;
  }
}

}  // namespace perform
}  // namespace tp
