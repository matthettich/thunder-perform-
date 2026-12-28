// Phase 6, S6 and S7: a song rendered as stems, and the clip that plays them as one layered pad. Real engine
// throughout: the layers must add up to the plain render, with a shared master compressor between the tracks.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "audiofile.h"
#include "cache.h"
#include "clip.h"
#include "host.h"
#include "perform.h"
#include "session.h"
#include "stem_song.h"
#include "stemrender.h"
#include "stretch.h"
#include "thunder/render.h"
#include "tracks.h"

namespace fs = std::filesystem;
using tp::session::StemGroup;
using tp::session::StemLayer;

namespace {
int failures = 0;
void check(bool ok, const std::string& what) {
  if (!ok) {
    std::printf("FAIL: %s\n", what.c_str());
    failures++;
  }
}

fs::path dir;
std::string at(const std::string& name) { return (dir / name).generic_string(); }
std::string readAll(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

// ---- A small song: two tracks, a note every fourth step each, through one master compressor ------------------------

std::string phrase(int inst, int key, int offset) {
  std::string out = "[";
  for (int i = 0; i < 16; i++) {
    out += i ? "," : "";
    if (i % 4 == offset)
      out += "[" + std::to_string(key) + ",-1,-1,-1,-1," + std::to_string(inst) + ",-1,-1,-1,-1,-1,-1]";
    else
      out += "[-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1]";
  }
  return out + "]";
}

// `more`: further song members, each starting with a comma.
std::string project(const std::string& more = "") {
  return R"({"app":"thunder-project","v":1,"song":{"v":6,"bpm":120,"lpb":4,"song":[[0,1]],)"
         R"("chains":[[[0,0]],[[1,0]]],"plen":[16,16],"phrases":[)" +
         phrase(0, 48, 0) + "," + phrase(1, 72, 2) +
         R"(],"insts":[{"pad":0},{"pad":1}],"mst":{"on":true,"comp":{"on":true,"thr":-30,"ratio":6,"atk":1,"rel":200}})" +
         more +
         R"(},"kit":{"voices":[{"name":"Low","len":300,"layers":[{"on":true,"type":"sine","level":1,"dec":250}]},)"
         R"({"name":"High","len":300,"layers":[{"on":true,"type":"saw","level":0.6,"dec":250}]}]}})";
}

tp::SongFile read(const std::string& text) {
  tp::SongFile file;
  std::string error;
  check(tp::readSong(text, &file, &error), "reads: " + error);
  return file;
}

StemGroup group(int id, uint32_t tracks, const char* name = "") {
  StemGroup g;
  g.id = id;
  g.tracks = tracks;
  g.name = name;
  return g;
}
const std::vector<StemGroup> kBoth = {group(1, 1u, "low"), group(2, 2u, "high")};

struct Audio {
  std::vector<double> left, right;
  size_t size() const { return left.size(); }
  double rms() const {
    double s = 0;
    for (size_t i = 0; i < size(); i++) s += left[i] * left[i] + right[i] * right[i];
    return size() ? std::sqrt(s / (2.0 * static_cast<double>(size()))) : 0;
  }
  void add(const Audio& o, double scale) {
    if (left.empty()) left.assign(o.size(), 0), right.assign(o.size(), 0);
    for (size_t i = 0; i < size() && i < o.size(); i++) left[i] += o.left[i] * scale, right[i] += o.right[i] * scale;
  }
};

double db(double v) { return 20 * std::log10(v + 1e-30); }

// The plain render read as it is: the session's reader holds float samples to -1 .. 1.
Audio floatWav(const std::string& path) {
  const std::string bytes = readAll(path);
  Audio a;
  for (size_t at = 44; at + 8 <= bytes.size(); at += 8) {
    float two[2];
    std::memcpy(two, bytes.data() + at, 8);
    a.left.push_back(two[0]);
    a.right.push_back(two[1]);
  }
  return a;
}

Audio layerAudio(const StemLayer& l) {
  std::vector<float> left, right;
  std::string error;
  tp::session::AudioFileInfo info;
  check(tp::session::readAudioSamples(l.file, &left, &right, &info, &error) && info.bits == 16 && info.channels == 2,
        "a 16-bit stereo layer: " + error);
  Audio a;
  a.left.assign(left.begin(), left.end());
  a.right.assign(right.begin(), right.end());
  for (double& v : a.left) v *= l.scale;
  for (double& v : a.right) v *= l.scale;
  return a;
}

// RMS of the difference between the layers added up and the plain render, in dB of full scale.
double sumError(const std::string& plain, const std::vector<StemLayer>& layers) {
  const Audio song = floatWav(plain);
  Audio sum;
  for (const StemLayer& l : layers) {
    const Audio a = layerAudio(l);
    check(a.size() == song.size(), "a layer as long as the song");
    sum.add(a, 1);
  }
  Audio d = song;
  d.add(sum, -1);
  return db(d.rms());
}

size_t filesBeginning(const std::string& prefix) {
  size_t n = 0;
  for (const auto& e : fs::directory_iterator(dir)) n += e.path().filename().string().rfind(prefix, 0) == 0;
  return n;
}

// ---- The render ------------------------------------------------------------------------------------------------------

void testSum(const std::string& text, double maxSeconds, const std::vector<StemGroup>& groups, const std::string& name) {
  tp::RenderOptions options;
  options.maxSeconds = maxSeconds;
  const tp::SongFile file = read(text);
  const std::string plain = at(name + ".wav");
  check(tp::renderSong(file, options, plain).ok, name + " renders");
  double last = 0;
  bool forward = true;
  const tp::StemResult r = tp::renderStems(file, options, groups, plain, at(name), [&](double p) {
    forward = forward && p >= last && p <= 1;
    last = p;
  });
  check(r.ok, name + " stems render: " + r.error);
  if (!r.ok) return;
  check(forward && last == 1, "progress goes forward to 1");
  check(r.layers.size() == groups.size() + 1 && r.layers.back().id == 0 && r.layers.front().id == groups.front().id,
        "the groups in order, REST last");
  check(!fs::exists(at(name + ".pass0.wav")) && !fs::exists(at(name + ".pass1.wav")), "no pass files left");
  const double error = sumError(plain, r.layers);
  std::printf("%s: the layers against the song %.1f dB RMS; passes", name.c_str(), error);
  for (double s : r.passSeconds) std::printf(" %.2f s", s);
  std::printf("\n");
  check(error < -85, name + ": the layers are the song within 16 bits: " + std::to_string(error));
}

void testRender() {
  testSum(project(), 20, kBoth, "small");
  const tp::SongFile file = read(project());
  const Audio song = floatWav(at("small.wav"));
  std::vector<StemLayer> layers;
  for (const char* suffix : {".s1.wav", ".s2.wav", ".rest.wav"}) {
    StemLayer l;
    l.file = at(std::string("small") + suffix);
    layers.push_back(l);
  }
  // Both groups are heard, and nothing is left when both are out.
  check(!readAll(layers[0].file).empty() && !readAll(layers[1].file).empty(), "both files");
  const std::string rest = readAll(layers[2].file);
  check(rest.find_first_not_of('\0', 44) == std::string::npos, "nothing outside the two groups");

  // Silencing through the mix: with solos, with a track that was muted, with the song's own mute lanes.
  const auto silent = [](const tp::SongFile& f, const std::string& name) {
    check(tp::renderSong(f, tp::RenderOptions(), at(name)).ok, name + " renders");
    return floatWav(at(name)).rms() < 1e-6;
  };
  const struct {
    const char* what;
    const char* more;
  } cases[] = {{"plain", ""},
               {"solo", R"(,"mix":[{"solo":true}])"},
               {"solo and mute", R"(,"mix":[{"solo":true,"mute":true},{}])"},
               {"a muted track", R"(,"mix":[{},{"mute":true}])"},
               {"mute lanes", R"(,"smute":[2])"}};
  for (const auto& c : cases) {
    const tp::SongFile f = read(project(c.more));
    tp::SongFile quiet, one;
    check(tp::silenceTracks(f, 3u, &quiet) && silent(quiet, "quiet.wav"), std::string(c.what) + ": both silenced");
    check(tp::silenceTracks(f, 0u, &one), "changed");
    check(tp::renderSong(f, tp::RenderOptions(), at("as.wav")).ok &&
              tp::renderSong(one, tp::RenderOptions(), at("one.wav")).ok && readAll(at("as.wav")) == readAll(at("one.wav")),
          std::string(c.what) + ": silencing nothing changes nothing");
    check(tp::silenceTracks(f, 1u, &one), "changed");
    const bool only = std::string(c.what) != "plain";   // track 2 is not heard in these songs
    check(silent(one, "one.wav") == only, std::string(c.what) + ": the other track is heard or not as before");
  }

  // Refusals and stops leave nothing.
  std::vector<StemGroup> effect = kBoth;
  effect[0].kind = StemGroup::Kind::Effect;
  const tp::StemResult no = tp::renderStems(file, tp::RenderOptions(), effect, at("small.wav"), at("no"));
  check(!no.ok && !no.error.empty() && filesBeginning("no.") == 0, "two kinds of group in one list");
  for (const double when : {0.1, 0.6}) {   // within the first pass, and in the second
    std::atomic<bool> cancel{false};
    const tp::StemResult r = tp::renderStems(file, tp::RenderOptions(), kBoth, at("small.wav"), at("stop"),
                                             [&](double p) { if (p >= when) cancel = true; }, &cancel);
    check(!r.ok && r.cancelled && r.layers.empty() && filesBeginning("stop.") == 0, "cancelled, and nothing left");
  }
}

// ---- The cache -------------------------------------------------------------------------------------------------------

tp::SongState finished(const tp::SongRenderer& r, tp::SongRenderer::Id id) {
  for (int i = 0; i < 12000; i++) {
    const tp::SongState s = r.state(id);
    if (s.status != tp::SongStatus::Waiting && s.status != tp::SongStatus::Rendering) return s;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return r.state(id);
}

struct Made {
  tp::SongState state;
  std::string file;
};

Made testCache() {
  Made out;
  out.file = at("song.thunder");
  std::ofstream(out.file, std::ios::binary) << project();
  const std::string cache = at("cache");
  tp::SongRenderer renderer(cache);
  out.state = finished(renderer, renderer.requestStemsFile(out.file, tp::RenderOptions(), kBoth));
  check(out.state.status == tp::SongStatus::Ready && out.state.plainReady, "plain and stems: " + out.state.message);
  check(out.state.key == tp::songKey(project(), tp::RenderOptions()), "the plain render keeps its key");
  check(out.state.stemKey == tp::stemsKey(out.state.key, kBoth) && out.state.layers.size() == 3, "three layers");
  std::vector<StemGroup> other = kBoth;
  other[1].name = "another name";
  check(tp::stemsKey(out.state.key, other) == out.state.stemKey, "a name is not another sound");
  other[1].tracks = 4;
  check(tp::stemsKey(out.state.key, other) != out.state.stemKey, "other tracks are");
  std::vector<StemLayer> found;
  check(tp::findStems(cache, out.state.stemKey, &found) && found.size() == 3, "found again");
  renderer.prune(0, {out.state.key, out.state.stemKey});
  check(tp::findStems(cache, out.state.stemKey, &found), "kept by prune");
  return out;
}

// ---- The clip --------------------------------------------------------------------------------------------------------

tp::session::Clip songClip(const Made& made) {
  tp::session::Clip clip;
  clip.name = "tune";
  clip.song = "song.thunder";
  tp::applySong(&clip, made.state.key, made.state.song);
  clip.sync = false;
  return clip;
}

tp::session::Clip stemClip(const Made& made) {
  tp::session::Clip clip = songClip(made);
  check(clip.setStemGroups(kBoth), "groups on a song clip");
  tp::applyStems(&clip, made.state.stemKey, made.state.layers);
  return clip;
}

tp::session::Set oneClip(const tp::session::Clip& clip) {
  tp::session::Set set;
  set.reset(1, 1);
  set.bpm = 120;
  set.quantize = tp::session::Quantize::None;
  set.addClip(0, 0, clip);
  return set;
}

void testSave(const Made& made) {
  tp::session::Set plain = oneClip(songClip(made));
  const std::string before = tp::session::toJson(plain);
  check(!before.empty() && before.find("\"stem") == std::string::npos, "a set without stems says nothing of them");

  tp::session::Set set = oneClip(stemClip(made));
  set.clips[0].faders[1] = {0.5, 100.0, 0.0};
  set.clips[0].faders[0] = {0.0, 0.0, 5000.0};
  std::string error;
  tp::session::Set back;
  const std::string text = tp::session::toJson(set);
  check(tp::session::fromJson(text, &back, &error), "loads: " + error);
  check(tp::session::toJson(back) == text, "and is written the same again");
  if (back.clips.size() == 1) {
    const tp::session::Clip& c = back.clips[0];
    check(c.stemGroups.size() == 2 && c.stemGroups[0].name == "low" && c.stemGroups[1].tracks == 2u, "the groups");
    check(c.layers.size() == 3 && c.layers[0].file == made.state.layers[0].file &&
              c.layers[0].scale == made.state.layers[0].scale && c.stemKey == made.state.stemKey,
          "the layers");
    check(c.faders[1] == set.clips[0].faders[1] && c.faders[0] == set.clips[0].faders[0] && c.faders[2].flat(),
          "the faders");
  }
  tp::session::Clip c = songClip(made);
  check(!c.setStemGroups({group(1, 1), group(1, 2)}) && !c.setStemGroups({group(9, 1)}) &&
            !c.setStemGroups({group(1, 0)}) && c.stemGroups.empty(),
        "bad groups are refused");
  tp::session::Clip audio;
  check(!audio.setStemGroups(kBoth), "and groups on a sound");
  std::string bad = text;
  bad.replace(bad.find("\"level\": 0.5"), 12, "\"level\": 9.5");
  check(!tp::session::fromJson(bad, &back, &error), "a fader out of range is not loaded");
}

// ---- Playing ---------------------------------------------------------------------------------------------------------

struct Player {
  tp::HostOptions options;
  std::unique_ptr<tp::HostCore> host;
  std::unique_ptr<tp::perform::Perform> perform;
  int64_t frame = 0;
  Audio out;

  explicit Player(const tp::session::Set& set, uint64_t budget = 0) {
    options.nullAudio = true;
    options.platform = "test";
    options.sampleRate = 48000;
    host = std::make_unique<tp::HostCore>(options);   // never started: this thread renders
    perform = std::make_unique<tp::perform::Perform>(*host, set);
    perform->enginePads()->setPadBudget(budget);
    perform->anchorClock(48000, set.bpm);
  }
  void run(int64_t frames) {
    for (const int64_t until = frame + frames; frame < until;) {
      const int n = static_cast<int>(std::min<int64_t>(until - frame, 128));
      std::vector<float> l(static_cast<size_t>(n), 0.0f), r = l;
      perform->advanceBlock(frame, n);
      perform->enginePads()->renderPads(frame, n, l.data(), r.data());
      out.left.insert(out.left.end(), l.begin(), l.end());
      out.right.insert(out.right.end(), r.begin(), r.end());
      frame += n;
    }
  }
  Audio part(int64_t from, int64_t frames) const {
    Audio a;
    a.left.assign(out.left.begin() + from, out.left.begin() + from + frames);
    a.right.assign(out.right.begin() + from, out.right.begin() + from + frames);
    return a;
  }
};

constexpr int64_t kBar = 96000;   // the song: one bar at 120 BPM
constexpr int64_t kLead = 512;

Audio played(const tp::session::Set& set, uint64_t budget = 0, std::string* why = nullptr, bool* layered = nullptr) {
  Player p(set, budget);
  if (why) *why = p.perform->padError();
  if (layered) *layered = p.perform->layered(0);
  p.run(kLead);   // the engine takes the pads in
  p.perform->press(0, 0);
  p.run(kBar + kBar / 2);
  return p.part(kLead, kBar + kBar / 2);
}

double apart(const Audio& a, const Audio& b) {
  Audio d = a;
  d.add(b, -1);
  return db(d.rms());
}

void testPlay(const Made& made) {
  const tp::session::Set plain = oneClip(songClip(made));
  tp::session::Set stems = oneClip(stemClip(made));
  bool layered = false;
  std::string why;
  const Audio a = played(plain), b = played(stems, 0, &why, &layered);
  check(layered && why.empty(), "one layered pad: " + why);
  const double whole = apart(a, b);
  std::printf("layered clip against the plain one, faders at 0 dB: %.1f dB RMS (the clip at %.1f)\n", whole, db(a.rms()));
  check(db(a.rms()) > -40 && whole < -85, "it plays like the plain clip: " + std::to_string(whole));

  // A fader at 0 takes its group out: what is left is the other layer alone.
  stems.clips[0].faders[1].level = 0;
  tp::session::Set only = oneClip(stemClip(made));
  only.clips[0].faders[2].level = 0;
  const Audio high = played(stems), low = played(only);
  Audio both = high;
  both.add(low, 1);
  check(apart(high, a) > -40 && apart(low, a) > -40 && apart(both, a) < -80,
        "the two halves differ from the song and add up to it: " + std::to_string(apart(both, a)));

  // A cut: the low layer through a low cut loses level.
  only.clips[0].faders[1].lowCutHz = 2000;
  check(played(only).rms() < 0.5 * low.rms(), "a low cut is applied");

  // Saved with the live values.
  {
    Player p(stems);
    p.perform->setStemFader(0, 2, {0.25, 0, 0});
    check(p.perform->saveSet(at("live.tpset")), "saved");
    tp::session::Set back;
    check(tp::session::loadSet(at("live.tpset"), &back) && back.clips[0].faders[2].level == 0.25 &&
              back.clips[0].faders[1].level == 0,
          "the faders in the file");
  }

  // Replaced while it plays: the new pad keeps the faders, a live one that is not in the set included.
  {
    Player p(oneClip(stemClip(made)));
    p.run(kLead);
    p.perform->press(0, 0);
    p.run(kBar / 2);
    p.perform->setStemFader(0, 1, {0, 0, 0});
    p.perform->collect();
    tp::session::Set edited = p.perform->set();
    edited.clips[0].gainDb = -6;
    check(p.perform->editSet(edited), "edited");
    check(p.perform->layered(0) && p.perform->stemFader(0, 1).level == 0, "still layered, the fader kept");
    p.run(2 * kBar);
    // The third time round is the new pad's, against the second time round of a clip with group 1 down from the start.
    Audio quiet, now = p.part(kLead + 2 * kBar, kBar / 2);
    quiet.add(high, std::pow(10.0, -6 / 20.0));
    quiet.left.assign(quiet.left.begin() + kBar, quiet.left.end());
    quiet.right.assign(quiet.right.begin() + kBar, quiet.right.end());
    check(quiet.size() == now.size() && apart(now, quiet) < -80,
          "the new pad plays without group 1: " + std::to_string(apart(now, quiet)));
  }

  // The budget: two float channels fit, three layers of two 16-bit ones do not.
  {
    const uint64_t budget = static_cast<uint64_t>(kBar) * 10;
    std::string note;
    bool still = true;
    const Audio c = played(oneClip(stemClip(made)), budget, &note, &still);
    check(!still && note.find("plays as one file") != std::string::npos, "it says so: " + note);
    check(apart(c, a) < -100, "and plays the plain clip");
  }

  // The layers fit as they are and not stretched to a slower tempo: it is said, and they go on by speed.
  {
    tp::session::Set slow = oneClip(stemClip(made));
    slow.clips[0].sync = slow.clips[0].keepPitch = true;
    slow.bpm = 100;
    const auto frames = static_cast<uint64_t>(layerAudio(made.state.layers[0]).size());
    Player p(slow, frames * 13);   // 12 bytes a frame as they are, 14.4 stretched
    check(p.perform->layered(0), "they fit as they are");
    std::string said;
    for (int i = 0; i < 1000 && said.empty(); i++) {
      p.perform->collect();
      p.run(512);
      said = p.perform->takeStretchNote();
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    check(said.find("by speed") != std::string::npos, "it says they do not fit stretched: " + said);
    check(p.perform->layered(0) && p.perform->enginePads()->padScale(0) == 1.0 && p.perform->takeStretchNote().empty(),
          "once, and the pad stays");
  }

  // A layer file gone: the plain clip, until the stems are made again.
  {
    tp::session::Set lost = oneClip(stemClip(made));
    lost.clips[0].layers[0].file = at("gone.wav");
    std::string note;
    bool still = true;
    check(apart(played(lost, 0, &note, &still), a) < -100 && !still && note.empty(), "one file, quietly");
  }

  // A legato start inside the clip (the engine's chop) lands in the same place in every layer.
  {
    tp::session::Set two, two2;
    for (tp::session::Set* s : {&two, &two2}) {
      s->reset(1, 2);
      s->quantize = tp::session::Quantize::Quarter;
      for (int i = 0; i < 2; i++) {
        tp::session::Clip c = s == &two ? songClip(made) : stemClip(made);
        c.legato = true;
        s->addClip(0, i, c);
      }
    }
    Player x(two), y(two2);
    for (Player* p : {&x, &y}) {
      p->run(kLead);
      p->perform->press(0, 0);
      p->run(30000);
      p->perform->press(0, 1);
      p->run(kBar);
    }
    check(apart(x.out, y.out) < -85, "a legato launch: " + std::to_string(apart(x.out, y.out)));
  }

  // Faders from another thread while the control and audio threads work.
  {
    Player p(oneClip(stemClip(made)));
    p.run(kLead);
    p.perform->press(0, 0);
    std::atomic<bool> stop{false};
    std::thread midi([&] {
      for (int i = 0; !stop; i++) p.perform->setStemFader(0, i % 3, {(i % 5) * 0.25, double(i % 2) * 200, 0});
    });
    for (int i = 0; i < 200; i++) {
      p.perform->collect();
      p.run(512);
    }
    stop = true;
    midi.join();
    check(p.out.rms() > 0, "it plays on");
  }
}

// Stretched to another tempo, the layers stay together: their sum is as loud as the stretched song, all along.
void testStretch(const Made& made) {
  tp::session::Set plain = oneClip(songClip(made)), stems = oneClip(stemClip(made));
  for (tp::session::Set* s : {&plain, &stems}) {
    s->clips[0].sync = true;
    s->clips[0].keepPitch = true;
    s->bpm = 100;
  }
  const auto stretched = [](const tp::session::Set& set) {
    Player p(set);
    for (int i = 0; i < 1000 && p.perform->enginePads()->padScale(0) == 1.0; i++) {
      p.perform->collect();
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    check(std::fabs(p.perform->enginePads()->padScale(0) - 1.2) < 0.001, "stretched");
    p.run(kLead);
    p.perform->press(0, 0);
    const int64_t bar = 115200;
    p.run(bar);
    return p.part(kLead, bar);
  };
  const Audio a = stretched(plain), b = stretched(stems);
  // This song (two bare tones with gaps) is one the stretcher answers very differently for a whisper of a change, so
  // the pads are held to their level as a whole; the window by window check is testStretchLevels, on real material.
  const double level = db(b.rms()) - db(a.rms());
  std::printf("stretched pads: the layers' level against the plain clip's %.2f dB\n", level);
  check(std::fabs(level) < 1.0, "the layers are as loud as the song: " + std::to_string(level));
}

// ELECTRO's layers from testSum, stretched as a pad is: window by window as loud as the stretched song.
void testStretchLevels() {
  const Audio song = floatWav(at("electro.wav"));
  std::vector<std::vector<float>> mix = {std::vector<float>(song.left.begin(), song.left.end()),
                                         std::vector<float>(song.right.begin(), song.right.end())};
  std::vector<std::vector<float>> layers;
  tp::RenderOptions options;
  options.maxSeconds = 8;
  const tp::StemResult r = tp::renderStems(read(readAll(std::string(TP_ENGINE_SOUNDS) + "/ELECTRO.thunder")), options,
                                           {group(1, 0x0fu), group(2, 0xf0u)}, at("electro.wav"), at("electro"));
  check(r.ok, "layers again: " + r.error);
  for (const StemLayer& l : r.layers) {
    const Audio a = layerAudio(l);
    layers.emplace_back(a.left.begin(), a.left.end());
    layers.emplace_back(a.right.begin(), a.right.end());
  }
  const auto want = static_cast<int64_t>(song.size() * 6 / 5);
  check(tp::session::stretchChannels(&mix, 48000, want, true) && tp::session::stretchLayers(&layers, 48000, want, true),
        "stretched");
  double worst = 0;
  const size_t window = 4800;
  for (size_t at = 0; at + window <= mix[0].size(); at += window) {
    double x = 0, y = 0;
    for (size_t i = at; i < at + window; i++) {
      double sum = 0;
      for (size_t c = 0; c < layers.size(); c += 2) sum += layers[c][i];
      x += static_cast<double>(mix[0][i]) * mix[0][i];
      y += sum * sum;
    }
    if (10 * std::log10(x / window + 1e-30) > -45) worst = std::max(worst, std::fabs(10 * std::log10((y + 1e-30) / (x + 1e-30))));
  }
  std::printf("stretched layers against the stretched song, 100 ms windows: within %.2f dB\n", worst);
  check(worst < 0.5, "no dip: " + std::to_string(worst));
}

// ---- The song's own STEM effect (decision 63) ----------------------------------------------------------------------

// What the engine itself says the song's groups are, as a mask (bit g-1).
int engineGroups(const tp::SongFile& file) {
  thunder_render_opts opts = {};
  opts.size = sizeof opts;
  opts.sample_rate = 48000;
  opts.effects = opts.master_chain = opts.chains = 1;
  opts.pdc_mode = 1;
  char error[256] = "";
  thunder_render* r = thunder_render_create(reinterpret_cast<const uint8_t*>(file.renderSong.data()), file.renderSong.size(),
                                            &opts, error, sizeof error);
  const int mask = r ? thunder_render_stem_groups(r) : -100;
  thunder_render_free(r);
  return mask;
}

tp::SongStems stemsOf(const std::string& text, const std::string& what) {
  const tp::SongFile file = read(text);
  tp::SongStems out;
  check(tp::readSongStems(file, &out), what + ": read");
  int mask = 0;
  for (const StemGroup& g : out.groups) mask |= 1 << (g.id - 1);
  check(mask == engineGroups(file), what + ": the groups the engine finds, " + std::to_string(mask) + " and " +
                                        std::to_string(engineGroups(file)));
  return out;
}

bool validText(const std::string& name) {
  for (const char c : name)
    if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) return false;
  return name.size() <= 64;
}

void testSongStems() {
  const tp::SongStems own = stemsOf(stemsong::project(), "the STEM song");
  check(own.groups.size() == 3, "three groups; the switched-off STEM is none");
  if (own.groups.size() != 3) return;
  check(own.groups[0].id == 1 && own.groups[0].name == "DRUMS" && own.groups[0].tracks == 3u, "1 is DRUMS on tracks 1 and 2");
  check(own.groups[1].id == 2 && own.groups[1].name == "Bass" && own.groups[1].tracks == 4u,
        "2 takes its sound's name: " + own.groups[1].name);
  check(own.groups[2].id == 3 && own.groups[2].name == "Synths" && own.groups[2].tracks == 16u,
        "3, on the bus, takes the bus's name: " + own.groups[2].name);
  check(own.groups[0].kind == StemGroup::Kind::Effect && tp::session::validStemGroups(own.groups), "of the effect's kind");
  check(own.inner == 0 && own.outer == 0, "no group inside another's bus");
  const tp::SongStems on = stemsOf(stemsong::project(stemsong::effects(1, 2, 3, true)), "the spare switched on");
  check(on.groups.size() == 4 && on.groups[3].id == 4 && on.groups[3].name == "Tick", "switched on, it counts");

  // A name made up from a track's is cut at a space; the song's own is as the song has it.
  std::string longName = stemsong::project(stemsong::effects(), R"(["Percussion and noises"])");
  longName.replace(longName.find("\"Synths\""), 8, "\"Percussion and noises loop\"");
  const tp::SongStems words = stemsOf(longName, "long names");
  check(words.groups.size() == 3 && words.groups[0].name == "Percussion and n" && words.groups[2].name == "Percussion and noises",
        "made-up names end at a word");

  // Group 3 on the lead itself, 1 on the bus it plays into.
  std::string fx = "[[],[],[],[" + stemsong::stem(3) + "],[" + stemsong::stem(1) + "]]";
  const tp::SongStems inside = stemsOf(stemsong::project(fx), "a group inside a bus");
  check(inside.inner == 3 && inside.outer == 1, "it is found: " + std::to_string(inside.inner));
  fx = "[[],[],[],[" + stemsong::stem(1) + "],[" + stemsong::stem(3) + "]]";
  check(stemsOf(stemsong::project(fx), "the inner one lower").inner == 0, "the right way round there is nothing to say");

  // Odd slots are read as the engine reads them.
  fx = R"([[{"type":"stem"}],[{"type":"stem","grp":99}],[{"type":"stem","grp":"x","on":0}],[null,7,"stem",{"type":"STEM","grp":5}]])";
  stemsOf(stemsong::project(fx, ""), "odd slots");
  stemsOf(stemsong::project("7", ""), "effects that are no list");
  check(stemsOf(project(), "a song from before STEM").groups.empty(), "has no groups");

  // Names are text from a stranger.
  const char* const junk[] = {R"("DRUMS")", "7", "null", "{}", "[]", R"([7,{},null,true])",
                              R"(["\u0000\u0007\n  A\tB  \u007f\u009f","\ud800x","    ",""])",
                              "[\"\xff\xfe\xc0\xafok\xe2\x82\",\"\",\"\"]",
                              R"(["0123456789012345678901234567890123456789","ééééééééééééééééééééééééé","\ud83d\ude00\ud83d\ude00"])"};
  for (const char* names : junk) {
    tp::SongFile file;
    std::string error;
    if (!tp::readSong(stemsong::project(stemsong::effects(), names), &file, &error)) continue;   // refused whole: fine
    tp::SongStems out;
    check(tp::readSongStems(file, &out) && out.groups.size() == 3, std::string("groups with names ") + names);
    for (const StemGroup& g : out.groups) check(!g.name.empty() && validText(g.name), "a clean name: " + g.name);
  }
  const tp::SongStems cut = stemsOf(stemsong::project(stemsong::effects(), R"([" \u0001A\nB ","0123456789012345678901234"])"), "long names");
  check(cut.groups.size() == 3 && cut.groups[0].name == "AB" && cut.groups[1].name == "0123456789012345",
        "controls out, sixteen characters kept");
}

// The effect's passes: the layers add up, and what is in a group is not in REST.
void testEffectRender() {
  const std::string text = stemsong::project();
  const tp::SongFile file = read(text);
  const std::vector<StemGroup> groups = stemsOf(text, "the STEM song again").groups;
  testSum(text, 20, groups, "stemfx");
  StemLayer rest;
  rest.file = at("stemfx.rest.wav");
  Audio layer = layerAudio(rest);   // scale 1: read it again with its own
  tp::RenderOptions options;
  const tp::StemResult r = tp::renderStems(file, options, groups, at("stemfx.wav"), at("again"));
  check(r.ok && r.layers.size() == 4, "again: " + r.error);
  if (!r.ok || r.layers.size() != 4) return;
  for (size_t i = 0; i < 4; i++)
    check(!r.layers[i].silent && layerAudio(r.layers[i]).rms() > 1e-3, "layer " + std::to_string(r.layers[i].id) + " has sound");
  // REST is the song with the three groups' tracks, the bus and what plays into it muted: nothing of them, the master compressor included.
  tp::SongFile quiet;
  check(tp::silenceTracks(file, 1u | 2u | 4u | 8u | 16u, &quiet) && tp::renderSong(quiet, options, at("without.wav")).ok, "muted");
  Audio d = floatWav(at("without.wav"));
  d.add(layerAudio(r.layers.back()), -1);
  std::printf("REST against the song with the groups' tracks muted: %.1f dB RMS\n", db(d.rms()));
  check(db(d.rms()) < -85, "the groups are really out of REST: " + std::to_string(db(d.rms())));
  // A group that the song has not is a silent layer.
  StemGroup stranger;
  stranger.id = 7;
  stranger.kind = StemGroup::Kind::Effect;
  const tp::StemResult none = tp::renderStems(file, options, {stranger}, at("stemfx.wav"), at("none"));
  check(none.ok && none.layers[0].silent, "a group the song has not");

  // Keys: the kind and the ids, not the names or the tracks.
  std::vector<StemGroup> other = groups;
  other[0].name = "else";
  other[0].tracks = 0;
  check(tp::stemsKey("k", other) == tp::stemsKey("k", groups), "an effect group's key is its id");
  other[0].id = 8;
  check(tp::stemsKey("k", other) != tp::stemsKey("k", groups), "another id is another key");
  other = groups;
  for (StemGroup& g : other) g.kind = StemGroup::Kind::Tracks, g.tracks = 0;
  check(tp::stemsKey("k", other) != tp::stemsKey("k", groups), "and another kind");
  check(!tp::session::validStemGroups({groups[0], group(2, 4u)}), "kinds are not mixed");

  // Through the cache, and into a set and back.
  const std::string cache = at("fxcache");
  tp::SongRenderer renderer(cache);
  const tp::SongState plain = finished(renderer, renderer.requestBytes(text, options));
  check(plain.status == tp::SongStatus::Ready && plain.song.info.stemsRead && plain.song.info.stemGroups.size() == 3 &&
            plain.song.info.stemGroups[0].name == "DRUMS",
        "the render says what groups the song has: " + plain.message);
  tp::CachedSong again;
  check(tp::findSong(cache, plain.key, &again) && again.info.stemsRead && again.info.stemGroups.size() == 3, "from the cache too");
  tp::session::Clip clip;
  clip.song = "tune.thunder";
  tp::applySong(&clip, plain.key, plain.song);
  clip.faders[2] = {0.5, 0, 0};
  check(tp::followSongStems(&clip, plain.song.info.stemGroups) && clip.stemGroups.size() == 3 && clip.faders[2].level == 0.5,
        "the clip takes them");
  check(!tp::followSongStems(&clip, plain.song.info.stemGroups), "once");
  std::vector<StemGroup> changed = {clip.stemGroups[0], clip.stemGroups[2]};
  clip.faders[3] = {0.25, 0, 0};
  clip.faders[0] = {0.75, 0, 0};
  check(tp::followSongStems(&clip, changed) && clip.stemGroups.size() == 2 && clip.faders[2].flat() &&
            clip.faders[3].level == 0.25 && clip.faders[0].level == 0.75,
        "a group gone takes its fader, the others keep theirs");
  clip.stemsOff = true;
  check(!tp::followSongStems(&clip, plain.song.info.stemGroups), "cleared stems stay off");
  tp::session::Set set = oneClip(clip), back;
  std::string error;
  check(tp::session::fromJson(tp::session::toJson(set), &back, &error) && back.clips[0].stemsOff &&
            back.clips[0].stemGroups.size() == 2 && back.clips[0].stemGroups[0].kind == StemGroup::Kind::Effect,
        "off and the groups are saved: " + error);
  clip.clearStems();
  clip.stemsOff = false;
  check(clip.setStemGroups({group(1, 1u)}) && !tp::followSongStems(&clip, plain.song.info.stemGroups),
        "tracks picked here are left alone");

  // A set from before this: no word of stems in it, and it is written as it was.
  tp::session::Clip old = clip;
  old.clearStems();
  const std::string before = tp::session::toJson(oneClip(old));
  check(before.find("\"stem") == std::string::npos && tp::session::fromJson(before, &back, &error) &&
            tp::session::toJson(back) == before,
        "a set without stems is as it was");
}

}  // namespace

// The tracks a group is picked from: those the arrangement plays, with the pads' names.
void testTracks() {
  std::vector<tp::SongTrack> tracks;
  std::string error;
  check(tp::listSongTracks(std::string(TP_ENGINE_SOUNDS) + "/ELECTRO.thunder", &tracks, &error), "ELECTRO's tracks: " + error);
  bool ordered = !tracks.empty(), sounds = false, bus = false;
  for (size_t i = 0; i < tracks.size(); i++) {
    ordered = ordered && tracks[i].track >= 0 && tracks[i].track < 32 && (!i || tracks[i].track > tracks[i - 1].track);
    sounds = sounds || !tracks[i].sound.empty();
    bus = bus || tracks[i].bus;
    std::printf("  track %d '%s' [%s]%s\n", tracks[i].track + 1, tracks[i].name.c_str(), tracks[i].sound.c_str(), tracks[i].bus ? " bus" : "");
  }
  check(ordered && sounds && bus, "in order, with sounds, and the bus is marked");
  check(!tp::listSongTracks(at("nothing.thunder"), &tracks, &error) && tracks.empty() && !error.empty(), "a missing file is said");
}

int main() {
  dir = fs::temp_directory_path() / "tp_test_song_stems";
  fs::remove_all(dir);
  fs::create_directories(dir);
  testRender();
  testSum(readAll(std::string(TP_ENGINE_SOUNDS) + "/ELECTRO.thunder"), 8,
          {group(1, 0x0fu), group(2, 0xf0u)}, "electro");
  testStretchLevels();
  testTracks();
  testSongStems();
  testEffectRender();
  const Made made = testCache();
  if (made.state.status == tp::SongStatus::Ready) {
    testSave(made);
    testPlay(made);
    testStretch(made);
  }
  fs::remove_all(dir);
  std::printf(failures == 0 ? "PASS\n" : "%d FAILED\n", failures);
  return failures == 0 ? 0 : 1;
}
