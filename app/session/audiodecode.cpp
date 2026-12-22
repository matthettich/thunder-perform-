#include "audiodecode.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>

#include "vendor/dr_config.h"
#include "vendor/dr_flac.h"
#include "vendor/dr_mp3.h"
#include "vendor/vorbis_config.h"
#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"
#undef STB_VORBIS_HEADER_ONLY

namespace tp {
namespace session {
namespace {

// A compressed file can name far more audio than its size suggests, so the decoded length has two ceilings: one that
// follows the file's size (silence in FLAC packs a few thousand frames into a byte at most), and one outright (about an
// hour and a half at 48 kHz).
constexpr uint64_t kMaxFrames = (uint64_t)1 << 28;
constexpr uint64_t kMaxFramesPerByte = 8192;

uint64_t frameCeiling(size_t size) {
  return (std::min)(kMaxFrames, (uint64_t)size * kMaxFramesPerByte + 65536);
}

// Where the decoded frames go: counted always, kept only when there is somewhere to keep them.
struct Sink {
  std::vector<float>* left = nullptr;
  std::vector<float>* right = nullptr;
  uint64_t frames = 0;
  uint64_t ceiling = 0;

  // The header's own frame count, used only to allocate once; never more than the ceiling.
  void expect(uint64_t n, int channels) {
    if (!left) return;
    const size_t want = (size_t)(std::min)(n, ceiling);
    left->reserve(want);
    if (channels > 1) right->reserve(want);
  }

  static float clamped(float v) {
    if (!(v >= -1.0f)) return v < -1.0f ? -1.0f : 0.0f;   // the second answer is for a NaN
    return v > 1.0f ? 1.0f : v;
  }

