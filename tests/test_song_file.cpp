// Phase 6, P2: a project file read into song and kit, and the fit check, one tiny project per reason. Each reason has
// to appear for its project and nothing for the clean one; damaged and oversized input must be refused quietly.
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "fit.h"
#include "songfile.h"

namespace {
int failures = 0;
void check(bool ok, const std::string& what) {
  if (!ok) {
    std::printf("FAIL: %s\n", what.c_str());
    failures++;
  }
}

const char* const kLayerVoice = R"({"name":"Kick","layers":[{"on":true,"type":"sine","level":1}]})";

// One project. Every member is JSON text, so a test changes only the part it is about.
struct Project {
  std::string row = "[60,-1,-1,-1,-1,0,-1,-1,-1,-1,-1,-1]";  // the one phrase row: C on instrument 0
  std::string insts = R"([{"pad":0},{"pad":1}])";
  std::string voice0 = kLayerVoice;
  std::string voice1 = kLayerVoice;
  std::string songMore;  // further song members, each starting with a comma
  std::string kitMore;   // further kit members, likewise

  std::string song() const {
    return R"({"v":6,"name":"Test","bpm":140,"lpb":8,"song":[[0]],"chains":[[[0,0]]],"plen":[4],"phrases":[[)" + row +
           R"(]],"insts":)" + insts + songMore + "}";
  }
  std::string kit() const { return R"({"voices":[)" + voice0 + "," + voice1 + "]" + kitMore + "}"; }
  std::string text() const {
    return R"({"app":"thunder-project","v":1,"build":876,"song":)" + song() + R"(,"kit":)" + kit() + "}";
  }
};

tp::FitReport fit(const std::string& text, const tp::FitOptions& options = tp::FitOptions()) {
  tp::SongFile file;
  std::string error;
  check(tp::readSong(text, &file, &error), "reads: " + error);
  return tp::checkSong(file, options);
}

int count(const tp::FitReport& report, const std::string& code) {
  int n = 0;
  for (const tp::FitIssue& issue : report.issues) n += issue.code == code;
  return n;
}

std::string all(const tp::FitReport& report) {
  std::string out;
  for (const tp::FitIssue& issue : report.issues) out += "[" + issue.code + ": " + issue.text + "]";
  return out;
}

// Exactly one issue, this one, with `word` in its text.
void only(const Project& p, const std::string& code, const std::string& word) {
  const tp::FitReport r = fit(p.text());
  check(r.canRender, code + " can still render");
  check(r.issues.size() == 1 && count(r, code) == 1, code + " alone, got " + all(r));
  const bool named = !r.issues.empty() && r.issues[0].text.find(word) != std::string::npos;
  check(named, code + " names " + word + ": " + all(r));
}

void none(const Project& p, const std::string& what) {
  const tp::FitReport r = fit(p.text());
  check(r.canRender && r.issues.empty() && !r.tempoChanges, what + ": nothing to report, got " + all(r));
}

void testRead() {
  const Project p;
  tp::SongFile f;
  std::string error;
  check(tp::readSong(p.text(), &f, &error), "a small project reads");
  check(f.song == p.song() && f.kit == p.kit(), "song and kit are the file's own text");
  check(f.renderSong == p.song(), "a song without samples is passed on unchanged");
  check(f.name == "Test" && f.bpm == 140 && f.lpb == 8 && f.build == 876, "title, bpm, lpb and build");
  check(tp::readSong("\xEF\xBB\xBF" + p.text(), &f, &error), "a byte order mark is skipped");
}

void testClamps() {
  const auto read = [](const std::string& members) {
    tp::SongFile f;
    std::string error;
    tp::readSong(R"({"app":"thunder-project","song":{"v":6)" + members + "}}", &f, &error);
    return f;
  };
  check(read("").bpm == 120 && read("").lpb == 4, "bpm and lpb defaults");
  check(read(R"(,"bpm":1,"lpb":0)").bpm == 40 && read(R"(,"bpm":1,"lpb":0)").lpb == 1, "low values clamp");
  check(read(R"(,"bpm":1e9,"lpb":99)").bpm == 300 && read(R"(,"bpm":1e9,"lpb":99)").lpb == 16, "high values clamp");
}

void testRefused() {
  const auto refused = [](const std::string& text, const std::string& word, size_t max = tp::kMaxSongFileBytes) {
    tp::SongFile f;
    f.song = "left over";
    std::string error;
    const bool ok = tp::readSong(text, &f, &error, max);
    check(!ok && f.song.empty() && error.find(word) != std::string::npos,
          "refused with '" + word + "': " + error + " <- " + text.substr(0, 40));
  };
  const std::string whole = Project().text();
  for (size_t n = 0; n < whole.size(); n++) refused(whole.substr(0, n), "damaged");
  refused(std::string("\x00\xff\x01PK\x03\x04", 7), "damaged");
  refused(std::string(100000, '['), "damaged");
  refused("[1,2]", "not a Thunder Plus");
  refused(R"({"app":"something-else","song":{}})", "not a Thunder Plus");
  refused(R"({"app":"thunder-project","kit":{}})", "no song");
  refused(R"({"app":"thunder-project","song":[1]})", "no song");
  refused(whole, "too big", whole.size() - 1);
  refused(std::string((size_t(4) << 20) + 1, ' '), "too big", size_t(4) << 20);
}

void testStripped() {
  Project p;
  // Braces, brackets, commas and escaped quotes inside strings, and nested members of the same names.
  p.songMore = R"(,"presets":{"voices":[{"name":"a}\"],{","irs":1}],"x":"\\"},"note":"\"presets\":{[","mix":[{"irs":2,)"
               R"("presets":3}], "irs" : [{"name":"}","L":{"b64":"AAAA"}},null] ,"last":"\\\"")";
  tp::SongFile f;
  std::string error;
  check(tp::readSong(p.text(), &f, &error), "a song with presets and irs reads");
  Project want;
  want.songMore = R"(,"note":"\"presets\":{[","mix":[{"irs":2,"presets":3}],"last":"\\\"")";
  check(f.renderSong == want.song(), "only the top-level presets and irs go: " + f.renderSong);
  check(f.song == p.song(), "the song's own text keeps them");
}

