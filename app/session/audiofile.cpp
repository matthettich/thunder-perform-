#include "audiofile.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <new>

#include "audiodecode.h"

namespace tp {
namespace session {
namespace {

uint16_t le16(const unsigned char* p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }

uint32_t le32(const unsigned char* p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

bool readAt(std::ifstream& f, uint64_t offset, void* dst, size_t n) {
  f.clear();
  f.seekg((std::streamoff)offset, std::ios::beg);
  if (!f) return false;
  f.read((char*)dst, (std::streamsize)n);
  return (size_t)f.gcount() == n;
}

uint16_t be16(const unsigned char* p) { return (uint16_t)(((uint16_t)p[0] << 8) | p[1]); }

uint32_t be32(const unsigned char* p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

// AIFF writes its sample rate as an 80-bit extended float: a sign bit, 15 bits of exponent, 64 of mantissa.
double be80(const unsigned char* p) {
  const int exponent = ((p[0] & 0x7f) << 8) | p[1];
  const uint64_t mantissa = ((uint64_t)be32(p + 2) << 32) | be32(p + 6);
  const double v = std::ldexp((double)mantissa, exponent - 16383 - 63);
  return (p[0] & 0x80) ? -v : v;
}

// How a WAV's or an AIFF's samples are laid out, beyond what AudioFileInfo says.
struct Layout {
  bool bigEndian = false;
  bool signed8 = false;   // AIFF's 8-bit samples are signed, WAV's are not
};

std::string rateProblem(double rate) {
  if (!(rate >= 1.0)) return "the file says its rate is 0 Hz";
  if (rate < (double)kMinRate || rate > (double)kMaxRate) {
    return "the rate " + std::to_string((long long)(std::min)(rate, 1e12)) + " Hz is outside the set's " +
           std::to_string(kMinRate) + " .. " + std::to_string(kMaxRate) + " Hz";
  }
  return "";
}

// The header of an AIFF or AIFF-C file, whose numbers are big-endian. COMM says what the samples are and SSND holds
// them; either may come first, and every chunk is padded to an even length.
bool readAiffHeader(std::ifstream& f, uint64_t size, bool aifc, AudioFileInfo* out, Layout* layout, std::string* why) {
  auto bad = [&](const std::string& text) {
    *why = text;
    return false;
  };
  bool haveComm = false;
  bool haveData = false;
  unsigned channels = 0;
  uint64_t frames = 0;
  unsigned bits = 0;
  double rate = 0.0;
  unsigned char type[4] = {'N', 'O', 'N', 'E'};
  uint64_t dataAt = 0;
  uint64_t dataBytes = 0;

  uint64_t offset = 12;
  while (offset + 8 <= size && !(haveComm && haveData)) {
    unsigned char chunk[8];
    if (!readAt(f, offset, chunk, 8)) break;
    const uint32_t bytes = be32(chunk + 4);
    const uint64_t body = offset + 8;

    if (std::memcmp(chunk, "COMM", 4) == 0 && !haveComm) {
      const uint32_t need = aifc ? 22 : 18;
      if (bytes < need || body + bytes > size) return bad("the COMM chunk is cut short");
      unsigned char comm[22] = {0};
      if (!readAt(f, body, comm, need)) return bad("cannot read the COMM chunk");
      channels = be16(comm);
      frames = be32(comm + 2);
      bits = be16(comm + 6);
      rate = be80(comm + 8);
      if (aifc) std::memcpy(type, comm + 18, 4);
      haveComm = true;
    } else if (std::memcmp(chunk, "SSND", 4) == 0 && !haveData) {
      if (body + bytes > size) return bad("the SSND chunk is longer than the file (a truncated file)");
      unsigned char ssnd[8];
      if (bytes < 8 || !readAt(f, body, ssnd, 8)) return bad("the SSND chunk is cut short");
      const uint32_t skip = be32(ssnd);   // bytes between the chunk's own header and the first sample
      if (skip > bytes - 8) return bad("the SSND chunk's offset is past its end");
      dataAt = body + 8 + skip;
      dataBytes = bytes - 8 - skip;
      haveData = true;
    }
    offset = body + bytes + (bytes & 1u);
  }

  if (!haveComm) return bad("no COMM chunk: the file does not say what its samples are");
  auto is = [&](const char* tag) { return std::memcmp(type, tag, 4) == 0; };
  bool flt = false;
  layout->bigEndian = true;
  layout->signed8 = true;
  if (is("NONE") || is("twos")) {
  } else if (is("sowt")) {
    layout->bigEndian = false;
  } else if (is("fl32") || is("FL32")) {
    flt = true;
    bits = 32;
  } else if (is("fl64") || is("FL64")) {
    flt = true;
    bits = 64;
  } else {
    std::string name;
    for (unsigned char c : type) name += (c >= 32 && c < 127) ? (char)c : '?';
    return bad("the samples are '" + name + "', a compression this app does not play");
  }
  if (channels == 0) return bad("the file says it has no channels");
  if (!flt && bits != 8 && bits != 16 && bits != 24 && bits != 32) {
    return bad("PCM at " + std::to_string(bits) + " bits is not a sample size (8, 16, 24 or 32)");
  }
  const std::string rateWhy = rateProblem(std::floor(rate + 0.5));
  if (!rateWhy.empty()) return bad(rateWhy);
  if (frames == 0) return bad("the file holds no audio (no sample frames)");
  if (!haveData) return bad("no SSND chunk: the file holds no audio");
  if (frames > dataBytes / ((uint64_t)channels * (bits / 8))) {
    return bad("the SSND chunk ends before its frames do (a truncated file)");
  }

  out->format = AudioFormat::Aiff;
  out->frames = (int64_t)frames;
  out->rate = (int)std::floor(rate + 0.5);
  out->channels = (int)channels;
  out->bits = (int)bits;
  out->floatSamples = flt;
  out->dataOffset = (int64_t)dataAt;
  return true;
}

std::string codecName(unsigned format) {
  switch (format) {
    case 1: return "PCM";
    case 2: return "MS ADPCM (0x0002)";
    case 3: return "IEEE float";
    case 6: return "A-law (0x0006)";
    case 7: return "mu-law (0x0007)";
    case 0x11: return "IMA ADPCM (0x0011)";
    case 0x55: return "MP3 (0x0055)";
    case 0xFFFE: return "WAVE_FORMAT_EXTENSIBLE without a subformat";
  }
  char text[24];
  std::snprintf(text, sizeof text, "0x%04x", format);
  return text;
}

std::string withSlashes(std::string path) {
  for (char& c : path) {
    if (c == '\\') c = '/';
  }
  return path;
}

std::string withoutTrailingSlashes(std::string path) {
  while (path.size() > 1 && path.back() == '/') path.pop_back();
  return path;
}

bool fileExistsAt(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  return f.good();
}

// The header of a WAV file (the file is known to start with RIFF).
bool readWavHeader(std::ifstream& f, uint64_t size, AudioFileInfo* out, std::string* why) {
  auto bad = [&](const std::string& text) {
    *why = text;
    return false;
  };

  unsigned char head[12];
  if (!readAt(f, 0, head, 12)) return bad("cannot read the file");
  if (std::memcmp(head + 8, "WAVE", 4) != 0) return bad("a RIFF file, but not WAVE");

  // Walk the chunks. The order is not fixed by the format, so fmt and data may come either way round; a chunk the
  // app does not use is skipped by its size rather than parsed, and every chunk is padded to an even length.
  bool haveFmt = false;
  bool haveData = false;
  unsigned format = 0;
  unsigned channels = 0;
  unsigned long rate = 0;
  unsigned blockAlign = 0;
  unsigned bits = 0;
  uint64_t dataBytes = 0;
  uint64_t dataAt = 0;

  uint64_t offset = 12;
  while (offset + 8 <= size) {
    unsigned char chunk[8];
    if (!readAt(f, offset, chunk, 8)) break;
    const char* id = (const char*)chunk;
    const uint32_t bytes = le32(chunk + 4);
    const uint64_t body = offset + 8;

    if (std::memcmp(id, "fmt ", 4) == 0 && !haveFmt) {
      if (bytes < 16 || body + bytes > size) return bad("the fmt chunk is cut short");
      unsigned char fmt[40] = {0};
      const size_t want = bytes < sizeof fmt ? bytes : sizeof fmt;
      if (!readAt(f, body, fmt, want)) return bad("cannot read the fmt chunk");
      format = le16(fmt);
      channels = le16(fmt + 2);
      rate = le32(fmt + 4);
      blockAlign = le16(fmt + 12);
      bits = le16(fmt + 14);
      if (format == 0xFFFE) {
        // WAVE_FORMAT_EXTENSIBLE: the real format is the first field of the subformat GUID, at byte 24.
        if (bytes < 40) return bad("extensible, but the fmt chunk is too short to hold a subformat");
        format = le16(fmt + 24);
      }
      haveFmt = true;
    } else if (std::memcmp(id, "data", 4) == 0 && !haveData) {
      dataBytes = bytes;
      dataAt = body;
      haveData = true;
      if (body + bytes > size) {
        return bad("the data chunk is longer than the file (a truncated file, or a stream written without its length)");
      }
    }
    if (haveFmt && haveData) break;
    offset = body + bytes + (bytes & 1u);   // the pad byte of an odd-sized chunk
  }

  if (!haveFmt) return bad("no fmt chunk: the file does not say what its samples are");
  if (!haveData) return bad("no data chunk: the file holds no audio");
  if (channels == 0) return bad("the file says it has no channels");
  if (bits == 0) return bad("the file says it has no sample size");
  if (blockAlign == 0 || blockAlign != channels * ((bits + 7u) / 8u)) {
    return bad("the frame size does not match its channels and bits");
  }
  if (format != 1 && format != 3) return bad("the samples are " + codecName(format) + ", which this phase does not play");
  if (format == 1 && bits != 8 && bits != 16 && bits != 24 && bits != 32) {
    return bad("PCM at " + std::to_string(bits) + " bits is not a sample size (8, 16, 24 or 32)");
  }
  if (format == 3 && bits != 32 && bits != 64) {
    return bad("float at " + std::to_string(bits) + " bits is not a sample size (32 or 64)");
  }
  const std::string rateWhy = rateProblem((double)rate);
  if (!rateWhy.empty()) return bad(rateWhy);
  if (dataBytes == 0) return bad("the data chunk is empty");
  if (dataBytes % blockAlign != 0) {
    return bad("the data chunk does not end on a frame boundary (" + std::to_string(dataBytes) + " bytes at " +
               std::to_string(blockAlign) + " bytes a frame)");
  }

  out->format = AudioFormat::Wav;
  out->frames = (int64_t)(dataBytes / blockAlign);
  out->rate = (int)rate;
  out->channels = (int)channels;
  out->bits = (int)bits;
  out->floatSamples = format == 3;
  out->dataOffset = (int64_t)dataAt;
  return true;
}

// How long an ID3v2 tag at `offset` is (0: there is none). Taggers put them in front of MP3 files, and some in front
// of FLAC.
uint64_t id3Length(std::ifstream& f, uint64_t offset, uint64_t size) {
  unsigned char h[10];
  if (offset + 10 > size || !readAt(f, offset, h, 10) || std::memcmp(h, "ID3", 3) != 0) return 0;
  if (h[3] == 0xff || ((h[6] | h[7] | h[8] | h[9]) & 0x80)) return 0;
  const uint64_t body = ((uint64_t)h[6] << 21) | ((uint64_t)h[7] << 14) | ((uint64_t)h[8] << 7) | h[9];
  return 10 + body + ((h[5] & 0x10) ? 10 : 0);   // flag 0x10: a footer follows
}

// An MPEG Layer III frame header. `bytes` gets the frame's length (0 for "free format", which does not say).
bool mp3Frame(const unsigned char* h, unsigned* bytes) {
  if (h[0] != 0xff || (h[1] & 0xe0) != 0xe0) return false;
  const unsigned version = (h[1] >> 3) & 3;   // 3: MPEG-1, 2: MPEG-2, 0: MPEG-2.5, 1: reserved
  const unsigned layer = (h[1] >> 1) & 3;     // 1: Layer III
  const unsigned bitrate = h[2] >> 4;
  const unsigned rate = (h[2] >> 2) & 3;
  if (version == 1 || layer != 1 || bitrate == 15 || rate == 3) return false;
  static const unsigned kbps1[15] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320};
  static const unsigned kbps2[15] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160};
  static const unsigned rates[3] = {44100, 48000, 32000};
  const unsigned hz = rates[rate] >> (version == 3 ? 0 : (version == 2 ? 1 : 2));
  const unsigned kbps = version == 3 ? kbps1[bitrate] : kbps2[bitrate];
  *bytes = kbps == 0 ? 0 : (version == 3 ? 144000u : 72000u) * kbps / hz + ((h[2] >> 1) & 1u);
  return true;
}

// What the first bytes say the file is. MP3 has no signature of its own, so it takes a frame header where the audio
// should start and another where that frame ends.
bool sniff(std::ifstream& f, uint64_t size, AudioFormat* format, uint64_t* start, std::string* why) {
  uint64_t at = 0;
  for (int i = 0; i < 8; i++) {
    const uint64_t tag = id3Length(f, at, size);
    if (tag == 0) break;
    at += tag;
  }
  const bool tagged = at != 0;
  unsigned char head[12] = {0};
  const size_t have = at < size ? (size_t)(std::min)((uint64_t)sizeof head, size - at) : 0;
  if (have < 4 || !readAt(f, at, head, have)) {
    *why = "the file is cut short: nothing follows its ID3 tag";
    return false;
  }
  *start = at;
  if (std::memcmp(head, "fLaC", 4) == 0) {
    *format = AudioFormat::Flac;
    return true;
  }
  if (!tagged && std::memcmp(head, "RIFF", 4) == 0) {
    *format = AudioFormat::Wav;
    return true;
  }
  if (!tagged && std::memcmp(head, "FORM", 4) == 0) {
    if (std::memcmp(head + 8, "AIFF", 4) != 0 && std::memcmp(head + 8, "AIFC", 4) != 0) {
      *why = "a FORM file, but not AIFF";
      return false;
    }
    *format = AudioFormat::Aiff;
    return true;
  }
  if (std::memcmp(head, "OggS", 4) == 0) {
    *format = AudioFormat::Vorbis;
    return true;
  }
  unsigned frame = 0;
  if (mp3Frame(head, &frame)) {
    unsigned char next[4];
    unsigned unused = 0;
    const uint64_t after = at + frame;
    // Free format (0) and a file that ends with its first frame have no second header to ask.
    if (frame == 0 || after + 4 > size ||
        (readAt(f, after, next, 4) && ((mp3Frame(next, &unused) && ((next[1] ^ head[1]) & 0xfe) == 0) ||
                                       std::memcmp(next, "TAG", 3) == 0 || std::memcmp(next, "APET", 4) == 0))) {
      *format = AudioFormat::Mp3;
      return true;
    }
  }
  // An ID3 tag says "MP3" clearly enough to let the decoder look for the first frame past some padding.
  if (tagged) {
    *format = AudioFormat::Mp3;
    return true;
  }
  if (have >= 8 && std::memcmp(head + 4, "ftyp", 4) == 0) {
    *why = "an MP4 / M4A file (AAC or ALAC), which this app does not read";
    return false;
  }
  *why = "not a RIFF file (a WAV starts with RIFF), and not AIFF, FLAC, MP3 or Ogg Vorbis either";
  return false;
}

// Everything readAudioFileInfo and readAudioSamples share: open, recognise, and either parse the header (WAV, AIFF:
// `f` is left open for the samples) or decode (the others; `left` and `right` get the samples when they are given).
bool openAudio(const std::string& path, std::ifstream& f, AudioFileInfo* out, Layout* layout, std::vector<float>* left,
               std::vector<float>* right, std::string* why) {
  auto bad = [&](const std::string& text) {
    *why = text;
    return false;
  };
  f.open(path, std::ios::binary);
  if (!f) return bad("cannot read the file");
  f.seekg(0, std::ios::end);
  const std::streamoff end = f.tellg();
  if (end < 12) return bad("too short for a WAV header (12 bytes of RIFF, size and WAVE) or any other audio file");
  const uint64_t size = (uint64_t)end;

  AudioFormat format = AudioFormat::Wav;
  uint64_t start = 0;
  if (!sniff(f, size, &format, &start, why)) return false;
  if (format == AudioFormat::Wav) return readWavHeader(f, size, out, why);
  if (format == AudioFormat::Aiff) {
    unsigned char head[12];
    if (!readAt(f, 0, head, 12)) return bad("cannot read the file");
    return readAiffHeader(f, size, std::memcmp(head + 8, "AIFC", 4) == 0, out, layout, why);
  }

  // The compressed formats are decoded from memory: the whole file, from where its audio starts.
  if (size - start > ((uint64_t)1 << 30)) return bad("the file is too large to import (over 1 GB compressed)");
  try {
    std::vector<unsigned char> data((size_t)(size - start));
    if (!readAt(f, start, data.data(), data.size())) return bad("cannot read the file");
    AudioFileInfo info;
    info.format = format;
    if (!decodeCompressed(format, data.data(), data.size(), &info, left, right, why)) return false;
    const std::string rateWhy = rateProblem((double)info.rate);
    if (!rateWhy.empty()) return bad(rateWhy);
    *out = info;
  } catch (const std::bad_alloc&) {
    return bad("out of memory for its samples");
  }
  return true;
}

}  // namespace

std::string setFolderFor(const std::string& setPath) {
  const std::string p = withoutTrailingSlashes(withSlashes(setPath));
  const size_t slash = p.find_last_of('/');
  if (slash == std::string::npos) return "";
  if (slash == 0) return "/";
  std::string dir = p.substr(0, slash);
  if (dir.size() == 2 && dir[1] == ':') dir += '/';   // "C:/file.tpset" -> the drive root, not "C:"
  return dir;
}

std::string resolveSetPath(const std::string& setDir, const std::string& stored) {
  const std::string path = withSlashes(stored);
  const bool absolute = !path.empty() &&
                        (path[0] == '/' || (path.size() >= 3 && std::isalpha((unsigned char)path[0]) && path[1] == ':' &&
                                            path[2] == '/'));
  if (absolute) return path;
  const std::string dir = withoutTrailingSlashes(withSlashes(setDir));
  return dir.empty() ? path : dir + "/" + path;
}

std::string setRelativePath(const std::string& setDir, const std::string& file) {
  const std::string dir = withoutTrailingSlashes(withSlashes(setDir));
  const std::string path = withSlashes(file);
  if (dir.empty()) return path;
  if (path.size() > dir.size() + 1 && path.compare(0, dir.size(), dir) == 0 && path[dir.size()] == '/') {
    return path.substr(dir.size() + 1);
  }
  return path;
}

bool readAudioFileInfo(const std::string& path, AudioFileInfo* out, std::string* error) {
  auto bad = [&](const std::string& why) {
    if (error) *error = path + ": " + why;
    return false;
  };
  if (!out) return bad("no place to put the header");
  std::ifstream f;
  AudioFileInfo info;
  Layout layout;
  std::string why;
  if (!openAudio(path, f, &info, &layout, nullptr, nullptr, &why)) return bad(why);
  *out = info;
  if (error) error->clear();
  return true;
}

bool readAudioSamples(const std::string& path, std::vector<float>* left, std::vector<float>* right, AudioFileInfo* info,
                      std::string* error) {
  auto bad = [&](const std::string& why) {
    if (error) *error = path + ": " + why;
    return false;
  };
  if (!left || !right) return bad("no place to put the samples");
  std::ifstream f;
  AudioFileInfo fi;
  Layout layout;
  std::string why;
  std::vector<float> l, r;
  if (!openAudio(path, f, &fi, &layout, &l, &r, &why)) return bad(why);
  if (fi.format != AudioFormat::Wav && fi.format != AudioFormat::Aiff) {   // already decoded
    *left = std::move(l);
    *right = std::move(r);
    if (info) *info = fi;
    if (error) error->clear();
    return true;
  }

  const int bytes = fi.bits / 8;
  const int frameBytes = fi.channels * bytes;
  const int64_t frames = fi.frames;
  try {
    l.assign((size_t)frames, 0.0f);
    if (fi.channels > 1) r.assign((size_t)frames, 0.0f);
  } catch (const std::bad_alloc&) {
    return bad("out of memory for its samples (" + std::to_string(frames) + " frames)");
  }
  // One sample, scaled to -1 .. 1: PCM is divided by its full scale, float is copied (and clamped: the engine's
  // pads hold audio, not numbers beyond full scale).
  auto sample = [&](const unsigned char* p) -> float {
    unsigned char swapped[8];
    if (layout.bigEndian) {   // turned round, so the lines below read either order
      for (int i = 0; i < bytes; i++) swapped[i] = p[bytes - 1 - i];
      p = swapped;
    }
    float v = 0.0f;
    if (fi.floatSamples) {
      if (fi.bits == 32) {
        std::memcpy(&v, p, 4);
      } else {
        double d = 0.0;
        std::memcpy(&d, p, 8);
        v = (float)d;
      }
    } else if (fi.bits == 8) {
      v = ((int)p[0] - (layout.signed8 ? (p[0] < 128 ? 0 : 256) : 128)) / 128.0f;
    } else if (fi.bits == 16) {
      v = (int16_t)(unsigned)(p[0] | ((unsigned)p[1] << 8)) / 32768.0f;
    } else if (fi.bits == 24) {
      int32_t s = (int32_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16));
      if (s & 0x800000) s -= 0x1000000;
      v = s / 8388608.0f;
    } else {
      int32_t s = 0;
      std::memcpy(&s, p, 4);
      v = s / 2147483648.0f;
    }
    if (v != v) return 0.0f;   // a float file can hold a NaN
    return v > 1.0f ? 1.0f : (v < -1.0f ? -1.0f : v);
  };

