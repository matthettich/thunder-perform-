// How long a song is, asked of the engine's own sequencer: swing, grooves, HOP, LPB and tempo commands are all its.
// Private to app/song.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>

#include "seq/seq.h"
#include "song/song.h"

namespace tp {

struct SongLength {
  double seconds = 0;        // from the render's start row to the end of the last step
  bool cut = false;          // the song goes on past `maxSeconds`, and `seconds` is maxSeconds
  bool tempoChanges = false; // some step is timed at another tempo than the song's
};

// `seed` must be the render's, so chance and random commands fall the same way. False when cancelled.
bool measureSong(const thunder::Song& song, uint32_t seed, double maxSeconds, const std::atomic<bool>* cancel,
                 SongLength* out);

// Every note a render of the song starts, from a sequencer set up as the render's is. `check` is called now and then,
// and may throw to stop.
void forEachNote(const thunder::Song& song, uint32_t seed, double maxSeconds, const std::function<void()>& check,
                 const std::function<void(const thunder::SeqEvent&)>& note);

}  // namespace tp