void testClean() {
  none(Project(), "a clean song");
  // Things that are only reported when a note reaches them.
  Project p;
  p.voice1 = R"({"engine":"wavesl","name":"Unused"})";
  none(p, "an unused pad");
  p = Project();
  p.insts = R"([{"pad":0},{"pad":1,"slc":8,"sync":1}])";
  none(p, "an unused sliced instrument");
  p = Project();
  p.songMore = R"(,"irs":[{"L":{"b64":"AAAA"}}])";
  none(p, "an impulse response nothing uses");
  p = Project();
  p.songMore = R"(,"tfx":[[{"type":"convolve","type_":10}]])";
  none(p, "a Song IR slot with no impulse response loaded");
  p = Project();
  p.row = "[-1,-1,-1,-1,-1,-1,41,1,-1,-1,-1,-1]";
  none(p, "MUT on a row with no note");
}

void testPads() {
  Project p;
  p.voice0 = R"({"name":"Break","layers":[{"on":true,"type":"sample","level":1,"sample":{"b64":"AAAA","sr":48000}}]})";
  none(p, "a sample in the file");
  p.voice0 = R"({"name":"Break","layers":[{"on":true,"type":"sample","level":1,"sample":{"ref":"x","sr":48000}}]})";
  only(p, "sample-layer", "Pad 00 (Break)");
  p.voice0 = R"({"layers":[{"on":true,"type":"grains","level":1,"sample":{"ref":"abc"}}]})";
  only(p, "sample-layer", "Pad 00");
  p.voice0 = R"({"layers":[{"on":false,"type":"sample","sample":{"b64":"AAAA"}},{"type":"sine"}]})";
  none(p, "a sample layer that is off");

  const std::string layers = R"("layers":[{},{},{},{},{},{},{"on":false,"type":"sample","sample":{"b64":"AAAA"}}])";
  p.voice0 = R"({"engine":"pzip","pzip":{"source":0},"fileL":{"pzip":[6]},)" + layers + "}";
  none(p, "a synth's own sound in the file");
  p.voice0 = R"({"engine":"pzip","pzip":{"source":0},"fileL":{"pzip":[0]},"layers":[{"on":false,"type":"sample","sample":{"ref":"x"}}]})";
  only(p, "synth-sample", "Pad 00");
  p.voice0 = R"({"engine":"pzip","pzip":{"source":2},"fileL":{"pzip":[6]},)" + layers + "}";
  none(p, "a synth whose source is not its file");

  p.voice0 = R"({"engine":"wavesl","name":"Live"})";
  only(p, "engine", "Pad 00 (Live)");
  p.voice0 = R"({"engine":"lxdrum"})";
  only(p, "no-lxr", "Pad 00");
  p.voice0 = R"({"layers":[{"type":"sine"}],"fx":[{"type":"nosuchthing","on":true}]})";
  only(p, "pad-effect", "Pad 00");
  p.voice0 = R"({"engine":"sf","sfFont":"mine"})";
  only(p, "font", "your own SoundFont");
  p.voice0 = R"({"engine":"sf"})";
  only(p, "font", "SoundFont");
  tp::FitOptions withFont;
  withFont.gmFont = true;
  check(fit(p.text(), withFont).issues.empty(), "the General MIDI font, when the renderer has it, is no issue");

  // A big kit is only a big kit: the instrument says which pad plays, not the track.
  Project many;
  std::string more;
  for (int i = 2; i < 40; i++) more += std::string(",") + (i == 8 ? R"({"engine":"lxdrum"})" : kLayerVoice);
  many.voice1 = std::string(kLayerVoice) + more;
  none(many, "a drum engine on pad 08, which no instrument plays");
  many.insts = R"([{"pad":8}])";
  only(many, "no-lxr", "Pad 08");
}

