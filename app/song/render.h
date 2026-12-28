// A Thunder Plus song rendered to one stereo WAV that loops as a clip: exactly as long as the song's steps, with what
// still sounds after the last one folded onto the start. It takes seconds: never call it on the audio or UI thread.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "songfile.h"

namespace tp {

// Reads the General MIDI SoundFont (thunder-plus/sounds/FluidR3Mono_GM.sf3, which each shell ships with the app).
// Empty when it cannot. Called on the thread that renders, and only for a song with a note that needs it.
using FontReader = std::function<std::vector<uint8_t>()>;

struct RenderOptions {
  int sampleRate = 48000;              // 8000 to 192000
  const uint8_t* gmFont = nullptr;     // the General MIDI SoundFont's bytes, when the caller has them
  size_t gmFontBytes = 0;
  FontReader gmFontRead;               // ... or how to read them when a song needs them; null: there is no font
  double maxSeconds = 1200;            // a longer song is cut here (and no longer than 1200, as Thunder Plus)
  uint32_t seed = 1;                   // chance and random commands: the same seed gives the same file
  bool foldTail = true;                // false: the tail stays at the end of the file, after musicalFrames
};

struct RenderResult {
  bool ok = false;
  bool cancelled = false;
  std::string error;                   // one sentence for the person, when not ok and not cancelled
  std::vector<std::string> warnings;   // what is missing from the sound, in words for a musician
  int sampleRate = 0;
  int64_t musicalFrames = 0;           // the loop's length
  int64_t fileFrames = 0;              // the same when the tail is folded
  double bpm = 0;
  double beats = 0;                    // the whole song; 0 when bpm cannot describe it (tempo changes, or cut)
  bool tempoChanges = false;
  bool cut = false;                    // the song is longer than maxSeconds
  float peak = 0;                      // may be above 1: the file is float and is not normalised
};

// The pads of one song, kept from one render to the next so that the passes of a stem render make them once. For one
// song and one set of options only (pads.h).
struct PadCache;
std::shared_ptr<PadCache> makePadCache();

// Writes `outPath` through `outPath`.part. On failure or cancel neither is left behind (an earlier file at `outPath`
// stays). `progress` gets 0 to 1, never going back. Nothing is thrown.
// `stemSilence`: bit g-1 = every STEM effect of the song's group g puts out silence (stemrender.h's passes only: it is
// no part of the options, so a render kept by its key can never be one of these).
RenderResult renderSong(const SongFile& file, const RenderOptions& options, const std::string& outPath,
                        const std::function<void(double)>& progress = nullptr,
                        const std::atomic<bool>* cancel = nullptr, PadCache* pads = nullptr, uint32_t stemSilence = 0);

}  // namespace tp
