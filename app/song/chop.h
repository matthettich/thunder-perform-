// The chop data of a pad that a sliced or synced instrument plays: what the sequencer cannot work out from the song, so
// the host hands it to the render (thunder_render_set_pad_chop and _hits). Ported number for number from
// thunder-plus/index.html (loopSecs, findHits); tools/chop-reference.mjs runs the originals.
//
// Both read the page's `cache[pad].data`: the pad as rendered, with its pad effects, at the playing rate, the left
// channel of a stereo one. That is the first `frames` floats of the pad filler's block, at the render's rate.
#pragma once

#include <cstddef>
#include <string_view>
#include <vector>

namespace tp {

// The pad's loop length in seconds: its first sample layer's (from the layer's start, at its pitch) when it has one,
// else the whole pad's. `voiceJson` is the kit's voice.
double loopSecs(std::string_view voiceJson, size_t frames, double sampleRate);

// Where the hits of the loop start, in seconds: at most `slices` points, sorted, the first at 0 among them.
std::vector<double> findHits(const float* data, size_t frames, double sampleRate, double loop, int slices);

}  // namespace tp
