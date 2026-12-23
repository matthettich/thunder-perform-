// How long a song is, asked of the engine's own sequencer: swing, grooves, HOP, LPB and tempo commands are all its.
// Private to app/song.
#pragma once

#include <atomic>
#include <cstdint>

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

}  // namespace tp
