// A Thunder Plus project file (.thunder, or .json): {app:'thunder-project', v:1, build, song, kit} as plain JSON text.
// This reads the file's bytes into the parts a render needs. It never throws and never trusts the bytes.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace tp {

// Samples travel inside the file as text, so real projects can be large. Past this a phone cannot hold the parsed copy.
constexpr size_t kMaxSongFileBytes = size_t(256) << 20;

struct SongFile {
  std::string song;         // the file's `song` object, as written
  std::string renderSong;   // the same without preset samples and impulse responses: what the engine is given
  std::string kit;          // the file's `kit` object, as written; empty when the file has none
  std::string name;         // the song's title; empty when it has none
  int bpm = 120;            // as the engine reads it (clamped, old files converted)
  int lpb = 4;              // lines per beat, likewise
  int build = 0;            // the Thunder Plus build that saved the file (0: not said)
};

// True when `bytes` is a project with a song in it. Otherwise `error` is one short sentence for the person, and `out`
// is left empty.
bool readSong(std::string_view bytes, SongFile* out, std::string* error, size_t maxBytes = kMaxSongFileBytes);

}  // namespace tp
