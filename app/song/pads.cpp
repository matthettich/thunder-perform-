// See pads.h. Each pad is rendered from a kit of its own, holding that one voice: given a kit of more than 16 voices
// the engine's pad filler takes it for "a voice per track" and ignores which slots are synths (pad_filler.cpp,
// openKit). Nothing a voice sounds like depends on its slot number, which is set here afterwards.
#include "pads.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <set>

#include "chop.h"
#include "length.h"
#include "pad_filler.h"
#include "rt/jsmath.h"
#include "rt/json.h"
#include "seq/chop.h"
#include "usage.h"

namespace tp {

// What the engine's pad filler made, and the SoundFont's bytes when they were read here.
struct PadCache {
  std::map<int, std::unique_ptr<tpa::PadSet>> pads;
  std::vector<uint8_t> font;
};

std::shared_ptr<PadCache> makePadCache() { return std::make_shared<PadCache>(); }

namespace {

using thunder::Json;

constexpr int kNoFont = -1;

struct Filler {
  thunder_render* handle;
  const thunder::Song& song;
  const RenderOptions& options;
  Json kit;
  std::vector<std::string>* warnings;
  std::vector<uint64_t> tracks;   // per pad: bit t = track t may play it (the live host's own rule)
  int font = kNoFont;
  PadCache* cache = nullptr;
  std::map<int, std::set<double>> rates = {};   // per pad: the rates its notes start at, when a SoundFont pad needs them

