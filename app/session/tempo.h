// Tempo and beat detection for a sample that has just been loaded (plan section 5): how fast it is, where its beats and
// first downbeat fall, how many beats long its loop is, and how sure we are. Written from scratch (spectral-flux
// onsets, autocorrelation and comb tempo, dynamic-programming beat tracking), so it brings no licence with it. It
// allocates and takes a while on a long file, so it runs on a worker thread, never on the audio thread.
#ifndef TP_SESSION_TEMPO_H
#define TP_SESSION_TEMPO_H

#include <cstdint>
#include <vector>

namespace tp {
namespace session {

struct TempoAnalysis {
  double bpm = 0.0;          // 0 when nothing usable was found
  float confidence = 0.0f;   // 0 .. 1; 0 means "do not use this"
  double halfBpm = 0.0;      // the two octave alternatives, for the editor's ÷2 and ×2 buttons
  double doubleBpm = 0.0;
  int64_t firstBeatFrame = 0;       // at the file's own rate
  int64_t firstDownbeatFrame = 0;   // a guess: where bar one starts
  std::vector<int64_t> beatFrames;  // ascending, all inside the file
  int loopBeats = 0;                // suggested loop length in beats, counted from the first downbeat
  bool exactLoop = false;           // the whole file is loopBeats beats long and bpm comes from its length
};

// `mono` holds `frames` samples at `sampleRate` (8000 .. 192000); only the first ten minutes are listened to.
// Silence, a file too short to hold a beat, a rate out of range or a null pointer answer with confidence 0 and no
// beats. Non-finite samples are read as silence.
TempoAnalysis analyzeTempo(const float* mono, int64_t frames, int sampleRate);

}  // namespace session
}  // namespace tp
#endif
