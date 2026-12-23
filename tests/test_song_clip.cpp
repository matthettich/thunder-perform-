// Phase 6, P5: a Thunder Plus song as a clip. The song file is told by its content and kept with the set; a finished
// render becomes a loop of exactly the song's beats, which is saved, loaded and launched on the line.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "audiofile.h"
#include "clip.h"
#include "host.h"
#include "perform.h"
#include "session.h"

namespace fs = std::filesystem;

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
void write(const std::string& path, const std::string& bytes) { std::ofstream(path, std::ios::binary) << bytes; }
std::string readAll(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

// Two phrases of 16 steps, a note on the first: 32 steps at 120 BPM and 4 lines a beat, so 8 beats.
std::string project() {
  const std::string rest = "[-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1]";
  std::string phrase = "[[60,-1,-1,-1,-1,0,-1,-1,-1,-1,-1,-1]";
  for (int i = 1; i < 16; i++) phrase += "," + rest;
  phrase += "]";
  return R"({"app":"thunder-project","v":1,"song":{"v":6,"bpm":120,"lpb":4,"song":[[0]],"chains":[[[0,0],[0,0]]],)"
         R"("plen":[16],"phrases":[)" + phrase +
         R"(],"insts":[{"pad":0}]},"kit":{"voices":[{"name":"Tone","layers":[{"on":true,"type":"sine","level":1}]}]}})";
}

void testLooks() {
  write(at("song.wav"), project());   // the name says nothing
  write(at("marked.thunder"), "\xef\xbb\xbf \r\n\t{\"app\":1}");
  write(at("sound.thunder"), std::string("RIFF\x24\0\0\0WAVEfmt ", 16));
  write(at("empty.thunder"), "");
  write(at("spaces.thunder"), std::string(5000, ' ') + "{}");
  check(tp::looksLikeSong(at("song.wav")), "a song is a song whatever it is called");
  check(tp::looksLikeSong(at("marked.thunder")), "after a byte order mark and space");
  check(!tp::looksLikeSong(at("sound.thunder")), "a WAV is not");
  check(!tp::looksLikeSong(at("empty.thunder")), "nor an empty file");
  check(!tp::looksLikeSong(at("spaces.thunder")), "nor one with nothing in its first 4096 bytes");
  check(!tp::looksLikeSong(at("missing.thunder")), "nor a missing one");
}

void testKeep() {
  fs::create_directories(dir / "from");
  fs::create_directories(dir / "other");
  fs::create_directories(dir / "set");
  write(at("from/tune.thunder"), "{one}");
  write(at("other/tune.thunder"), "{two}");
  const std::string set = at("set");
  std::string stored, error;
  const auto keep = [&](const std::string& folder, const std::string& file) {
    stored.clear();
    return tp::keepSong(folder, file, &stored, &error);
  };
  check(keep(set, at("from/tune.thunder")) && stored == "media/tune.thunder", "copied into media: " + stored + error);
  check(readAll(at("set/media/tune.thunder")) == "{one}", "with its bytes");
  check(keep(set, at("from/tune.thunder")) && stored == "media/tune.thunder", "the same bytes are reused: " + stored);
  check(!fs::exists(at("set/media/tune-2.thunder")), "without a second copy");
  check(keep(set, at("other/tune.thunder")) && stored == "media/tune-2.thunder", "other bytes get -2: " + stored);
  check(readAll(at("set/media/tune.thunder")) == "{one}", "and the first is left alone");
  check(keep(set, at("set/media/tune-2.thunder")) && stored == "media/tune-2.thunder", "already inside: " + stored);
  write(at("set/loose.thunder"), "{}");
  check(keep(set, at("set/loose.thunder")) && stored == "loose.thunder", "inside but not in media: " + stored);
  check(keep("", at("from/tune.thunder")) && stored == at("from/tune.thunder"), "no folder: as given " + stored);
  check(!keep(set, at("from/none.thunder")) && !error.empty() && stored.empty(), "a missing file is refused");
  check(!keep("", at("from/none.thunder")), "with no folder too");
  check(!keep(at("song.wav"), at("from/tune.thunder")) && !error.empty(), "a folder that cannot be made: " + error);
  int files = 0;
  for (const auto& e : fs::directory_iterator(dir / "set" / "media")) files += e.is_regular_file() ? 1 : 0;
  check(files == 2, "and nothing half written is left");
}

tp::CachedSong made(int64_t frames) {
  tp::CachedSong s;
  s.wavPath = "/cache/x.wav";
  s.info.sampleRate = 48000;
  s.info.fileFrames = s.info.musicalFrames = frames;
  s.info.bpm = 120;
  s.info.beats = static_cast<double>(frames) / 24000;
  s.info.issues = {{"a", "One."}, {"b", "Two."}};
  s.info.warnings = {"Two.", "Three."};
  return s;
}

void testApply() {
  tp::session::Clip c;
  c.gainDb = -3;
  c.loop = false;
  c.keepPitch = true;
  tp::applySong(&c, "k1", made(192000));
  check(c.audio == "/cache/x.wav" && c.songKey == "k1" && c.frames == 192000 && c.rate == 48000, "the file and key");
  check(c.start == 0 && c.end == 0 && c.bpm == 120 && c.sync && !c.keepPitch && c.beats() == 8, "a synced loop");
  check(c.gainDb == -3 && !c.loop, "gain and loop are left");
  check(c.songNotes == std::vector<std::string>({"One.", "Two.", "Three."}), "notes, each once");

  c.setRegion(24000, 96000);
  c.bpm = 121;
  c.sync = false;
  c.keepPitch = true;
  tp::applySong(&c, "k2", made(192000));
  check(c.songKey == "k2" && c.start == 24000 && c.end == 96000 && c.bpm == 121 && !c.sync && c.keepPitch &&
            c.gainDb == -3,
        "the same length again keeps what was set");
  c.warp = {{0, 0}, {96000, 4}};
  tp::applySong(&c, "k3", made(96000));
  check(c.frames == 96000 && c.start == 0 && c.end == 0 && c.warp.empty() && c.bpm == 120 && c.sync && !c.keepPitch,
        "another length starts over");

  tp::CachedSong t = made(96000);
  t.info.beats = 0;
  t.info.tempoChanges = true;
  t.info.issues.clear();
  t.info.warnings.clear();
  tp::session::Clip d;
  tp::applySong(&d, "k", t);
  check(d.bpm == 0 && !d.sync && d.beats() == 0, "a tempo change: its own speed");
  check(d.songNotes.size() == 1 && d.songNotes[0].find("own tempo") != std::string::npos, "and said");
  t.info.issues = {{"tempo", "The song changes tempo, so the clip cannot follow the set's tempo."}};
  tp::applySong(&d, "k", t);
  check(d.songNotes.size() == 1, "once");
  t.info.issues.clear();
  t.info.tempoChanges = false;
  t.info.cut = true;
  tp::applySong(&d, "k", t);
  check(d.songNotes.size() == 1 && d.songNotes[0].find("20 minutes") != std::string::npos, "a cut song says so");
  t.info.warnings = {"The song is longer than the limit and was cut, so it may not loop well."};
  tp::applySong(&d, "k", t);
  check(d.songNotes.size() == 1, "the render's own words are not repeated");
}

// The file to the pad: rendered, saved, loaded and launched with no device, so every frame is the test's.
void testEndToEnd() {
  using tp::session::Launcher;
  const std::string setDir = at("night"), source = at("night.thunder");
  fs::create_directories(setDir);
  write(source, project());
  tp::session::Set set;
  set.reset(1, 1);
  set.bpm = 100;   // not the song's tempo
  tp::session::Clip clip;
  std::string error;
  check(tp::looksLikeSong(source) && tp::keepSong(setDir, source, &clip.song, &error), "kept: " + error);

  tp::SongState state;
  {
    tp::SongRenderer renderer(at("cache"));
    const auto id = renderer.requestFile(tp::session::resolveSetPath(setDir, clip.song));
    for (int i = 0; i < 6000; i++) {
      state = renderer.state(id);
      if (state.status != tp::SongStatus::Waiting && state.status != tp::SongStatus::Rendering) break;
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }
  check(state.status == tp::SongStatus::Ready, "renders: " + state.message);
  if (state.status != tp::SongStatus::Ready) return;
  tp::applySong(&clip, state.key, state.song);
  check(clip.frames == 192000 && state.song.info.beats == 8 && clip.beats() == 8, "eight whole beats");
  check(clip.sync && clip.songKey == state.key, "in sync");
  check(set.addClip(0, 0, clip) == 0 && tp::session::saveSet(set, setDir + "/a.tpset", &error), "saved " + error);
  tp::session::Set back;
  check(tp::session::loadSet(setDir + "/a.tpset", &back, &error), "loaded " + error);
  if (back.clips.size() != 1) return;
  const tp::session::Clip& b = back.clips[0];
  check(b.song == "media/night.thunder" && b.songKey == clip.songKey && b.audio == clip.audio && b.beats() == 8 &&
            b.songNotes == clip.songNotes,
        "as it was");

  tp::HostOptions options;
  options.nullAudio = true;
  options.platform = "test";
  options.sampleRate = 48000;
  tp::HostCore host(options);   // never started: this thread renders
  tp::perform::Perform perform(host, back);
  perform.setFolder(setDir);
  perform.anchorClock(48000, 100.0);
  check(perform.padError().empty() && perform.enginePads() && perform.enginePads()->loadedPads() == 1,
        "the pad is in the engine: " + perform.padError());
  if (!perform.enginePads()) return;

  // 100 BPM is 28800 frames a beat: the bar line after 48000 is 115200, and the loop is eight beats of it.
  const int64_t line = 115200, loop = 8 * 28800;
  std::vector<float> l(static_cast<size_t>(line + loop + 4800), 0.0f), r = l;
  int64_t frame = 0;
  const auto run = [&](int64_t until) {
    while (frame < until) {
      const int n = static_cast<int>(std::min<int64_t>(until - frame, 128));
      perform.advanceBlock(frame, n);
      perform.enginePads()->renderPads(frame, n, l.data() + frame, r.data() + frame);
      frame += n;
    }
  };
  run(48000);
  check(perform.press(0, 0) == line, "due on the next bar line");
  run(static_cast<int64_t>(l.size()));

  std::vector<tp::perform::PadEvent> events(16);
  events.resize(static_cast<size_t>(perform.drainPadEvents(events.data(), 16)));
  check(events.size() == 2, "a launch and one retrigger: " + std::to_string(events.size()));
  if (events.size() == 2) {
    check(events[0].kind == Launcher::EventKind::Launch && events[0].frame == line, "launched on the line");
    check(std::fabs(events[0].rate - 100.0 / 120.0) < 1e-9, "at the set's tempo");
    check(events[1].kind == Launcher::EventKind::Retrigger && events[1].frame == line + loop,
          "again after eight beats: " + std::to_string(events[1].frame - line));
  }
  const auto peak = [&l](int64_t from, int64_t to) {
    float p = 0;
    for (int64_t i = from; i < to; i++) p = std::max(p, std::fabs(l[static_cast<size_t>(i)]));
    return p;
  };
  check(peak(0, line) < 1e-9f, "silent before the line");
  check(peak(line, line + 4800) > 0.01f, "and heard from it");
  check(peak(line + loop, line + loop + 4800) > 0.01f, "and from the retrigger");

  // The render is its own file: without the song it was made from, the clip still plays.
  fs::remove(source);
  fs::remove(tp::session::resolveSetPath(setDir, b.song));
  std::vector<float> left, right;
  check(tp::session::readAudioSamples(tp::session::resolveSetPath(setDir, b.audio), &left, &right, nullptr, &error) &&
            left.size() == 192000,
        "the cached audio loads with the song gone: " + error);
}

}  // namespace

int main() {
  dir = fs::temp_directory_path() / "tp_test_song_clip";
  fs::remove_all(dir);
  fs::create_directories(dir);
  testLooks();
  testKeep();
  testApply();
  testEndToEnd();
  fs::remove_all(dir);
  std::printf(failures == 0 ? "PASS\n" : "%d FAILED\n", failures);
  return failures == 0 ? 0 : 1;
}