  void warn(int pad, const char* what) { warnings->push_back(padName(kit.arr("voices"), pad) + " " + what); }
};

// isSyn (index.html), with no voice per track: what `held` says, else every pad from 08 up.
bool isSyn(Json kit, int pad) {
  const Json held = kit.arr("held").at(static_cast<size_t>(pad));
  return held.isBool() ? held.asBool() : pad >= 8;
}

std::string oneVoiceKit(Json kit, int pad) {
  std::string out = "{\"voices\":[";
  thunder::json_write(kit.arr("voices").at(static_cast<size_t>(pad)), out);
  out += isSyn(kit, pad) ? "],\"held\":[true]" : "],\"held\":[false]";
  if (kit.obj("waves").isObj()) {
    out += ",\"waves\":";
    thunder::json_write(kit.obj("waves"), out);
  }
  return out + "}";
}

bool setSampler(Filler& f, int pad, const tpa::RenderedPad& p) {
  const float* right = p.stereo ? p.block + p.frames : nullptr;
  if (thunder_render_set_pad(f.handle, pad, p.block, right, p.frames, f.options.sampleRate) != THUNDER_RENDER_OK) {
    f.warn(pad, "did not fit in memory and will be silent.");
    return false;
  }
  thunder_render_set_pad_kit(f.handle, pad, p.choke, p.syn, p.rel);
  return true;
}

// What a sliced or synced instrument on this pad needs (chop.h). After set_pad, which drops it.
void setChop(Filler& f, int pad, const tpa::RenderedPad& p) {
  std::string voice;
  double loop = 0;
  for (const thunder::SongInst& inst : f.song.insts) {
    if (inst.pad != pad || !chops(inst)) continue;
    if (voice.empty()) {
      thunder::json_write(f.kit.arr("voices").at(static_cast<size_t>(pad)), voice);
      loop = loopSecs(voice, static_cast<size_t>(p.frames), f.options.sampleRate);
      if (thunder_render_set_pad_chop(f.handle, pad, loop) != THUNDER_RENDER_OK) return;
    }
    const int n = std::min(inst.slc, thunder::kSeqChopMaxSlices);
    if (n < 2 || !inst.smode) continue;
    const std::vector<double> pts = findHits(p.block, static_cast<size_t>(p.frames), f.options.sampleRate, loop, n);
    thunder_render_set_pad_hits(f.handle, pad, n, pts.data(), static_cast<int>(pts.size()));
  }
}

// The live engine when it can be built, else the pad keeps the buffer it already has.
void setLive(Filler& f, int pad, const tpa::LivePad& live, const std::string& oneKit, bool hasBuffer) {
  thunder_render_live_params params = {};
  params.size = sizeof params;
  const uint64_t mask = f.tracks[static_cast<size_t>(pad)];
  params.track_mask = mask ? mask : THUNDER_RENDER_LIVE_NO_TRACKS;
  const auto* json = reinterpret_cast<const uint8_t*>(live.json.data());
  if (thunder_render_set_pad_live(f.handle, pad, live.kind, json, live.json.size(), &params) != THUNDER_RENDER_OK) {
    f.warn(pad, hasBuffer ? "could not play live. It will play its simpler rendered version."
                          : "could not be set up and will be silent.");
    return;
  }
  thunder_render_set_pad_route(f.handle, pad, THUNDER_RENDER_ROUTE_LIVE);
  thunder::JsonDoc doc;
  int choke = 0;
  bool syn = false;
  double rel = 0;
  if (!hasBuffer && doc.parse(oneKit) && tpa::kitEntryOf(doc.root(), 0, &choke, &syn, &rel))
    thunder_render_set_pad_kit(f.handle, pad, choke, syn, rel);
}

bool hasFont(const RenderOptions& o) { return (o.gmFont && o.gmFontBytes > 0) || o.gmFontRead; }

// Hands the render the font, once. The engine copies it, so one read here is let go straight away.
bool addFont(Filler& f) {
  if (f.font != kNoFont) return true;
  const uint8_t* bytes = f.options.gmFont;
  size_t size = f.options.gmFontBytes;
  std::vector<uint8_t> local;
  std::vector<uint8_t>& read = f.cache ? f.cache->font : local;
  if (!bytes || size == 0) {
    if (read.empty()) read = f.options.gmFontRead();
    bytes = read.data();
    size = read.size();
  }
  const int id = size ? thunder_render_add_font(f.handle, bytes, size) : -1;
  if (id >= 0) f.font = id;
  return id >= 0;
}

// The MIDI keys the pad's notes start on, by the player's own rule (sf_live.cpp, SfPool::note). Only their zones are
// decoded: a whole Grand Piano is 191 MB of the render's 512.
std::vector<uint8_t> keysOf(const Filler& f, int pad, double trans) {
  std::set<uint8_t> keys;
  const auto found = f.rates.find(pad);
  if (found != f.rates.end())
    for (double rate : found->second) {
      const double key = thunder::js_round(60 + 12 * thunder::js_log2(std::max(1e-4, rate)) + trans);
      keys.insert(static_cast<uint8_t>(std::min(127.0, std::max(0.0, key))));
    }
  return {keys.begin(), keys.end()};
}

void setSoundFont(Filler& f, int pad, const tpa::SfPadSpec& sf) {
  if (!sf.builtIn) return f.warn(pad, "uses your own SoundFont, which is not in the file. It will be silent.");
  if (!hasFont(f.options))
    return f.warn(pad, "uses the General MIDI SoundFont, which was not supplied. It will be silent.");
  const std::vector<uint8_t> keys = keysOf(f, pad, sf.P.trans);
  if (keys.empty()) return;   // no note of the song starts on this pad
  if (!addFont(f) || thunder_render_set_pad_sf(f.handle, pad, f.font, sf.bank, sf.prog, &sf.P, keys.data(),
                                               keys.size()) != THUNDER_RENDER_OK) {
    return f.warn(pad, "could not load its SoundFont sound and will be silent.");
  }
  thunder_render_set_pad_route(f.handle, pad, THUNDER_RENDER_ROUTE_SF);
  thunder_render_set_pad_kit(f.handle, pad, sf.choke, sf.syn, sf.rel);
}

void fillPad(Filler& f, int pad) {
  const std::string oneKit = oneVoiceKit(f.kit, pad);
  std::unique_ptr<tpa::PadSet> own;
  std::unique_ptr<tpa::PadSet>& held = f.cache ? f.cache->pads[pad] : own;
  if (!held) {
    auto made = std::make_unique<tpa::PadSet>();
    if (!tpa::renderPads(oneKit, f.song.bpm, f.song.lpb, f.options.sampleRate, made.get()))
      return f.warn(pad, "could not be rendered and will be silent.");
    held = std::move(made);
  }
  const tpa::PadSet& set = *held;
  for (const tpa::SfPadSpec& sf : set.sf) setSoundFont(f, pad, sf);
  bool buffer = false;
  for (const tpa::RenderedPad& p : set.pads) {
    if (!setSampler(f, pad, p)) continue;
    buffer = true;
    setChop(f, pad, p);
  }
  for (const tpa::LivePad& live : set.live) setLive(f, pad, live, oneKit, buffer);
  if (set.pads.empty() && set.live.empty() && set.sf.empty())
    f.warn(pad, "could not be rendered and will be silent.");
  for (const std::string& n : set.notes)   // the engine's words, for a sample it could not read (one the file lacks: fit.cpp)
    if (n.find(" refused (") != std::string::npos && n.find("reference only") == std::string::npos)
      f.warn(pad, "has a sample that could not be read. It will play without it.");
  if (set.dry > 0) f.warn(pad, "has a pad effect this app does not have. It will play without it.");
}

// The pads the arrangement plays: by its instruments, and by the live host's wider rule, which also knows the
// instruments of PERFORM parts.
std::set<int> padsToFill(Filler& f, const std::string& songJson) {
  std::set<int> pads = usedPads(f.song, scanUsage(f.song));
  std::vector<uint64_t> need(THUNDER_LIVE_PADS, 0);
  if (tpa::livePadTracks(songJson, tpa::LivePlayCtx(), false, need.data()))
    for (int p = 0; p < THUNDER_LIVE_PADS; p++) {
      f.tracks[static_cast<size_t>(p)] = need[static_cast<size_t>(p)] & tpa::kLiveAllTracks;
      if (need[static_cast<size_t>(p)]) pads.insert(p);
    }
  else
    f.tracks.assign(THUNDER_LIVE_PADS, tpa::kLiveAllTracks);
  return pads;
}

// The rates of every note, by pad, when one of these pads is a SoundFont's and there is a font for it.
void collectRates(Filler& f, const std::set<int>& pads, const std::function<void(double)>& tick) {
  const Json voices = f.kit.arr("voices");
  const bool wanted = hasFont(f.options) && std::any_of(pads.begin(), pads.end(), [voices](int pad) {
    return voices.at(static_cast<size_t>(pad)).str("engine") == "sf";
  });
  if (!wanted) return;
  forEachNote(f.song, f.options.seed, std::min(f.options.maxSeconds, 1200.0), [&tick] { tick(0); },
              [&f](const thunder::SeqEvent& e) {
                if (e.pad >= 0 && e.pad < THUNDER_RENDER_PADS && e.rate > 0 && std::isfinite(e.rate))
                  f.rates[static_cast<int>(e.pad)].insert(e.rate);
              });
}

}  // namespace

void fillPads(thunder_render* handle, const SongFile& file, const thunder::Song& song, const RenderOptions& options,
              const std::function<void(double)>& tick, std::vector<std::string>* warnings, PadCache* cache) {
  thunder::JsonDoc doc;
  if (file.kit.empty() || !doc.parse(file.kit) || !doc.root().arr("voices").isArr()) {
    warnings->push_back("The file has no pads, so the song may be silent.");
    return;
  }
  Filler f{handle, song, options, doc.root(), warnings, std::vector<uint64_t>(THUNDER_LIVE_PADS, 0)};
  f.cache = cache;
  const Json voices = f.kit.arr("voices");
  const std::set<int> pads = padsToFill(f, file.renderSong);
  collectRates(f, pads, tick);
  size_t done = 0;
  for (int pad : pads) {
    tick(static_cast<double>(done++) / static_cast<double>(pads.size()));
    if (pad < 0 || pad >= THUNDER_RENDER_PADS || !voices.at(static_cast<size_t>(pad)).isObj()) continue;
    try {
      fillPad(f, pad);
    } catch (...) {
      f.warn(pad, "could not be rendered and will be silent.");
    }
  }
}

}  // namespace tp