  f.clear();
  f.seekg((std::streamoff)fi.dataOffset, std::ios::beg);
  if (!f) return bad("cannot read the data chunk");
  const int chunkFrames = 4096;
  std::vector<unsigned char> buf((size_t)chunkFrames * (size_t)frameBytes);
  int64_t done = 0;
  while (done < frames) {
    const int want = (int)std::min<int64_t>(chunkFrames, frames - done);
    f.read((char*)buf.data(), (std::streamsize)want * frameBytes);
    if ((int)f.gcount() != want * frameBytes) return bad("the data chunk ends before its frames do");
    const unsigned char* p = buf.data();
    for (int i = 0; i < want; i++, p += frameBytes) {
      l[(size_t)(done + i)] = sample(p);
      if (fi.channels > 1) r[(size_t)(done + i)] = sample(p + bytes);   // more than two channels: the first two
    }
    done += want;
  }
  *left = std::move(l);
  *right = std::move(r);
  if (info) *info = fi;
  if (error) error->clear();
  return true;
}

std::string uniqueImportPath(const std::string& dir, const std::string& name) {
  std::string base = name;
  const size_t slash = base.find_last_of("/\\");
  if (slash != std::string::npos) base = base.substr(slash + 1);
  if (base.empty() || base == "." || base == "..") base = "import.wav";

  const std::string folder = withoutTrailingSlashes(withSlashes(dir));
  auto join = [&folder](const std::string& file) { return folder.empty() ? file : folder + "/" + file; };

  std::string candidate = join(base);
  if (!fileExistsAt(candidate)) return candidate;

  const size_t dot = base.find_last_of('.');
  const bool hasExt = dot != std::string::npos && dot > 0;   // a leading dot is a name, not an extension
  const std::string stem = hasExt ? base.substr(0, dot) : base;
  const std::string ext = hasExt ? base.substr(dot) : std::string();
  for (int n = 2; n < 1000; n++) {
    candidate = join(stem + "-" + std::to_string(n) + ext);
    if (!fileExistsAt(candidate)) return candidate;
  }
  return join(stem + "-" + std::to_string((long long)std::time(nullptr)) + ext);
}

bool importClipAudio(Clip* clip, const std::string& setDir, const std::string& file, std::string* error) {
  if (!clip) {
    if (error) *error = "no clip to import into";
    return false;
  }
  if (file.empty()) {
    if (error) *error = "no file to import";
    return false;
  }
  AudioFileInfo info;
  if (!readAudioFileInfo(file, &info, error)) return false;   // nothing is written until the file has answered
  clip->audio = setRelativePath(setDir, file);
  clip->frames = info.frames;
  clip->rate = info.rate;
  if (error) error->clear();
  return true;
}

}  // namespace session
}  // namespace tp
