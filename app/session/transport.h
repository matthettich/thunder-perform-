// The phase 1 transport: the sample and musical position the launcher quantizes against. One thread (the audio
// callback's) advances it; the UI thread only asks for changes, and reads the position back.
//
// Positions are kept as (frame, beat): the frame counts the device's samples since the transport started; the beat
// is the musical position, advanced at bpm x nudge. A tempo change keeps the beat where it is, so a queued launch
// (which lives on the beat grid) stays on its musical boundary and only its frame moves.
//
// Across threads (docs/ARCHITECTURE.md, "The session core across threads"): start(), stop(), setBpm() and setNudge()
// are requests. They store the value and return; the audio thread commits them at the top of the next advance(),
// where it also re-anchors the beat, so the anchor arithmetic has exactly one writer. frame(), beat(), bpm(), nudge()
// and now() may be read from either thread; a value read between a request and the next block is the old one (or, for
// a start that has not been committed yet, beat 0, which is where the new grid begins). tap() belongs to the UI
// thread: it owns the taps. init() belongs to whoever starts the audio, before any callback can run.
#ifndef TP_SESSION_TRANSPORT_H
#define TP_SESSION_TRANSPORT_H

#include <atomic>
#include <cstdint>
#include <vector>

namespace tp {
namespace session {

// The set's tempo range, in one place for the whole app: a `.tpset` may hold this range, `Transport` clamps every
// request to it, and the UI offers exactly it. The UI used to carry its own 40 .. 240, so it could not ask for a tempo
// the engine accepts and offered ones a set refuses (phase 0 code review, "smaller items").
inline constexpr double kMinBpm = 20.0;
inline constexpr double kMaxBpm = 400.0;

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

  // The rate and starting tempo. Call before the audio thread runs (it writes the same fields).
  void init(int sampleRate, double bpm = 120.0);

  // A request: the musical grid goes back to zero at the top of the next advance(). Until then beat() is 0 and
  // playing() is true, which is what the grid would start from if it began now.
  void start();
  void stop();
  bool playing() const { return playing_.load(std::memory_order_acquire); }

  // Advance by the frames one audio callback rendered. While stopped, the frame still moves (the audio timeline
  // does) and the beat does not. The audio thread.
  void advance(int64_t frames);

  double bpm() const { return bpm_.load(std::memory_order_acquire); }   // the tempo asked for
  void setBpm(double bpm);   // a request, clamped to 20 .. 400; the beat stays where it is

  // Nudge: a temporary tempo multiplier while held (0.5 .. 2). 1.0 is off.
  double nudge() const { return nudge_.load(std::memory_order_acquire); }
  void setNudge(double factor);

  // Tap tempo: taps are host frames. Returns the median BPM of the intervals that are 30 .. 300 BPM, or 0 until
  // there are at least two usable taps. A tap older than 3 seconds starts a new measurement.
  double tap(int64_t frame);
  void clearTaps();

  TimePoint now() const;
  int64_t frame() const { return frame_.load(std::memory_order_acquire); }
  double beat() const;   // 0 while a start() is waiting to be committed

  // The tempo in force (bpm x nudge), in frames per quarter note.
  double framesPerBeat() const;

 private:
  // The audio thread, at the top of advance(): commit the requests, re-anchoring the beat once so that a tempo change
  // moves the frames and not the musical position.
  void applyRequests();
  double framesPerBeatAt(double bpm, double nudge) const;

  std::atomic<int> sampleRate_{48000};
  std::atomic<double> bpm_{120.0};        // asked for by the UI
  std::atomic<double> nudge_{1.0};        // asked for by the UI
  std::atomic<bool> playing_{false};
  std::atomic<bool> restart_{false};      // start() asked for the grid to go back to zero
  std::atomic<int64_t> frame_{0};         // written by the audio thread, read by both
  std::atomic<double> beat_{0.0};         // written by the audio thread, read by both

  // The audio thread's own: the anchor the beat is computed from, and the tempo that anchor was set with.
  int64_t anchorFrame_ = 0;
  double anchorBeat_ = 0.0;
  double appliedBpm_ = 120.0;
  double appliedNudge_ = 1.0;

  // The UI thread's own.
  std::vector<int64_t> taps_;
};

}  // namespace session
}  // namespace tp
#endif
