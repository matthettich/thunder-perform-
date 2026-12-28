// Rendered songs kept on disk, and the one background thread that makes them. A render is named by what went into it,
// so asking again for the same song costs a file read, and any change to the song or the engine makes a new one.
// The cache folder holds <key>.wav and <key>.json and belongs to one SongRenderer at a time.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "fit.h"
#include "render.h"
#include "stems.h"

namespace tp {

// Raise this when a change in app/song alters the sound or the length of a render, so old cached files are not reused.
constexpr int kRendererVersion = 5;

// 32 hex digits, the same on every platform, from the file's bytes, the engine commit, kRendererVersion and the options
// that change the result. Of a General MIDI font only its presence counts, not which one it is, and only for a file that
// has a SoundFont voice: every other song keeps its key whether the app has the font or not.
std::string songKey(std::string_view fileBytes, const RenderOptions& options);

// A FontReader over the file at `path`; null when there is no file there.
FontReader fontFileReader(const std::string& path);

// What is known about a render without making it again (see RenderResult and FitReport).
struct SongInfo {
  int sampleRate = 0;
  int64_t musicalFrames = 0;
  int64_t fileFrames = 0;
  double bpm = 0;
  double beats = 0;
  bool tempoChanges = false;
  bool cut = false;
  double peak = 0;
  std::string title;
  std::vector<std::string> warnings;
  std::vector<FitIssue> issues;
  // The song's own STEM groups (tracks.h), id and name. `stemsRead` false: not looked for, so nothing is known.
  bool stemsRead = false;
  std::vector<session::StemGroup> stemGroups;
};

struct CachedSong {
  std::string wavPath;
  SongInfo info;
};

// True when `folder` holds a whole render under `key`. A damaged or half-written one is a miss. A hit counts as a use
// for SongRenderer::prune.
bool findSong(const std::string& folder, const std::string& key, CachedSong* out);

// ---- Stems (decision 61) --------------------------------------------------------------------------------------------
// The layers of a song under one group list: <stemKey>.s<id>.wav and <stemKey>.rest.wav, 16-bit, and
// <stemKey>.stems.json, written last. The plain render keeps its own name.

// The plain render's key and the groups' ids, kinds and picked tracks. Names do not change the sound.
std::string stemsKey(const std::string& songKey, const std::vector<session::StemGroup>& groups);

// True when `folder` holds a whole set under `stemKey`; the layers come groups in id order, REST last. A hit is a use.
bool findStems(const std::string& folder, const std::string& stemKey, std::vector<session::StemLayer>* out);

// Makes the layers for a cache miss from the finished plain render: writes <prefix>.s<id>.wav and <prefix>.rest.wav
// and fills `layers` (file names are filled in by the cache). It may make other files that begin <prefix>.pass, and
// removes them. It runs on the worker. Tests pass their own.
using StemBuild = std::function<bool(const std::string& fileBytes, const RenderOptions& options,
                                     const std::vector<session::StemGroup>& groups, const std::string& plainWav,
                                     const std::string& prefix, const std::function<void(double)>& progress,
                                     const std::atomic<bool>* cancel, std::vector<session::StemLayer>* layers,
                                     std::string* error)>;

enum class SongStatus { Unknown, Waiting, Rendering, Ready, Failed, Cancelled };

struct SongState {
  SongStatus status = SongStatus::Unknown;   // Unknown: never asked for, or forgotten
  double progress = 0;                       // 0 to 1
  std::string key;                           // empty until the worker has read the file
  CachedSong song;                           // when Ready, and for a stem request as soon as `plainReady`
  bool plainReady = false;                   // the plain render is in `song`
  std::string stemKey;                       // of a stem request
  std::vector<session::StemLayer> layers;    // of a stem request, when Ready
  std::string message;                       // one sentence for the person, when Failed
};

// Makes the render for a cache miss: writes a float WAV at `outWav` and fills `info`. False with `error` when it
// cannot, or when `cancel` was set. It runs on the worker. Tests pass their own, so the queue needs no engine.
using SongBuild = std::function<bool(const std::string& fileBytes, const RenderOptions& options,
                                     const std::string& outWav, const std::function<void(double)>& progress,
                                     const std::atomic<bool>* cancel, SongInfo* info, std::string* error)>;

// One worker thread that renders one song at a time, in the order asked. Nothing calls back into the caller: the UI
// thread polls state(). The General MIDI font bytes in the options are not copied, so they must outlive the renderer.
class SongRenderer {
 public:
  using Id = uint64_t;   // never 0

  explicit SongRenderer(std::string folder);   // renders with the engine (cache_build.cpp)
  SongRenderer(std::string folder, SongBuild build, StemBuild stems = nullptr);
  SongRenderer(const SongRenderer&) = delete;
  SongRenderer& operator=(const SongRenderer&) = delete;
  ~SongRenderer();   // cancels what is running and waits for the worker

  Id requestFile(std::string path, const RenderOptions& options = RenderOptions());
  Id requestBytes(std::string fileBytes, const RenderOptions& options = RenderOptions());
  // The plain render first (made if it is not there, under its usual key), then its stems. state().plainReady says
  // when the plain one can be played; the status is Ready when the stems are in too. Progress runs over all passes.
  Id requestStemsFile(std::string path, const RenderOptions& options, std::vector<session::StemGroup> groups);
  Id requestStemsBytes(std::string fileBytes, const RenderOptions& options, std::vector<session::StemGroup> groups);
  SongState state(Id id) const;
  void cancel(Id id);   // a finished request is left as it is
  void forget(Id id);   // cancels, then drops the request

  // Removes renders, least recently used first, until the folder's renders take at most `maxBytes`, and clears away
  // half-written files. Never touches a key in `keep`, the one being made, one still reported Ready, or any file that
  // is not named like ours.
  void prune(uint64_t maxBytes, std::set<std::string> keep);

 private:
  struct Job {
    std::string path, bytes;   // one of the two; the worker's once queued
    bool fromFile = false;
    RenderOptions options;
    std::vector<session::StemGroup> groups;   // empty: the plain render only
    Id id = 0;
    std::atomic<bool> cancel{false};
    std::atomic<double> progress{0};
    SongState state;           // guarded by mutex_
  };
  struct Failure {
    Id upTo = 0;   // requests made before the failure share it; later ones try again
    std::string message;
  };

  Id enqueue(std::shared_ptr<Job> job);
  void cancelLocked(Job& job);
  void work();
  void handle(Job& job);
  bool make(Job& job, const std::string& key, double share, CachedSong* song);
  void makeStems(Job& job, const CachedSong& plain, const std::string& key, double done);
  void remember(Job& job, const std::string& key, const std::string& error);
  void ready(Job& job, const CachedSong& song);
  void fail(Job& job, const std::string& message);
  void hold(const std::string& key);   // prune leaves this one alone

  const std::string folder_;
  const SongBuild build_;
  const StemBuild stemBuild_;

  mutable std::mutex mutex_;   // the queue, the requests and their states
  std::condition_variable wake_;
  std::deque<std::shared_ptr<Job>> queue_;
  std::map<Id, std::shared_ptr<Job>> jobs_;
  std::shared_ptr<Job> running_;
  std::map<std::string, Failure> failures_;   // emptied when the queue runs dry
  Id lastId_ = 0;
  bool stop_ = false;

  std::mutex files_;   // publishing and pruning; taken before mutex_, never while holding it
  std::set<std::string> busy_;   // the keys being made or read, guarded by files_

  std::thread thread_;   // last: it uses all of the above
};

}  // namespace tp
