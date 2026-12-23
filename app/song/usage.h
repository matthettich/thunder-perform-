// What a song's arrangement really plays, and the names Thunder Plus shows for it. Private to app/song: it needs the
// engine's headers. The fit check and the render share it, so they cannot disagree about which pads matter.
#pragma once

#include <set>
#include <string>

#include "rt/json.h"
#include "song/song.h"

namespace tp {

// Command numbers a phrase stores: enum Fxc in thunder-plus/native/core/src/seq/seq.cpp (index.html's FXC).
constexpr int kCmdIns = 7, kCmdTpo = 19, kCmdMut = 41, kCmdGen = 42, kCmdFxs = 44, kCmdFxv = 45;

struct Usage {
  std::set<int> insts;            // instruments with at least one note
  std::set<int> variationTracks;  // tracks with MUT or GEN on a note
  std::set<int> fxTracks;         // tracks (kSongNT: the master) that move an effect setting
  bool tempo = false;
};

bool chops(const thunder::SongInst& inst);
Usage scanUsage(const thunder::Song& song);
std::set<int> usedPads(const thunder::Song& song, const Usage& use);

// As the Thunder Plus page writes them: pads and instruments in hex from 00.
std::string hex2(int v);
std::string padName(thunder::Json voices, int pad);

}  // namespace tp
