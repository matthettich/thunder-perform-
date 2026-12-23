// The cue: one clip heard in the headphones before the room hears it.
//
// It is the app's own small player and not the engine's: the engine has one stereo output, and a clip sent through it
// would be in the mix. This one reads a clip's samples straight into the host's cue pair (HostCore::setCueRender), which
// only a cue output carries (CueOut). It is before the faders and the EQ, so a track that is down can be listened to.
//
// In time without being launched: a loop that follows the tempo is played where it would be if it had been going round
// since beat 0, and a clip that is playing on its track is played where the track is.
#ifndef TP_PERFORM_CUE_H
#define TP_PERFORM_CUE_H

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "../host/host.h"
#include "session.h"
#include "transport.h"

namespace tp {
namespace perform {

// A file's samples to a clip's: its part of the file, short fades at a cut inside the sound, its gain. A mono file gets
// +3 dB for the engine's pan law. (live_pads.cpp; the engine's pads and the cue are made by the same hand.)
// A warped clip is warped by speed here, unless `warp` is off: the stretcher does both at once and must not get it twice.
void prepareSamples(const session::Clip& clip, std::vector<float>* left, std::vector<float>* right, bool warp = true);

class Cue final : public CueRender {
 public:
  Cue() = default;
  ~Cue() override;
  Cue(const Cue&) = delete;
  Cue& operator=(const Cue&) = delete;

  // ---- the window's thread
  // Starts `clip` (its index, and the track it belongs to); the file is read on a thread of its own and heard once it is
  // in. `bpm` is the set's tempo: a clip that keeps its pitch is stretched to it.
  void start(int index, int track, const session::Clip& clip, const std::string& path, double bpm);
  void stop();
  int clip() const { return clip_; }   // what was asked for last, -1 for nothing
  void collect(std::string* error);    // once a frame: takes what was read, frees what is done, ends a one-shot
  void setLevel(int level) { level_.store(level < 0 ? 0 : level > 255 ? 255 : level, std::memory_order_relaxed); }
  int level() const { return level_.load(std::memory_order_relaxed); }

  // ---- the audio thread
  // The block about to be rendered. `origin`: the frame the clip's first sample falls on where its track plays it, -1
  // when it does not (cuedTrack / cuedClip say which to look up).
  void block(const session::TimePoint& now, int64_t origin);
  int liveClip() const { return now_ ? now_->clip : -1; }
  int liveTrack() const { return now_ ? now_->track : -1; }
  void renderCue(int frames, float* left, float* right) override;

 private:
  struct Voice {
    int clip = -1, track = -1;   // clip -1: silence
    uint64_t ticket = 0;
    bool loop = false;
    double clipBpm = 0.0, clipBeats = 0.0;   // 0 beats: it plays at its own speed
    double rate = 48000.0;
    std::vector<float> left, right;
  };
  struct Read {
    uint64_t ticket = 0;
    std::unique_ptr<Voice> voice;
    std::string error;
  };
  struct Inbox {
    std::mutex lock;
    std::vector<Read> done;
  };
  void publish(std::unique_ptr<Voice> voice);

  int clip_ = -1;
  uint64_t ticket_ = 0;
  std::shared_ptr<Inbox> inbox_ = std::make_shared<Inbox>();
  std::atomic<Voice*> next_{nullptr};      // for the audio thread to take ...
  std::atomic<Voice*> retired_{nullptr};   // ... and what it gives back; it takes no other until this is empty
  std::atomic<uint64_t> ended_{0};         // the ticket of a one-shot that reached its end
  std::atomic<int> level_{200};

  Voice* now_ = nullptr;   // the audio thread's, from here on
  double at_ = 0.0;        // where in its samples
  double step_ = 1.0;
  bool placed_ = false;
  float fade_ = 0.0f;      // 0 .. 1: in after a start, out before another takes over
};

}  // namespace perform
}  // namespace tp
#endif
