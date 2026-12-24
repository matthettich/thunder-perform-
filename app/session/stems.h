// A song clip's stems (docs/PHASE-5-PLAN.md, decision 61): which groups a clip asks for, the layers a render made of
// them, and each group's fader. Data only; app/song renders them and app/perform plays them.
#ifndef TP_SESSION_STEMS_H
#define TP_SESSION_STEMS_H

#include <cstdint>
#include <string>
#include <vector>

namespace tp {
namespace session {

constexpr int kMaxStemGroups = 8;                    // group ids are 1 .. 8
constexpr int kStemIds = kMaxStemGroups + 1;         // ... and 0 is REST, what no group holds
constexpr double kMaxStemLevel = 4.0;                // linear, the engine's ceiling
constexpr double kMaxStemCutHz = 48000.0;

struct StemGroup {
  // Tracks: a mask of the song's 32 tracks, picked here. Effect: the song's own STEM effect of this id (decision 63).
  enum class Kind { Tracks, Effect };
  std::string name;
  int id = 1;
  Kind kind = Kind::Tracks;
  uint32_t tracks = 0;   // bit 0 = the song's track 1. Effect: the tracks that hold the STEM, for names; a clip keeps none
};

// One layer of a finished render: a 16-bit stereo WAV whose sound is its samples times `scale`.
struct StemLayer {
  int id = 0;            // the group's; 0: REST
  std::string file;
  double scale = 1.0;
  bool silent = false;
};

struct StemFader {
  double level = 1.0;      // linear: 0 off, 1 as rendered
  double lowCutHz = 0.0;   // 0: off
  double highCutHz = 0.0;
  bool flat() const { return level == 1.0 && lowCutHz == 0.0 && highCutHz == 0.0; }
  bool operator==(const StemFader& o) const { return level == o.level && lowCutHz == o.lowCutHz && highCutHz == o.highCutHz; }
  bool operator!=(const StemFader& o) const { return !(*this == o); }
};

// At most 8 groups, ids 1 .. 8 and each once, all of one kind, a track group with a track in it.
inline bool validStemGroups(const std::vector<StemGroup>& groups) {
  if (groups.size() > (size_t)kMaxStemGroups) return false;
  unsigned seen = 0;
  for (const StemGroup& g : groups) {
    if (g.id < 1 || g.id > kMaxStemGroups || (seen >> g.id & 1u)) return false;
    if (g.kind != groups.front().kind || (g.kind == StemGroup::Kind::Tracks && !g.tracks)) return false;
    seen |= 1u << g.id;
  }
  return true;
}

}  // namespace session
}  // namespace tp
#endif
