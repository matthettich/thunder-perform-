// Phase 6, P3: a song rendered to the WAV of a clip. The same input gives the same bytes; the file is exactly as long
// as the song's steps; what sounds after the last step is folded onto the start; a cancel or a failure leaves nothing.
#include <atomic>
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
#include "cache.h"
#include "render.h"
#include "songfile.h"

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

std::string readAll(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

// ---- A small project ------------------------------------------------------------------------------------------------

const char* const kSine = R"({"name":"Tone","layers":[{"on":true,"type":"sine","level":1}]})";

// One phrase row: a C on instrument 0, with one command when given.
std::string note(int cmd = -1, int val = -1) {
  return "[60,-1,-1,-1,-1,0," + std::to_string(cmd) + "," + std::to_string(val) + ",-1,-1,-1,-1]";
}
const char* const kRest = "[-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1]";

struct Project {
  int bpm = 120, lpb = 4, plen = 16;
  std::string song = "[[0]]";
  std::string chain = "[[0,0]]";
  std::vector<std::string> rows;   // phrase 0; rows not given are rests, and row 0 is a note
  std::string more;                // further song members, each starting with a comma
  std::string voices = kSine;
  int pad = 0;                     // instrument 0's
  std::string insts;               // further instruments, each starting with a comma

  std::string text() const {
    std::string phrase = "[";
    for (int i = 0; i < plen; i++) {
      const size_t at = static_cast<size_t>(i);
      phrase += std::string(i ? "," : "") + (at < rows.size() ? rows[at] : i == 0 ? note() : kRest);
    }
    phrase += "]";
    const std::string len = std::to_string(plen);
    return R"({"app":"thunder-project","v":1,"song":{"v":6,"bpm":)" + std::to_string(bpm) + R"(,"lpb":)" +
           std::to_string(lpb) + R"(,"song":)" + song + R"(,"chains":[)" + chain + R"(],"plen":[)" + len + "," + len +
           R"(],"phrases":[)" + phrase + "," + phrase + R"(],"insts":[{"pad":)" + std::to_string(pad) + "}" + insts + "]" + more +
           R"(},"kit":{"voices":[)" + voices + "]}}";
  }
};

tp::SongFile read(const std::string& text) {
  tp::SongFile file;
  std::string error;
  check(tp::readSong(text, &file, &error), "reads: " + error);
  return file;
}

struct Audio {
  std::vector<float> left, right;
  double peak() const {
    double p = 0;
    for (float v : left) p = std::fmax(p, std::fabs(v));
    for (float v : right) p = std::fmax(p, std::fabs(v));
    return p;
  }
};

Audio load(const std::string& path) {
  Audio a;
  tp::session::AudioFileInfo info;
  std::string error;
  check(tp::session::readAudioSamples(path, &a.left, &a.right, &info, &error), "reads back: " + error);
  check(info.channels == 2 && info.floatSamples && info.bits == 32 && info.rate == 48000, "float stereo WAV");
  return a;
}

std::string at(const char* name) { return (dir / name).string(); }

tp::RenderResult render(const Project& p, const char* name, const tp::RenderOptions& options = tp::RenderOptions()) {
  const tp::RenderResult r = tp::renderSong(read(p.text()), options, at(name));
  check(r.ok, std::string(name) + " renders: " + r.error);
  check(!fs::exists(at(name) + ".part"), std::string(name) + " leaves no .part");
  return r;
}

bool warned(const tp::RenderResult& r, const std::string& word) {
  for (const std::string& w : r.warnings)
    if (w.find(word) != std::string::npos) return true;
  return false;
}
std::string all(const tp::RenderResult& r) {
  std::string out;
  for (const std::string& w : r.warnings) out += "[" + w + "]";
  return out;
}

// ---- Length ---------------------------------------------------------------------------------------------------------

void length(const Project& p, long long frames, const char* what) {
  const tp::RenderResult r = render(p, "length.wav");
  check(r.musicalFrames == frames && r.fileFrames == frames,
        std::string(what) + ": " + std::to_string(frames) + " frames, got " + std::to_string(r.musicalFrames));
  check(static_cast<long long>(load(at("length.wav")).left.size()) == frames, std::string(what) + ": the file too");
}

// 120 bpm at 48 kHz: a step is 6000 frames at 4 lines a beat, 3000 at 8.
void testLength() {
  for (int lpb : {4, 8}) {
    for (int phrases : {1, 2, 5}) {
      Project p;
      p.lpb = lpb;
      p.chain = "[";
      for (int i = 0; i < phrases; i++) p.chain += std::string(i ? "," : "") + "[0,0]";
      p.chain += "]";
      const long long frames = 16LL * phrases * (24000 / lpb);
      const std::string what = std::to_string(phrases) + " phrases at lpb " + std::to_string(lpb);
      length(p, frames, what.c_str());
    }
  }
  Project p;
  const tp::RenderResult r = render(p, "length.wav");
  check(r.beats == 4 && r.bpm == 120 && !r.tempoChanges && !r.cut, "one phrase is four beats");

  p.song = "[[0],[0]]";
  length(p, 192000, "two song rows");
  p.song = "[[0],[0],[0]]";
  p.more = R"(,"renderFrom":1)";
  length(p, 192000, "from the second of three rows");

  p = Project();
  p.chain = "[[0,0],[1,0]]";
  p.rows = {note(), kRest, kRest, kRest, kRest, kRest, kRest, note(6, 0)};   // HOP: both phrases stop after 8 rows
  length(p, 96000, "HOP");
  p = Project();
  p.rows = {note(), kRest, kRest, kRest, kRest, kRest, kRest, kRest, note(73, 0)};   // END
  length(p, 48000, "END stops before its row");
  p = Project();
  p.plen = 3;
  p.more = R"(,"swing":75)";
  length(p, 21000, "an odd number of swung steps");

  p = Project();
  p.rows = {note(), kRest, kRest, kRest, kRest, kRest, kRest, kRest, note(19, 240)};   // TPO
  const tp::RenderResult t = render(p, "length.wav");
  check(t.musicalFrames == 9 * 6000 + 7 * 3000, "a tempo change: " + std::to_string(t.musicalFrames));
  check(t.tempoChanges && t.beats == 0 && t.bpm == 120, "and no beat count for it");
}

// ---- The file -------------------------------------------------------------------------------------------------------

// A quarter-beat loop whose one note rings on for several loops.
Project ringing() {
  Project p;
  p.plen = 1;
  p.voices = R"({"name":"Ring","len":900,"layers":[{"on":true,"type":"sine","level":1,"dec":800}]})";
  p.more = R"(,"tfx":[[{"type":"delay","on":true}]])";
  return p;
}

void testFold() {
  const Project p = ringing();
  tp::RenderOptions flat;
  flat.foldTail = false;
  const tp::RenderResult a = render(p, "folded.wav"), b = render(p, "flat.wav", flat);
  const Audio f = load(at("folded.wav")), u = load(at("flat.wav"));
  const size_t loop = static_cast<size_t>(a.musicalFrames);
  check(loop == 6000 && b.musicalFrames == a.musicalFrames && f.left.size() == loop, "the loop is one step");
  check(b.fileFrames == static_cast<long long>(u.left.size()) && u.left.size() > 2 * loop,
        "the tail stays in the unfolded file and is longer than the loop: " + std::to_string(u.left.size()));
  if (f.left.size() != loop || u.left.size() <= loop) return;
  std::vector<float> l(u.left.begin(), u.left.begin() + static_cast<long>(loop));
  std::vector<float> r(u.right.begin(), u.right.begin() + static_cast<long>(loop));
  std::vector<float> sl(loop, 0.0f), sr(loop, 0.0f);
  for (size_t i = loop; i < u.left.size(); i++) {
    sl[(i - loop) % loop] += u.left[i];
    sr[(i - loop) % loop] += u.right[i];
  }
  double worst = 0;
  for (size_t i = 0; i < loop; i++) {
    worst = std::fmax(worst, std::fabs(l[i] + sl[i] - f.left[i]));
    worst = std::fmax(worst, std::fabs(r[i] + sr[i] - f.right[i]));
  }
  check(worst < 1e-6, "folded is the start plus the tail, off by " + std::to_string(worst));
  check(std::fabs(a.peak - f.peak()) < 1e-6 && a.peak > 0.01, "the peak is the file's");
}

void testSameAndSound() {
  Project p;
  p.rows = {note(), kRest, note(), kRest, note()};
  render(p, "one.wav");
  render(p, "two.wav");
  check(readAll(at("one.wav")) == readAll(at("two.wav")), "the same input gives the same bytes");
  const Audio a = load(at("one.wav"));
  check(a.peak() > 0.01, "the song is heard");

  // Forty voices are not a voice per track: instrument 0 still plays pad 00, and the file is the same.
  Project many = p;
  for (int i = 1; i < 40; i++) many.voices += std::string(",") + kSine;
  render(many, "many.wav");
  check(readAll(at("one.wav")) == readAll(at("many.wav")), "a big kit renders as a small one");
  many.pad = 5;   // nothing a voice sounds like depends on its slot
  render(many, "slot.wav");
  check(readAll(at("one.wav")) == readAll(at("slot.wav")), "the same voice on another pad sounds the same");
}

void testWarnings() {
  Project p;
  p.rows = {note(41, 1)};   // MUT: ties the command number to the engine's
  tp::RenderResult r = render(p, "warn.wav");
  check(warned(r, "MUT or GEN"), "a MUT note is said to be silent: " + all(r));
  p = Project();
  // A sample saved in the file: left and right are its own (decision 56). 0.5 and -0.25 as 16-bit PCM, 4800 frames.
  const auto pcm = [](int16_t v) {   // two frames are four bytes, so three pairs are one whole base64 group
    static const char* const k = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string bytes, out;
    for (int i = 0; i < 4800; i++) bytes += {static_cast<char>(v & 0xff), static_cast<char>((v >> 8) & 0xff)};
    for (size_t i = 0; i < bytes.size(); i += 3) {
      const uint32_t w = (uint32_t(uint8_t(bytes[i])) << 16) | (uint32_t(uint8_t(bytes[i + 1])) << 8) | uint8_t(bytes[i + 2]);
      for (int s = 18; s >= 0; s -= 6) out += k[(w >> s) & 63];
    }
    return out;
  };
  const auto sampled = [](const std::string& sample) {
    return R"({"name":"Smp","layers":[{"on":true,"type":"sample","level":1,"sample":)" + sample + "}]}";
  };
  p.voices = sampled(R"({"sr":48000,"b64":")" + pcm(16384) + R"(","b64r":")" + pcm(-8192) + "\"}");
  const tp::RenderResult smp = render(p, "sample.wav");
  const Audio heard = load(at("sample.wav"));
  check(smp.warnings.empty() && smp.peak > 0.05f, "a sample layer is heard " + all(smp));
  check(heard.left[1000] > 0.01f && heard.right[1000] < -0.005f, "each side its own: " + std::to_string(heard.left[1000]) + ", " + std::to_string(heard.right[1000]));
  // Its own impulse response in a track's Convolution reverb, and one that is damaged.
  Project ir;
  const std::string conv = R"(,"tfx":[[{"type":"convolve","type_":10,"on":true,"mix":100}]])";
  ir.more = conv;
  render(ir, "ir-none.wav");
  ir.more = conv + R"(,"irs":[{"L":{"sr":48000,"b64":")" + pcm(3000) + "\"}}]";
  const tp::RenderResult wet = render(ir, "ir.wav");
  check(wet.warnings.empty() && readAll(at("ir.wav")) != readAll(at("ir-none.wav")), "the song's impulse response is heard " + all(wet));
  ir.more = conv + R"(,"irs":[{"L":{"sr":48000,"b64":"*"}}])";
  check(warned(render(ir, "ir.wav"), "Song IR 1"), "a damaged one is said");
  p.voices = sampled(R"({"sr":48000,"b64":"not base64!"})");
  check(warned(render(p, "sample.wav"), "could not be read"), "a damaged sample is said");
  p.voices = R"({"engine":"lxdrum","name":"Gone"})";
  r = render(p, "warn.wav");
  check(warned(r, "Pad 00 (Gone)") && warned(r, "no sound"), "a pad that cannot render: " + all(r));
  p.voices = R"({"engine":"bass","name":"Low"})";
  r = render(p, "warn.wav");
  check(r.warnings.empty() && load(at("warn.wav")).peak() > 0.001, "a live bass pad plays: " + all(r));
  p.voices = R"({"engine":"sf","name":"Keys"})";
  r = render(p, "warn.wav");
  check(warned(r, "not supplied"), "no font: " + all(r));
  const std::string font = readAll(TP_ENGINE_SOUNDS "/FluidR3Mono_GM.sf3");
  tp::RenderOptions withFont;
  withFont.gmFont = reinterpret_cast<const uint8_t*>(font.data());
  withFont.gmFontBytes = font.size();
  r = render(p, "warn.wav", withFont);
  check(r.warnings.empty() && load(at("warn.wav")).peak() > 0.001, "the font's piano plays: " + all(r));
}

