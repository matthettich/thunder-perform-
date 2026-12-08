// Reading a clip's audio file, so a clip's length comes from the file instead of from a number someone typed into the
// set. Only the header is read: the chunks' sizes, no samples and no decode. Phase 1 plays a clip unwarped, so the
// launcher needs the file's own frame count and rate (decision 23's loop length, the gate's bar), and the engine's
// decode arrives with the engine's scheduled pad start (decision 19). A file this refuses is refused at import time,
// on the thread that chooses the file, never on the audio thread.
//
// A set stores a clip's file as `audio`, relative to the set's media folder (`media/<name>.wav`, decision 25);
// importClipAudio() keeps that shape. Nothing is copied: the set points at the file where it is.
#ifndef TP_SESSION_AUDIOFILE_H
#define TP_SESSION_AUDIOFILE_H

#include <cstdint>
#include <string>

#include "session.h"

namespace tp {
namespace session {

// What a WAV file says about itself. `frames` is sample frames at the file's own `rate`, which is what a clip stores:
// length in the device's frames is Clip::lengthFrames(), a rate conversion, not a tempo change.
struct AudioFileInfo {
  int64_t frames = 0;
  int rate = 0;
  int channels = 0;
  int bits = 0;
  bool floatSamples = false;

  double seconds() const { return rate > 0 ? (double)frames / (double)rate : 0.0; }
};

// The header of a WAV file. Understands uncompressed PCM (8, 16, 24, 32 bits) and IEEE float (32, 64 bits), including
// WAVE_FORMAT_EXTENSIBLE, and skips the chunks it does not need (LIST, fact, a junk chunk). Refuses compressed codecs,
// a streamed file that never wrote its data size, a file cut short, and a data chunk that is not whole frames — each
// with a reason, so the UI can say why a file did not import.
bool readAudioFileInfo(const std::string& path, AudioFileInfo* out, std::string* error = nullptr);

// The folder a .tpset lives in: `setFolderFor("/sets/night/show.tpset")` is `/sets/night`, forward slashes. This is
// what a set's stored audio paths are relative to. A path with no folder part answers "" (the set sits next to where
// the app happens to be started), and a bare drive letter keeps its slash ("C:/show.tpset" -> "C:/").
std::string setFolderFor(const std::string& setPath);

// The file a stored `audio` names, given the set's folder: `folder + '/' + stored`, unless `stored` is absolute
// (leading '/', a drive letter or a UNC share), in which case it is the file as stored. Forward slashes throughout.
std::string resolveSetPath(const std::string& setDir, const std::string& stored);

// The folder a set keeps its audio in, named in a clip's `audio` ("media/sweep.wav").
constexpr const char* kMediaFolder = "media";

// The path a set stores for `file`: relative to the set's folder when the file is inside it, with forward slashes;
// otherwise the file as given (an absolute path outside the set is kept rather than silently rewritten).
std::string setRelativePath(const std::string& setDir, const std::string& file);

// The import: `clip` takes the file's path (setRelativePath), its frame count and its rate. Reads the header before it
// writes anything, so a refused file leaves the clip as it was — no half-imported clip in a set that is then saved.
bool importClipAudio(Clip* clip, const std::string& setDir, const std::string& file, std::string* error = nullptr);

// Where a picker's copy of a file can land: `dir + '/' + name`, with "-2", "-3" ... before the extension when that name
// is already taken, so an import never writes over a file a clip already points at. `name` is reduced to its last path
// component first (a picker's display name must not be able to choose the folder), and an empty name, or one that is
// only dots, becomes "import.wav". Android's document picker copies the file it is given here (decision 29); the
// desktop dialogs import a file where it already is and do not use it.
std::string uniqueImportPath(const std::string& dir, const std::string& name);

}  // namespace session
}  // namespace tp
#endif
