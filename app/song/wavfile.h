// The render's output: a 32-bit float stereo WAV, written beside its final name and put there only when complete.
// Private to app/song.
#pragma once

#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

namespace tp {

class WavPart {
 public:
  WavPart() = default;
  WavPart(const WavPart&) = delete;
  WavPart& operator=(const WavPart&) = delete;
  ~WavPart();   // removes the ".part" file unless commit() succeeded

  bool open(const std::string& path, int sampleRate);
  bool append(const float* interleaved, int64_t frames);
  // Adds `start` (interleaved, no longer than what was appended) onto the file's first frames, and measures the peak of
  // the whole file.
  bool finish(const std::vector<float>& start, float* peak);
  bool commit();   // the header, then the rename to `path`

 private:
  std::string path_, part_;
  std::fstream file_;
  int rate_ = 0;
  int64_t frames_ = 0;
  bool done_ = false;
};

}  // namespace tp
