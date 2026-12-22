// Clip import beyond WAV: AIFF / AIFF-C (written by this test), and FLAC, MP3 and Ogg Vorbis (tiny fixtures in
// tests/fixtures, sine waves made here). What is asked of each: the file is recognised by its bytes, the header read
// and the sample read give the same frame count, the samples are the signal that went in (so an MP3's encoder delay is
// gone), and a damaged or cut file is refused without touching what the caller had.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "audiofile.h"
#include "session.h"

namespace {

namespace s = tp::session;
namespace fs = std::filesystem;

int failures = 0;
fs::path dir;
const double kTau = 6.283185307179586;
using Bytes = std::vector<unsigned char>;

void check(bool ok, const std::string& what) {
  std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
  if (!ok) failures++;
}

std::string write(const std::string& name, const Bytes& bytes) {
  const fs::path path = dir / name;
  std::FILE* f = std::fopen(path.string().c_str(), "wb");
  if (!f) return "<unwritable " + name + ">";
  if (!bytes.empty()) std::fwrite(bytes.data(), 1, bytes.size(), f);
  std::fclose(f);
  return path.string();
}

Bytes load(const std::string& path) {
  Bytes out;
  std::FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) return out;
  unsigned char buf[4096];
  size_t n = 0;
  while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out.insert(out.end(), buf, buf + n);
  std::fclose(f);
  return out;
}

std::string fixture(const char* name) { return std::string(TP_FIXTURES) + "/" + name; }

double left(int64_t i, int rate) { return 0.5 * std::sin(kTau * 440.0 * (double)i / rate); }
double right(int64_t i, int rate) { return 0.25 * std::sin(kTau * 880.0 * (double)i / rate); }

// The root-mean-square difference between the samples and the signal.
double error(const std::vector<float>& got, double (*want)(int64_t, int), int rate) {
  double sum = 0.0;
  for (size_t i = 0; i < got.size(); i++) {
    const double d = got[i] - want((int64_t)i, rate);
    sum += d * d;
  }
  return got.empty() ? 1.0 : std::sqrt(sum / (double)got.size());
}

// Both reads of a good file: the same answer, the right shape and the right sound.
void good(const std::string& what, const std::string& path, s::AudioFormat format, int rate, int channels,
          int64_t frames, double tolerance) {
  s::AudioFileInfo info, second;
  std::string why;
  const bool header = s::readAudioFileInfo(path, &info, &why);
  check(header, what + " is read" + (header ? "" : ": " + why));
  if (!header) return;
  check(info.format == format && info.rate == rate && info.channels == channels,
        what + ": format, rate " + std::to_string(info.rate) + ", channels " + std::to_string(info.channels));
  check(info.frames == frames, what + ": " + std::to_string(frames) + " frames (" + std::to_string(info.frames) + ")");
  std::vector<float> l, r;
  const bool samples = s::readAudioSamples(path, &l, &r, &second, &why);
  check(samples, what + ": the samples load" + (samples ? "" : ": " + why));
  check((int64_t)l.size() == info.frames && (int64_t)r.size() == (channels > 1 ? info.frames : 0) &&
            second.frames == info.frames,
        what + ": the header's count and the samples' count are the same");
  const double el = error(l, left, rate);
  check(el <= tolerance, what + ": the left channel is the signal (rms error " + std::to_string(el) + ")");
  if (channels > 1) {
    const double er = error(r, right, rate);
    check(er <= tolerance, what + ": and the right one (rms error " + std::to_string(er) + ")");
  }
}

// A file neither read will take, with a reason that says `expect`, and nothing of the caller's changed.
void refused(const std::string& what, const std::string& path, const std::string& expect) {
  s::AudioFileInfo info;
  info.frames = 123;
  std::string why, why2;
  std::vector<float> l(3, 0.5f), r(2, 0.25f);
  const bool a = s::readAudioFileInfo(path, &info, &why);
  const bool b = s::readAudioSamples(path, &l, &r, &info, &why2);
  check(!a && !b && why.find(expect) != std::string::npos && !why2.empty() && info.frames == 123 && l.size() == 3 &&
            r.size() == 2,
        what + " is refused (" + why + ")");
}