// ---- The General MIDI font, as the app renders with it (decision 58) ----------------------------------------------

tp::SongState finished(tp::SongRenderer& renderer, const std::string& bytes, const tp::RenderOptions& options) {
  const auto id = renderer.requestBytes(bytes, options);
  for (;;) {
    const tp::SongState s = renderer.state(id);
    if (s.status != tp::SongStatus::Waiting && s.status != tp::SongStatus::Rendering) return s;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
}

void testGmFont() {
  // Four Grand Pianos, each with its own trans, playing under a chain transpose and the TSP, RND and ARP commands. With
  // every zone decoded they would take 764 MB of the render's 512; a key the render was not given would be silent.
  Project p;
  p.chain = "[[0,7]]";
  p.insts = R"(,{"pad":1},{"pad":2},{"pad":3})";
  p.voices.clear();
  for (int trans : {0, -24, -7, 5})
    p.voices += std::string(p.voices.empty() ? "" : ",") + R"({"engine":"sf","name":"Piano","sf":{"trans":)" +
                std::to_string(trans) + "}}";
  const auto row = [](int key, int inst, int cmd, int val) {
    return "[" + std::to_string(key) + ",-1,-1,-1,-1," + std::to_string(inst) + "," + std::to_string(cmd) + "," +
           std::to_string(val) + ",-1,-1,-1,-1]";
  };
  p.rows = {row(60, 0, -1, -1), row(36, 1, -1, -1), row(84, 2, -1, -1), row(60, 3, 0, 0x47),
            row(61, 0, 20, 5),  row(48, 1, 13, 0x2c), row(72, 2, 11, 4), row(55, 3, 20, 251)};
  const std::string font = TP_ENGINE_SOUNDS "/FluidR3Mono_GM.sf3";
  tp::RenderOptions with;
  with.gmFontRead = tp::fontFileReader(font);
  check(static_cast<bool>(with.gmFontRead) && with.gmFontRead().size() > 20000000, "the submodule's font is read");
  tp::SongRenderer renderer(at("songs"));
  const tp::SongState heard = finished(renderer, p.text(), with);
  check(heard.status == tp::SongStatus::Ready, "renders: " + heard.message);
  if (heard.status != tp::SongStatus::Ready) return;
  std::string said;
  for (const std::string& w : heard.song.info.warnings) said += "[" + w + "]";
  for (const tp::FitIssue& i : heard.song.info.issues) said += "[" + i.text + "]";
  check(said.empty(), "every note of the pianos sounds and nothing is listed: " + said);
  check(load(heard.song.wavPath).peak() > 0.01, "the pianos are heard");

  const tp::SongState silent = finished(renderer, p.text(), tp::RenderOptions());
  check(silent.status == tp::SongStatus::Ready && silent.key != heard.key, "without the font: another render");
  if (silent.status != tp::SongStatus::Ready) return;
  check(!silent.song.info.issues.empty() && silent.song.info.issues[0].code == "font", "without the font it is listed");
  check(load(silent.song.wavPath).peak() == 0, "and silent");

  // A font that is there and cannot be read: the pads are listed, nothing fails.
  tp::RenderOptions broken;
  broken.gmFontRead = [] { return std::vector<uint8_t>(); };
  const tp::RenderResult r = render(p, "broken.wav", broken);
  check(warned(r, "could not load"), "an unreadable font is said: " + all(r));
}

// ---- Cancel and failure ---------------------------------------------------------------------------------------------

// A live note that is never let go rings to the end of the loop, not to the start of its last step (decision 59).
void testHeldToTheEnd() {
  Project p;
  p.voices = R"({"engine":"bass","name":"Low"})";
  p.rows.assign(16, kRest);
  p.rows[12] = note();
  tp::RenderOptions raw;
  raw.foldTail = false;   // so that nothing of the release is added to the start
  const tp::RenderResult r = render(p, "held.wav", raw);
  check(r.musicalFrames == 96000, "two seconds: " + std::to_string(r.musicalFrames));
  const Audio a = load(at("held.wav"));
  const auto level = [&a](size_t from, size_t to) {
    double sum = 0;
    for (size_t i = from; i < to; i++) sum += double(a.left[i]) * a.left[i];
    return std::sqrt(sum / double(to - from));
  };
  const double before = level(87000, 90000), last = level(93000, 96000);   // the last step starts at 90000
  check(before > 0.001 && last > before * 0.5, "held through the last step: " + std::to_string(before) + ", " + std::to_string(last));
}

void testCancel() {
  const tp::SongFile file = read(ringing().text());
  const std::string path = at("cancel.wav");
  for (double stopAt : {-1.0, 0.0, 0.1, 0.5, 0.95}) {
    std::atomic<bool> cancel{stopAt < 0};
    double last = 0;
    bool forward = true;
    const auto progress = [&](double v) {
      forward = forward && v >= last && v <= 1;
      last = v;
      if (v >= stopAt) cancel = true;
    };
    const tp::RenderResult r = tp::renderSong(file, tp::RenderOptions(), path, progress, &cancel);
    const std::string what = "cancel at " + std::to_string(stopAt);
    check(!r.ok && r.cancelled && r.error.empty(), what + " is a cancel: " + r.error);
    check(!fs::exists(path) && !fs::exists(path + ".part"), what + " leaves nothing");
    check(forward, what + ": progress only goes forward");
  }
  std::ofstream(path) << "old";
  std::atomic<bool> cancel{true};
  tp::renderSong(file, tp::RenderOptions(), path, nullptr, &cancel);
  check(readAll(path) == "old", "a cancelled render leaves the earlier file");

  double last = 0;
  bool forward = true;
  const auto progress = [&](double v) {
    forward = forward && v >= last;
    last = v;
  };
  check(tp::renderSong(file, tp::RenderOptions(), path, progress).ok && forward && last == 1, "progress ends at 1");
}

void testRefused() {
  const tp::SongFile file = read(Project().text());
  const auto refused = [&](const std::string& path, const tp::RenderOptions& options, const char* what) {
    const tp::RenderResult r = tp::renderSong(file, options, path);
    check(!r.ok && !r.cancelled && !r.error.empty(), std::string(what) + " is refused");
    check(!fs::exists(path + ".part"), std::string(what) + " leaves no .part");
  };
  refused((dir / "no-such-folder" / "x.wav").string(), tp::RenderOptions(), "a missing folder");
  fs::create_directory(dir / "folder.wav");
  refused(at("folder.wav"), tp::RenderOptions(), "a folder as the file");
  tp::RenderOptions bad;
  bad.sampleRate = 100;
  refused(at("rate.wav"), bad, "a silly sample rate");
  Project p;
  p.song = "[]";
  const tp::RenderResult r = tp::renderSong(read(p.text()), tp::RenderOptions(), at("empty.wav"));
  check(!r.ok && r.error.find("nothing to play") != std::string::npos, "an empty song: " + r.error);
  check(!fs::exists(at("empty.wav")), "and no file for it");
}

void testRealSong() {
  const tp::SongFile file = read(readAll(TP_ENGINE_SOUNDS "/ELECTRO.thunder"));
  tp::RenderOptions options;
  options.maxSeconds = 10;
  const tp::RenderResult r = tp::renderSong(file, options, at("electro.wav"));
  check(r.ok && r.cut && r.musicalFrames == 480000 && r.beats == 0, "ELECTRO cut at 10 s: " + r.error);
  if (!r.ok) return;
  const Audio a = load(at("electro.wav"));
  double l = 0, rr = 0;
  bool finite = true;
  for (size_t i = 0; i < a.left.size(); i++) {
    finite = finite && std::isfinite(a.left[i]) && std::isfinite(a.right[i]);
    l += double(a.left[i]) * a.left[i];
    rr += double(a.right[i]) * a.right[i];
  }
  check(finite, "no NaN");
  check(std::sqrt(l / 480000) > 0.01 && std::sqrt(rr / 480000) > 0.01, "both channels are heard");
}

}  // namespace

int main() {
  dir = fs::temp_directory_path() / "tp_test_song_render";
  fs::remove_all(dir);
  fs::create_directories(dir);
  testLength();
  testFold();
  testSameAndSound();
  testWarnings();
  testGmFont();
  testHeldToTheEnd();
  testCancel();
  testRefused();
  testRealSong();
  fs::remove_all(dir);
  std::printf(failures == 0 ? "PASS\n" : "%d FAILED\n", failures);
  return failures == 0 ? 0 : 1;
}
