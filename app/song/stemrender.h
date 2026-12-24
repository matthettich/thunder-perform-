// A song as stems (docs/PHASE-5-PLAN.md section 4): pass 0 is the song, pass n the song with groups 1 .. n silent,
// stem n is pass (n - 1) minus pass n, and REST is the last pass. A group of tracks is silenced by muting them; a group
// of the song's STEM effect by the engine, at the effect, with the song as it is (one kind for all of a list). So the layers add up to the song, whatever it does
// on its buses and master. It takes a render per group: never call it on the audio or UI thread.
#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include "render.h"
#include "songfile.h"
#include "stems.h"

namespace tp {

struct StemResult {
  bool ok = false;
  bool cancelled = false;
  std::string error;                        // one sentence, when not ok and not cancelled
  std::vector<session::StemLayer> layers;   // the groups in id order, REST last
  std::vector<double> passSeconds;          // how long each render took
};

// `file` with the tracks of `mask` (bit 0 = track 1) silent, and every other track heard or not as before: a mute is
// written in the mix, and solos, if the song has any, are written out as mutes (a solo would beat the mute). The song's
// own mute lanes only ever silence more. False when the song's text cannot be changed.
bool silenceTracks(const SongFile& file, uint32_t mask, SongFile* out);

// `plainWav` is the finished render of `file` with the same options: it is pass 0. Writes <prefix>.s<id>.wav and
// <prefix>.rest.wav (16-bit stereo, each as long as plainWav), by way of <prefix>.pass0.wav and .pass1.wav, which are
// removed. On failure or cancel nothing of this is left. Nothing is thrown.
StemResult renderStems(const SongFile& file, const RenderOptions& options, const std::vector<session::StemGroup>& groups,
                       const std::string& plainWav, const std::string& prefix,
                       const std::function<void(double)>& progress = nullptr,
                       const std::atomic<bool>* cancel = nullptr);

}  // namespace tp
