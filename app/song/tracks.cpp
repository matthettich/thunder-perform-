// See tracks.h. The engine's own loader and bus plan, so a track is what the render takes it for.
#include "tracks.h"

#include <filesystem>
#include <fstream>
#include <memory>
#include <new>

#include "fx/fxhost.h"
#include "mix/mix.h"
#include "rt/json.h"
#include "song/song.h"
#include "usage.h"

namespace tp {

namespace {

// The start of `text` as a name: whole UTF-8 characters that are not controls, `most` of them and 64 bytes at most (what
// a set keeps), without spaces at the ends.
std::string cleanName(std::string_view text, int most) {
  std::string out;
  int count = 0;
  for (size_t i = 0; i < text.size() && count < most;) {
    const auto first = static_cast<unsigned char>(text[i]);
    const size_t n = first < 0x80 ? 1 : (first & 0xe0) == 0xc0 ? 2 : (first & 0xf0) == 0xe0 ? 3 : (first & 0xf8) == 0xf0 ? 4 : 0;
    uint32_t c = n == 1 ? first : first & (0x7fu >> n);
    bool whole = n > 0 && i + n <= text.size();
    for (size_t k = 1; whole && k < n; k++) {
      const auto next = static_cast<unsigned char>(text[i + k]);
      whole = (next & 0xc0) == 0x80;
      c = c << 6 | (next & 0x3f);
    }
    const uint32_t least[5] = {0, 0, 0x80, 0x800, 0x10000};
    if (!whole || c < least[n] || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff)) {
      i++;
      continue;
    }
    const bool control = c < 0x20 || (c >= 0x7f && c <= 0x9f) || c == 0x2028 || c == 0x2029;
    if (!control && !(c == ' ' && out.empty())) {
      if (out.size() + n > 64) break;
      out.append(text.substr(i, n));
      count++;
    }
    i += n;
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

bool readWholeSong(const std::string& path, SongFile* file, std::string* error) {
  const auto bad = [error](const char* why) {
    if (error) *error = why;
    return false;
  };
  std::error_code failed;
  const auto size = std::filesystem::file_size(path, failed);
  if (failed) return bad("The song's file is not there.");
  if (size > kMaxSongFileBytes) return bad("This file is too big to open.");
  std::string bytes(static_cast<size_t>(size), '\0');
  std::ifstream in(path, std::ios::binary);
  if (!in.read(&bytes[0], static_cast<std::streamsize>(size))) return bad("The song's file could not be read.");
  return readSong(bytes, file, error);
}

// The names of the pads the notes of `insts` play, three at most.
std::string soundOf(const thunder::Song& song, const thunder::Json& voices, const std::set<int>& insts) {
  std::set<int> pads;
  for (int i : insts) pads.insert(song.insts[i].pad);
  std::string out;
  int named = 0;
  for (int pad : pads) {
    const std::string_view name = voices.at(static_cast<size_t>(pad)).str("name");
    if (name.empty() || named >= 3) continue;
    out += (named++ ? ", " : "") + std::string(name.substr(0, 40));
  }
  return out;
}

// A name made up from a track's or a sound's: cut to `most` characters at a space where there is one.
std::string madeName(std::string_view text, int most) {
  std::string out = cleanName(text, most);
  const std::string more = cleanName(text, most + 1);
  if (more.size() > out.size() && more.back() != ' ') {
    const size_t space = out.find_last_of(' ');
    if (space != std::string::npos) out.resize(space);
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

std::string_view trackName(const thunder::Song& song, int track) {
  return song.S.arr("mix").at(static_cast<size_t>(track)).str("nm");
}

}  // namespace

bool listSongTracks(const std::string& path, std::vector<SongTrack>* out, std::string* error) {
  out->clear();
  const auto bad = [error](const char* why) {
    if (error) *error = why;
    return false;
  };
  try {
    SongFile file;
    if (!readWholeSong(path, &file, error)) return false;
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
      one.name = std::string(trackName(*song, t).substr(0, 40));
      one.sound = soundOf(*song, voices, insts);
      out->push_back(std::move(one));
    }
  } catch (const std::bad_alloc&) {
    return bad("There is not enough memory to open this file.");
  }
  return true;
}

bool readSongStems(const SongFile& file, SongStems* out) {
  *out = SongStems();
  try {
    auto song = std::make_unique<thunder::Song>();
    if (!song->load(file.renderSong.data(), file.renderSong.size(), nullptr)) return false;
    uint32_t tracks[session::kMaxStemGroups + 1] = {};
    for (int t = 0; t < thunder::kSongNT && t < song->ntr; t++) {
      const thunder::Json slots = song->tfx.at(static_cast<size_t>(t));
      for (int k = 0; k < thunder::kFxSlots; k++) {
        thunder::FxEntry e;   // the engine's own reading of a slot: its group and whether it is on
        if (!thunder::FxHost::entryFromSlot(slots.at(static_cast<size_t>(k)), k, 48000, song->bpm, 0, &e) ||
            e.t != thunder::kStemType || !e.on)
          continue;
        const int id = static_cast<int>(e.vals[0]);
        if (id >= 1 && id <= session::kMaxStemGroups) tracks[id] |= 1u << t;
      }
    }
    thunder::JsonDoc kit;
    const thunder::Json voices = !file.kit.empty() && kit.parse(file.kit) ? kit.root().arr("voices") : thunder::Json();
    for (int id = 1; id <= session::kMaxStemGroups; id++) {
      if (!tracks[id]) continue;
      session::StemGroup g;
      g.id = id;
      g.kind = session::StemGroup::Kind::Effect;
      g.tracks = tracks[id];
      g.name = cleanName(song->S.arr("stemNm").at(static_cast<size_t>(id - 1)).asStr(), 16);
      if (g.name.empty()) {   // as the group editor names a group of picked tracks
        std::string shared, lead;
        bool first = true;
        for (int t = 0; t < thunder::kSongNT; t++) {
          if (!(g.tracks >> t & 1u)) continue;
          const std::string name = madeName(trackName(*song, t), 24);
          if (first) shared = name;
          else if (name != shared) shared.clear();
          first = false;
          if (lead.empty()) lead = !name.empty() ? name : soundOf(*song, voices, trackInstruments(*song, t));
        }
        g.name = !shared.empty() ? shared : madeName(std::string_view(lead).substr(0, lead.find(',')), 24);
        if (g.name.empty()) g.name = "Group " + std::to_string(id);
      }
      out->groups.push_back(std::move(g));
    }
    // The lower number is taken out first, so a bus's group takes along what plays into the bus.
    const thunder::BusPlan plan = thunder::bus_plan(song->chainPatch, song->chainOn);
    for (const session::StemGroup& low : out->groups)
      for (const session::StemGroup& high : out->groups)
        for (int t = 0; !out->inner && high.id > low.id && t < thunder::kSongNT; t++)
          if ((high.tracks >> t & 1u) && (plan.busAll[t] & low.tracks)) out->inner = high.id, out->outer = low.id;
  } catch (const std::bad_alloc&) {
    *out = SongStems();
    return false;
  }
  return true;
}

bool listSongStems(const std::string& path, SongStems* out, std::string* error) {
  *out = SongStems();
  try {
    SongFile file;
    if (!readWholeSong(path, &file, error)) return false;
    if (readSongStems(file, out)) return true;
  } catch (const std::bad_alloc&) {
  }
  if (error) *error = "The song could not be read.";
  return false;
}

}  // namespace tp
