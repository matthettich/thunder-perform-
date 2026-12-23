// What a render of a song will leave out or play differently, found before rendering so the person can be told.
#pragma once

#include <string>
#include <vector>

#include "songfile.h"

namespace tp {

struct FitIssue {
  std::string code;   // stable, for the program
  std::string text;   // for a musician, naming pads, tracks and instruments by the numbers Thunder Plus shows
};

struct FitReport {
  bool canRender = true;      // false only when the song cannot be loaded at all
  bool tempoChanges = false;  // the song changes its own tempo, so one bpm does not describe the clip
  std::vector<FitIssue> issues;
};

struct FitOptions {
  bool gmFont = false;   // the renderer has the General MIDI SoundFont to hand
};

FitReport checkSong(const SongFile& file, const FitOptions& options = FitOptions());

}  // namespace tp
