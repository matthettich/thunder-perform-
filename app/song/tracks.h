// The tracks of a Thunder Plus song that have something on them, as a person picks stem groups from them (decision 62).
#pragma once

#include <string>
#include <vector>

#include "songfile.h"
#include "stems.h"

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

// A song's own STEM groups (decision 63), by the engine's rules (thunder_render_stem_groups): a group is in the song when
// a STEM slot of it is switched on in one of the song's tracks, bus tracks included, the master not.
struct SongStems {
  // Kind::Effect, in id order. `tracks`: the tracks that hold the group's STEM. `name`: the song's own, else what its
  // tracks are called, else "Group n"; cleaned of anything that is not text (the file is not trusted).
  std::vector<session::StemGroup> groups;
  // A group inside the bus of a lower-numbered one, which takes it along (PHASE-5-PLAN section 4). 0, 0: none.
  int inner = 0, outer = 0;
};
bool readSongStems(const SongFile& file, SongStems* out);
bool listSongStems(const std::string& path, SongStems* out, std::string* error);

}  // namespace tp
