// The phase 1 set model: a performance file (.tpset) — tempo, launch quantization, tracks, scenes, clips and the
// grid that binds them. It is the app's own data, above the engine: the engine is handed audio and a song later, and
// nothing here allocates on the audio thread.
//
// Phase 1 has audio clips without warping: a clip carries its file, its own rate and its frame count. Length in the
// device's frames is a conversion, not a tempo change (phase 2 adds stretch and the warp markers).
//
// The file is JSON, written by app/session/json.h. Unknown fields are ignored on load; the defaults are what an
// empty set has, so a set written by a later version still opens with everything it understood.
#ifndef TP_SESSION_SESSION_H
#define TP_SESSION_SESSION_H

#include <cstdint>
#include <string>
#include <vector>

#include "midi.h"
#include "stems.h"

namespace tp {
namespace session {

// The plan's launch quantization values, plus Inherit for a clip that follows the set's setting. `beats` is the
// grid in quarter notes, in 4/4: none = 0, a 1/16 = 0.25, a 1/8 = 0.5, a 1/4 = 1, a 1/2 = 2, a bar = 4.
enum class Quantize { Inherit = -1, None = 0, Sixteenth, Eighth, Quarter, Half, Bar1, Bar2, Bar4, Bar8 };

// A set's bounds, in one place: the engine's mixer has 32 tracks (mix.h, THUNDER_LIVE_TRACKS), and 256 scenes keeps a
// grid sensible. The launcher's fixed per-track arrays are sized by kMaxTracks too.
// Clamped by value. std::min and std::max hand references to temporaries around, and MSVC's optimiser read one after its
// place on the stack was used again (the crash in test_ui's step6). Where `lo` is over `hi`, `lo` wins.
template <class T>
inline T within(T v, T lo, T hi) {
  const T under = v > hi ? hi : v;
  return under < lo ? lo : under;
}

constexpr int kMaxTracks = 32;
constexpr int kMaxScenes = 256;

// A clip file's rate, in one place: the set's validator, the .tpset reader and clip import (audiofile.h) all refuse
// the same range, so a file cannot be imported into a clip that could not then be saved.
constexpr int kMinRate = 8000;
constexpr int kMaxRate = 384000;

const char* quantizeName(Quantize q);
bool parseQuantize(const std::string& text, Quantize* out);
double quantizeBeats(Quantize q);   // 0 for None and Inherit

enum class LaunchMode { Trigger, Gate, Toggle, Repeat };
const char* launchModeName(LaunchMode m);
bool parseLaunchMode(const std::string& text, LaunchMode* out);

enum class CrossfaderAssign { Off, A, B };
const char* crossfaderAssignName(CrossfaderAssign a);
bool parseCrossfaderAssign(const std::string& text, CrossfaderAssign* out);

enum class CrossfaderCurve { Smooth, ConstantPower, Sharp };
const char* crossfaderCurveName(CrossfaderCurve c);
bool parseCrossfaderCurve(const std::string& text, CrossfaderCurve* out);
// The gains of sides A and B at `position` (0 = A, 1 = B), each 0 .. 1.
void crossfaderGains(double position, CrossfaderCurve curve, double* a, double* b);

// The delay's times in beats: 1/4, a dotted 1/8, 1/8, 1/16.
inline constexpr double kEchoBeats[4] = {1.0, 0.75, 0.5, 0.25};

struct Track {
  std::string name;
  int volume = 224;          // the engine's mixer scale (mix.h: 0 .. 255, 224 = 0 dB)
  int pan = 128;             // 0 .. 255, 128 = centre
  bool mute = false;
  bool solo = false;
  CrossfaderAssign crossfader = CrossfaderAssign::Off;
  int eq[3] = {255, 255, 255};   // low, mid, high: 255 is flat, 0 takes the band out (decision 39)
  int sends[2] = {0, 0};         // how much delay and how much reverb is added, 0 .. 255
  int echo = 1;                  // the delay's time: an index into kEchoBeats
  int filter = 0;                // -1000 .. 1000: 0 off, below a low-pass closing, above a high-pass opening
};

struct Scene {
  std::string name;
  std::string color = "#6b7280";
};

// A place in a file whose beat is known: `frame` of the file is beat `beat` (counted from anywhere).
struct WarpMarker {
  int64_t frame = 0;
  double beat = 0.0;
};
// A place in a warped clip: `out`, 0 .. 1 of its length, plays what the file has `in` frames after the clip's start.
struct WarpPoint {
  double out = 0.0;
  double in = 0.0;
};

struct Clip {
  std::string name;
  std::string color = "#ffb020";
  std::string audio;         // the file, relative to the set's media folder ("media/sweep.wav"; empty until imported)
  int64_t frames = 0;        // frames in the file, at `rate`
  int rate = 48000;          // the file's own rate
  int64_t start = 0;         // the part of the file that is the clip, in the file's frames: from `start` ...
  int64_t end = 0;           // ... up to `end`; 0: to the file's end
  double gainDb = 0.0;
  Quantize quantize = Quantize::Inherit;   // per-clip override (plan section 4)
  LaunchMode mode = LaunchMode::Trigger;
  bool legato = false;
  double bpm = 0.0;          // the file's own tempo; 0: not known
  bool sync = false;         // follow the set's tempo (by speed, so by pitch too: decision 36); needs `bpm`
  bool keepPitch = false;    // with `sync`: stretched to the tempo and not sped up to it (decision 38)
  bool loop = true;          // a playing clip restarts at its own length (decision 23); off: it plays once, to its end
  // A Thunder Plus song as a clip (app/song/clip.h): `audio` is then a render of `song`.
  std::string song;          // the project it is rendered from, stored as `audio` is; empty: an ordinary audio clip
  // A hash of which file `song` was picked from (its full path, or the shell's name for it): the same again, the same song.
  std::string songFrom;
  std::string songKey;       // which render `audio` is (app/song/cache.h songKey)
  std::vector<std::string> songNotes;   // what the render leaves out, in words for a musician
  static constexpr size_t kMaxSongNotes = 256, kMaxSongNoteBytes = 400;   // the reader cuts to these
  bool fromSong() const { return !song.empty(); }