void testPatterns() {
  Project p;
  p.insts = R"([{"pad":0,"slc":16}])";
  none(p, "a sliced instrument");
  p.insts = R"([{"pad":0,"sync":1}])";
  none(p, "a synced instrument");

  p = Project();
  p.row = "[60,-1,-1,-1,-1,0,41,1,-1,-1,-1,-1]";  // MUT
  only(p, "mut-gen", "Track 01");
  p.row = "[60,-1,-1,-1,-1,0,-1,-1,-1,-1,42,1]";  // GEN, third command column
  only(p, "mut-gen", "Track 01");
  p.row = "[60,-1,-1,-1,-1,0,44,17,-1,-1,-1,-1]";  // FXS
  only(p, "fx-command", "Track 01");
  p.row = "[60,-1,-1,-1,-1,0,-1,-1,45,128,-1,-1]";  // FXV
  only(p, "fx-command", "Track 01");
  p.row = "[60,-1,-1,-1,-1,0,19,90,-1,-1,-1,-1]";  // TPO 90
  only(p, "tempo", "tempo");
  check(fit(p.text()).tempoChanges, "TPO sets tempoChanges");

  // INS changes the instrument a note plays.
  p = Project();
  p.insts = R"([{"pad":0},{"pad":1,"slc":4}])";
  p.row = "[60,-1,-1,-1,-1,0,7,1,-1,-1,-1,-1]";
  p.voice1 = R"({"engine":"sf","sfFont":"mine"})";
  const tp::FitReport r = fit(p.text());
  check(count(r, "chop") == 1 && all(r).find("Instrument 01") != std::string::npos, "INS reaches 01: " + all(r));
}

void testSongWide() {
  const std::string irs = R"(,"irs":[null,{"L":{"b64":"AAAA"}}])";
  Project p;
  p.songMore = irs + R"(,"tfx":[[{"type":"convolve","type_":11,"on":true}]])";
  only(p, "song-ir", "Track 01");
  p.songMore = irs + R"(,"mfx":[{"type":"convolve","type_":11,"on":true}])";
  only(p, "song-ir", "master");
  p.songMore = irs + R"(,"chainOn":[true],"chainPatch":{"format":"chains.patch",)"
               R"("modules":[{"type":"convolve","params":{"type":11}}]})";
  only(p, "song-ir", "chains");
  p.songMore = irs;
  p.voice0 = R"({"layers":[{"type":"sine"}],"fx":[{"type":"convolve","type_":11,"on":true}]})";
  only(p, "song-ir", "Pad 00");

  p = Project();
  p.songMore = R"(,"tfx":[[{"type":"pvox","nin":2}]])";
  only(p, "notes-from", "Track 01, effect 1");
  p.songMore = R"(,"chainOn":[true],"chainPatch":{"format":"chains.patch","modules":[{"type":"nosuchmodule"}]})";
  only(p, "module", "chains");
}

void testFile() {
  tp::SongFile f;
  std::string error;
  check(tp::readSong(R"({"app":"thunder-project","song":{"v":6}})", &f, &error), "a project without a kit reads");
  tp::FitReport r = tp::checkSong(f);
  check(r.canRender && count(r, "no-kit") == 1 && r.issues.size() == 1, "no kit: " + all(r));

  const std::string old = R"({"app":"thunder-project","song":{"v":1},"kit":{"voices":[]}})";
  check(tp::readSong(old, &f, &error), "an old song reads");
  r = tp::checkSong(f);
  check(r.canRender && count(r, "old-format") == 1, "old format: " + all(r));

  Project p;
  p.songMore = R"(,"pad":")" + std::string(size_t(17) << 20, 'x') + "\"";
  r = fit(p.text());
  check(!r.canRender && count(r, "too-big") == 1, "a song over the engine's limit cannot render: " + all(r));
  // The same weight in preset samples is dropped, so it can.
  p.songMore = R"(,"presets":")" + std::string(size_t(17) << 20, 'x') + "\"";
  none(p, "preset samples do not count against the limit");

  tp::SongFile broken;
  broken.song = broken.renderSong = "[1";
  r = tp::checkSong(broken);
  check(!r.canRender && count(r, "unreadable") >= 1, "a song that is not JSON cannot render");
}
}  // namespace

// Two real songs of the engine's repository, saved by Thunder Plus itself.
static void testRealSongs() {
  for (const char* name : {"ELECTRO", "BETA-TESTING-ELECTRO"}) {
    std::ifstream in(std::string(TP_ENGINE_SOUNDS) + "/" + name + ".thunder", std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    check(!bytes.empty(), std::string(name) + " is there");
    tp::SongFile file;
    std::string error;
    check(tp::readSong(bytes, &file, &error), std::string(name) + " reads: " + error);
    check(file.lpb == 8 && file.bpm == (name[0] == 'E' ? 131 : 120), std::string(name) + "'s tempo");
    const tp::FitReport report = tp::checkSong(file);
    check(report.canRender && report.issues.empty(), std::string(name) + " has nothing to report, got " + all(report));
  }
}

int main() {
  testRealSongs();
  testRead();
  testClamps();
  testRefused();
  testStripped();
  testClean();
  testPads();
  testPatterns();
  testSongWide();
  testFile();
  if (failures) std::printf("%d failures\n", failures);
  return failures ? 1 : 0;
}