// ---- AIFF, written here -----------------------------------------------------------------------------------------
void be(Bytes& v, uint64_t x, int n) {
  for (int i = n - 1; i >= 0; i--) v.push_back((unsigned char)((x >> (8 * i)) & 0xff));
}
void tag(Bytes& v, const char* t) { v.insert(v.end(), t, t + 4); }
void chunk(Bytes& v, const char* t, const Bytes& body) {
  tag(v, t);
  be(v, body.size(), 4);
  v.insert(v.end(), body.begin(), body.end());
  if (body.size() & 1u) v.push_back(0);
}

struct Aiff {
  const char* type = nullptr;   // null: plain AIFF; otherwise AIFF-C with this compression type
  int channels = 2;
  int rate = 44100;
  int bits = 16;
  int64_t frames = 4411;
  bool soundFirst = false;      // SSND before COMM, with an offset and a chunk to skip
};

Bytes buildAiff(const Aiff& a) {
  const std::string type = a.type ? a.type : "NONE";
  const bool little = type == "sowt";
  const bool flt = type == "fl32" || type == "FL32" || type == "fl64";
  const int bytes = a.bits / 8;

  Bytes comm;
  be(comm, (uint64_t)a.channels, 2);
  be(comm, (uint64_t)a.frames, 4);
  be(comm, (uint64_t)a.bits, 2);
  int exponent = 0;
  const double fraction = std::frexp((double)a.rate, &exponent);   // rate = fraction * 2^exponent, 0.5 .. 1
  be(comm, (uint64_t)(16382 + exponent), 2);
  be(comm, (uint64_t)std::ldexp(fraction, 64), 8);
  if (a.type) {
    tag(comm, a.type);
    be(comm, 0, 2);   // an empty name, padded
  }

  Bytes sound;
  const int skip = a.soundFirst ? 6 : 0;
  be(sound, (uint64_t)skip, 4);
  be(sound, 0, 4);
  sound.insert(sound.end(), (size_t)skip, 0xaa);
  for (int64_t i = 0; i < a.frames; i++) {
    for (int c = 0; c < a.channels; c++) {
      const double x = c == 0 ? left(i, a.rate) : right(i, a.rate);
      uint64_t raw = 0;
      if (flt && bytes == 4) {
        const float v = (float)x;
        uint32_t u = 0;
        std::memcpy(&u, &v, 4);
        raw = u;
      } else if (flt) {
        std::memcpy(&raw, &x, 8);
      } else {
        raw = (uint64_t)(int64_t)std::llround(x * (std::ldexp(1.0, a.bits - 1) - 1.0));
      }
      for (int b = 0; b < bytes; b++) {
        const int shift = little ? 8 * b : 8 * (bytes - 1 - b);
        sound.push_back((unsigned char)((raw >> shift) & 0xff));
      }
    }
  }

  Bytes chunks;
  if (a.soundFirst) chunk(chunks, "NAME", Bytes(5, 'x'));
  if (a.soundFirst) chunk(chunks, "SSND", sound);
  chunk(chunks, "COMM", comm);
  if (!a.soundFirst) chunk(chunks, "SSND", sound);

  Bytes out;
  tag(out, "FORM");
  be(out, 4 + chunks.size(), 4);
  tag(out, a.type ? "AIFC" : "AIFF");
  out.insert(out.end(), chunks.begin(), chunks.end());
  return out;
}

