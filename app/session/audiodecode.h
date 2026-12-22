// The compressed formats behind readAudioFileInfo and readAudioSamples (audiofile.h): FLAC, MP3 and Ogg Vorbis. Used
// by audiofile.cpp only.
#ifndef TP_SESSION_AUDIODECODE_H
#define TP_SESSION_AUDIODECODE_H

#include <cstddef>
#include <string>
#include <vector>

#include "audiofile.h"

namespace tp {
namespace session {

// Decodes the whole file in `data` as `format` (Flac, Mp3 or Vorbis). `info` gets the rate, the channels and the
// frames that decoding really produced, which is why the header read and the sample read cannot disagree. With `left`
// and `right` null the samples are counted and thrown away; otherwise they are appended (right stays empty for mono).
// False with a reason in `why` for a file that is damaged, cut short or too long. May throw std::bad_alloc.
bool decodeCompressed(AudioFormat format, const unsigned char* data, size_t size, AudioFileInfo* info,
                      std::vector<float>* left, std::vector<float>* right, std::string* why);

}  // namespace session
}  // namespace tp
#endif
