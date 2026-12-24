// Hands an offline render the pads its song plays: rendered buffers, live engines and SoundFont presets, filled by the
// engine's own pad filler. Private to app/song.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "render.h"
#include "song/song.h"
#include "songfile.h"
#include "thunder/render.h"

namespace tp {

// Never fails for one pad: what could not be set up is a line in `warnings`. `tick` gets the fraction done before each
// pad, and may throw to stop.
void fillPads(thunder_render* handle, const SongFile& file, const thunder::Song& song, const RenderOptions& options,
              const std::function<void(double)>& tick, std::vector<std::string>* warnings, PadCache* cache = nullptr);

}  // namespace tp