// Cut and corrupt a file many ways. Nothing may crash, and whatever is still accepted must agree with itself.
void batter(const std::string& what, const Bytes& whole) {
  bool agree = true;
  uint32_t seed = 12345;
  auto next = [&seed]() { return seed = seed * 1664525u + 1013904223u; };
  auto ask = [&](const Bytes& bytes) {
    const std::string path = write("batter.bin", bytes);
    s::AudioFileInfo info;
    std::vector<float> l, r;
    const bool a = s::readAudioFileInfo(path, &info, nullptr);
    s::AudioFileInfo second;
    const bool b = s::readAudioSamples(path, &l, &r, &second, nullptr);
    if (a != b || (a && ((int64_t)l.size() != info.frames || second.frames != info.frames))) agree = false;
  };
  for (size_t n = 0; n < whole.size(); n += 1 + whole.size() / 60) ask(Bytes(whole.begin(), whole.begin() + n));
  for (int i = 0; i < 150; i++) {
    Bytes b = whole;
    const size_t span = i % 2 ? b.size() : (b.size() < 256 ? b.size() : 256);   // half the hits land in the headers
    for (int k = 0; k <= i % 4; k++) b[next() % span] ^= (unsigned char)(1 + (next() >> 24));
    ask(b);
  }
  check(agree, what + ": cut and corrupted copies never crash, and both reads always agree");
}

}  // namespace

