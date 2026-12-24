// See clip.h.
#include "clip.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <vector>

#include "audiofile.h"

namespace tp {
namespace {

namespace fs = std::filesystem;

constexpr size_t kSniffBytes = 4096;
constexpr double kMaxBpm = 1000;   // what a set's validator takes

bool sameBytes(const fs::path& a, const fs::path& b) {
  std::error_code failed;
  if (!fs::is_regular_file(b, failed)) return false;
  const uintmax_t size = fs::file_size(a, failed);
  if (failed || fs::file_size(b, failed) != size || failed) return false;
  std::ifstream left(a, std::ios::binary), right(b, std::ios::binary);
  std::vector<char> x(1 << 16), y(1 << 16);
  for (uintmax_t done = 0; done < size;) {
    const size_t want = static_cast<size_t>(std::min<uintmax_t>(x.size(), size - done));
    if (!left.read(x.data(), static_cast<std::streamsize>(want))) return false;
    if (!right.read(y.data(), static_cast<std::streamsize>(want))) return false;
    if (std::memcmp(x.data(), y.data(), want) != 0) return false;
    done += want;
  }
  return true;
}

bool says(const std::vector<std::string>& notes, const char* words) {
  for (const std::string& n : notes)
    if (n.find(words) != std::string::npos) return true;
  return false;
}

std::vector<std::string> notesFor(const SongInfo& info) {
  std::vector<std::string> notes;
  const auto add = [&notes](const std::string& text) {
    if (std::find(notes.begin(), notes.end(), text) == notes.end()) notes.push_back(text);
  };
  bool tempoSaid = false;
  for (const FitIssue& i : info.issues) {
    add(i.text);
    tempoSaid = tempoSaid || i.code == "tempo";
  }
  for (const std::string& w : info.warnings) add(w);
  if (info.tempoChanges && !tempoSaid) add("The song changes its own tempo, so it plays at its own speed.");
  if (info.cut && !says(notes, "was cut")) add("The song is longer than 20 minutes and is cut there.");
  return notes;
}

}  // namespace

bool looksLikeSong(const std::string& path) {
  try {
    std::error_code failed;
    if (!fs::is_regular_file(fs::path(path), failed)) return false;
    std::ifstream file(fs::path(path), std::ios::binary);
    char head[kSniffBytes];
    file.read(head, sizeof head);
    const size_t have = static_cast<size_t>(file.gcount());
    size_t at = have >= 3 && std::memcmp(head, "\xef\xbb\xbf", 3) == 0 ? 3 : 0;
    while (at < have && (head[at] == ' ' || head[at] == '\t' || head[at] == '\r' || head[at] == '\n')) at++;
    return at < have && head[at] == '{';
  } catch (...) {   // a name the platform cannot convert, or no memory
    return false;
  }
}

bool keepSong(const std::string& setFolder, const std::string& file, std::string* stored, std::string* error) {
  const auto bad = [error](const char* why) {
    if (error) *error = why;
    return false;
  };
  if (!stored) return bad("The song could not be kept.");
  try {
    const fs::path from(file);
    std::error_code failed;
    if (!fs::is_regular_file(from, failed)) return bad("The song file could not be found.");
    const uintmax_t size = fs::file_size(from, failed);
    if (failed) return bad("The song file could not be read.");
    if (size > kMaxSongFileBytes) return bad("The song file is too large.");

    const std::string asGiven = session::setRelativePath("", file);   // forward slashes only
    const std::string inside = session::setRelativePath(setFolder, file);
    if (setFolder.empty() || inside != asGiven) {
      *stored = inside;
    } else {
      const std::string media = session::setRelativePath("", setFolder + "/" + session::kMediaFolder);
      fs::create_directories(fs::path(media), failed);
      if (failed) return bad("The song could not be copied into the set's folder.");
      std::string to = media + "/" + asGiven.substr(asGiven.find_last_of('/') + 1);
      if (!sameBytes(from, fs::path(to))) {
        to = session::uniqueImportPath(media, asGiven);
        // Beside it first, so that a failure leaves no half file.
        const fs::path half(to + ".saving");
        fs::copy_file(from, half, fs::copy_options::overwrite_existing, failed);
        if (!failed) fs::rename(half, fs::path(to), failed);
        if (failed) {
          std::error_code ignored;
          fs::remove(half, ignored);
          return bad("The song could not be copied into the set's folder.");
        }
      }
      *stored = session::setRelativePath(setFolder, to);
    }
    if (error) error->clear();
    return true;
  } catch (...) {
    return bad("The song could not be kept.");
  }
}

void applySong(session::Clip* clip, const std::string& key, const CachedSong& song) {
  if (!clip) return;
  const SongInfo& info = song.info;
  const bool fresh = clip->songKey.empty() || clip->frames != info.fileFrames;
  if (clip->songKey != key) {   // the stems are of the old sound
    clip->stemKey.clear();
    clip->layers.clear();
  }
  clip->audio = song.wavPath;
  clip->songKey = key;
  clip->frames = info.fileFrames;
  clip->rate = info.sampleRate;
  clip->songNotes = notesFor(info);
  if (!fresh) return;
  clip->start = clip->end = 0;
  clip->warp.clear();
  clip->bpm = info.beats > 0 && info.bpm > 0 && info.bpm <= kMaxBpm ? info.bpm : 0.0;
  clip->sync = clip->bpm > 0;
  clip->keepPitch = false;
}

void applyStems(session::Clip* clip, const std::string& stemKey, const std::vector<session::StemLayer>& layers) {
  if (!clip) return;
  clip->stemKey = stemKey;
  clip->layers = layers;
}

bool followSongStems(session::Clip* clip, const std::vector<session::StemGroup>& song) {
  if (!clip || !clip->fromSong() || clip->stemsOff) return false;
  for (const session::StemGroup& g : clip->stemGroups)
    if (g.kind != session::StemGroup::Kind::Effect) return false;
  bool same = clip->stemGroups.size() == song.size(), changed = false;
  for (size_t i = 0; same && i < song.size(); i++) same = clip->stemGroups[i].id == song[i].id;
  if (same) {   // the layers stay; a name may be new
    for (size_t i = 0; i < song.size(); i++)
      if (clip->stemGroups[i].name != song[i].name) clip->stemGroups[i].name = song[i].name, changed = true;
  } else {
    if (!clip->setStemGroups(song)) return false;
    changed = true;
  }
  unsigned kept = song.empty() ? 0u : 1u;   // REST
  for (const session::StemGroup& g : song) kept |= 1u << g.id;
  for (int id = 0; id < session::kStemIds; id++)
    if (!(kept >> id & 1u) && !clip->faders[id].flat()) clip->faders[id] = session::StemFader(), changed = true;
  return changed;
}

}  // namespace tp
