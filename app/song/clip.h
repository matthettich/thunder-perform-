// A Thunder Plus song as a clip on a pad: the file a set keeps, and a finished render put on the clip. The model only;
// the render itself is cache.h's. No engine here.
#pragma once

#include <string>

#include "cache.h"
#include "session.h"

namespace tp {

// True when the file's first byte that is not space, after an optional UTF-8 mark, is '{'. Like audio, a file is told
// by its content and never its name. At most 4096 bytes are read; a file that cannot be read is not a song.
bool looksLikeSong(const std::string& path);

// The path a set stores for the song `file`, into `stored`. A file outside `setFolder` is copied into its media folder
// (one there with the same name and bytes is used as it is); "" (an unsaved set) leaves the file where it is. False
// with `error`, one short sentence, when the file is missing, too large or cannot be copied. Nothing is thrown.
bool keepSong(const std::string& setFolder, const std::string& file, std::string* stored, std::string* error);

// Puts a finished render, made under `key`, on the clip. The first one, and one of another length, sets the whole
// file as the loop at the song's tempo; a new render of the same length keeps the part, tempo and sync the person set.
void applySong(session::Clip* clip, const std::string& key, const CachedSong& song);

// Puts a finished stem render on the clip (its groups stay as asked; the plain render stays the clip's audio).
void applyStems(session::Clip* clip, const std::string& stemKey, const std::vector<session::StemLayer>& layers);

// Makes a song clip follow its song's STEM groups (`song`, as the file has them now; decision 63): they become the clip's,
// faders of ids that stay are kept and the rest are at 0 dB. A clip with tracks picked here, or whose stems were cleared,
// is left alone. True when the clip changed.
bool followSongStems(session::Clip* clip, const std::vector<session::StemGroup>& song);

}  // namespace tp
