// Clip import: a clip's length comes from the audio file, not from a nominal number in the set. The files here are
// written by this test — a real RIFF/WAVE header and real chunk sizes, silence for samples — so the reader is asked
// the same questions a DAW export asks it: chunks in an unusual order, an extensible format, a 24-bit frame, a pad
// byte, a streamed file, a compressed codec, a file cut short. Nothing is decoded: the header is the whole answer in
// phase 1, and the frames are the ones the file itself claims.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "audiofile.h"
#include "session.h"

namespace {

int failures = 0;

void check(bool ok, const std::string& what) {
  std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
  if (!ok) failures++;
}

void put16(std::vector<unsigned char>& v, uint32_t x) {
  v.push_back((unsigned char)(x & 0xff));
  v.push_back((unsigned char)((x >> 8) & 0xff));
}

void put32(std::vector<unsigned char>& v, uint32_t x) {
  for (int i = 0; i < 4; i++) v.push_back((unsigned char)((x >> (8 * i)) & 0xff));
}

void putTag(std::vector<unsigned char>& v, const char* tag) { v.insert(v.end(), tag, tag + 4); }

void putChunk(std::vector<unsigned char>& v, const char* tag, const std::vector<unsigned char>& body) {
  putTag(v, tag);
  put32(v, (uint32_t)body.size());
  v.insert(v.end(), body.begin(), body.end());
  if (body.size() & 1u) v.push_back(0);   // RIFF pads every chunk to an even length
}

// A WAV the test can bend: every field is what a real exporter sets it to, and every flag is one of the ways a real
// file goes wrong or unusual.
struct Wav {
  int channels = 1;
  int rate = 48000;
  int bits = 16;
  bool flt = false;
  int64_t frames = 0;
  bool junk = false;        // an unknown chunk before fmt, which the reader must skip by its size
  bool extensible = false;  // WAVE_FORMAT_EXTENSIBLE (0xFFFE) with a PCM subformat, as most exporters write
  bool fact = false;        // a fact chunk, which float files carry
  bool list = false;        // a LIST chunk after data
  bool noFmt = false;
  bool noData = false;
  unsigned format = 0;      // override the codec tag (0 = PCM, or float when `flt`)
  bool streamed = false;    // the data chunk says 0xFFFFFFFF instead of a length
  int64_t dataBytes = -1;   // override the data chunk's size (a file whose frames are not whole)
  const char* riff = "RIFF";
  const char* wave = "WAVE";
};

std::vector<unsigned char> buildWav(const Wav& w) {
  const unsigned bytesPerSample = (unsigned)((w.bits + 7) / 8);
  const unsigned blockAlign = (unsigned)w.channels * bytesPerSample;
  const uint32_t dataSize =
      w.dataBytes >= 0 ? (uint32_t)w.dataBytes : (uint32_t)(w.frames * (int64_t)blockAlign);

  std::vector<unsigned char> chunks;
  if (w.junk) putChunk(chunks, "junk", std::vector<unsigned char>(7, 0x5a));   // odd, so the pad byte matters

  if (!w.noFmt) {
    std::vector<unsigned char> fmt;
    const unsigned tag = w.format ? w.format : (w.flt ? 3u : 1u);
    put16(fmt, w.extensible ? 0xFFFEu : tag);
    put16(fmt, (uint32_t)w.channels);
    put32(fmt, (uint32_t)w.rate);
    put32(fmt, (uint32_t)w.rate * blockAlign);
    put16(fmt, blockAlign);
    put16(fmt, (uint32_t)w.bits);
    if (w.extensible) {
      put16(fmt, 22);        // cbSize: the rest of the extensible fields
      put16(fmt, (uint32_t)w.bits);
      put32(fmt, 0);         // channel mask
      put16(fmt, tag);       // the subformat GUID, whose first field is the real format tag
      for (int i = 0; i < 14; i++) fmt.push_back(0);
    }
    putChunk(chunks, "fmt ", fmt);
  }
  if (w.fact) {
    std::vector<unsigned char> fact;
    put32(fact, (uint32_t)w.frames);
    putChunk(chunks, "fact", fact);
  }
  if (!w.noData) {
    putTag(chunks, "data");
    put32(chunks, w.streamed ? 0xFFFFFFFFu : dataSize);
    chunks.insert(chunks.end(), (size_t)dataSize, 0);   // silence: the reader never looks at a sample
    if (dataSize & 1u) chunks.push_back(0);
  }
  if (w.list) putChunk(chunks, "LIST", std::vector<unsigned char>{'I', 'N', 'F', 'O', 'I', 'S', 'F', 'T'});

  std::vector<unsigned char> out;
  putTag(out, w.riff);
  put32(out, (uint32_t)(4 + chunks.size()));
  putTag(out, w.wave);
  out.insert(out.end(), chunks.begin(), chunks.end());
  return out;
}

std::filesystem::path dir;

std::string write(const std::string& name, const std::vector<unsigned char>& bytes) {
  const std::filesystem::path path = dir / name;
  std::FILE* f = std::fopen(path.string().c_str(), "wb");
  if (!f) return "<unwritable " + name + ">";
  std::fwrite(bytes.data(), 1, bytes.size(), f);
  std::fclose(f);
  return path.string();
}

std::string wavNamed(const std::string& name, const Wav& w) { return write(name, buildWav(w)); }

bool refused(const std::string& path, const std::string& expectInReason) {
  tp::session::AudioFileInfo info;
  std::string why;
  const bool ok = tp::session::readAudioFileInfo(path, &info, &why);
  if (ok) {
    std::printf("FAIL  %s was accepted, and should not have been\n", path.c_str());
    failures++;
    return false;
  }
  return why.find(expectInReason) != std::string::npos;
}

}  // namespace

