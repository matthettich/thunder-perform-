// The app's pad output: see perform.h for the contract. This is the one place a `PadEvent` becomes an engine call, and
// the engine's audio is rendered by the host's callback on the same frames (HostCore::setPadRender).
//
// The engine is the live host of the engine submodule (thunder-plus/native/core/include/thunder/live.h,
// thunder_live_*). A clip is a pad: the launcher's clip index is the pad index, so `thunder_live_pad_start(track, clip,
// frame, offset)` is exactly the event. Nothing here resamples, re-times or re-orders an event: the launcher already
// decided the frame, and the engine takes a host frame.
#include <algorithm>
#include <chrono>
#include <cstring>
#include <thread>

#include "audiofile.h"
#include "perform.h"
#include "thunder/live.h"

namespace tp {
namespace perform {
namespace {

// The longest the control thread waits for the audio side to adopt a pads publish (waitPadsAdopted). Two quanta at
// 48 kHz are 5.3 ms; this leaves room for a device with a large block.
constexpr int kAdoptWaitMs = 10;

// A clip's pad is the engine's pad: this is the one number, and it is the engine's (live.h, THUNDER_LIVE_PADS).
static_assert(kEnginePads == THUNDER_LIVE_PADS, "a clip's pad index must be an engine pad");

}  // namespace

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
  std::memset(hasAudio_, 0, sizeof hasAudio_);
  loaded_ = 0;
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
  // The engine took its pads with it: the next open() has an empty pool, so loadPads() starts from nothing.
  std::memset(hasAudio_, 0, sizeof hasAudio_);
  loaded_ = 0;
}

bool EnginePads::loadPads(const session::Set& set, const std::string& setFolder, std::string* error) {
  // A UI thread: this reads each clip's file and hands its samples to the engine. The engine's pads are staged by
  // control calls and adopted by the audio side as one snapshot, so this may run while a song or a pad plays; nothing
  // here touches the engine's command ring (the audio thread's one producer of it).
  if (error) error->clear();
  thunder_live* L = live_;
  if (!L) {
    if (error) *error = "the pad engine is not open";
    return false;
  }
  bool ok = true;
  auto fail = [&](const std::string& why) {
    if (ok) {
      ok = false;
      if (error) *error = why;
    }
  };

  const int clips = (int)set.clips.size();
  // A pad this set no longer has would keep the previous set's audio: remove it (0 frames is how the engine removes one).
  for (int i = clips; i < kEnginePads; i++) {
    if (!hasAudio_[i]) continue;
    thunder_live_pad_set(L, i, nullptr, nullptr, 0, 1.0);
    hasAudio_[i] = false;
  }
  // A clip past the engine's 256 pads cannot be heard at all: say which one, rather than loading the ones before it and
  // leaving that clip to launch into silence.
  if (clips > kEnginePads) {
    fail("clip " + std::to_string(kEnginePads) + " and after: the engine has " + std::to_string(kEnginePads) +
         " pads (0 .. " + std::to_string(kEnginePads - 1) + "), so this clip cannot be heard");
  }
  loaded_ = 0;
  for (int i = 0; i < clips && i < kEnginePads; i++) {
    const session::Clip& clip = set.clips[(size_t)i];
    if (clip.audio.empty()) {
      // No file (a clip typed by hand, or an import that never happened): its pad must not keep an older clip's audio.
      if (hasAudio_[i]) {
        thunder_live_pad_set(L, i, nullptr, nullptr, 0, 1.0);
        hasAudio_[i] = false;
      }
      continue;
    }
    const std::string path = session::resolveSetPath(setFolder, clip.audio);
    std::vector<float> left, right;
    session::AudioFileInfo info;
    std::string why;
    if (!session::readAudioSamples(path, &left, &right, &info, &why)) {
      fail(why.empty() ? clip.audio + ": the samples did not load" : why);
      continue;
    }
    const int rc = thunder_live_pad_set(L, i, left.data(), right.empty() ? nullptr : right.data(), (int64_t)left.size(),
                                        (double)info.rate);
    if (rc != THUNDER_LIVE_OK) {
      fail(clip.audio + ": the engine refused the pad (" + std::to_string(rc) + ")");
      continue;
    }
    hasAudio_[i] = true;
    loaded_++;
  }
  // One snapshot for the whole set: the audio side adopts it at the top of a quantum, so nothing half-loaded is heard.
  const int rc = thunder_live_pads_publish(L);
  if (rc != THUNDER_LIVE_OK) fail("the engine refused the pads snapshot (" + std::to_string(rc) + ")");
  return ok;
}

void EnginePads::waitPadsAdopted() {
  thunder_live* L = live_;
  if (!L) return;
  thunder_live_stats s;
  std::memset(&s, 0, sizeof s);
  s.size = (uint32_t)sizeof s;
  if (thunder_live_stats_get(L, &s) != THUNDER_LIVE_OK) return;
  const uint64_t want = s.quanta + 2;   // one quantum may already have been in flight when the pads were published
  for (int i = 0; i < kAdoptWaitMs; i++) {
    if (s.quanta >= want) return;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    if (thunder_live_stats_get(L, &s) != THUNDER_LIVE_OK) return;
  }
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
