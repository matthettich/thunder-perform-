// Phase 6, P4: rendered songs kept on disk, and the thread that makes them. A stand-in does the rendering, so the
// queue and the files are tested exactly and quickly; one small real song goes through the engine at the end.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>

#include "cache.h"

namespace fs = std::filesystem;
using tp::SongStatus;

namespace {
int failures = 0;
void check(bool ok, const std::string& what) {
  if (!ok) {
    std::printf("FAIL: %s\n", what.c_str());
    failures++;
  }
}

fs::path dir;

std::string readAll(const fs::path& path) {
  std::ifstream f(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}
void writeAll(const fs::path& path, const std::string& text) { std::ofstream(path, std::ios::binary) << text; }

void pause() { std::this_thread::sleep_for(std::chrono::milliseconds(1)); }

template <class Done>
bool until(const Done& done) {
  for (int i = 0; i < 20000; i++) {   // 20 s at least: a slow or sanitised machine is not a failure
    if (done()) return true;
    pause();
  }
  return false;
}

tp::SongState finished(const tp::SongRenderer& r, tp::SongRenderer::Id id) {
  check(until([&] {
          const SongStatus s = r.state(id).status;
          return s != SongStatus::Waiting && s != SongStatus::Rendering;
        }),
        "a request finishes");
  return r.state(id);
}

// ---- The stand-in ---------------------------------------------------------------------------------------------------

// Four frames of silence, written as the real render writes them.
std::string tinyWav(int rate) {
  std::string out;
  const auto le = [&out](uint32_t v, int bytes) {
    for (int i = 0; i < bytes; i++) out.push_back(static_cast<char>((v >> (8 * i)) & 0xff));
  };
  out += "RIFF";
  le(36 + 32, 4);
  out += "WAVEfmt ";
  le(16, 4);
  le(3, 2);
  le(2, 2);
  le(static_cast<uint32_t>(rate), 4);
  le(static_cast<uint32_t>(rate) * 8, 4);
  le(8, 2);
  le(32, 2);
  out += "data";
  le(32, 4);
  out.append(32, '\0');
  return out;
}

// The song's text says what happens: "fail..." fails, "wait..." renders until released or cancelled.
struct Fake {
  std::atomic<int> renders{0};
  std::atomic<bool> release{false};
  std::atomic<bool> cancelledSeen{false};

  tp::SongBuild build() {
    return [this](const std::string& bytes, const tp::RenderOptions& options, const std::string& out,
                  const std::function<void(double)>& progress, const std::atomic<bool>* cancel, tp::SongInfo* info,
                  std::string* error) {
      renders++;
      writeAll(out + ".part", "half");
      progress(0.5);
      while (bytes.rfind("wait", 0) == 0 && !release.load() && !cancel->load()) pause();
      std::error_code ignored;
      fs::remove(out + ".part", ignored);
      if (cancel->load()) {
        cancelledSeen = true;
        return false;
      }
      if (bytes.rfind("fail", 0) == 0) {
        *error = "No good.";
        return false;
      }
      writeAll(out, tinyWav(options.sampleRate));
      info->sampleRate = options.sampleRate;
      info->musicalFrames = info->fileFrames = 4;
      info->bpm = 133;
      info->beats = 16;
      info->cut = true;
      info->peak = 0.5;
      info->title = "A \"title\"\n";
      info->warnings = {"one", "two"};
      info->issues = {{"font", "Pad 01 is silent."}};
      return true;
    };
  }
};

std::string folder(const char* name) {
  const fs::path p = dir / name;
  fs::remove_all(p);
  return p.string();
}

// ---- Keys -----------------------------------------------------------------------------------------------------------

void testKey() {
  const tp::RenderOptions o;
  const std::string key = tp::songKey("abc", o);
  check(key.size() == 32 && key.find_first_not_of("0123456789abcdef") == std::string::npos, "32 hex digits");
  check(key == tp::songKey("abc", o), "the same input, the same key");
  check(key != tp::songKey("abd", o) && key != tp::songKey(std::string("abc\0", 4), o), "other bytes, other key");
  std::string longer(100, 'x'), other = longer;
  other[99] = 'y';
  check(tp::songKey(longer, o) != tp::songKey(other, o), "the last byte of a long file counts");
  tp::RenderOptions a = o, b = o, c = o, d = o, e = o, f = o;
  a.sampleRate = 44100;
  b.foldTail = false;
  c.maxSeconds = 10;
  d.seed = 2;
  const uint8_t font = 0;
  f.maxSeconds = 5000;   // the render stops at 1200 anyway
  for (const tp::RenderOptions& changed : {a, b, c, d}) check(tp::songKey("abc", changed) != key, "an option");
  check(tp::songKey("abc", f) == key, "a limit past the ceiling is no change");
  // The General MIDI font counts for a song with a SoundFont voice, and for no other (decision 58).
  e.gmFont = &font;
  e.gmFontBytes = 1;
  tp::RenderOptions reader;
  reader.gmFontRead = [] { return std::vector<uint8_t>(1); };
  for (const char* plain : {"abc", R"({"engine":"bass","name":"sf"})", R"({"sfFont":"gm-fluidr3","engine":""})"})
    check(tp::songKey(plain, e) == tp::songKey(plain, o) && tp::songKey(plain, reader) == tp::songKey(plain, o),
          std::string("no SoundFont voice, the same key with the font: ") + plain);
  for (const char* sf : {R"({"engine":"sf"})", "{ \"engine\" : \n\t\"sf\" }"})
    check(tp::songKey(sf, e) != tp::songKey(sf, o) && tp::songKey(sf, reader) == tp::songKey(sf, e),
          std::string("a SoundFont voice is rendered again with the font: ") + sf);
  check(!tp::fontFileReader((dir / "none.sf3").string()), "no file, no reader");
}

// ---- Hits and damage ------------------------------------------------------------------------------------------------

void testHitAndMiss() {
  Fake fake;
  const std::string where = folder("hit");
  const fs::path song = dir / "song.thunder";
  writeAll(song, "one");
  tp::SongState first;
  {
    tp::SongRenderer r(where, fake.build());
    first = finished(r, r.requestFile(song.string()));
    check(first.status == SongStatus::Ready && fake.renders == 1 && first.progress == 1, "a miss renders");
    check(first.key == tp::songKey("one", tp::RenderOptions()) && fs::exists(first.song.wavPath), "named by the key");
  }
  tp::SongRenderer r(where, fake.build());
  const tp::SongState again = finished(r, r.requestFile(song.string()));
  const tp::SongInfo& i = again.song.info;
  check(again.status == SongStatus::Ready && fake.renders == 1, "a hit does not render, also in a new run");
  check(i.sampleRate == 48000 && i.musicalFrames == 4 && i.fileFrames == 4 && i.bpm == 133 && i.beats == 16 &&
            i.cut && !i.tempoChanges && i.peak == 0.5 && i.title == "A \"title\"\n" && i.warnings.size() == 2 &&
            i.issues.size() == 1 && i.issues[0].code == "font" && i.issues[0].text == "Pad 01 is silent.",
        "everything comes back");
  check(finished(r, r.requestBytes("one")).key == first.key && fake.renders == 1, "bytes are the same song");

  writeAll(song, "two");
  const tp::SongState changed = finished(r, r.requestFile(song.string()));
  check(changed.status == SongStatus::Ready && changed.key != first.key && fake.renders == 2, "a changed file");
  tp::RenderOptions other;
  other.sampleRate = 44100;
  check(finished(r, r.requestFile(song.string(), other)).key != changed.key && fake.renders == 3, "changed options");

  const tp::SongState gone = finished(r, r.requestFile((dir / "none").string()));
  check(gone.status == SongStatus::Failed && !gone.message.empty() && fake.renders == 3, "a missing file");
}

void testDamage() {
  Fake fake;
  const std::string where = folder("damage");
  tp::SongRenderer r(where, fake.build());
  const tp::SongState good = finished(r, r.requestBytes("one"));
  const fs::path wav = good.song.wavPath, json = fs::path(where) / (good.key + ".json");
  const std::string wavBytes = readAll(wav), jsonBytes = readAll(json);
  tp::CachedSong found;
  const auto damaged = [&](const fs::path& file, const std::string& bytes, const char* what) {
    writeAll(file, bytes);
    check(!tp::findSong(where, good.key, &found), std::string(what) + " is a miss");
    const int before = fake.renders;
    const tp::SongState s = finished(r, r.requestBytes("one"));
    check(s.status == SongStatus::Ready && fake.renders == before + 1, std::string(what) + " is rendered again");
    check(readAll(wav) == wavBytes && tp::findSong(where, good.key, &found), std::string(what) + " is replaced");
  };
  damaged(json, "{nonsense", "a damaged .json");
  damaged(json, jsonBytes.substr(0, jsonBytes.size() / 2), "half a .json");
  damaged(json, "{}", "an empty object");
  damaged(wav, wavBytes.substr(0, wavBytes.size() - 1), "a short .wav");
  damaged(wav, wavBytes + "x", "a long .wav");
  damaged(wav, std::string(wavBytes.size(), '\0'), "a blank .wav");

  fs::remove(json);
  writeAll(fs::path(wav.string() + ".part"), "old");
  writeAll(fs::path(where) / (good.key + ".new.wav.part"), "old");
  writeAll(fs::path(where) / (good.key + ".json.saving"), "old");
  check(!tp::findSong(where, good.key, &found), "a .wav with no .json is a miss");
  check(finished(r, r.requestBytes("one")).status == SongStatus::Ready, "stale half files do not stop a render");
}

// ---- The queue ------------------------------------------------------------------------------------------------------

void testFailureKeepsTheOld() {
  Fake fake;
  const std::string where = folder("fail");
  tp::SongRenderer r(where, fake.build());
  const tp::SongState good = finished(r, r.requestBytes("good"));
  const std::string wav = readAll(good.song.wavPath);
  const tp::SongState bad = finished(r, r.requestBytes("fail"));
  check(bad.status == SongStatus::Failed && bad.message == "No good.", "a failed render says why");
  tp::CachedSong found;
  check(!tp::findSong(where, bad.key, &found) && readAll(good.song.wavPath) == wav &&
            tp::findSong(where, good.key, &found),
        "and leaves the good one alone");
  const tp::SongState retried = finished(r, r.requestBytes("fail"));
  check(retried.status == SongStatus::Failed && fake.renders == 3, "asked again, tried again");

  const auto block = r.requestBytes("wait");
  const auto a = r.requestBytes("fail twice"), b = r.requestBytes("fail twice");
  check(until([&] { return fake.renders == 4; }), "the first is running");
  fake.release = true;
  check(finished(r, a).status == SongStatus::Failed && finished(r, b).message == "No good.", "both are told");
  check(finished(r, block).status == SongStatus::Ready && fake.renders == 5, "one try for two waiting requests");
}

void testCancelAndTwins() {
  Fake fake;
  tp::SongRenderer r(folder("cancel"), fake.build());
  check(r.state(99).status == SongStatus::Unknown, "never asked for");
  const auto running = r.requestBytes("wait 1");
  const auto waiting = r.requestBytes("dropped");
  const auto a = r.requestBytes("twin"), b = r.requestBytes("twin");
  check(until([&] { return r.state(running).progress == 0.5; }), "progress is seen while rendering");
  check(r.state(running).status == SongStatus::Rendering && r.state(a).status == SongStatus::Waiting, "one at a time");
  r.cancel(waiting);
  check(r.state(waiting).status == SongStatus::Cancelled, "a waiting one is cancelled at once");
  r.cancel(running);
  check(r.state(running).status == SongStatus::Cancelled, "and so is the running one");
  check(finished(r, a).status == SongStatus::Ready && finished(r, b).status == SongStatus::Ready, "twins are ready");
  check(fake.cancelledSeen && fake.renders == 2, "the render heard the cancel; one render for two requests");
  check(r.state(a).key == r.state(b).key && r.state(running).status == SongStatus::Cancelled, "and it stays so");
  r.cancel(a);
  check(r.state(a).status == SongStatus::Ready, "cancel after the end changes nothing");
  r.forget(a);
  check(r.state(a).status == SongStatus::Unknown, "forgotten");

  const auto last = r.requestBytes("wait 2");
  check(until([&] { return fake.renders == 3; }), "running");
  r.forget(last);
  check(r.state(last).status == SongStatus::Unknown, "forgetting a running one");
  check(finished(r, r.requestBytes("next")).status == SongStatus::Ready, "frees the worker");
}

void testDestructor() {
  Fake fake;
  const std::string where = folder("quit");
  const std::string key = tp::songKey("wait", tp::RenderOptions());
  const auto before = std::chrono::steady_clock::now();
  {
    tp::SongRenderer r(where, fake.build());
    r.requestBytes("wait");
    for (int i = 0; i < 20; i++) r.requestBytes("queued " + std::to_string(i));
    check(until([&] { return fake.renders == 1; }), "mid-render");
  }
  check(std::chrono::steady_clock::now() - before < std::chrono::seconds(10), "quits promptly");
  check(fake.cancelledSeen && fake.renders == 1, "the render was cancelled and the queue dropped");
  tp::CachedSong found;
  check(!tp::findSong(where, key, &found) && fs::is_empty(where), "and left nothing");
  tp::SongRenderer idle(folder("idle"), fake.build());   // never used, destroyed at once
}

// ---- Pruning --------------------------------------------------------------------------------------------------------

void testPrune() {
  Fake fake;
  const std::string where = folder("prune");
  tp::SongRenderer r(where, fake.build());
  std::string keys[4];
  uint64_t one = 0;
  for (int i = 0; i < 4; i++) {
    const auto id = r.requestBytes("song " + std::to_string(i));
    keys[i] = finished(r, id).key;
    r.forget(id);
    const fs::path json = fs::path(where) / (keys[i] + ".json");
    one = fs::file_size(json) + fs::file_size(fs::path(where) / (keys[i] + ".wav"));
    fs::last_write_time(json, fs::file_time_type::clock::now() - std::chrono::hours(10 - i));
  }
  tp::CachedSong found;
  check(tp::findSong(where, keys[1], &found), "song 1 is used again");
  const std::string stray(32, 'a');
  const fs::path others[] = {fs::path(where) / "notes.txt", fs::path(where) / (stray + ".mp3"),
                             fs::path(where) / (stray.substr(1) + ".wav"), fs::path(where) / (stray + "a.wav")};
  for (const fs::path& p : others) writeAll(p, std::string(10000, 'x'));
  fs::create_directory(fs::path(where) / (std::string(32, 'b') + ".wav"));
  writeAll(fs::path(where) / (stray + ".new.wav.part"), "left over");
  writeAll(fs::path(where) / (std::string(32, 'c') + ".wav"), "no .json");

  r.prune(one * 2 + 8, {keys[0]});
  const auto there = [&](int i) { return tp::findSong(where, keys[i], &found); };
  check(there(0) && there(1) && !there(2) && !there(3), "kept and newest used stay, oldest used go");
  for (const fs::path& p : others) check(fs::exists(p), p.filename().string() + " is not ours");
  check(fs::is_directory(fs::path(where) / (std::string(32, 'b') + ".wav")), "nor is a folder");
  check(!fs::exists(fs::path(where) / (stray + ".new.wav.part")) &&
            !fs::exists(fs::path(where) / (std::string(32, 'c') + ".wav")),
        "half files are cleared");

  r.prune(0, {keys[0]});
  check(there(0) && !there(1), "a kept key survives any limit");
  const auto ready = r.requestBytes("song 0");
  finished(r, ready);
  r.prune(0, {});
  check(there(0), "so does one still reported ready");
  r.forget(ready);
  r.prune(0, {});
  check(!there(0), "until it is forgotten");

  const auto making = r.requestBytes("wait");
  check(until([&] { return fake.renders == 5; }), "rendering");
  r.prune(0, {});
  fake.release = true;
  check(finished(r, making).status == SongStatus::Ready, "pruning does not disturb the render under way");
}
// ---- Stems: the files and the queue, with a stand-in for the render --------------------------------------------------

// A 16-bit stereo WAV of the stand-in's four frames.
std::string tinyLayer() {
  std::string out = tinyWav(48000).substr(0, 44);
  out[4] = 36 + 16;
  out[20] = 1;
  out[32] = 4;
  out[34] = 16;
  out[40] = 16;
  out.append(16, '\0');
  return out;
}

// The song's text says what happens: "stemfail" writes one layer and fails, "stemwait" one and waits to be cancelled.
tp::StemBuild fakeStems(std::atomic<int>* builds) {
  return [builds](const std::string& bytes, const tp::RenderOptions&, const std::vector<tp::session::StemGroup>& groups,
                  const std::string&, const std::string& prefix, const std::function<void(double)>& progress,
                  const std::atomic<bool>* cancel, std::vector<tp::session::StemLayer>* layers, std::string* error) {
    (*builds)++;
    progress(0.5);
    for (size_t i = 0; i <= groups.size(); i++) {
      tp::session::StemLayer l;
      l.id = i < groups.size() ? groups[i].id : 0;
      writeAll(prefix + (l.id ? ".s" + std::to_string(l.id) : std::string(".rest")) + ".wav", tinyLayer());
      layers->push_back(l);
      if (bytes == "stemfail") {
        *error = "No stems.";
        return false;
      }
      while (bytes == "stemwait" && !cancel->load()) pause();
      if (cancel->load()) return false;
    }
    return true;
  };
}

size_t countFiles(const std::string& folder) {
  size_t n = 0;
  for (const auto& e : fs::directory_iterator(folder)) n += e.is_regular_file() ? 1 : 0;
  return n;
}

void testStems() {
  const std::string cache = folder("stems");
  Fake fake;
  std::atomic<int> builds{0};
  tp::SongRenderer r(cache, fake.build(), fakeStems(&builds));
  tp::session::StemGroup g;
  g.tracks = 1;
  const std::vector<tp::session::StemGroup> groups = {g};
  const tp::RenderOptions o;

  const tp::SongState a = finished(r, r.requestStemsBytes("song", o, groups));
  check(a.status == SongStatus::Ready && a.plainReady && a.layers.size() == 2, "stems made: " + a.message);
  check(a.key == tp::songKey("song", o) && a.stemKey == tp::stemsKey(a.key, groups), "their keys");
  check(countFiles(cache) == 5, "the plain pair, two layers and a sidecar: " + std::to_string(countFiles(cache)));
  const tp::SongState again = finished(r, r.requestStemsBytes("song", o, groups));
  check(again.status == SongStatus::Ready && builds == 1 && fake.renders == 1, "the second time is a file read");

  // A half set is a miss, is made again, and prune clears one away.
  std::vector<tp::session::StemLayer> layers;
  fs::resize_file(a.layers[0].file, 50);
  check(!tp::findStems(cache, a.stemKey, &layers), "a short layer is a miss");
  check(finished(r, r.requestStemsBytes("song", o, groups)).status == SongStatus::Ready && builds == 2, "made again");
  fs::remove(fs::path(cache) / (a.stemKey + ".stems.json"));
  check(!tp::findStems(cache, a.stemKey, &layers), "without its sidecar nothing is there");

  const tp::SongState bad = finished(r, r.requestStemsBytes("stemfail", o, groups));
  check(bad.status == SongStatus::Failed && bad.plainReady && bad.message == "No stems.", "a failure, after the plain one");
  const auto waiting = r.requestStemsBytes("stemwait", o, groups);
  check(until([&] { return r.state(waiting).plainReady && builds == 4; }), "the plain render is there first");
  check(r.state(waiting).status == SongStatus::Rendering, "while the stems are not");
  r.cancel(waiting);
  r.forget(waiting);
  finished(r, r.requestBytes("after", o));
  for (const std::string& name : {std::string("stemfail"), std::string("stemwait")}) {
    const std::string key = tp::stemsKey(tp::songKey(name, o), groups);
    for (const auto& e : fs::directory_iterator(cache))
      check(e.path().filename().string().rfind(key, 0) != 0, name + " leaves no half set: " + e.path().string());
  }

  // Prune: an orphaned half set goes, the kept one stays whole, and nothing is left for nothing kept.
  writeAll(fs::path(cache) / (std::string(32, 'a') + ".s1.wav"), "x");
  writeAll(fs::path(cache) / (std::string(32, 'b') + ".new.pass0.wav"), "x");
  const tp::SongState kept = finished(r, r.requestStemsBytes("kept", o, groups));
  tp::SongRenderer other(cache, fake.build());   // nothing Ready: only what is named is kept
  other.prune(1ull << 30, {});
  check(!fs::exists(fs::path(cache) / (std::string(32, 'a') + ".s1.wav")) &&
            !fs::exists(fs::path(cache) / (std::string(32, 'b') + ".new.pass0.wav")),
        "half sets are cleared away");
  check(tp::findStems(cache, kept.stemKey, &layers), "a whole set within the size stays");
  other.prune(0, {kept.key, kept.stemKey});
  check(tp::findStems(cache, kept.stemKey, &layers) && countFiles(cache) == 5, "only the kept ones");
  other.prune(0, {});
  check(countFiles(cache) == 0, "then none");
}


#ifndef TP_CACHE_NO_ENGINE
// ---- The engine -----------------------------------------------------------------------------------------------------

void testRealSong() {
  std::string phrase = "[[60,-1,-1,-1,-1,0,-1,-1,-1,-1,-1,-1]";
  for (int i = 1; i < 16; i++) phrase += ",[-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1]";
  phrase += "]";
  const std::string text =
      R"({"app":"thunder-project","v":1,"song":{"v":6,"name":"Tiny","bpm":120,"lpb":4,"song":[[0]],)"
      R"("chains":[[[0,0]]],"plen":[16],"phrases":[)" + phrase +
      R"(],"insts":[{"pad":0}]},"kit":{"voices":[{"name":"Tone","layers":[{"on":true,"type":"sine","level":1}]}]}})";
  const std::string where = folder("real");
  tp::SongRenderer r(where);
  const tp::SongState s = finished(r, r.requestBytes(text));
  check(s.status == SongStatus::Ready, "a real song renders: " + s.message);
  if (s.status != SongStatus::Ready) return;
  check(s.song.info.musicalFrames == 96000 && s.song.info.beats == 4 && s.song.info.peak > 0.01 &&
            s.song.info.title == "Tiny",
        "one phrase at 120: " + std::to_string(s.song.info.musicalFrames));
  check(fs::file_size(s.song.wavPath) == 44 + 8 * 96000, "the file");
  tp::CachedSong found;
  check(tp::findSong(where, s.key, &found), "and it is a hit");
  const tp::SongState bad = finished(r, r.requestBytes("not a song"));
  check(bad.status == SongStatus::Failed && !bad.message.empty(), "not a song: " + bad.message);
}
#endif

}  // namespace

int main() {
  dir = fs::temp_directory_path() /
        ("tp_test_song_cache_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  fs::create_directories(dir);
  testKey();
  testHitAndMiss();
  testDamage();
  testFailureKeepsTheOld();
  testCancelAndTwins();
  testDestructor();
  testPrune();
  testStems();
#ifndef TP_CACHE_NO_ENGINE
  testRealSong();
#endif
  fs::remove_all(dir);
  std::printf(failures == 0 ? "PASS\n" : "%d FAILED\n", failures);
  return failures == 0 ? 0 : 1;
}
