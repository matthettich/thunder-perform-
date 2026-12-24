// See usage.h. Field names come from thunder-plus/index.html and native/core.
#include "usage.h"

#include <algorithm>
#include <cstdio>

namespace tp {
namespace {

// Phrase columns: seq/seq.cpp (IC, NCOL, NOTE_OFF).
constexpr int kNoteCols = 4, kInstCol = 5, kNoteLimit = 120;

void scanRow(const thunder::Song& song, const int16_t* row, int track, int* inst, Usage* use) {
  if (row[kInstCol] >= 0) *inst = std::min<int>(row[kInstCol], thunder::kNI - 1);
  bool variation = false;
  for (int k = thunder::kFX0; k < thunder::kRW; k += 2) {
    const int cmd = row[k], val = std::max<int>(row[k + 1], 0);
    if (cmd == kCmdIns) *inst = std::min(val, thunder::kNI - 1);
    if (cmd == kCmdMut || cmd == kCmdGen) variation = true;
    if (cmd == kCmdTpo && val >= 40) use->tempo = true;   // seq/seq.cpp: TPO below 40 does nothing
  }
  bool note = false;
  for (int n = 0; n < kNoteCols; n++) note = note || (row[n] >= 0 && row[n] < kNoteLimit);
  if (!note || track >= thunder::kSongNT) return;
  use->insts.insert(*inst);
  // A sliced or synced instrument ignores MUT and GEN in Thunder Plus too (render/players.cpp).
  if (variation && !chops(song.insts[*inst])) use->variationTracks.insert(track);
}

void scanChain(const thunder::Song& song, const int16_t* chain, int track, int* inst, Usage* use) {
  for (int c = 0; c < thunder::kChainRows; c++) {
    const int id = chain[c * 2];
    const int16_t* phrase = song.phrase(id);
    if (!phrase) continue;
    const int rows = std::min<int>(thunder::kPhraseRows, song.plen[static_cast<size_t>(id)]);
    for (int r = 0; r < rows; r++) scanRow(song, phrase + r * thunder::kRW, track, inst, use);
  }
}

void scanTrack(const thunder::Song& song, int track, Usage* use) {
  int inst = 0;
  for (int row = 0; row < thunder::kSongRows; row++) {
    const int16_t* chain = song.chain(song.cell(row, track));
    if (chain) scanChain(song, chain, track, &inst, use);
  }
}

}  // namespace

bool chops(const thunder::SongInst& inst) { return inst.slc > 1 || inst.sync != 0; }

// Track by track in playing order, so a note without an instrument number gets the one before it.
Usage scanUsage(const thunder::Song& song) {
  Usage use;
  for (int track = 0; track < thunder::kSongCols; track++) scanTrack(song, track, &use);
  return use;
}

std::set<int> trackInstruments(const thunder::Song& song, int track) {
  Usage use;
  scanTrack(song, track, &use);
  return use.insts;
}

// The pads those instruments are on. Never the engine pad filler's guess (more than 16 voices: a voice per track): that
// is a setting of the page on one machine, not of the song, and kits have had up to 256 slots without it for a long
// time. Songs saved with 40 voices have instrument 0 on pad 0 (thunder-plus/sounds/ELECTRO.thunder).
std::set<int> usedPads(const thunder::Song& song, const Usage& use) {
  std::set<int> pads;
  for (int i : use.insts) pads.insert(song.insts[i].pad);
  return pads;
}

std::string hex2(int v) {
  char b[8];
  std::snprintf(b, sizeof b, "%02X", static_cast<unsigned>(v) & 255u);
  return b;
}

std::string padName(thunder::Json voices, int pad) {
  std::string out = "Pad " + hex2(pad);
  const std::string_view name = voices.at(static_cast<size_t>(pad)).str("name");
  if (!name.empty()) out += " (" + std::string(name.substr(0, 40)) + ")";
  return out;
}

}  // namespace tp
