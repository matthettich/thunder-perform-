// A clip's samples at another length with the same pitch (decision 38). Offline: it makes the whole clip at once, on a
// worker thread, and the engine then plays the result like any other pad.
#ifndef TP_SESSION_STRETCH_H
#define TP_SESSION_STRETCH_H

#include <cstdint>
#include <vector>

#include "session.h"   // WarpPoint

namespace tp {
namespace session {

// `left` / `right` (right empty: mono) become `outFrames` frames, in place. `loop`: the end runs into the start, so the
// sound is made as if it went round, and the seam is as smooth as the file's own. False (nothing changed) when there is
// nothing to do it with: no samples, a length below one frame, or a change of more than 8 times either way.
// `warp` (Clip::warpPoints(), or null): the speed changes inside the clip as it says, and the pitch still does not.
bool stretchSamples(std::vector<float>* left, std::vector<float>* right, int rate, int64_t outFrames, bool loop,
                    const std::vector<WarpPoint>* warp = nullptr);

// The same for any number of channels of one length, through ONE stretcher. One or two channels are exactly
// stretchSamples.
bool stretchChannels(std::vector<std::vector<float>>* channels, int rate, int64_t outFrames, bool loop,
                     const std::vector<WarpPoint>* warp = nullptr);

// Stereo layers (left, right, left, right ...) at their real levels, stretched so that they add up to what their sum
// would be: the sum goes through the same stretcher as a guide, loud enough to decide every phase, and is thrown away.
bool stretchLayers(std::vector<std::vector<float>>* channels, int rate, int64_t outFrames, bool loop,
                   const std::vector<WarpPoint>* warp = nullptr);

// The warp alone, by speed: the clip keeps its length, and its pitch moves as much as the playing did. Quick.
void warpSamples(std::vector<float>* left, std::vector<float>* right, const std::vector<WarpPoint>& warp, bool loop);

}  // namespace session
}  // namespace tp
#endif
