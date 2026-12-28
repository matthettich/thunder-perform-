// The performance layer: see perform.h for the contract. This file is small on purpose — the timing is the
// session's (app/session) and the audio is the host's (app/host); what happens here is the order of the three calls
// per block and the one place an event becomes an engine pad start.
#include "perform.h"

#include <algorithm>
#include <chrono>
#include <cstdio>

#include "audiofile.h"   // setFolderFor: a stored clip path resolves against the set's folder

namespace tp {
namespace perform {
namespace {

constexpr uint32_t kRingMask = (uint32_t)(Perform::kPadRing - 1);
static_assert((Perform::kPadRing & kRingMask) == 0, "the pad ring must be a power of two");

}  // namespace

Perform::Perform(HostCore& host, session::Set set, PadOutput* pads)
    : host_(host), transport_(), launcher_(set), enginePads_(host), wantedBpm_(set.bpm) {
  // The app's pad output is the engine (decision 19): a launch starts a pad on its frame. A shell or a test may hand
  // over another one instead (the tests' recorder), and the engine is then never made.
  if (pads) pads_ = pads;
  else pads_ = &enginePads_;
  enginePads_.setMixer(&mixer_);   // the mixer band's faders are the engine's strips
  // A rate and a tempo to be usable before the first block; play() anchors the clock to the device's real rate.
  transport_.init(48000, set.bpm);
  mixer_.load(launcher_.set());   // the launcher holds the copy: the mixer takes the set's own fader positions
  takeStemFaders(launcher_.set(), nullptr);
  host_.setBlockSink(this);
  host_.setCueRender(&cue_);
}

Perform::~Perform() {
  // The sink is this object: the device is closed (which joins the audio thread) before the sink is taken away, so no
  // callback can be inside advanceBlock() when this destructor returns.
  host_.stop();
  host_.setBlockSink(nullptr);
  host_.setCueRender(nullptr);
}

// ---- the set -------------------------------------------------------------------------------------------------------

bool Perform::setSet(const session::Set& set, std::string* error) {
  // Read the rate before stop(): a stopped host reports 0. The new set is adopted with the audio stopped, because
  // Launcher::setSet copies the set and clears the queue, and the audio thread reads that copy.
  const int rate = host_.sampleRate() > 0 ? host_.sampleRate() : 48000;
  const bool wasRunning = host_.running();
  if (wasRunning) host_.stop();
  clockReady_.store(false, std::memory_order_release);
  pads_->allPadsStopped();
  enginePads_.dropTrackPeaks();
  cue_.stop();
  // A stopped engine never lets the old set's pads go, so they would take the new set's room: a fresh engine, at once, so
  // that a set opened with the audio off is loaded too.
  if (pads_ == &enginePads_ && enginePads_.ready()) {
    const int at = wasRunning ? rate : enginePads_.sampleRate();
    enginePads_.close();
    std::string why;
    if (!enginePads_.open(at, &why)) padError_ = why.empty() ? "the pad engine did not open" : why;
  }
  launcher_.setSet(set);
  mixer_.load(set);   // the new set's fader positions: its file is the truth a swap brings in
  takeStemFaders(set, nullptr);
  wantedBpm_ = set.bpm;
  transport_.init(rate, set.bpm);   // the grid starts again from zero: a new set is a new performance
  // The new set's clips go into the engine with the audio stopped, so the set is ready before its first block (and an
  // import is audible as soon as the grid restarts). With no engine yet it waits for play() to open one.
  padsStale_ = true;
  loadEnginePads();
  if (!wasRunning) return true;
  if (!host_.start(error)) return false;
  syncClock(set.bpm);   // the rate the device actually opened at, and a frame zero the host's frames() agree with
  return true;
}

bool Perform::editSet(const session::Set& set, std::string* error) {
  std::string why;
  if (!set.valid(&why)) {
    if (error) *error = why.empty() ? "the edited set is not valid" : why;
    return false;
  }
  // The samples first: the launcher only learns of a clip once the audio side has its pad, so its first launch is heard.
  padsStale_ = true;
  takeStemFaders(set, &launcher_.set());   // before the pads: they start with them
  if (loadEnginePads(set) && host_.running()) enginePads_.waitPadsAdopted();
  mixer_.resize(set);
  launcher_.updateSet(set);
  if (error) error->clear();
  return true;
}

void Perform::takeStemFaders(const session::Set& set, const session::Set* before) {
  for (int i = 0; i < kEnginePads; i++) {
    const session::Clip* clip = set.clip(i);
    const session::Clip* was = before ? before->clip(i) : nullptr;
    for (int id = 0; id < session::kStemIds; id++) {
      const session::StemFader want = clip ? clip->faders[id] : session::StemFader();
      // An edit leaves the live values alone unless it is about them, or the clip is another one now, or its stems were
      // taken away.
      const bool cleared = was && clip && clip->stemGroups.empty() && !was->stemGroups.empty();
      if (before && clip && was && !cleared && was->faders[id] == want && was->song == clip->song) continue;
      enginePads_.setStemFader(i, id, want);
    }
  }
}

bool Perform::moveTo(const session::Set& set, const std::string& folder, std::string* error) {
  const std::string before = std::exchange(mediaFolder_, folder);
  if (editSet(set, error)) return true;
  mediaFolder_ = before;
  return false;
}

int Perform::freeClip(const session::Set& set) const {
  for (int i = 0; i < (int)set.clips.size(); i++) {
    if (set.clipInUse(i)) continue;
    bool busy = false;
    for (int t = 0; t < session::kMaxTracks && !busy; t++) busy = playingClip(t) == i || queuedClip(t) == i;
    if (!busy) return i;
  }
  return (int)set.clips.size();
}

bool Perform::cue(int track, int scene, std::string* error) {
  const session::Set& open = set();
  const auto refuse = [error](const char* why) {
    if (error) *error = why;
    return false;
  };
  if (!open.inGrid(track, scene)) return refuse("cue: the slot is outside the grid");
  const session::Cell& cell = open.cell(track, scene);
  const session::Clip* clip = cell.kind == session::CellKind::Clip ? open.clip(cell.clip) : nullptr;
  if (!clip) return refuse("cue: that pad has no clip");
  if (cue_.clip() == cell.clip) {
    cue_.stop();
    return true;
  }
  if (clip->audio.empty()) return refuse("cue: the clip has no file");
  const CueOut out = host_.cueOut();
  if (out == CueOut::None || (out == CueOut::Outs34 && host_.outputChannels() < 4)) return refuse("cue: pick an output for it first");
  cue_.start(cell.clip, track, *clip, session::resolveSetPath(mediaFolder_, clip->audio), bpm());
  return true;
}

void Perform::collect() {
  cue_.collect(&cueError_);
  enginePads_.followEq(bpm());
  enginePads_.followStems();
  enginePads_.collect();
  const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
  const double tempo = bpm();
  if (tempo != stretchBpm_) {
    stretchBpm_ = tempo;
    stretchSince_ = now;
  }
  stretching_ = enginePads_.takeStretched([this](int clip) { launcher_.requestResync(clip); });
  if (now - stretchSince_ >= 0.2) enginePads_.stretchFor(launcher_.set(), mediaFolder_, tempo);
}

double Perform::tapTempo(double seconds) {
  const int rate = transport_.now().sampleRate;
  const double bpm = transport_.tap((int64_t)(seconds * (double)rate));
  if (bpm > 0.0) setBpm(bpm);
  return bpm;
}

double Perform::clipProgress(int track) const {
  const session::Clip* clip = launcher_.set().clip(launcher_.playingClip(track));
  const session::TimePoint now = transport_.now();
  int64_t length = clip ? clip->lengthFrames(now.sampleRate) : 0;
  if (clip && clip->syncedBeats() > 0.0) length = (int64_t)(clip->syncedBeats() * transport_.framesPerBeat());
  const int64_t origin = launcher_.playingOrigin(track);
  if (length <= 0 || origin < 0) return -1.0;
  const int64_t at = std::max<int64_t>(0, transport_.frame() - origin) % length;
  return (double)at / (double)length;
}

bool Perform::loadSet(const std::string& path, std::string* error) {
  session::Set loaded;
  if (!session::loadSet(path, &loaded, error)) return false;
  // The set's own folder is what its stored audio paths resolve against, and the clips load into the engine from it.
  mediaFolder_ = session::setFolderFor(path);
  return setSet(loaded, error);
}

void Perform::setFolder(std::string folder) {
  mediaFolder_ = std::move(folder);
  padsStale_ = true;   // the clips may resolve to different files now
  // The set's clips are read against the new folder: with the audio playing they must be adopted before a launch.
  if (loadEnginePads() && host_.running()) enginePads_.waitPadsAdopted();
}

session::Set Perform::liveSet() const {
  session::Set copy = launcher_.set();
  for (int i = 0; i < (int)copy.clips.size() && i < kEnginePads; i++)
    for (int id = 0; id < session::kStemIds; id++) copy.clips[(size_t)i].faders[id] = enginePads_.stemFader(i, id);
  return copy;
}

bool Perform::saveSet(const std::string& path, std::string* error) const {
  // The tempo the performance is at belongs in the file even if the set was loaded at another one, and so do the
  // fader positions: they are moved in Perform::mixer(), not in the launcher's copy of the set (decision 32).
  session::Set copy = liveSet();
  copy.bpm = transport_.bpm();
  mixer_.store(&copy);
  return session::saveSet(copy.compacted(), path, error);
}

// ---- transport -----------------------------------------------------------------------------------------------------

void Perform::syncClock(double bpm) {
  const int rate = host_.sampleRate() > 0 ? host_.sampleRate() : 48000;
  transport_.init(rate, bpm);
  // The engine the pads start on, at the device's rate. A refusal is counted by the pad output itself, never fatal:
  // the grid keeps its clock and the launches stay silent.
  if (pads_ == &enginePads_) {
    std::string why;
    if (!enginePads_.open(rate, &why)) {
      // The engine is made at one rate, and a resume that skipped hostStopped() is how it can differ: say why the pads
      // cannot reach this rate, and load the clips as soon as it does.
      padsStale_ = true;
      padError_ = why.empty() ? "the pad engine did not open" : why;
    }
  }
  const bool published = loadEnginePads();   // the first play opens the engine: the set's clips go in with it
  clockReady_.store(true, std::memory_order_release);
  // The pads went in with the clock anchored, so the audio side adopts them while the sink advances the transport: the
  // grid's first launch is then after the adoption (see waitPadsAdopted) and the two timelines stay one timeline.
  if (published && host_.running()) enginePads_.waitPadsAdopted();
}

bool Perform::loadEnginePads(const session::Set& set) {
  // Once per set and per engine: the engine's pads are staged on the control side and adopted as one snapshot, so this
  // can run with the audio playing (the first play opens the engine before it gets here). True when it published them,
  // which is when the caller must wait for the adoption before a launch can be queued (waitPadsAdopted).
  if (!padsStale_ || pads_ != &enginePads_ || !enginePads_.ready()) return false;
  padsStale_ = false;
  std::string why;
  const auto sounding = [this](int clip) {
    for (int t = 0; t < session::kMaxTracks; t++)
      if (playingClip(t) == clip || (trackQueued(t) && queuedClip(t) == clip)) return true;
    return false;
  };
  if (enginePads_.loadPads(set, mediaFolder_, &why, sounding)) padError_.clear();
  else padError_ = why.empty() ? "a clip's audio did not load" : why;
  return true;
}

bool Perform::play(std::string* error) {
  // A pad refused for room while the audio was off gets another try: what it was refused for may be freed once it runs.
  if ((!host_.running() || !clockReady_.load(std::memory_order_acquire)) && enginePads_.anyNoRoom()) padsStale_ = true;
  if (!host_.running()) {
    if (!host_.start(error)) return false;
    syncClock(wantedBpm_);   // frame 0 of the transport is frame 0 of the host's timeline
  } else if (!clockReady_.load(std::memory_order_acquire)) {
    syncClock(wantedBpm_);
  }
  transport_.start();   // a request: the grid goes back to zero at the top of the next block
  return true;
}

void Perform::stop() {
  transport_.stop();
  // Nothing fires while the transport is stopped, so whatever the engine has sounding would play on for ever.
  pads_->allPadsStopped();
}

void Perform::anchorClock(int sampleRate, double bpm) {
  const int rate = sampleRate > 0 ? sampleRate : 48000;
  transport_.init(rate, bpm);
  if (pads_ == &enginePads_) enginePads_.open(rate);
  loadEnginePads();
  wantedBpm_ = transport_.bpm();
  clockReady_.store(true, std::memory_order_release);
  transport_.start();
}

void Perform::hostStopped() {
  clockReady_.store(false, std::memory_order_release);
  pads_->allPadsStopped();
  // The device may come back at another rate and the engine cannot change its own (open() refuses): with the audio
  // stopped here, the engine is freed and the next play makes it again at whatever rate the device has, with the set's
  // clips loaded. A pause that keeps the engine would play the pads at the old rate.
  if (pads_ == &enginePads_) {
    enginePads_.close();
    padsStale_ = true;
  }
}

void Perform::setBpm(double bpm) {
  transport_.setBpm(bpm);   // the transport clamps to session::kMinBpm .. kMaxBpm
  wantedBpm_ = transport_.bpm();
}

// ---- the grid's presses --------------------------------------------------------------------------------------------

std::string Perform::deadClip(int clip) const {
  const session::Clip* c = pads_ == &enginePads_ ? set().clip(clip) : nullptr;
  if (!c || c->audio.empty()) return std::string();
  const std::string path = session::resolveSetPath(mediaFolder_, c->audio);
  const bool failed = enginePads_.failed(clip, path);
  if (failed && !enginePads_.noRoom(clip).empty() && !enginePads_.holds(clip, path)) return enginePads_.noRoom(clip);
  if (enginePads_.holds(clip, path)) return std::string();   // in the engine, whatever became of the file since
  FILE* f = std::fopen(path.c_str(), "rb");
  if (f) std::fclose(f);
  if (!f) return "its file is missing";
  return failed ? "its file did not load" : std::string();
}

int64_t Perform::press(int track, int scene, std::string* error, bool coming) {
  const session::Set& set = launcher_.set();
  if (!set.inGrid(track, scene)) {
    if (error) *error = "that cell is not in the grid";
    return -1;
  }
  const session::Cell cell = set.cell(track, scene);
  if (cell.kind == session::CellKind::Empty) {
    if (error) *error = "that cell is empty";
    return -1;
  }
  // A clip's index is its pad in the engine, which has kEnginePads of them. A press on a later clip would launch it
  // into silence: refuse it with the reason (the same one loadEnginePads() records for the whole set).
  if (cell.kind == session::CellKind::Clip && (cell.clip < 0 || cell.clip >= kEnginePads)) {
    if (error) {
      *error = "that clip is number " + std::to_string(cell.clip) + ": the engine has only " +
               std::to_string(kEnginePads) + " pads, so it cannot be heard";
    }
    return -1;
  }
  // Nor one whose file is not there or did not load: it would show as playing and be silent.
  const auto dead = [&] {
    const std::string why = cell.kind == session::CellKind::Clip && !coming ? deadClip(cell.clip) : std::string();
    if (!why.empty() && error) *error = set.clip(cell.clip)->name + " cannot play: " + why;
    return !why.empty();
  };
  if (dead()) return -1;
  // A press on a cell is a press on the clock: a grid whose pads wait for a separate play button feels broken, and
  // it is what a DJ expects. The press is timestamped just after, so its boundary is one on the new grid. A clock that
  // was anchored offline (anchorClock) is already running, so nothing is opened here.
  if (!clockReady_.load(std::memory_order_acquire)) {
    std::string why;
    if (!play(&why)) {
      if (error) *error = why.empty() ? "the audio did not start" : why;
      return -1;
    }
  } else if (!transport_.playing()) {
    transport_.start();
  }
  if (cell.kind == session::CellKind::Stop) return launcher_.requestStop(track, clockNow());
  if (dead()) return -1;   // the clock's start loads the pads: only now is a file known to be unreadable
  return launcher_.requestLaunch(track, scene, clockNow(), error);
}

void Perform::release(int track, int clip) { launcher_.release(track, clockNow(), clip); }

int64_t Perform::stopTrack(int track, bool forEdit) { return launcher_.requestStop(track, clockNow(), forEdit); }

void Perform::launchScene(int scene) { launcher_.requestScene(scene, clockNow()); }

// ---- the audio thread ----------------------------------------------------------------------------------------------

void Perform::advanceBlock(int64_t blockStart, int frames) {
  if (frames <= 0 || !clockReady_.load(std::memory_order_acquire)) return;
  // The clock is taken BEFORE the transport moves: that reading is the block's start, which is what the launcher's
  // press queue and its loop-restart check both assume (docs/ARCHITECTURE.md, "The session in the host").
  session::TimePoint now = transport_.now();
  if (now.frame != blockStart) {
    // The host restarted under the session — a device reopened, a resume that did not go through hostStopped(). Its
    // frames count from zero again, so the transport's must too: otherwise every launch from here on names a frame the
    // engine has already passed, and none of them are ever heard. Counted, because it is a mismatch and a test says it
    // should not happen; a clock that is ahead of the host is the case worth repairing, a clock behind it only lags.
    frameMismatches_.fetch_add(1, std::memory_order_relaxed);
    if (blockStart < now.frame) {
      const bool wasPlaying = transport_.playing();
      // Only the clock: this is the audio thread, and syncClock() opens the engine and reads files. The rate is the
      // transport's own (a device that came back at another rate goes through hostStopped() or setSet()).
      transport_.init(now.sampleRate, transport_.bpm());       // the transport starts again at frame 0
      if (blockStart > 0) transport_.advance(blockStart);     // and catches up to where the host already is
      if (wasPlaying) transport_.start();                     // the grid restarts with it, from its own zero
      now = transport_.now();
    } else {
      // The clock is BEHIND the host: the device rendered blocks before the clock was anchored (the first play opens
      // the engine, which takes a moment; a device that resumed without hostStopped() looks the same). Catch the
      // transport up to the block's frame — from this block on the two are one number again, so a launch's frame names
      // its host frame. Without it, every launch after a first play would name a frame the engine has already passed.
      transport_.advance(blockStart - now.frame);
      now = transport_.now();
    }
  }
  transport_.advance(frames);
  const int count = launcher_.advance(now, frames);
  if (now.frame != blockStart) frameMismatches_.fetch_add(1, std::memory_order_relaxed);
  const int cued = cue_.liveTrack();
  cue_.block(now, cued >= 0 && launcher_.playingClip(cued) == cue_.liveClip() ? launcher_.playingOrigin(cued) : -1);

  for (int i = 0; i < count; i++) {
    const session::Launcher::Event& e = launcher_.events()[i];
    PadEvent p;
    p.kind = e.kind;
    p.track = e.track;
    p.clip = e.clip;
    p.frame = e.frame;
    p.offset = e.offset;
    p.rate = e.rate;
    pushPad(p);
  }
}

void Perform::pushPad(const PadEvent& event) {
  // The one place a launch becomes something the engine is told. No allocation, no lock, no logging: this is the
  // device callback.
  pads_->padEvent(event);
  padsApplied_.fetch_add(1, std::memory_order_relaxed);

  const uint32_t head = padHead_.load(std::memory_order_relaxed);
  if (head - padTail_.load(std::memory_order_acquire) < (uint32_t)kPadRing) {
    padRing_[head & kRingMask] = event;
    padHead_.store(head + 1, std::memory_order_release);
  } else {
    // The UI is not draining (a hidden window, a long frame): the events it misses are counted, never waited for.
    padsDropped_.fetch_add(1, std::memory_order_relaxed);
  }
}

int Perform::drainPadEvents(PadEvent* out, int capacity) {
  if (!out || capacity <= 0) return 0;
  uint32_t tail = padTail_.load(std::memory_order_relaxed);
  const uint32_t head = padHead_.load(std::memory_order_acquire);
  int n = 0;
  while (tail != head && n < capacity) {
    out[n++] = padRing_[tail & kRingMask];
    tail++;
  }
  padTail_.store(tail, std::memory_order_release);
  return n;
}

}  // namespace perform
}  // namespace tp
