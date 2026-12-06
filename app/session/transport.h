// The phase 1 transport: the sample and musical position the launcher quantizes against. One thread (the UI's, and
// the tests'), advanced by the frames the audio callback has rendered — the engine's process call will drive it.
//
// Positions are kept as (frame, beat): the frame counts the device's samples since the transport started; the beat
// is the musical position, advanced at bpm x nudge. A tempo change keeps the beat where it is, so a queued launch
// (which lives on the beat grid) stays on its musical boundary and only its frame moves.
#ifndef TP_SESSION_TRANSPORT_H
#define TP_SESSION_TRANSPORT_H

#include <cstdint>
#include <vector>

namespace tp {
namespace session {

struct TimePoint {
  int64_t frame = 0;       // device frames since the transport started
  double beat = 0.0;       // quarter notes since the transport started
  double bpm = 120.0;
  double nudge = 1.0;      // the tempo multiplier in force (nudge)
  int sampleRate = 48000;
  bool playing = false;
};

class Transport {
 public:
  static constexpr int kMaxTaps = 8;

  void init(int sampleRate, double bpm = 120.0);

  void start();
  void stop();
  bool playing() const { return playing_; }

  // Advance by the frames one audio callback rendered. While stopped, the frame still moves (the audio timeline
  // does) and the beat does not.
  void advance(int64_t frames);

  double bpm() const { return bpm_; }
  void setBpm(double bpm);   // clamped to 20 .. 400; the beat stays where it is

  // Nudge: a temporary tempo multiplier while held (0.5 .. 2). 1.0 is off.
  double nudge() const { return nudge_; }
  void setNudge(double factor);

  // Tap tempo: taps are host frames. Returns the median BPM of the intervals that are 30 .. 300 BPM, or 0 until
  // there are at least two usable taps. A tap older than 3 seconds starts a new measurement.
  double tap(int64_t frame);
  void clearTaps();

  TimePoint now() const;
  int64_t frame() const { return frame_; }
  double beat() const { return beat_; }

  // The tempo in force (bpm x nudge), in frames per quarter note.
  double framesPerBeat() const;

 private:
  int sampleRate_ = 48000;
  double bpm_ = 120.0;
  double nudge_ = 1.0;
  bool playing_ = false;
  int64_t frame_ = 0;
  double beat_ = 0.0;
  // The beat is computed from the frames since the last tempo change, not accumulated per block: a long set must
  // not drift by a frame.
  int64_t anchorFrame_ = 0;
  double anchorBeat_ = 0.0;
  std::vector<int64_t> taps_;
};

}  // namespace session
}  // namespace tp
#endif