int main() {
  std::error_code ec;
  dir = fs::temp_directory_path(ec) / "tp-audio-decode-test";
  fs::remove_all(dir, ec);
  fs::create_directories(dir, ec);
  if (ec) {
    std::printf("FAIL  no temporary directory: %s\n", ec.message().c_str());
    return 1;
  }

  // ---- AIFF and AIFF-C: every sample type, both byte orders
  struct Kind { const char* type; int bits; double tolerance; };
  const Kind kinds[] = {{nullptr, 8, 0.01},     {nullptr, 16, 0.0001},  {nullptr, 24, 0.00001}, {nullptr, 32, 0.00001},
                        {"NONE", 16, 0.0001},   {"sowt", 16, 0.0001},   {"sowt", 24, 0.00001},  {"fl32", 32, 0.00001},
                        {"FL32", 32, 0.00001},  {"fl64", 64, 0.00001}};
  for (const Kind& k : kinds) {
    Aiff a;
    a.type = k.type;
    a.bits = k.bits;
    const std::string what = std::string(k.type ? "AIFC " : "AIFF ") + (k.type ? k.type : "") + " " +
                             std::to_string(k.bits) + "-bit";
    good(what, write("a.aif", buildAiff(a)), s::AudioFormat::Aiff, 44100, 2, 4411, k.tolerance);
  }
  {
    Aiff a;
    a.channels = 1;
    a.rate = 48000;
    a.bits = 24;
    a.frames = 1001;   // an odd data size
    a.soundFirst = true;
    good("AIFF mono, SSND first with an offset", write("b.aif", buildAiff(a)), s::AudioFormat::Aiff, 48000, 1, 1001,
         0.00001);
  }
  {
    Bytes b = buildAiff(Aiff{});
    b.resize(b.size() - 100);
    refused("an AIFF cut short", write("cut.aif", b), "truncated");
    Aiff a;
    a.type = "ima4";
    refused("a compressed AIFF-C", write("ima.aif", buildAiff(a)), "ima4");
    a = Aiff{};
    a.channels = 0;
    refused("an AIFF with no channels", write("none.aif", buildAiff(a)), "channels");
    a = Aiff{};
    a.rate = 1000;
    refused("an AIFF at 1 kHz", write("slow.aif", buildAiff(a)), "rate");
    a = Aiff{};
    a.frames = 0;
    refused("an AIFF with no frames", write("empty.aif", buildAiff(a)), "no audio");
    b = buildAiff(Aiff{});
    b[22] = 0xff;   // COMM's frame count: billions of frames in a small file
    refused("an AIFF that claims far more frames than it holds", write("liar.aif", b), "truncated");
    batter("AIFF", buildAiff(Aiff{"sowt", 2, 44100, 16, 200, false}));
  }

  // ---- the fixtures
  // (The MP3 tolerance covers the few percent the encoder turns a tone down; one sample of misalignment is already 0.02.)
  good("FLAC", fixture("sine.flac"), s::AudioFormat::Flac, 44100, 2, 22050, 0.0001);
  good("MP3 CBR with an ID3 tag", fixture("sine_cbr.mp3"), s::AudioFormat::Mp3, 44100, 2, 22050, 0.02);
  good("MP3 VBR mono", fixture("sine_vbr.mp3"), s::AudioFormat::Mp3, 48000, 1, 24000, 0.01);
  good("Ogg Vorbis", fixture("sine.ogg"), s::AudioFormat::Vorbis, 44100, 2, 22050, 0.01);

  const Bytes flac = load(fixture("sine.flac"));
  const Bytes mp3 = load(fixture("sine_cbr.mp3"));
  const Bytes vbr = load(fixture("sine_vbr.mp3"));
  const Bytes ogg = load(fixture("sine.ogg"));
  check(!flac.empty() && !mp3.empty() && !vbr.empty() && !ogg.empty(), "the fixtures are there");

  // ---- the name says nothing: the bytes do
  good("a FLAC named .wav", write("flac.wav", flac), s::AudioFormat::Flac, 44100, 2, 22050, 0.0001);
  good("an MP3 named .flac", write("mp3.flac", mp3), s::AudioFormat::Mp3, 44100, 2, 22050, 0.02);
  good("a Vorbis file with no extension", write("vorbis", ogg), s::AudioFormat::Vorbis, 44100, 2, 22050, 0.01);
  good("an AIFF named .mp3", write("aiff.mp3", buildAiff(Aiff{})), s::AudioFormat::Aiff, 44100, 2, 4411, 0.0001);
  {
    Bytes tagged = {'I', 'D', '3', 4, 0, 0, 0, 0, 0, 20};
    tagged.insert(tagged.end(), 20, 0);
    tagged.insert(tagged.end(), flac.begin(), flac.end());
    good("a FLAC behind an ID3 tag", write("tagged.flac", tagged), s::AudioFormat::Flac, 44100, 2, 22050, 0.0001);
  }

  // ---- cut short, and not audio
  auto half = [](const Bytes& b) { return Bytes(b.begin(), b.begin() + b.size() / 2); };
  refused("half a FLAC", write("half.flac", half(flac)), "cut short");
  refused("half an MP3", write("half.mp3", half(mp3)), "cut short");
  refused("half a VBR MP3", write("halfv.mp3", half(vbr)), "cut short");
  refused("half a Vorbis file", write("half.ogg", half(ogg)), "cut short");
  refused("a FLAC that is only its magic", write("magic.flac", Bytes{'f', 'L', 'a', 'C', 0, 0, 0, 0, 0, 0, 0, 0}),
          "FLAC");
  refused("an ID3 tag with nothing after it", write("tag.mp3", Bytes{'I', 'D', '3', 4, 0, 0, 0, 0, 1, 0, 0, 0}),
          "cut short");
  refused("an Opus file", fixture("opus.ogg"), "not Vorbis");
  refused("an M4A", write("a.m4a", Bytes{0, 0, 0, 24, 'f', 't', 'y', 'p', 'M', '4', 'A', ' '}), "M4A");
  refused("a text file", write("text.mp3", Bytes(200, 'a')), "not a RIFF file");
  refused("noise that opens like an MP3 frame", write("noise.mp3", [] {
            Bytes b(4000, 0x37);
            b[0] = 0xff;
            b[1] = 0xfb;
            b[2] = 0x90;
            return b;
          }()),
          "not a RIFF file");

  batter("FLAC", flac);
  batter("MP3", mp3);
  batter("VBR MP3", vbr);
  batter("Ogg Vorbis", ogg);

  // ---- the import takes the decoded length
  {
    s::Clip clip;
    std::string why;
    const std::string path = write("loop.mp3", mp3);
    check(s::importClipAudio(&clip, dir.string(), path, &why) && clip.frames == 22050 && clip.rate == 44100 &&
              clip.audio == "loop.mp3",
          "an MP3 imports into a clip at its own length" + (why.empty() ? "" : ": " + why));
  }

  fs::remove_all(dir, ec);
  std::printf("%s\n", failures == 0 ? "PASS" : "FAIL");
  return failures == 0 ? 0 : 1;
}