  // Stems of a song clip (stems.h). `stemGroups` is what is asked for; `layers` is the render `stemKey` names, the groups
  // in id order and REST last (none: the clip plays as one file). The faders are by group id and outlive a new render.
  std::vector<StemGroup> stemGroups;
  bool stemsOff = false;   // CLEAR was used: the song's STEM groups are not put on this clip by themselves (decision 63)
  std::string stemKey;
  std::vector<StemLayer> layers;
  StemFader faders[kStemIds];
  // False, changing nothing, for a list validStemGroups() refuses or a clip that is not a song. Any change drops the
  // layers: they are of the old groups.
  bool setStemGroups(std::vector<StemGroup> groups);
  void clearStems();   // groups, layers and faders

  int64_t regionEnd() const { return end > 0 && end < frames ? end : frames; }
  int64_t regionFrames() const { return regionEnd() > start ? regionEnd() - start : 0; }
  // Sets the part, kept inside the file and at least kMinRegion frames long.
  static constexpr int64_t kMinRegion = 256;
  void setRegion(int64_t from, int64_t to);

  // Warp (decision 46): with two markers or more, the file's own beats are evened out inside the clip, which keeps its
  // length. `bpm` is then the average of the part, and everything else treats the clip as one with a steady tempo.
  std::vector<WarpMarker> warp;
  static constexpr size_t kMaxWarp = 8192;
  bool warped() const { return warp.size() >= 2 && regionFrames() > 0; }
  double beatAt(double frame) const;    // of the file, by the markers; past the outer ones at their neighbours' speed
  double frameAt(double beat) const;
  void rewarp();                        // `bpm` after the part or a marker moved
  std::vector<WarpPoint> warpPoints() const;   // from (0, 0) to (1, regionFrames()), rising in both

