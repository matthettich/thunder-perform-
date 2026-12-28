#include "session.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "json.h"
#include "transport.h"   // kMinBpm/kMaxBpm: the set's tempo range and the transport's are one pair

namespace tp {
namespace session {
namespace {

int clampInt(double v, int lo, int hi) {
  if (!std::isfinite(v)) return lo;
  const double r = std::floor(v + 0.5);
  return r < lo ? lo : r > hi ? hi : (int)r;
}

std::string textOr(const json::Value* v, const std::string& fallback) { return v ? v->text(fallback) : fallback; }
double numOr(const json::Value* v, double fallback) { return v ? v->num(fallback) : fallback; }
bool flagOr(const json::Value* v, bool fallback) { return v ? v->flag(fallback) : fallback; }

// At most `limit` bytes, never ending inside a UTF-8 character.
std::string cutUtf8(const std::string& text, size_t limit) {
  if (text.size() <= limit) return text;
  size_t n = limit;
  while (n > 0 && ((unsigned char)text[n] & 0xc0) == 0x80) n--;
  return text.substr(0, n);
}

}  // namespace

const char* quantizeName(Quantize q) {
  switch (q) {
    case Quantize::Inherit: return "inherit";
    case Quantize::None: return "none";
    case Quantize::Sixteenth: return "1/16";
    case Quantize::Eighth: return "1/8";
    case Quantize::Quarter: return "1/4";
    case Quantize::Half: return "1/2";
    case Quantize::Bar1: return "1bar";
    case Quantize::Bar2: return "2bars";
    case Quantize::Bar4: return "4bars";
    case Quantize::Bar8: return "8bars";
  }
  return "1bar";
}

bool parseQuantize(const std::string& text, Quantize* out) {
  static const Quantize all[] = {Quantize::Inherit, Quantize::None, Quantize::Sixteenth, Quantize::Eighth,
                                 Quantize::Quarter, Quantize::Half, Quantize::Bar1, Quantize::Bar2,
                                 Quantize::Bar4, Quantize::Bar8};
  for (Quantize q : all) {
    if (text == quantizeName(q)) {
      if (out) *out = q;
      return true;
    }
  }
  return false;
}

double quantizeBeats(Quantize q) {
  switch (q) {
    case Quantize::Sixteenth: return 0.25;
    case Quantize::Eighth: return 0.5;
    case Quantize::Quarter: return 1.0;
    case Quantize::Half: return 2.0;
    case Quantize::Bar1: return 4.0;
    case Quantize::Bar2: return 8.0;
    case Quantize::Bar4: return 16.0;
    case Quantize::Bar8: return 32.0;
    case Quantize::None:
    case Quantize::Inherit: return 0.0;
  }
  return 0.0;
}

const char* launchModeName(LaunchMode m) {
  switch (m) {
    case LaunchMode::Trigger: return "trigger";
    case LaunchMode::Gate: return "gate";
    case LaunchMode::Toggle: return "toggle";
    case LaunchMode::Repeat: return "repeat";
  }
  return "trigger";
}

bool parseLaunchMode(const std::string& text, LaunchMode* out) {
  static const LaunchMode all[] = {LaunchMode::Trigger, LaunchMode::Gate, LaunchMode::Toggle, LaunchMode::Repeat};
  for (LaunchMode m : all) {
    if (text == launchModeName(m)) {
      if (out) *out = m;
      return true;
    }
  }
  return false;
}

const char* crossfaderAssignName(CrossfaderAssign a) {
  switch (a) {
    case CrossfaderAssign::Off: return "off";
    case CrossfaderAssign::A: return "a";
    case CrossfaderAssign::B: return "b";
  }
  return "off";
}

bool parseCrossfaderAssign(const std::string& text, CrossfaderAssign* out) {
  static const CrossfaderAssign all[] = {CrossfaderAssign::Off, CrossfaderAssign::A, CrossfaderAssign::B};
  for (CrossfaderAssign a : all) {
    if (text == crossfaderAssignName(a)) {
      if (out) *out = a;
      return true;
    }
  }
  return false;
}

const char* crossfaderCurveName(CrossfaderCurve c) {
  switch (c) {
    case CrossfaderCurve::Smooth: return "smooth";
    case CrossfaderCurve::ConstantPower: return "constant-power";
    case CrossfaderCurve::Sharp: return "sharp";
  }
  return "constant-power";
}

bool parseCrossfaderCurve(const std::string& text, CrossfaderCurve* out) {
  static const CrossfaderCurve all[] = {CrossfaderCurve::Smooth, CrossfaderCurve::ConstantPower,
                                        CrossfaderCurve::Sharp};
  for (CrossfaderCurve c : all) {
    if (text == crossfaderCurveName(c)) {
      if (out) *out = c;
      return true;
    }
  }
  return false;
}

void crossfaderGains(double position, CrossfaderCurve curve, double* a, double* b) {
  const double t = within(std::isfinite(position) ? position : 0.0, 0.0, 1.0);
  double ga = 1.0 - t, gb = t;
  switch (curve) {
    case CrossfaderCurve::Smooth: {
      // Smoothstep: flat at both ends, no corner in the middle.
      const double s = t * t * (3.0 - 2.0 * t);
      ga = 1.0 - s;
      gb = s;
      break;
    }
    case CrossfaderCurve::ConstantPower:
      // cos/sin: ga^2 + gb^2 == 1 at every position, the usual equal-power law.
      ga = std::cos(t * 3.14159265358979323846 * 0.5);
      gb = std::sin(t * 3.14159265358979323846 * 0.5);
      break;
    case CrossfaderCurve::Sharp:
      // A hard cut at the centre: the DJ switch, not a blend.
      ga = t < 0.5 ? 1.0 : 0.0;
      gb = t < 0.5 ? 0.0 : 1.0;
      break;
  }
  if (a) *a = ga;
  if (b) *b = gb;
}

int64_t Clip::lengthFrames(int deviceRate) const {
  if (frames <= 0 || rate <= 0 || deviceRate <= 0) return 0;
  const long double n = (long double)regionFrames() * (long double)deviceRate / (long double)rate;
  if (n > 9.0e15L) return 0;   // decades of audio: a corrupt file, not a clip
  return (int64_t)std::llround(n);
}

void Clip::setRegion(int64_t from, int64_t to) {
  if (to <= 0 || to > frames) to = frames;
  from = std::max<int64_t>(0, std::min(from, frames - kMinRegion));
  to = std::min(frames, std::max(to, from + kMinRegion));
  start = from;
  end = to == frames ? 0 : to;
  rewarp();
}

double Clip::beatAt(double frame) const {
  if (warp.size() < 2) return rate > 0 ? frame / (double)rate * bpm / 60.0 : 0.0;
  size_t i = (size_t)(std::upper_bound(warp.begin(), warp.end(), frame, [](double f, const WarpMarker& m) { return f < (double)m.frame; }) - warp.begin());
  i = std::min(std::max<size_t>(i, 1), warp.size() - 1);
  const WarpMarker &a = warp[i - 1], &b = warp[i];
  return a.beat + (frame - (double)a.frame) * (b.beat - a.beat) / (double)(b.frame - a.frame);
}
double Clip::frameAt(double beat) const {
  if (warp.size() < 2) return bpm > 0.0 ? beat * 60.0 / bpm * (double)rate : 0.0;
  size_t i = (size_t)(std::upper_bound(warp.begin(), warp.end(), beat, [](double b, const WarpMarker& m) { return b < m.beat; }) - warp.begin());
  i = std::min(std::max<size_t>(i, 1), warp.size() - 1);
  const WarpMarker &a = warp[i - 1], &b = warp[i];
  return (double)a.frame + (beat - a.beat) * (double)(b.frame - a.frame) / (b.beat - a.beat);
}
void Clip::rewarp() {
  if (!warped() || rate <= 0) return;
  bpm = (beatAt((double)regionEnd()) - beatAt((double)start)) * 60.0 * (double)rate / (double)regionFrames();
}
std::vector<WarpPoint> Clip::warpPoints() const {
  std::vector<WarpPoint> out;
  if (!warped()) return out;
  const double from = beatAt((double)start), beats = beatAt((double)regionEnd()) - from, length = (double)regionFrames();
  out.push_back({0.0, 0.0});
  if (beats > 0.0)
    for (const WarpMarker& m : warp) {
      const WarpPoint p{(m.beat - from) / beats, (double)(m.frame - start)};
      if (p.in >= out.back().in + 1.0 && p.in <= length - 1.0 && p.out > out.back().out && p.out < 1.0) out.push_back(p);
    }
  out.push_back({1.0, length});
  return out;
}
double Clip::beats() const {
  if (!(bpm > 0.0) || !std::isfinite(bpm) || frames <= 0 || rate <= 0) return 0.0;
  const double n = (double)regionFrames() / (double)rate * bpm / 60.0;
  const double whole = std::round(n);
  return whole >= 1.0 && std::fabs(n - whole) <= 0.02 ? whole : n;
}

bool Clip::setStemGroups(std::vector<StemGroup> groups) {
  if (!fromSong() || !validStemGroups(groups)) return false;
  stemGroups = std::move(groups);
  for (StemGroup& g : stemGroups)
    if (g.kind == StemGroup::Kind::Effect) g.tracks = 0;   // the song says where they are
  stemKey.clear();
  layers.clear();
  return true;
}

void Clip::clearStems() {
  stemGroups.clear();
  stemKey.clear();
  layers.clear();
  for (StemFader& f : faders) f = StemFader();
}

void Set::reset(int trackCount, int sceneCount) {
  trackCount = std::min(kMaxTracks, std::max(1, trackCount));
  sceneCount = std::min(kMaxScenes, std::max(1, sceneCount));
  name = "Untitled";
  bpm = 120.0;
  quantize = Quantize::Bar1;
  masterVolume = 224;
  crossfader = 0.0;
  crossfaderCurve = CrossfaderCurve::ConstantPower;
  tracks.assign((size_t)trackCount, Track());
  for (int i = 0; i < trackCount; i++) tracks[(size_t)i].name = "Track " + std::to_string(i + 1);
  scenes.assign((size_t)sceneCount, Scene());
  for (int i = 0; i < sceneCount; i++) scenes[(size_t)i].name = "Scene " + std::to_string(i + 1);
  clips.clear();
  midi.clear();
  cells.assign((size_t)(trackCount * sceneCount), Cell());
}

Set starterSet() {
  // The demo the app opens with (session.h). Names and colours only: nothing here has audio yet, and the grid says so
  // by drawing a clip that was never imported in a dimmer ink.
  struct Row {
    const char* track;
    const char* color;
    const char* clips[3];
  };
  static const Row rows[4] = {
      {"DRUMS", "#2f8fd0", {"Intro Beat", "Four Floor", "Break"}},
      {"BASS", "#1f9e5a", {"Sub Intro", "Rolling Bass", "Bass Drop"}},
      {"KEYS", "#d9a514", {"Pad Swell", "Stabs", "Chord Wash"}},
      {"VOX", "#a8246c", {"Vox Chop", "Hook", "Vox Out"}},
  };
  static const char* const scenes[4] = {"INTRO", "GROOVE", "BREAK", "OUTRO"};

  Set set;
  set.reset(4, 4);
  set.name = "First Set";
  for (int s = 0; s < 4; s++) set.scenes[(size_t)s].name = scenes[s];
  for (int t = 0; t < 4; t++) {
    set.tracks[(size_t)t].name = rows[t].track;
    set.tracks[(size_t)t].crossfader = t < 2 ? CrossfaderAssign::A : CrossfaderAssign::B;
    for (int s = 0; s < 3; s++) {
      Clip clip;
      clip.name = rows[t].clips[s];
      clip.color = rows[t].color;
      clip.frames = 96000;   // one bar at 120 BPM and 48 kHz; the file will set the real length
      clip.rate = 48000;
      set.addClip(t, s, clip);
    }
    set.setStopCell(t, 3);
  }
  return set;
}

bool Set::valid(std::string* error) const {
  auto bad = [&](const std::string& why) {
    if (error) *error = why;
    return false;
  };
  if (!std::isfinite(bpm) || bpm < kMinBpm || bpm > kMaxBpm) return bad("the tempo must be 20 .. 400 BPM");
  if (quantize == Quantize::Inherit) return bad("the set's quantize cannot be \"inherit\"");
  if (tracks.empty() || tracks.size() > (size_t)kMaxTracks) return bad("1 .. 32 tracks");
  if (scenes.empty() || scenes.size() > (size_t)kMaxScenes) return bad("1 .. 256 scenes");
  if (cells.size() != tracks.size() * scenes.size()) return bad("the grid is not tracks x scenes");
  if (midi.size() > kMaxMidiBindings) return bad("too many MIDI bindings");
  for (const MidiBinding& b : midi)
    if (!b.valid()) return bad("a MIDI binding is not one");
  if (masterVolume < 0 || masterVolume > 255) return bad("the master volume must be 0 .. 255");
  if (!std::isfinite(crossfader) || crossfader < 0.0 || crossfader > 1.0) return bad("the crossfader is 0 .. 1");
  for (size_t i = 0; i < tracks.size(); i++) {
    const Track& t = tracks[i];
    if (t.volume < 0 || t.volume > 255) return bad("track " + std::to_string(i) + ": the volume must be 0 .. 255");
    for (int band : t.eq)
      if (band < 0 || band > 255) return bad("track " + std::to_string(i) + ": an EQ band must be 0 .. 255");
    for (int v : t.sends)
      if (v < 0 || v > 255) return bad("track " + std::to_string(i) + ": a send must be 0 .. 255");
    if (t.echo < 0 || t.echo > 3) return bad("track " + std::to_string(i) + ": the delay time must be 0 .. 3");
    if (t.filter < -1000 || t.filter > 1000) return bad("track " + std::to_string(i) + ": the filter must be -1000 .. 1000");
    if (t.pan < 0 || t.pan > 255) return bad("track " + std::to_string(i) + ": the pan must be 0 .. 255");
  }
  for (size_t i = 0; i < clips.size(); i++) {
    const Clip& c = clips[i];
    if (c.frames < 0) return bad("clip " + std::to_string(i) + ": a negative length");
    if (c.warp.size() > Clip::kMaxWarp) return bad("clip " + std::to_string(i) + ": too many warp markers");
    for (size_t k = 0; k < c.warp.size(); k++)
      if (!std::isfinite(c.warp[k].beat) || c.warp[k].frame < 0 ||
          (k && (c.warp[k].frame <= c.warp[k - 1].frame || c.warp[k].beat <= c.warp[k - 1].beat)))
        return bad("clip " + std::to_string(i) + ": the warp markers must rise in time and in beats");
    if (c.start < 0 || c.end < 0 || (c.frames > 0 && c.regionEnd() <= c.start))
      return bad("clip " + std::to_string(i) + ": its start and end are not a part of the file");
    if (c.rate < kMinRate || c.rate > kMaxRate) return bad("clip " + std::to_string(i) + ": the rate is out of range");
    if (!std::isfinite(c.bpm) || c.bpm < 0.0 || c.bpm > 1000.0) return bad("clip " + std::to_string(i) + ": the tempo must be 0 .. 1000");
    if (!std::isfinite(c.gainDb)) return bad("clip " + std::to_string(i) + ": the gain is not finite");
    if (!validStemGroups(c.stemGroups)) return bad("clip " + std::to_string(i) + ": its stem groups are not 1 .. 8, each once and of one kind");
    if (c.layers.size() > (size_t)kStemIds) return bad("clip " + std::to_string(i) + ": too many stem layers");
    for (const StemLayer& l : c.layers)
      if (l.id < 0 || l.id > kMaxStemGroups || l.file.empty() || !std::isfinite(l.scale) || l.scale < 0.0 || l.scale > 1e6)
        return bad("clip " + std::to_string(i) + ": a stem layer is not one");
    for (const StemFader& f : c.faders)
      if (!(f.level >= 0.0 && f.level <= kMaxStemLevel && f.lowCutHz >= 0.0 && f.lowCutHz <= kMaxStemCutHz &&
            f.highCutHz >= 0.0 && f.highCutHz <= kMaxStemCutHz))
        return bad("clip " + std::to_string(i) + ": a stem fader is out of range");
  }
  std::vector<bool> seen(clips.size(), false);
  for (size_t i = 0; i < cells.size(); i++) {
    const Cell& c = cells[i];
    if (c.kind == CellKind::Stop) {
      if (c.clip != -1) return bad("a stop slot names a clip");
      continue;
    }
    if (c.kind == CellKind::Empty) {
      if (c.clip != -1) return bad("an empty slot names a clip");
      continue;
    }
    if (c.clip < 0 || (size_t)c.clip >= clips.size()) return bad("a grid slot names a clip that does not exist");
    if (seen[(size_t)c.clip]) return bad("clip " + std::to_string(c.clip) + " is in more than one slot");
    seen[(size_t)c.clip] = true;
  }
  if (error) error->clear();
  return true;
}

bool Set::inGrid(int track, int scene) const {
  return track >= 0 && track < trackCount() && scene >= 0 && scene < sceneCount();
}

const Cell& Set::cell(int track, int scene) const {
  static const Cell empty;
  if (!inGrid(track, scene)) return empty;
  return cells[(size_t)track * scenes.size() + (size_t)scene];
}

void Set::setCell(int track, int scene, Cell c) {
  if (!inGrid(track, scene)) return;
  cells[(size_t)track * scenes.size() + (size_t)scene] = c;
}

int Set::clipAt(int track, int scene) const {
  const Cell& c = cell(track, scene);
  return c.kind == CellKind::Clip ? c.clip : -1;
}

void Set::setStopCell(int track, int scene) {
  Cell c;
  c.kind = CellKind::Stop;
  setCell(track, scene, c);
}

int Set::addClip(int track, int scene, Clip clip) {
  if (!inGrid(track, scene)) return -1;
  clips.push_back(std::move(clip));
  Cell c;
  c.kind = CellKind::Clip;
  c.clip = (int)clips.size() - 1;
  setCell(track, scene, c);
  return c.clip;
}

void Set::resizeGrid(int trackCount, int sceneCount) {
  const int nt = std::min(kMaxTracks, std::max(1, trackCount));
  const int ns = std::min(kMaxScenes, std::max(1, sceneCount));
  std::vector<Cell> grid((size_t)(nt * ns));
  for (int t = 0; t < std::min(nt, this->trackCount()); t++)
    for (int s = 0; s < std::min(ns, this->sceneCount()); s++) grid[(size_t)(t * ns + s)] = cell(t, s);
  const int hadTracks = this->trackCount(), hadScenes = this->sceneCount();
  tracks.resize((size_t)nt);
  scenes.resize((size_t)ns);
  for (int t = hadTracks; t < nt; t++) tracks[(size_t)t].name = "Track " + std::to_string(t + 1);
  for (int s = hadScenes; s < ns; s++) scenes[(size_t)s].name = "Scene " + std::to_string(s + 1);
  cells = std::move(grid);
}

bool Set::clipInUse(int index) const {
  for (const Cell& c : cells)
    if (c.kind == CellKind::Clip && c.clip == index) return true;
  return false;
}

Set Set::compacted() const {
  Set out = *this;
  out.clips.clear();
  std::vector<int> moved(clips.size(), -1);
  for (size_t i = 0; i < clips.size(); i++) {
    if (!clipInUse((int)i)) continue;
    moved[i] = (int)out.clips.size();
    out.clips.push_back(clips[i]);
  }
  for (Cell& c : out.cells)
    if (c.kind == CellKind::Clip && c.clip >= 0 && (size_t)c.clip < moved.size()) c.clip = moved[(size_t)c.clip];
  return out;
}

const Clip* Set::clip(int index) const {
  return index >= 0 && (size_t)index < clips.size() ? &clips[(size_t)index] : nullptr;
}

Clip* Set::clip(int index) {
  return index >= 0 && (size_t)index < clips.size() ? &clips[(size_t)index] : nullptr;
}

Quantize Set::effectiveQuantize(int clipIndex) const {
  const Clip* c = clip(clipIndex);
  if (!c || c->quantize == Quantize::Inherit) return quantize;
  return c->quantize;
}

std::string toJson(const Set& set) {
  // JSON has no nan and no inf. saveSet validates before it calls this, but the writer is the last place a non-finite
  // number could become a file nothing can read, so it refuses one here too — returning nothing, not a truncated
  // document (the session core's review, finding 3).
  std::string why;
  if (!set.valid(&why)) return std::string();

  json::Value root = json::Value::objectOf();
  root.set("format", json::Value::of(std::string("thunder-perform-set")));
  root.set("version", json::Value::of(1));
  root.set("name", json::Value::of(set.name));
  root.set("bpm", json::Value::of(set.bpm));
  root.set("quantize", json::Value::of(std::string(quantizeName(set.quantize))));

  json::Value master = json::Value::objectOf();
  master.set("volume", json::Value::of(set.masterVolume));
  master.set("crossfader", json::Value::of(set.crossfader));
  master.set("curve", json::Value::of(std::string(crossfaderCurveName(set.crossfaderCurve))));
  root.set("master", std::move(master));

  json::Value tracks = json::Value::arrayOf();
  for (const Track& t : set.tracks) {
    json::Value o = json::Value::objectOf();
    o.set("name", json::Value::of(t.name));
    o.set("volume", json::Value::of(t.volume));
    o.set("pan", json::Value::of(t.pan));
    o.set("eqLow", json::Value::of(t.eq[0]));
    o.set("eqMid", json::Value::of(t.eq[1]));
    o.set("eqHigh", json::Value::of(t.eq[2]));
    o.set("filter", json::Value::of(t.filter));
    o.set("delay", json::Value::of(t.sends[0]));
    o.set("reverb", json::Value::of(t.sends[1]));
    o.set("echo", json::Value::of(t.echo));
    o.set("mute", json::Value::of(t.mute));
    o.set("solo", json::Value::of(t.solo));
    o.set("crossfader", json::Value::of(std::string(crossfaderAssignName(t.crossfader))));
    tracks.array.push_back(std::move(o));
  }
  root.set("tracks", std::move(tracks));

  json::Value scenes = json::Value::arrayOf();
  for (const Scene& s : set.scenes) {
    json::Value o = json::Value::objectOf();
    o.set("name", json::Value::of(s.name));
    o.set("color", json::Value::of(s.color));
    scenes.array.push_back(std::move(o));
  }
  root.set("scenes", std::move(scenes));

  json::Value clips = json::Value::arrayOf();
  for (const Clip& c : set.clips) {
    json::Value o = json::Value::objectOf();
    o.set("name", json::Value::of(c.name));
    o.set("color", json::Value::of(c.color));
    o.set("audio", json::Value::of(c.audio));
    o.set("frames", json::Value::of((double)c.frames));
    o.set("start", json::Value::of((double)c.start));
    o.set("end", json::Value::of((double)c.end));
    o.set("rate", json::Value::of(c.rate));
    o.set("gainDb", json::Value::of(c.gainDb));
    o.set("quantize", json::Value::of(std::string(quantizeName(c.quantize))));
    o.set("mode", json::Value::of(std::string(launchModeName(c.mode))));
    o.set("legato", json::Value::of(c.legato));
    o.set("loop", json::Value::of(c.loop));
    o.set("bpm", json::Value::of(c.bpm));
    o.set("sync", json::Value::of(c.sync));
    o.set("keepPitch", json::Value::of(c.keepPitch));
    if (!c.warp.empty()) {   // frame, beat, frame, beat, ...
      json::Value marks = json::Value::arrayOf();
      for (const WarpMarker& m : c.warp) {
        marks.array.push_back(json::Value::of((double)m.frame));
        marks.array.push_back(json::Value::of(m.beat));
      }
      o.set("warp", std::move(marks));
    }
    if (!c.song.empty()) o.set("song", json::Value::of(c.song));
    if (!c.songFrom.empty()) o.set("songFrom", json::Value::of(c.songFrom));
    if (!c.songKey.empty()) o.set("songKey", json::Value::of(c.songKey));
    if (!c.songNotes.empty()) {
      json::Value notes = json::Value::arrayOf();
      for (const std::string& n : c.songNotes) notes.array.push_back(json::Value::of(n));
      o.set("songNotes", std::move(notes));
    }
    // Only when there is something to say: a set without stems is written as it always was.
    if (!c.stemGroups.empty()) {
      json::Value groups = json::Value::arrayOf();
      for (const StemGroup& g : c.stemGroups) {
        json::Value one = json::Value::objectOf();
        one.set("id", json::Value::of(g.id));
        one.set("name", json::Value::of(g.name));
        one.set("kind", json::Value::of(std::string(g.kind == StemGroup::Kind::Effect ? "effect" : "tracks")));
        if (g.kind == StemGroup::Kind::Tracks) one.set("tracks", json::Value::of((double)g.tracks));
        groups.array.push_back(std::move(one));
      }
      o.set("stemGroups", std::move(groups));
    }
    if (c.stemsOff) o.set("stemsOff", json::Value::of(true));
    if (!c.stemKey.empty()) o.set("stemKey", json::Value::of(c.stemKey));
    if (!c.layers.empty()) {
      json::Value layers = json::Value::arrayOf();
      for (const StemLayer& l : c.layers) {
        json::Value one = json::Value::objectOf();
        one.set("id", json::Value::of(l.id));
        one.set("file", json::Value::of(l.file));
        one.set("scale", json::Value::of(l.scale));
        if (l.silent) one.set("silent", json::Value::of(true));
        layers.array.push_back(std::move(one));
      }
      o.set("stems", std::move(layers));
    }
    json::Value faders = json::Value::arrayOf();
    for (int id = 0; id < kStemIds; id++) {
      const StemFader& f = c.faders[id];
      if (f.flat()) continue;
      json::Value one = json::Value::objectOf();
      one.set("id", json::Value::of(id));
      one.set("level", json::Value::of(f.level));
      one.set("lowCut", json::Value::of(f.lowCutHz));
      one.set("highCut", json::Value::of(f.highCutHz));
      faders.array.push_back(std::move(one));
    }
    if (!faders.array.empty()) o.set("stemFaders", std::move(faders));
    clips.array.push_back(std::move(o));
  }
  root.set("clips", std::move(clips));

  // One row per track, one column per scene: null (empty), a clip index, or "stop". Compact on purpose: a grid is
  // read by a person as a grid.
  json::Value grid = json::Value::arrayOf();
  for (int t = 0; t < set.trackCount(); t++) {
    json::Value row = json::Value::arrayOf();
    for (int s = 0; s < set.sceneCount(); s++) {
      const Cell& c = set.cell(t, s);
      if (c.kind == CellKind::Clip) row.array.push_back(json::Value::of(c.clip));
      else if (c.kind == CellKind::Stop) row.array.push_back(json::Value::of(std::string("stop")));
      else row.array.push_back(json::Value::null());
    }
    grid.array.push_back(std::move(row));
  }
  root.set("cells", std::move(grid));
  if (!set.midi.empty()) root.set("midi", midiToJson(set.midi));

  return json::write(root, 2);
}

bool fromJson(const std::string& text, Set* out, std::string* error) {
  if (!out) return false;
  auto bad = [&](const std::string& why) {
    if (error) *error = why;
    return false;
  };
  json::Value root;
  std::string parseError;
  if (!json::parse(text, &root, &parseError)) return bad("not JSON: " + parseError);
  if (!root.isObject()) return bad("the set is not a JSON object");

  if (const json::Value* format = root.find("format")) {
    if (!format->isString() || format->string != "thunder-perform-set")
      return bad("not a Thunder Perform set (format " + format->text("?") + ")");
  }
  if (const json::Value* version = root.find("version")) {
    const double v = version->num(0);
    if (!std::isfinite(v) || v < 1) return bad("the set's version is not a number");
    if (v > 1) return bad("the set's version " + std::to_string((int)v) + " is newer than this build (1)");
  }

  Set set;
  set.name = textOr(root.find("name"), "Untitled");
  set.bpm = numOr(root.find("bpm"), 120.0);
  set.quantize = Quantize::Bar1;
  if (const json::Value* q = root.find("quantize")) {
    if (q->isString()) {
      if (!parseQuantize(q->string, &set.quantize) || set.quantize == Quantize::Inherit)
        return bad("unknown set quantize: " + q->string);
    }
  }

  if (const json::Value* master = root.find("master")) {
    if (master->isObject()) {
      set.masterVolume = clampInt(numOr(master->find("volume"), 224), 0, 255);
      const double xf = numOr(master->find("crossfader"), 0.0);
      set.crossfader = std::isfinite(xf) ? std::min(1.0, std::max(0.0, xf)) : 0.0;
      if (const json::Value* curve = master->find("curve")) {
        if (curve->isString() && !parseCrossfaderCurve(curve->string, &set.crossfaderCurve))
          return bad("unknown crossfader curve: " + curve->string);
      }
    }
  }

  const json::Value* tracks = root.find("tracks");
  if (!tracks || !tracks->isArray() || tracks->array.empty()) return bad("the set has no tracks");
  if (tracks->array.size() > (size_t)kMaxTracks) return bad("more than 32 tracks");
  for (size_t i = 0; i < tracks->array.size(); i++) {
    const json::Value& o = tracks->array[i];
    Track t;
    t.name = "Track " + std::to_string(i + 1);
    if (o.isObject()) {
      t.name = textOr(o.find("name"), t.name);
      t.volume = clampInt(numOr(o.find("volume"), 224), 0, 255);
      t.pan = clampInt(numOr(o.find("pan"), 128), 0, 255);
      t.eq[0] = clampInt(numOr(o.find("eqLow"), 255), 0, 255);
      t.eq[1] = clampInt(numOr(o.find("eqMid"), 255), 0, 255);
      t.eq[2] = clampInt(numOr(o.find("eqHigh"), 255), 0, 255);
      t.filter = clampInt(numOr(o.find("filter"), 0), -1000, 1000);
      t.sends[0] = clampInt(numOr(o.find("delay"), 0), 0, 255);
      t.sends[1] = clampInt(numOr(o.find("reverb"), 0), 0, 255);
      t.echo = clampInt(numOr(o.find("echo"), 1), 0, 3);
      t.mute = flagOr(o.find("mute"), false);
      t.solo = flagOr(o.find("solo"), false);
      if (const json::Value* xf = o.find("crossfader")) {
        if (xf->isString() && !parseCrossfaderAssign(xf->string, &t.crossfader))
          return bad("track " + std::to_string(i) + ": unknown crossfader assign: " + xf->string);
      }
    }
    set.tracks.push_back(std::move(t));
  }

  const json::Value* scenes = root.find("scenes");
  if (!scenes || !scenes->isArray() || scenes->array.empty()) return bad("the set has no scenes");
  if (scenes->array.size() > (size_t)kMaxScenes) return bad("more than 256 scenes");
  for (size_t i = 0; i < scenes->array.size(); i++) {
    const json::Value& o = scenes->array[i];
    Scene s;
    s.name = "Scene " + std::to_string(i + 1);
    if (o.isObject()) {
      s.name = textOr(o.find("name"), s.name);
      s.color = textOr(o.find("color"), s.color);
    }
    set.scenes.push_back(std::move(s));
  }

  const json::Value* clips = root.find("clips");
  if (clips && !clips->isArray()) return bad("clips is not an array");
  if (clips) {
    for (size_t i = 0; i < clips->array.size(); i++) {
      const json::Value& o = clips->array[i];
      if (!o.isObject()) return bad("clip " + std::to_string(i) + " is not an object");
      Clip c;
      c.name = textOr(o.find("name"), "Clip " + std::to_string(i + 1));
      c.color = textOr(o.find("color"), c.color);
      c.audio = textOr(o.find("audio"), "");
      const double frames = numOr(o.find("frames"), 0.0);
      if (!std::isfinite(frames) || frames < 0.0 || frames > 9.0e15)
        return bad("clip " + std::to_string(i) + ": the length is out of range");
      c.frames = (int64_t)std::llround(frames);
      const double from = numOr(o.find("start"), 0.0), to = numOr(o.find("end"), 0.0);
      if (std::isfinite(from) && std::isfinite(to) && from >= 0.0 && to >= 0.0 && from < 9.0e15 && to < 9.0e15 &&
          c.frames > 0 && (from > 0.0 || to > 0.0))
        c.setRegion((int64_t)std::llround(from), (int64_t)std::llround(to));   // kept inside the file
      c.rate = clampInt(numOr(o.find("rate"), 48000), kMinRate, kMaxRate);
      c.gainDb = numOr(o.find("gainDb"), 0.0);
      if (const json::Value* q = o.find("quantize")) {
        if (q->isString() && !parseQuantize(q->string, &c.quantize))
          return bad("clip " + std::to_string(i) + ": unknown quantize: " + q->string);
      }
      if (const json::Value* m = o.find("mode")) {
        if (m->isString() && !parseLaunchMode(m->string, &c.mode))
          return bad("clip " + std::to_string(i) + ": unknown launch mode: " + m->string);
      }
      c.legato = flagOr(o.find("legato"), false);
      // Decision 23: a set written before the flag existed loads as a loop, which is what a sample in a cell is.
      c.loop = flagOr(o.find("loop"), true);
      c.bpm = numOr(o.find("bpm"), 0.0);
      c.sync = flagOr(o.find("sync"), false);
      c.keepPitch = flagOr(o.find("keepPitch"), false);
      if (const json::Value* w = o.find("warp"); w && w->isArray()) {
        for (size_t k = 0; k + 1 < w->array.size() && c.warp.size() <= Clip::kMaxWarp; k += 2) {
          const double frame = numOr(&w->array[k], -1.0), beat = numOr(&w->array[k + 1], 0.0);
          if (!(frame >= 0.0 && frame <= 9.0e15)) return bad("clip " + std::to_string(i) + ": a warp marker is out of range");
          c.warp.push_back({(int64_t)std::llround(frame), beat});
        }
        for (size_t k = 1; k < c.warp.size(); k++)
          if (c.warp[k].frame <= c.warp[k - 1].frame || !(c.warp[k].beat > c.warp[k - 1].beat))
            return bad("clip " + std::to_string(i) + ": the warp markers must rise in time and in beats");
        c.rewarp();
      }
      c.song = textOr(o.find("song"), "");
      c.songFrom = cutUtf8(textOr(o.find("songFrom"), ""), 4096);
      c.songKey = textOr(o.find("songKey"), "");
      if (const json::Value* notes = o.find("songNotes"); notes && notes->isArray()) {
        for (const json::Value& v : notes->array) {
          if (c.songNotes.size() >= Clip::kMaxSongNotes) break;
          if (v.isString()) c.songNotes.push_back(cutUtf8(v.string, Clip::kMaxSongNoteBytes));
        }
      }
      if (const json::Value* groups = o.find("stemGroups"); groups && groups->isArray()) {
        for (const json::Value& v : groups->array) {
          if (c.stemGroups.size() > (size_t)kMaxStemGroups) break;   // valid() refuses it
          StemGroup g;
          g.id = clampInt(numOr(v.find("id"), 0), 0, 255);
          g.name = cutUtf8(textOr(v.find("name"), ""), 64);
          g.kind = textOr(v.find("kind"), "tracks") == "effect" ? StemGroup::Kind::Effect : StemGroup::Kind::Tracks;
          const double mask = numOr(v.find("tracks"), 0.0);
          g.tracks = g.kind == StemGroup::Kind::Tracks && mask >= 0.0 && mask <= 4294967295.0 ? (uint32_t)mask : 0u;
          c.stemGroups.push_back(std::move(g));
        }
      }
      c.stemsOff = flagOr(o.find("stemsOff"), false);
      c.stemKey = textOr(o.find("stemKey"), "");
      if (const json::Value* layers = o.find("stems"); layers && layers->isArray()) {
        for (const json::Value& v : layers->array) {
          if (c.layers.size() > (size_t)kStemIds) break;
          StemLayer l;
          l.id = clampInt(numOr(v.find("id"), -1), -1, 255);
          l.file = textOr(v.find("file"), "");
          l.scale = numOr(v.find("scale"), 1.0);
          l.silent = flagOr(v.find("silent"), false);
          c.layers.push_back(std::move(l));
        }
      }
      if (const json::Value* faders = o.find("stemFaders"); faders && faders->isArray()) {
        for (const json::Value& v : faders->array) {
          const int id = clampInt(numOr(v.find("id"), -1), -1, 255);
          if (id < 0 || id >= kStemIds) return bad("clip " + std::to_string(i) + ": a stem fader names no group");
          c.faders[id] = {numOr(v.find("level"), 1.0), numOr(v.find("lowCut"), 0.0), numOr(v.find("highCut"), 0.0)};
        }
      }
      set.clips.push_back(std::move(c));
    }
  }

  set.cells.assign((size_t)(set.trackCount() * set.sceneCount()), Cell());
  const json::Value* grid = root.find("cells");
  if (grid) {
    if (!grid->isArray()) return bad("cells is not an array");
    for (int t = 0; t < set.trackCount(); t++) {
      if ((size_t)t >= grid->array.size() || !grid->array[(size_t)t].isArray()) continue;
      const json::Value& row = grid->array[(size_t)t];
      for (int s = 0; s < set.sceneCount() && (size_t)s < row.array.size(); s++) {
        const json::Value& v = row.array[(size_t)s];
        Cell cell;
        if (v.isNumber()) {
          if (!std::isfinite(v.number) || v.number < 0.0 || v.number != std::floor(v.number) ||
              v.number >= (double)set.clips.size())
            return bad("the grid names a clip that does not exist");
          cell.kind = CellKind::Clip;
          cell.clip = (int)v.number;
        } else if (v.isString() && v.string == "stop") {
          cell.kind = CellKind::Stop;
        }
        set.setCell(t, s, cell);
      }
    }
  }

  if (const json::Value* midi = root.find("midi")) set.midi = midiFromJson(*midi);

  std::string why;
  if (!set.valid(&why)) return bad(why);
  *out = std::move(set);
  if (error) error->clear();
  return true;
}

bool writeFileWhole(const std::string& path, const std::string& text, std::string* error) {
  // Beside the file first, and in its place only when all of it is on the disk: a full disk or a crash half way leaves
  // the set that was there.
  const std::string half = path + ".saving";
  {
    std::ofstream f(half, std::ios::binary | std::ios::trunc);
    if (f) f.write(text.data(), (std::streamsize)text.size());
    if (f) f.close();   // what the stream still held is written here, so this is where a full disk shows
    if (!f) {
      f.close();
      std::error_code ignored;
      std::filesystem::remove(half, ignored);
      if (error) *error = "cannot write " + path + " (is the disk full, or the folder read-only?)";
      return false;
    }
  }
  std::error_code failed;
  std::filesystem::rename(half, path, failed);
  if (failed) {
    std::error_code ignored;
    std::filesystem::remove(half, ignored);
    if (error) *error = "cannot write " + path + ": " + failed.message();
    return false;
  }
  if (error) error->clear();
  return true;
}

bool saveSet(const Set& set, const std::string& path, std::string* error) {
  // A set the reader would refuse must never reach the disk. JSON has no nan or inf: a non-finite tempo, crossfader
  // or gain is written as `nan`/`inf`, which fromJson cannot parse at all, so the file would be unloadable. Checking
  // valid() first keeps save and load symmetric, and it runs before the file is opened, so nothing is truncated.
  std::string why;
  if (!set.valid(&why)) {
    if (error) *error = "cannot save " + path + ": " + why;
    return false;
  }
  const std::string text = toJson(set);
  if (text.empty()) {
    // Unreachable while valid() above and toJson's own check agree; if they ever stop agreeing, a refused set must not
    // leave an empty (or truncated) file behind.
    if (error) *error = "cannot save " + path + ": the set has no JSON form";
    return false;
  }
  return writeFileWhole(path, text, error);
}

bool loadSet(const std::string& path, Set* out, std::string* error) {
  std::ifstream f(path, std::ios::binary);
  if (!f) {
    if (error) *error = "cannot read " + path;
    return false;
  }
  std::ostringstream s;
  s << f.rdbuf();
  return fromJson(s.str(), out, error);
}

}  // namespace session
}  // namespace tp