  // `n` frames: channel c's samples are at p[c][i * stride]. `r` is null for mono.
  bool add(const float* l, const float* r, size_t stride, size_t n) {
    if (frames + n > ceiling) return false;
    frames += n;
    if (!left) return true;
    for (size_t i = 0; i < n; i++) left->push_back(clamped(l[i * stride]));
    if (r) {
      for (size_t i = 0; i < n; i++) right->push_back(clamped(r[i * stride]));
    }
    return true;
  }
};

const char* const kTooLong = "it holds more audio than a clip can";
constexpr int kChunk = 4096;

bool decodeFlac(const unsigned char* data, size_t size, AudioFileInfo* info, Sink* sink, std::string* why) {
  struct Close {
    void operator()(drflac* p) const { drflac_close(p); }
  };
  std::unique_ptr<drflac, Close> flac(drflac_open_memory(data, size, nullptr));
  if (!flac) {
    *why = "the FLAC header is damaged or cut short";
    return false;
  }
  const int channels = (int)flac->channels;
  if (channels < 1 || channels > 8) {
    *why = "the FLAC header names an impossible channel count";
    return false;
  }
  const uint64_t declared = (uint64_t)flac->totalPCMFrameCount;   // 0: the writer did not know it
  if (declared > sink->ceiling) {
    *why = kTooLong;
    return false;
  }
  info->rate = (int)(std::min)(flac->sampleRate, (drflac_uint32)0x7fffffff);
  info->channels = channels;
  info->bits = (int)flac->bitsPerSample;
  sink->expect(declared, channels);
  std::vector<float> buf((size_t)kChunk * (size_t)channels);
  for (;;) {
    const size_t got = (size_t)drflac_read_pcm_frames_f32(flac.get(), kChunk, buf.data());
    if (got == 0) break;
    if (!sink->add(buf.data(), channels > 1 ? buf.data() + 1 : nullptr, (size_t)channels, got)) {
      *why = kTooLong;
      return false;
    }
  }
  if (declared != 0 && sink->frames != declared) {
    *why = "the FLAC stream is damaged or cut short (" + std::to_string(sink->frames) + " of " +
           std::to_string(declared) + " frames decode)";
    return false;
  }
  return true;
}

bool decodeMp3(const unsigned char* data, size_t size, AudioFileInfo* info, Sink* sink, std::string* why) {
  std::unique_ptr<drmp3> mp3(new drmp3());
  if (!drmp3_init_memory(mp3.get(), data, size, nullptr)) {
    *why = "no MP3 audio could be decoded (damaged or cut short)";
    return false;
  }
  struct Uninit {
    drmp3* p;
    ~Uninit() { drmp3_uninit(p); }
  } uninit{mp3.get()};
  const int channels = (int)mp3->channels;
  if (channels < 1 || channels > 2) {
    *why = "the MP3 names an impossible channel count";
    return false;
  }
  info->rate = (int)mp3->sampleRate;
  info->channels = channels;
  // A Xing / Info tag says how many MP3 frames there are, and LAME's part of it how much silence the encoder added at
  // each end. dr_mp3 cuts that silence off as it decodes, so a loop comes out at the length that was encoded.
  uint64_t declared = 0;
  if (mp3->totalPCMFrameCount != DRMP3_UINT64_MAX) {
    const uint64_t trim = (uint64_t)mp3->delayInPCMFrames + mp3->paddingInPCMFrames;
    declared = mp3->totalPCMFrameCount > trim ? mp3->totalPCMFrameCount - trim : 0;
    sink->expect(declared, channels);
  }
  std::vector<float> buf((size_t)kChunk * (size_t)channels);
  for (;;) {
    const size_t got = (size_t)drmp3_read_pcm_frames_f32(mp3.get(), kChunk, buf.data());
    if (got == 0) break;
    if (!sink->add(buf.data(), channels > 1 ? buf.data() + 1 : nullptr, (size_t)channels, got)) {
      *why = kTooLong;
      return false;
    }
  }
  // Some writers' counts are one MP3 frame (1152 samples) out; more than that missing is a file cut short.
  if (declared > sink->frames + 1152) {
    *why = "the MP3 is damaged or cut short (" + std::to_string(sink->frames) + " of " + std::to_string(declared) +
           " frames decode)";
    return false;
  }
  return true;
}

uint32_t le32At(const unsigned char* p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

// The checksum every Ogg page carries: CRC-32 (0x04c11db7, not reflected) over the page with its own field as zero.
struct OggCrc {
  uint32_t table[256];
  OggCrc() {
    for (uint32_t i = 0; i < 256; i++) {
      uint32_t c = i << 24;
      for (int k = 0; k < 8; k++) c = (c & 0x80000000u) ? (c << 1) ^ 0x04c11db7u : c << 1;
      table[i] = c;
    }
  }
  uint32_t page(const unsigned char* p, size_t n) const {
    uint32_t c = 0;
    for (size_t i = 0; i < n; i++) {
      const unsigned char b = (i >= 22 && i < 26) ? 0 : p[i];
      c = (c << 8) ^ table[((c >> 24) ^ b) & 0xff];
    }
    return c;
  }
};

// Walks the Ogg pages before anything is decoded: one Vorbis stream, every page whole and passing its checksum, and
// the last one marked as the end (a file cut short has no such page). `granule` is that stream's length in frames.
bool checkOgg(const unsigned char* data, size_t size, uint64_t* granule, std::string* why) {
  static const OggCrc crc;
  const char* const damaged = "the Ogg file is damaged or cut short";
  size_t at = 0;
  uint32_t serial = 0;
  bool first = true;
  *granule = 0;
  for (;;) {
    if (size - at < 27 || std::memcmp(data + at, "OggS", 4) != 0 || data[at + 4] != 0) break;
    const unsigned char* p = data + at;
    const size_t segments = p[26];
    if (size - at < 27 + segments) break;
    size_t body = 0;
    for (size_t i = 0; i < segments; i++) body += p[27 + i];
    const size_t length = 27 + segments + body;
    if (size - at < length || crc.page(p, length) != le32At(p + 22)) break;
    if (first) {
      serial = le32At(p + 14);
      first = false;
      if (body < 7 || std::memcmp(p + 27 + segments, "\x01vorbis", 7) != 0) {
        *why = "an Ogg file, but not Vorbis (Opus and Ogg FLAC are not read)";
        return false;
      }
    } else if (le32At(p + 14) != serial) {
      *why = "the Ogg file holds more than one stream, which this app does not read";
      return false;
    }
    const uint64_t g = (uint64_t)le32At(p + 6) | ((uint64_t)le32At(p + 10) << 32);
    if (g != UINT64_MAX) *granule = g;   // all ones: no packet ends on this page
    at += length;
    if (p[5] & 4) {                      // the stream's last page
      if (size - at >= 4 && std::memcmp(data + at, "OggS", 4) == 0) {
        *why = "the Ogg file holds more than one stream, which this app does not read";
        return false;
      }
      return true;
    }
  }
  *why = damaged;
  return false;
}

bool decodeVorbis(const unsigned char* data, size_t size, AudioFileInfo* info, Sink* sink, std::string* why) {
  uint64_t granule = 0;
  if (size > 0x7fffffff) {
    *why = kTooLong;
    return false;
  }
  if (!checkOgg(data, size, &granule, why)) return false;
  if (granule > sink->ceiling) {
    *why = kTooLong;
    return false;
  }
  // The decoder allocates only from this block, so a header that asks for gigabytes is refused. A real file uses a few
  // hundred kilobytes, plus what its comments take (cover art can be megabytes, and is never bigger than the file).
  std::vector<char> memory(((size_t)8 << 20) + (std::min)(size, (size_t)64 << 20));
  stb_vorbis_alloc alloc = {memory.data(), (int)memory.size()};
  int err = 0;
  struct Close {
    void operator()(stb_vorbis* p) const { stb_vorbis_close(p); }
  };
  std::unique_ptr<stb_vorbis, Close> v(stb_vorbis_open_memory(data, (int)size, &err, &alloc));
  if (!v) {
    *why = "the Vorbis headers are damaged (decoder error " + std::to_string(err) + ")";
    return false;
  }
  const stb_vorbis_info vi = stb_vorbis_get_info(v.get());
  if (vi.channels < 1) {
    *why = "the Vorbis header names no channels";
    return false;
  }
  info->rate = (int)(std::min)(vi.sample_rate, 0x7fffffffu);
  info->channels = vi.channels;
  sink->expect(granule, vi.channels);
  for (;;) {
    int channels = 0;
    float** out = nullptr;
    const int got = stb_vorbis_get_frame_float(v.get(), &channels, &out);
    if (got <= 0 || channels < 1) break;
    // The last page's position is the stream's true length: the final block decodes past it.
    size_t n = (size_t)got;
    if (granule > 0) n = (size_t)(std::min)((uint64_t)n, granule - (std::min)(granule, sink->frames));
    if (n > 0 && !sink->add(out[0], channels > 1 ? out[1] : nullptr, 1, n)) {
      *why = kTooLong;
      return false;
    }
  }
  return true;
}

}  // namespace

bool decodeCompressed(AudioFormat format, const unsigned char* data, size_t size, AudioFileInfo* info,
                      std::vector<float>* left, std::vector<float>* right, std::string* why) {
  Sink sink;
  sink.left = left;
  sink.right = right;
  sink.ceiling = frameCeiling(size);
  bool ok = false;
  if (format == AudioFormat::Flac) {
    ok = decodeFlac(data, size, info, &sink, why);
  } else if (format == AudioFormat::Mp3) {
    ok = decodeMp3(data, size, info, &sink, why);
  } else {
    ok = decodeVorbis(data, size, info, &sink, why);
  }
  if (!ok) return false;
  if (sink.frames == 0) {
    *why = "it decodes to no audio (empty, damaged or cut short)";
    return false;
  }
  info->frames = (int64_t)sink.frames;
  return true;
}

}  // namespace session
}  // namespace tp