  // The clip's length in the device's frames (no warping: a rate conversion only). 0 when it has no audio.
  int64_t lengthFrames(int deviceRate) const;
  // The clip's length in beats at its own tempo, a whole number when it is within a fiftieth of one. 0: tempo unknown.
  double beats() const;
  // beats() for a clip that follows the set's tempo, 0 for one that plays at its own speed.
  bool stretched() const { return keepPitch && syncedBeats() > 0.0; }
  double syncedBeats() const { return sync ? beats() : 0.0; }
};

enum class CellKind { Empty, Clip, Stop };

struct Cell {
  CellKind kind = CellKind::Empty;
  int clip = -1;             // index into Set::clips for CellKind::Clip
};

struct Set {
  std::string name = "Untitled";
  double bpm = 120.0;
  Quantize quantize = Quantize::Bar1;
  std::vector<Track> tracks;
  std::vector<Scene> scenes;
  std::vector<Clip> clips;
  std::vector<Cell> cells;   // tracks x scenes, row per track (track * scenes + scene)
  int masterVolume = 224;
  double crossfader = 0.0;   // 0 = side A, 1 = side B
  CrossfaderCurve crossfaderCurve = CrossfaderCurve::ConstantPower;
  std::vector<MidiBinding> midi;   // what a controller moves, one binding to a control (decision 47)

  // A new empty set: 8 tracks (the plan's phone grid) and 8 scenes (its unfolded 8x8), every cell empty.
  void reset(int trackCount = 8, int sceneCount = 8);

  bool valid(std::string* error = nullptr) const;

  int trackCount() const { return (int)tracks.size(); }
  int sceneCount() const { return (int)scenes.size(); }
  bool inGrid(int track, int scene) const;

  const Cell& cell(int track, int scene) const;   // an out-of-range read is Empty
  void setCell(int track, int scene, Cell cell);
  int clipAt(int track, int scene) const;          // -1 unless the cell holds a clip
  void setStopCell(int track, int scene);

  int addClip(int track, int scene, Clip clip);    // returns the clip's index, or -1 if the cell is out of range
  const Clip* clip(int index) const;
  Clip* clip(int index);

  // The grid at another size, every cell that still fits where it was. New tracks and scenes get default names.
  void resizeGrid(int trackCount, int sceneCount);
  bool clipInUse(int index) const;   // some cell holds it
  // A copy without the clips no cell holds (a cleared cell leaves its clip behind, because a clip's index must not
  // change while the set plays). For the file.
  Set compacted() const;

  // The quantize a clip launches with: its own, or the set's when it inherits.
  Quantize effectiveQuantize(int clipIndex) const;
};

// The set the app opens: four tracks and four scenes of named clips, so the grid has something to press before clip
// import lands (and a shot of the app shows the launcher, not an empty grid). The clips have no audio file yet —
// `audio` is empty — and `frames` is one bar at 120 BPM and 48 kHz, a nominal length the scheduler can loop and stop
// at until a real file sets it. The fourth scene is each track's stop cell.
Set starterSet();

// Written beside the file and then put in its place, so a failure leaves the file that was there (decision 45).
bool writeFileWhole(const std::string& path, const std::string& text, std::string* error);

// The file: {"format":"thunder-perform-set","version":1,...}. Reading accepts a bare object with the same fields;
// an unknown format or a newer major version is refused with a reason.
//
// toJson returns "" for a set that valid() refuses: JSON has no nan and no inf, so a non-finite tempo, crossfader or
// gain would be written as a literal fromJson cannot read. valid() runs first, which is why the writer's own guard is
// a check of its input and not a second validation pass. A caller that writes the text itself must check for "":
// saveSet does, before it touches the file (the session core's review, finding 3).
std::string toJson(const Set& set);
bool fromJson(const std::string& text, Set* out, std::string* error = nullptr);
// Writes the set. A set that valid() refuses is refused here too, before the file is touched: writing it would put a
// non-finite tempo, crossfader or gain on disk as nan/inf, and JSON has no such literal, so the file could never be
// read back. A refused save never creates or truncates the file.
bool saveSet(const Set& set, const std::string& path, std::string* error = nullptr);
bool loadSet(const std::string& path, Set* out, std::string* error = nullptr);

}  // namespace session
}  // namespace tp
#endif
