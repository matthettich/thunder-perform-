// See tracks.h. The engine's own loader and bus plan, so a track is what the render takes it for.
#include "tracks.h"

#include <filesystem>
#include <fstream>
#include <memory>
#include <new>

#include "mix/mix.h"
#include "songfile.h"
#include "usage.h"

namespace tp {

bool listSongTracks(const std::string& path, std::vector<SongTrack>* out, std::string* error) {
  out->clear();
  const auto bad = [error](const char* why) {
    if (error) *error = why;
    return false;
  };
  try {
    std::error_code failed;
    const auto size = std::filesystem::file_size(path, failed);
    if (failed) return bad("The song's file is not there.");
    if (size > kMaxSongFileBytes) return bad("This file is too big to open.");
    std::string bytes(static_cast<size_t>(size), '\0');
    std::ifstream in(path, std::ios::binary);
    if (!in.read(&bytes[0], static_cast<std::streamsize>(size))) return bad("The song's file could not be read.");
    SongFile file;
    if (!readSong(bytes, &file, error)) return false;
    auto song = std::make_unique<thunder::Song>();
    if (!song->load(file.renderSong.data(), file.renderSong.size(), nullptr)) return bad("The song could not be read.");
    thunder::JsonDoc kit;
    const thunder::Json voices = !file.kit.empty() && kit.parse(file.kit) ? kit.root().arr("voices") : thunder::Json();
    const thunder::BusPlan plan = thunder::bus_plan(song->chainPatch, song->chainOn);
    for (int t = 0; t < thunder::kSongNT; t++) {
      SongTrack one;
      one.track = t;
      one.bus = plan.nFeeds[t] > 0;
      const std::set<int> insts = trackInstruments(*song, t);
      if (insts.empty() && !one.bus) continue;
      one.name = std::string(song->S.arr("mix").at(static_cast<size_t>(t)).str("nm").substr(0, 40));
      std::set<int> pads;
      for (int i : insts) pads.insert(song->insts[i].pad);
      int named = 0;
      for (int pad : pads) {
        const std::string_view name = voices.at(static_cast<size_t>(pad)).str("name");
        if (name.empty() || named >= 3) continue;
        one.sound += (named++ ? ", " : "") + std::string(name.substr(0, 40));
      }
      out->push_back(std::move(one));
    }
  } catch (const std::bad_alloc&) {
    return bad("There is not enough memory to open this file.");
  }
  return true;
}

}  // namespace tp
