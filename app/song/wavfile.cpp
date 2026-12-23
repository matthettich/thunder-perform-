// See wavfile.h. Samples go to the file as they lie in memory: every platform the app builds for is little-endian.
#include "wavfile.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <system_error>

namespace tp {
namespace {

constexpr int kHeaderBytes = 44;
constexpr int64_t kFrameBytes = 2 * sizeof(float);
constexpr int64_t kBlock = 4096;

void le16(unsigned char* p, uint32_t v) {
  p[0] = static_cast<unsigned char>(v);
  p[1] = static_cast<unsigned char>(v >> 8);
}
void le32(unsigned char* p, uint32_t v) {
  le16(p, v);
  le16(p + 2, v >> 16);
}

void header(unsigned char* h, int rate, int64_t frames) {
  const auto data = static_cast<uint32_t>(frames * kFrameBytes);
  std::memcpy(h, "RIFF", 4);
  le32(h + 4, 36 + data);
  std::memcpy(h + 8, "WAVEfmt ", 8);
  le32(h + 16, 16);
  le16(h + 20, 3);   // IEEE float
  le16(h + 22, 2);
  le32(h + 24, static_cast<uint32_t>(rate));
  le32(h + 28, static_cast<uint32_t>(rate * kFrameBytes));
  le16(h + 32, static_cast<uint32_t>(kFrameBytes));
  le16(h + 34, 32);
  std::memcpy(h + 36, "data", 4);
  le32(h + 40, data);
}

}  // namespace

WavPart::~WavPart() {
  if (done_ || part_.empty()) return;
  file_.close();
  std::error_code ignored;
  std::filesystem::remove(part_, ignored);
}

bool WavPart::open(const std::string& path, int sampleRate) {
  path_ = path;
  rate_ = sampleRate;
  std::error_code ignored;
  if (path.empty() || std::filesystem::is_directory(path, ignored)) return false;
  const std::string part = path + ".part";
  file_.open(part, std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
  if (!file_) return false;
  part_ = part;   // only a file this object made is ever removed
  const unsigned char blank[kHeaderBytes] = {0};
  file_.write(reinterpret_cast<const char*>(blank), kHeaderBytes);
  return static_cast<bool>(file_);
}

bool WavPart::append(const float* interleaved, int64_t frames) {
  file_.write(reinterpret_cast<const char*>(interleaved), static_cast<std::streamsize>(frames * kFrameBytes));
  frames_ += frames;
  return static_cast<bool>(file_);
}

bool WavPart::finish(const std::vector<float>& start, float* peak) {
  std::vector<float> block(static_cast<size_t>(kBlock * 2));
  const auto startFrames = static_cast<int64_t>(start.size() / 2);
  *peak = 0;
  for (int64_t at = 0; at < frames_; at += kBlock) {
    const int64_t n = std::min(kBlock, frames_ - at);
    const auto where = static_cast<std::streamoff>(kHeaderBytes + at * kFrameBytes);
    const auto bytes = static_cast<std::streamsize>(n * kFrameBytes);
    file_.seekg(where);
    file_.read(reinterpret_cast<char*>(block.data()), bytes);
    if (!file_) return false;
    const int64_t add = std::max<int64_t>(0, std::min(n, startFrames - at));
    for (int64_t i = 0; i < add * 2; i++) block[static_cast<size_t>(i)] += start[static_cast<size_t>(at * 2 + i)];
    for (int64_t i = 0; i < n * 2; i++) *peak = std::max(*peak, std::fabs(block[static_cast<size_t>(i)]));
    if (add > 0) {
      file_.seekp(where);
      file_.write(reinterpret_cast<const char*>(block.data()), bytes);
    }
  }
  return static_cast<bool>(file_);
}

bool WavPart::commit() {
  unsigned char h[kHeaderBytes];
  header(h, rate_, frames_);
  file_.seekp(0);
  file_.write(reinterpret_cast<const char*>(h), kHeaderBytes);
  file_.close();   // a full disk shows here
  if (!file_) return false;
  std::error_code failed;
  std::filesystem::rename(part_, path_, failed);
  done_ = !failed;
  return done_;
}

}  // namespace tp