int main() {
  namespace fs = std::filesystem;
  namespace s = tp::session;

  std::error_code ec;
  dir = fs::temp_directory_path(ec) / "tp-clip-import-test";
  if (ec) {
    std::printf("FAIL  no temporary directory: %s\n", ec.message().c_str());
    return 1;
  }
  fs::remove_all(dir, ec);
  fs::create_directories(dir / "media", ec);
  if (ec) {
    std::printf("FAIL  cannot make %s: %s\n", dir.string().c_str(), ec.message().c_str());
    return 1;
  }

  // ---- a mono 16-bit file at the device's rate: the header is the length
  {
    const std::string path = wavNamed("media/kick 48k.wav", Wav{1, 48000, 16, false, 72000});
    s::AudioFileInfo info;
    std::string why;
    check(s::readAudioFileInfo(path, &info, &why), "a mono 16-bit 48 kHz WAV is read" + (why.empty() ? "" : ": " + why));
    check(info.frames == 72000, "and its frames are the data chunk's bytes divided by a frame (" +
                                    std::to_string(info.frames) + ")");
    check(info.rate == 48000 && info.channels == 1 && info.bits == 16 && !info.floatSamples,
          "with its rate, channels, bits and sample type");
    check(info.seconds() == 1.5, "so a second and a half is a second and a half (" + std::to_string(info.seconds()) + " s)");
  }

  // ---- a 24-bit stereo file at 44.1 kHz: another frame size, another rate
  {
    const std::string path = wavNamed("media/loop 44k.wav", Wav{2, 44100, 24, false, 1000});
    s::AudioFileInfo info;
    check(s::readAudioFileInfo(path, &info, nullptr), "a 24-bit stereo 44.1 kHz WAV is read");
    check(info.frames == 1000 && info.channels == 2 && info.bits == 24 && info.rate == 44100,
          "and its 6-byte frames are counted, not its bytes");
  }

  // ---- the chunks a real exporter writes around the samples
  {
    Wav w{2, 48000, 16, false, 4800};
    w.junk = true;
    w.list = true;
    w.fact = true;
    const std::string path = wavNamed("media/chunks.wav", w);
    s::AudioFileInfo info;
    std::string why;
    check(s::readAudioFileInfo(path, &info, &why),
          "unknown and metadata chunks are skipped, not parsed" + (why.empty() ? "" : ": " + why));
    check(info.frames == 4800, "and the data chunk is still found by its tag");
  }
  {
    Wav w{1, 96000, 32, false, 96000};
    w.extensible = true;
    const std::string path = wavNamed("media/extensible.wav", w);
    s::AudioFileInfo info;
    std::string why;
    check(s::readAudioFileInfo(path, &info, &why),
          "WAVE_FORMAT_EXTENSIBLE is read through its subformat" + (why.empty() ? "" : ": " + why));
    check(info.frames == 96000 && info.rate == 96000 && info.bits == 32 && !info.floatSamples,
          "and it is PCM at 32 bits, which is 96 kHz for one second");
  }
  {
    Wav w{2, 48000, 32, true, 24000};
    w.fact = true;
    const std::string path = wavNamed("media/float.wav", w);
    s::AudioFileInfo info;
    check(s::readAudioFileInfo(path, &info, nullptr), "IEEE float samples are read");
    check(info.floatSamples && info.bits == 32 && info.frames == 24000, "and the file says so");
  }
  {
    // 8-bit mono: a byte a frame, an odd data size, and the chunk's pad byte must not become a frame.
    const std::string path = wavNamed("media/odd.wav", Wav{1, 8000, 8, false, 3});
    s::AudioFileInfo info;
    check(s::readAudioFileInfo(path, &info, nullptr), "an 8-bit file with an odd data chunk is read");
    check(info.frames == 3, "and the pad byte is not a fourth frame (" + std::to_string(info.frames) + ")");
  }

  // ---- the files it must refuse, each with a reason a UI could show
  check(refused(wavNamed("notriff.wav", Wav{1, 48000, 16, false, 10, false, false, false, false, false, false, 0, false,
                                            -1, "NOPE", "WAVE"}),
                "RIFF"),
        "a file that is not RIFF is refused, and says so");
  check(refused(wavNamed("notwave.wav", Wav{1, 48000, 16, false, 10, false, false, false, false, false, false, 0, false,
                                            -1, "RIFF", "AVI "}),
                "WAVE"),
        "a RIFF file that is not WAVE is refused");
  {
    Wav w{1, 48000, 16, false, 10};
    w.noFmt = true;
    check(refused(wavNamed("nofmt.wav", w), "fmt"), "a file with no fmt chunk is refused");
  }
  {
    Wav w{1, 48000, 16, false, 10};
    w.noData = true;
    check(refused(wavNamed("nodata.wav", w), "data"), "a file with no data chunk is refused");
  }
  {
    Wav w{1, 48000, 16, false, 1000};
    w.dataBytes = 4000;
    // The chunk claims 4000 bytes and the file holds them; cutting the file short is the next case, so this one
    // claims more than was written.
    std::vector<unsigned char> bytes = buildWav(w);
    bytes.resize(bytes.size() - 400);
    check(refused(write("short.wav", bytes), "longer than the file"), "a file cut short is refused");
  }
  check(refused(wavNamed("streamed.wav", Wav{1, 48000, 16, false, 1000, false, false, false, false, false, false, 0, true}),
                "longer than the file"),
        "a streamed file that never wrote its length is refused (its 0xFFFFFFFF size runs past the end)");
  check(refused(wavNamed("adpcm.wav", Wav{1, 48000, 4, false, 1000, false, false, false, false, false, false, 2}),
                "ADPCM"),
        "a compressed codec is refused by name");
  check(refused(wavNamed("empty.wav", Wav{1, 48000, 16, false, 0}), "empty"),
        "a data chunk with no frames is refused");
  check(refused(wavNamed("rate.wav", Wav{1, 1000, 16, false, 10}), "rate"),
        "a rate outside the set's range is refused, so an import cannot make an unsaveable clip");
  check(refused(wavNamed("noframes.wav", Wav{2, 48000, 16, false, 0, false, false, false, false, false, false, 0, false,
                                           3}),
                "frame boundary"),
        "a data chunk that is not whole frames is refused");
  check(refused(wavNamed("nochannels.wav", Wav{0, 48000, 16, false, 10}), "channels"),
        "a file with no channels is refused");
  check(refused((dir / "missing.wav").string(), "cannot read"), "a file that is not there is refused");

  // ---- the import: the clip takes the file's length, at the file's rate, and a refused file changes nothing
  {
    const std::string path = wavNamed("media/sweep.wav", Wav{1, 48000, 16, false, 72000});
    s::Clip clip;
    clip.name = "Sweep";
    std::string why;
    check(s::importClipAudio(&clip, dir.string(), path, &why), "a file imports into a clip" + (why.empty() ? "" : ": " + why));
    check(clip.frames == 72000 && clip.rate == 48000, "and the clip's length is the file's");
    check(clip.audio == "media/sweep.wav", "with the path a set stores (" + clip.audio + ")");
    check(clip.lengthFrames(48000) == 72000, "so one and a half seconds at the device's rate is 72000 frames");
    check(clip.lengthFrames(44100) == 66150, "and at another device rate it is converted, not stretched by tempo");
  }
  {
    s::Clip clip;
    clip.name = "Kept";
    clip.frames = 96000;   // the starter set's placeholder: a file that fails must not leave the clip half imported
    clip.rate = 48000;
    clip.audio = "media/was.wav";
    std::string why;
    check(!s::importClipAudio(&clip, dir.string(), (dir / "nothere.wav").string(), &why),
          "an import that fails is reported");
    check(clip.frames == 96000 && clip.rate == 48000 && clip.audio == "media/was.wav",
          "and the clip is left as it was, not half imported");
    check(!why.empty(), "with a reason to show (" + why + ")");
  }
  {
    s::Clip clip;
    check(!s::importClipAudio(&clip, dir.string(), "", nullptr), "an empty file name is refused");
    check(!s::importClipAudio(nullptr, dir.string(), "media/sweep.wav", nullptr), "and so is a null clip");
  }

  // ---- the path a set stores: relative inside the set, unchanged outside it, always forward slashes
  {
    const std::string setDir = "/sets/first";
    check(s::setRelativePath(setDir, "/sets/first/media/loop.wav") == "media/loop.wav",
          "a file inside the set's folder is stored relative to it");
    check(s::setRelativePath(setDir + "/", "/sets/first/media/loop.wav") == "media/loop.wav",
          "and a trailing slash on the folder changes nothing");
    check(s::setRelativePath(setDir, "media/loop.wav") == "media/loop.wav", "a relative path is kept as written");
    check(s::setRelativePath(setDir, "/downloads/loop.wav") == "/downloads/loop.wav",
          "a file outside the set is kept where it is, not rewritten");
    check(s::setRelativePath(setDir, "/sets/firstly/loop.wav") == "/sets/firstly/loop.wav",
          "a folder that only starts with the set's name is not inside it");
    check(s::setRelativePath("", "/x/y.wav") == "/x/y.wav", "with no set folder, the path is the path");
    check(s::setRelativePath("sets\\first", "sets\\first\\media\\a.wav") == "media/a.wav",
          "Windows separators are stored as slashes, so a set written there reads here");
  }

  // ---- the path a set's stored file names: the folder it lives in, and where a stored path resolves to
  {
    check(s::setFolderFor("/sets/night/show.tpset") == "/sets/night", "the set's folder is the file's folder");
    check(s::setFolderFor("shows/night/show.tpset") == "shows/night", "and a relative set path keeps its folder");
    check(s::setFolderFor("show.tpset") == "", "a set with no folder in its path has none ("
                                               + s::setFolderFor("show.tpset") + ")");
    check(s::setFolderFor("/show.tpset") == "/", "a set at the root of a volume keeps the root");
    check(s::setFolderFor("C:/sets/show.tpset") == "C:/sets", "a drive letter keeps its folders");
    check(s::setFolderFor("C:/show.tpset") == "C:/", "and a bare drive keeps its slash");
    check(s::setFolderFor("C:\\sets\\show.tpset") == "C:/sets", "Windows separators read the same");
    check(s::setFolderFor("/sets/night/") == "/sets", "a trailing slash is not a folder of its own");

    check(s::resolveSetPath("/sets/night", "media/loop.wav") == "/sets/night/media/loop.wav",
          "a stored relative path resolves against the set's folder");
    check(s::resolveSetPath("/sets/night/", "media/loop.wav") == "/sets/night/media/loop.wav",
          "a trailing slash on the folder changes nothing");
    check(s::resolveSetPath("", "media/loop.wav") == "media/loop.wav",
          "no set folder, the path is the path");
    check(s::resolveSetPath("/sets/night", "/elsewhere/loop.wav") == "/elsewhere/loop.wav",
          "an absolute stored path is left alone");
    check(s::resolveSetPath("/sets/night", "C:/elsewhere/loop.wav") == "C:/elsewhere/loop.wav",
          "and so is one with a drive letter");
  }

  // ---- where a picked file's copy lands (Android's document picker, decision 29): never over a file a clip points at
  {
    // generic_string: uniqueImportPath answers with forward slashes, and a Windows temp path arrives with backslashes.
    const std::string media = (dir / "picked").generic_string();
    fs::create_directories(media, ec);
    check(s::uniqueImportPath(media, "loop.wav") == media + "/loop.wav", "a new name lands in the folder as itself");
    write("picked/loop.wav", buildWav(Wav{1, 48000, 16, false, 10}));
    check(s::uniqueImportPath(media, "loop.wav") == media + "/loop-2.wav",
          "a name that is taken gets a number before its extension");
    write("picked/loop-2.wav", buildWav(Wav{1, 48000, 16, false, 10}));
    check(s::uniqueImportPath(media, "loop.wav") == media + "/loop-3.wav", "and the next copy takes the next number");
    check(s::uniqueImportPath(media, "C:\\music\\kick.wav") == media + "/kick.wav",
          "a picker's path is reduced to its file name: it cannot choose the folder");
    check(s::uniqueImportPath(media, "..") == media + "/import.wav", "a name that is only dots becomes import.wav");
    check(s::uniqueImportPath(media, "") == media + "/import.wav", "and so does an empty one");
    check(s::uniqueImportPath("", "kick.wav") == "kick.wav", "with no folder, the name is the path");
  }

  // ---- the whole way: the set's own file keeps the length the file gave it
  {
    const std::string path = wavNamed("media/round trip.wav", Wav{2, 44100, 24, false, 44100});
    s::Set set;
    set.reset(2, 2);
    set.name = "Import";
    s::Clip clip;
    clip.name = "Loop";
    const int index = set.addClip(0, 0, clip);
    std::string why;
    check(s::importClipAudio(set.clip(index), dir.string(), path, &why),
          "a clip in a set imports a file" + (why.empty() ? "" : ": " + why));
    check(set.clip(index)->frames == 44100, "the set now says the clip is a second long, because the file is");
    check(set.valid(&why), "and the set it belongs to is still valid" + (why.empty() ? "" : ": " + why));

    s::Set back;
    check(s::fromJson(s::toJson(set), &back, &why), "the set writes and reads back" + (why.empty() ? "" : ": " + why));
    check(back.clips.size() == 1 && back.clips[0].frames == 44100 && back.clips[0].rate == 44100,
          "with the file's length and rate in the .tpset");
    check(back.clips[0].audio == "media/round trip.wav", "and its path, spaces and all (" + back.clips[0].audio + ")");
  }

  fs::remove_all(dir, ec);
  std::printf("%s\n", failures == 0 ? "PASS" : "FAIL");
  return failures == 0 ? 0 : 1;
}
