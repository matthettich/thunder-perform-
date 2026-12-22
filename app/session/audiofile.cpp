#include "audiofile.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <new>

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

  std::ifstream f(path, std::ios::binary);
  if (!f) return bad("cannot read the file");
  f.seekg(0, std::ios::end);
  const std::streamoff end = f.tellg();
  if (end < 12) return bad("too short for a WAV header (12 bytes of RIFF, size and WAVE)");
  const uint64_t size = (uint64_t)end;

  unsigned char head[12];
  if (!readAt(f, 0, head, 12)) return bad("cannot read the file");
  if (std::memcmp(head, "RIFF", 4) != 0) return bad("not a RIFF file (a WAV starts with RIFF)");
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
  if (rate == 0) return bad("the file says its rate is 0 Hz");
  if ((int64_t)rate < (int64_t)kMinRate || (int64_t)rate > (int64_t)kMaxRate) {
    return bad("the rate " + std::to_string(rate) + " Hz is outside the set's " + std::to_string(kMinRate) + " .. " +
               std::to_string(kMaxRate) + " Hz");
  }
  if (dataBytes == 0) return bad("the data chunk is empty");
  if (dataBytes % blockAlign != 0) {
    return bad("the data chunk does not end on a frame boundary (" + std::to_string(dataBytes) + " bytes at " +
               std::to_string(blockAlign) + " bytes a frame)");
  }

  out->frames = (int64_t)(dataBytes / blockAlign);
  out->rate = (int)rate;
  out->channels = (int)channels;
  out->bits = (int)bits;
  out->floatSamples = format == 3;
  out->dataOffset = (int64_t)dataAt;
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
  AudioFileInfo fi;
  if (!readAudioFileInfo(path, &fi, error)) return false;

  const int bytes = fi.bits / 8;
  const int frameBytes = fi.channels * bytes;
  const int64_t frames = fi.frames;
  std::vector<float> l, r;
  try {
    l.assign((size_t)frames, 0.0f);
    if (fi.channels > 1) r.assign((size_t)frames, 0.0f);
  } catch (const std::bad_alloc&) {
    return bad("out of memory for its samples (" + std::to_string(frames) + " frames)");
  }
  // One sample, scaled to -1 .. 1: PCM is divided by its full scale, float is copied (and clamped: the engine's
  // pads hold audio, not numbers beyond full scale).
  auto sample = [&](const unsigned char* p) -> float {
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
      v = ((int)p[0] - 128) / 128.0f;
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
    return v > 1.0f ? 1.0f : (v < -1.0f ? -1.0f : v);
  };

  std::ifstream f(path, std::ios::binary);
  if (!f) return bad("cannot read the file");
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
