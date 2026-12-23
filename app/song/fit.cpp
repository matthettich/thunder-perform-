// See fit.h. The engine's songFit answers for what it knows about; the checks after it are for what a C++ host cannot
// supply to a render (docs/PHASE-6-PLAN.md section 2). Field names come from thunder-plus/index.html and native/core.
#include "fit.h"

#include <algorithm>
#include <cstdio>
#include <memory>
#include <set>

#include "rt/json.h"
#include "song/song.h"
#include "songfit.h"
#include "thunder/live.h"

namespace tp {
namespace {

using thunder::Json;

// Phrase columns and command numbers: seq/seq.cpp:46 (IC, FX0) and :50 (enum Fxc); index.html:21838 (FXC).
constexpr int kNoteCols = 4, kInstCol = 5, kNoteLimit = 120, kDrumPads = 8;
constexpr int kCmdIns = 7, kCmdTpo = 19, kCmdMut = 46, kCmdGen = 47, kCmdFxs = 49, kCmdFxv = 50;

// What the arrangement really plays.
struct Usage {
  std::set<int> insts;            // instruments with at least one note
  std::set<int> noteTracks;       // tracks with at least one note
  std::set<int> variationTracks;  // tracks with MUT or GEN on a note
  std::set<int> fxTracks;         // tracks (kSongNT: the master) that move an effect setting
  bool tempo = false;
};

bool chops(const thunder::SongInst& inst) { return inst.slc > 1 || inst.sync != 0; }

void scanRow(const thunder::Song& song, const int16_t* row, int track, int* inst, Usage* use) {
  if (row[kInstCol] >= 0) *inst = std::min<int>(row[kInstCol], thunder::kNI - 1);
  bool variation = false;
  for (int k = thunder::kFX0; k < thunder::kRW; k += 2) {
    const int cmd = row[k], val = std::max<int>(row[k + 1], 0);
    if (cmd == kCmdIns) *inst = std::min(val, thunder::kNI - 1);
    if (cmd == kCmdMut || cmd == kCmdGen) variation = true;
    if (cmd == kCmdFxs || cmd == kCmdFxv) use->fxTracks.insert(track);
    if (cmd == kCmdTpo && val >= 40) use->tempo = true;   // seq/seq.cpp:966
  }
  bool note = false;
  for (int n = 0; n < kNoteCols; n++) note = note || (row[n] >= 0 && row[n] < kNoteLimit);
  if (!note || track >= thunder::kSongNT) return;
  use->insts.insert(*inst);
  use->noteTracks.insert(track);
  // A sliced or synced instrument ignores MUT and GEN in Thunder Plus too (render/players.cpp:77).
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

// Track by track in playing order, so a note without an instrument number gets the one before it.
Usage scan(const thunder::Song& song) {
  Usage use;
  for (int track = 0; track < thunder::kSongCols; track++) {
    int inst = 0;
    for (int row = 0; row < thunder::kSongRows; row++) {
      const int16_t* chain = song.chain(song.cell(row, track));
      if (chain) scanChain(song, chain, track, &inst, &use);
    }
  }
  return use;
}

// The same guess as the engine's pad filler (pad_filler.cpp, openKit): more than 16 voices means a voice per track,
// where the pad follows the track and not the instrument (seq/seq.cpp, ev.pad).
std::set<int> usedPads(const thunder::Song& song, const Usage& use, Json voices) {
  std::set<int> pads;
  if (voices.size() > 16) {
    for (int t : use.noteTracks) pads.insert(kDrumPads + t);
  } else {
    for (int i : use.insts) pads.insert(song.insts[i].pad);
  }
  return pads;
}

// ---- Names, as the Thunder Plus page writes them: pads and instruments in hex from 00, tracks in decimal from 01 ---

std::string hex2(int v) {
  char b[8];
  std::snprintf(b, sizeof b, "%02X", static_cast<unsigned>(v) & 255u);
  return b;
}

std::string trackName(int track) {
  if (track >= thunder::kSongNT) return "The master track";
  char b[24];
  std::snprintf(b, sizeof b, "Track %02d", track + 1);
  return b;
}

std::string padName(Json voices, int pad) {
  std::string out = "Pad " + hex2(pad);
  const std::string_view name = voices.at(static_cast<size_t>(pad)).str("name");
  if (!name.empty()) out += " (" + std::string(name.substr(0, 40)) + ")";
  return out;
}

// songFit's "(track 3 effect 2 and 1 more)" or "(master effect 1)".
std::string effectPlace(const std::string& theirs) {
  const size_t open = theirs.find('(');
  if (open == std::string::npos) return "An effect";
  int track = 0, slot = 0;
  if (std::sscanf(theirs.c_str() + open, "(track %d effect %d", &track, &slot) == 2)
    return trackName(track - 1) + ", effect " + std::to_string(slot);
  if (std::sscanf(theirs.c_str() + open, "(master effect %d", &slot) == 1)
    return "Master effect " + std::to_string(slot);
  return "An effect";
}

void add(FitReport* report, const char* code, std::string text) { report->issues.push_back({code, std::move(text)}); }

// ---- songFit's reasons in our words (songfit.h lists the codes) -----------------------------------------------------

// The reasons about one pad. A pad no note reaches is not worth a line.
void addPadReason(const tpa::FitReason& why, Json voices, const std::set<int>& pads, FitReport* report) {
  int pad = -1;
  if (std::sscanf(why.text.c_str(), "pad %d", &pad) != 1 || !pads.count(pad)) return;
  const std::string who = padName(voices, pad);
  if (why.code == "font") {
    const bool own = why.text.find("of your own") != std::string::npos;
    add(report, "font", who + (own ? " uses your own SoundFont, which is not in the file. It will be silent."
                                   : " uses a SoundFont this app cannot load. It will be silent."));
  } else if (why.code == "no-lxr") {
    add(report, "no-lxr", who + " uses an optional drum engine that this app does not include. It will be silent.");
  } else if (why.code == "pad-effect") {
    add(report, "pad-effect", who + " has a pad effect this app does not have. It will play without it.");
  } else {
    add(report, "engine", who + " uses an instrument this app cannot render. It will be silent.");
  }
}

void addReason(const tpa::FitReason& why, const thunder::Song& song, const Usage& use, Json voices,
               const std::set<int>& pads, FitReport* report) {
  const std::string& c = why.code;
  if (c == "font" || c == "engine" || c == "no-lxr" || c == "pad-effect") {
    addPadReason(why, voices, pads, report);
  } else if (c == "too-big" || c == "unreadable") {
    report->canRender = false;
    add(report, c.c_str(), c == "too-big" ? "The song is too big to render." : "The song could not be read.");
  } else if (c == "no-effects") {
    add(report, "no-effects", "This version of the app has no effects. The song will play without them.");
  } else if (c == "no-chains" || c == "sidechain" || c == "resample" || c == "pump-in-chain" || c == "module") {
    add(report, c.c_str(), "Part of the song's chains patch cannot be rendered, so those sounds will differ.");
  } else if (c == "fx-sidechain") {
    add(report, "fx-sidechain", effectPlace(why.text) + " listens to another track, which cannot be rendered yet.");
  } else if (c == "notes-from") {
    add(report, "notes-from", effectPlace(why.text) + " takes notes from a track. It will be left out.");
  } else if (c == "stretch") {
    for (int i : use.insts)
      if (song.insts[i].sync >= 2 || song.insts[i].sx)
        add(report, "stretch", "Instrument " + hex2(i) + " uses time stretch, which cannot be rendered.");
  } else {
    add(report, c.c_str(), "Part of this song may sound different from Thunder Plus.");
  }
}

void addSongFit(const SongFile& file, const thunder::Song& song, const Usage& use, Json voices,
                const std::set<int>& pads, const FitOptions& options, FitReport* report) {
  tpa::FitContext context;
  context.sfGmFont = options.gmFont;
  const uint32_t caps = thunder_live_caps() | THUNDER_LIVE_CAP_CHAINS;   // a render can always run chains
  const tpa::FitResult theirs = tpa::songFit(file.renderSong, file.kit, caps, 0, false, context);
  for (const tpa::FitReason& why : theirs.reasons)
    if (why.code != "no-kit") addReason(why, song, use, voices, pads, report);
  for (const std::string& warn : theirs.warns) {
    if (warn.find("chain pump") != std::string::npos)
      add(report, "pump-dry", "This version of the app leaves the pump effects in the chains patch dry.");
    else
      add(report, "live-twin", "Some live instruments will play their simpler rendered version.");
  }
}

// ---- What songFit does not look at ----------------------------------------------------------------------------------

bool hasSample(Json layer) {
  const Json s = layer.obj("sample");
  return s.isObj() && (!s.get("b64").missing() || !s.get("data").missing() || !s.get("ref").missing());
}

// A layer voice with a sample, grains or PWM layer of its own audio. The engine only reads a number array, which a
// file never has (engine/layer_u23.cpp:21 and :52).
bool usesSampleLayer(Json voice) {
  const std::string_view engine = voice.str("engine");
  if (!engine.empty() && engine != "layers") return false;
  const Json layers = voice.arr("layers");
  for (size_t i = 0; i < layers.size(); i++) {
    const Json layer = layers.at(i);
    const std::string_view type = layer.str("type");
    const bool on = !(layer.get("on").isBool() && !layer.get("on").asBool()) && layer.num("level", 1) > 0;
    if (on && (type == "sample" || type == "grains" || type == "pwm") && hasSample(layer)) return true;
  }
  return false;
}

// The pump synths that can play a sound of the pad's own: where each keeps the layer number, and the SOURCE value that
// means "File" (pump/synth/pump-synth-engine.js:276 FILE_SPEC; engine/xeng_voice.cpp:228).
bool usesSynthSample(Json voice) {
  struct Slot { const char* engine; const char* param; int file; };
  static constexpr Slot kSlots[] = {{"pfreeze", "source", 0}, {"pzip", "source", 0}, {"pprism", "source_a", 0},
                                    {"pprism", "source_b", 1}, {"pbreak", "source", 14}};
  const std::string_view engine = voice.str("engine");
  for (const Slot& slot : kSlots) {
    const std::string base = slot.engine;
    if (engine != base && engine != base + "l") continue;   // "l": the live twin, which shares the settings
    const Json own = voice.obj(engine).isObj() ? voice.obj(engine) : voice.obj(base);
    const Json source = own.get(slot.param);
    if (source.isNum() && source.asNum() != slot.file) continue;
    const size_t which = slot.file == 1 ? 1 : 0;
    const Json index = base == "pfreeze" ? voice.get("frzL") : voice.obj("fileL").arr(base).at(which);
    if (index.isNum() && index.asNum() >= 0 && index.asNum() < 64 &&
        hasSample(voice.arr("layers").at(static_cast<size_t>(index.asNum()))))
      return true;
  }
  return false;
}

void addSamples(Json voices, const std::set<int>& pads, FitReport* report) {
  for (int pad : pads) {
    const Json voice = voices.at(static_cast<size_t>(pad));
    if (usesSampleLayer(voice))
      add(report, "sample-layer", padName(voices, pad) + " plays a sample. Sample layers cannot be rendered yet.");
    if (usesSynthSample(voice))
      add(report, "synth-sample", padName(voices, pad) + " feeds a sample to its synth, which cannot be rendered yet.");
  }
}

// A Convolution reverb set to one of the song's own impulse responses (index.html:5956 and :30707). Types 10 to 13 are
// Song IR 1 to 4; the value is stored as `type_` in an effect slot (index.html:6122) and `type` in a chains module.
bool wantsSongIr(Json irs, double type) {
  if (!(type >= 10 && type < 14)) return false;
  return irs.at(static_cast<size_t>(type) - 10).obj("L").isObj();
}

bool slotWantsIr(Json irs, Json slot) {
  return slot.str("type") == "convolve" && wantsSongIr(irs, slot.num("type_", 1));
}

void addIr(FitReport* report, const std::string& who) {
  add(report, "song-ir", who + " uses the song's own impulse response, which cannot be rendered yet.");
}

void addImpulses(const thunder::Song& song, Json voices, const std::set<int>& pads, FitReport* report) {
  const Json irs = song.irs;
  for (size_t t = 0; t < song.tfx.size() && t < static_cast<size_t>(thunder::kSongNT); t++)
    for (size_t k = 0; k < song.tfx.at(t).size(); k++)
      if (slotWantsIr(irs, song.tfx.at(t).at(k))) addIr(report, trackName(static_cast<int>(t)));
  for (size_t k = 0; k < song.mfx.size(); k++)
    if (slotWantsIr(irs, song.mfx.at(k))) addIr(report, "The master track");
  for (int pad : pads) {
    const Json fx = voices.at(static_cast<size_t>(pad)).arr("fx");
    for (size_t k = 0; k < fx.size(); k++)
      if (slotWantsIr(irs, fx.at(k))) addIr(report, padName(voices, pad));
  }
  const Json modules = song.chainPatch.arr("modules");
  const bool chained = std::any_of(std::begin(song.chainOn), std::end(song.chainOn), [](bool on) { return on; });
  for (size_t i = 0; chained && i < modules.size(); i++) {
    const Json m = modules.at(i);
    const bool wants = m.str("type") == "convolve" && wantsSongIr(irs, m.obj("params").num("type", 1));
    if (wants) addIr(report, "The chains patch");
  }
}

void addPatternIssues(const thunder::Song& song, const Usage& use, FitReport* report) {
  for (int i : use.insts)
    if (chops(song.insts[i]))
      add(report, "chop", "Instrument " + hex2(i) + " is sliced or synced, which cannot be rendered yet.");
  for (int t : use.variationTracks)
    add(report, "mut-gen", trackName(t) + " uses MUT or GEN. Those notes will be silent.");
  for (int t : use.fxTracks)
    add(report, "fx-command", trackName(t) + " uses FXS or FXV. The effect changes will not happen.");
  if (use.tempo) add(report, "tempo", "The song changes tempo, so the clip cannot follow the set's tempo.");
}

void check(const SongFile& file, const FitOptions& options, FitReport* report) {
  auto song = std::make_unique<thunder::Song>();
  if (!song->load(file.song.data(), file.song.size(), nullptr)) {
    report->canRender = false;
    add(report, "unreadable", "The song could not be read.");
    return;
  }
  thunder::JsonDoc kit;
  const Json voices = !file.kit.empty() && kit.parse(file.kit) ? kit.root().arr("voices") : Json();
  const Usage use = scan(*song);
  const std::set<int> pads = usedPads(*song, use, voices);
  report->tempoChanges = use.tempo;
  // Songs from before version 2 number their commands differently and the engine does not convert them (song/song.h).
  if (song->legacyFx)
    add(report, "old-format", "This song is in an old format. Open and save it in Thunder Plus first.");
  if (!voices.isArr()) add(report, "no-kit", "The file has no pads, so the song may be silent.");
  addSongFit(file, *song, use, voices, pads, options, report);
  addSamples(voices, pads, report);
  addImpulses(*song, voices, pads, report);
  addPatternIssues(*song, use, report);
}

}  // namespace

FitReport checkSong(const SongFile& file, const FitOptions& options) {
  FitReport report;
  try {
    check(file, options, &report);
  } catch (...) {
    report.canRender = false;
    add(&report, "unreadable", "The song could not be checked. There may not be enough memory.");
  }
  return report;
}

}  // namespace tp
