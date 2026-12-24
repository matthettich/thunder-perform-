// The tracks of a Thunder Plus song that have something on them, as a person picks stem groups from them (decision 62).
#pragma once

#include <string>
#include <vector>

namespace tp {

struct SongTrack {
  int track = 0;       // 0 .. 31: bit `track` of a StemGroup's mask
  std::string name;    // the song's own name for it; empty: it has none
  std::string sound;   // the pads its notes play, by name ("Kick, Snare"); empty: none that has a name
  bool bus = false;    // other tracks are routed into it
};

// Every track with a note in the arrangement, and every bus, in track order. False with `error`, one short sentence,
// when the file is not a song that can be read.
bool listSongTracks(const std::string& path, std::vector<SongTrack>* out, std::string* error);

}  // namespace tp
