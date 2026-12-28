// UNDO and unsaved work (decision 67): the history of the sets that were open, which clip is which in each, what SAVE
// would write against what it last wrote, the question before that is left, and the autosave. All on the window's thread.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>

#include "audiofile.h"
#include "ui.h"

namespace tp {
namespace ui {
namespace {

bool holds(const session::Set& set, int track, int clip) {
  for (int s = 0; s < set.sceneCount(); s++)
    if (set.clipAt(track, s) == clip) return true;
  return false;
}

double seconds() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

}  // namespace

// ---- which clip is which ----------------------------------------------------------------------------------------------

// A clip in an index no pad held is a new one, whatever was there before (Perform::freeClip gives indices out again).
void Ui::syncIds(const session::Set* before, const session::Set& after) {
  if (ids_.size() > after.clips.size()) ids_.resize(after.clips.size());
  for (size_t i = 0; i < after.clips.size(); i++) {
    if (i >= ids_.size()) ids_.push_back(nextId_++);
    else if (before && after.clipInUse((int)i) && !before->clipInUse((int)i)) ids_[i] = nextId_++;
  }
}

int Ui::clipOf(uint32_t id) const {
  for (size_t i = 0; i < ids_.size(); i++)
    if (ids_[i] == id) return (int)i;
  return -1;
}

uint32_t Ui::idOf(int clip) {
  if (clip >= (int)ids_.size()) syncIds(nullptr, perform_.set());
  return clip >= 0 && clip < (int)ids_.size() ? ids_[(size_t)clip] : 0;
}

void Ui::fold(uint32_t id, const std::function<void(session::Set*, int)>& f) {
  for (std::deque<Step>* list : {&undo_, &redo_})
    for (Step& step : *list)
      for (size_t i = 0; i < step.ids.size() && i < step.set.clips.size(); i++)
        if (step.ids[i] == id) {
          f(&step.set, (int)i);
          break;
        }
}

void Ui::resetHistory() {
  undo_.clear();
  redo_.clear();
  ids_.clear();
  syncIds(nullptr, perform_.set());
  stepKey_.clear();
  steps_ = savedSteps_ = 0;
}

// ---- undo and redo ----------------------------------------------------------------------------------------------------

bool Ui::travel(std::deque<Step>& from, std::deque<Step>& to, const char* said) {
  if (from.empty()) return false;
  closeGroups();
  syncIds(nullptr, perform_.set());
  session::Set current = perform_.liveSet();
  perform_.mixer().store(&current);
  session::Set next = from.back().set;
  std::vector<uint32_t> ids = from.back().ids;
  const std::string label = from.back().label;
  ids.resize(next.clips.size(), 0);
  next.midi = current.midi;   // the controller's map is not undone
  // The stem faders are live: they stay where they are for a clip that has stems on both sides.
  for (size_t i = 0; i < next.clips.size(); i++) {
    const int k = clipOf(ids[i]);
    if (k < 0 || k >= (int)current.clips.size() || current.clips[(size_t)k].stemGroups.empty() || next.clips[i].stemGroups.empty()) continue;
    for (int id = 0; id < session::kStemIds; id++) next.clips[i].faders[id] = current.clips[(size_t)k].faders[id];
  }

  // What a track plays, waits for or has in the headphones is known by its index: that index keeps its clip.
  std::vector<int> busy;
  const int had = perform_.set().trackCount();
  std::vector<int> playing((size_t)had, -1), queued((size_t)had, -1);
  for (int t = 0; t < had; t++) {
    playing[(size_t)t] = perform_.playingClip(t);
    if (perform_.trackQueued(t)) queued[(size_t)t] = perform_.queuedClip(t);
    for (int clip : {playing[(size_t)t], queued[(size_t)t]})
      if (clip >= 0) busy.push_back(clip);
  }
  if (perform_.cuedClip() >= 0) busy.push_back(perform_.cuedClip());
  const auto isBusy = [&busy](int i) { return std::find(busy.begin(), busy.end(), i) != busy.end(); };
  // `a` and `b` of the restored set trade places, and the pads with them.
  const auto swap = [&next, &ids](int a, int b) {
    std::swap(next.clips[(size_t)a], next.clips[(size_t)b]);
    std::swap(ids[(size_t)a], ids[(size_t)b]);
    for (session::Cell& c : next.cells) {
      if (c.kind != session::CellKind::Clip) continue;
      if (c.clip == a) c.clip = b;
      else if (c.clip == b) c.clip = a;
    }
  };
  const auto grow = [&next, &ids, this](int size) {
    while ((int)next.clips.size() < size) {
      next.clips.push_back(session::Clip());
      ids.push_back(nextId_++);
    }
  };
  for (int h : busy) {
    if (h >= (int)current.clips.size()) continue;
    const uint32_t id = ids_[(size_t)h];
    grow(h + 1);
    if (next.clipInUse(h) && ids[(size_t)h] == id) continue;
    int k = -1;   // the same clip, on a pad at another index there
    for (int i = 0; i < (int)next.clips.size() && k < 0; i++)
      if (i != h && ids[(size_t)i] == id && next.clipInUse(i)) k = i;
    if (k >= 0) {
      swap(h, k);
      continue;
    }
    if (next.clipInUse(h)) {   // another clip comes back into an index that is taken: it gets a free one
      int j = 0;
      while (j < (int)next.clips.size() && (next.clipInUse(j) || isBusy(j))) j++;
      if (j >= perform::kEnginePads) {
        error_ = "there is no free pad to put it back on: stop a track first";
        note("undo: " + error_);
        return false;
      }
      grow(j + 1);
      swap(h, j);
    }
    // No pad there has it: the clip stays at its index, as a cleared one does, until the track lets go.
    next.clips[(size_t)h] = current.clips[(size_t)h];
    ids[(size_t)h] = id;
  }

  const session::Set prior = perform_.set();
  std::string why;
  if (!perform_.editSet(next, &why)) {
    error_ = why.empty() ? "the edit was refused" : why;
    note("undo: " + error_);
    return false;
  }
  for (int i = 0; i < (int)next.clips.size() && i < perform::kEnginePads; i++)
    for (int id = 0; id < session::kStemIds; id++) perform_.setStemFader(i, id, next.clips[(size_t)i].faders[id]);
  // A clip that is gone from its track stops as a cleared one does.
  for (int t = 0; t < had && t < next.trackCount(); t++) {
    const int p = playing[(size_t)t], q = queued[(size_t)t];
    if (p >= 0 && holds(prior, t, p) && !holds(next, t, p) && !(q >= 0 && holds(next, t, q))) perform_.stopTrack(t, true);
  }
  if (perform_.cuedClip() >= 0 && !next.clipInUse(perform_.cuedClip())) perform_.stopCue();

  to.push_back({std::move(current), ids_, label});
  if (to.size() > kMaxUndo) to.pop_front();
  from.pop_back();
  ids_ = std::move(ids);
  steps_ += &from == &undo_ ? -1 : 1;
  stepKey_.clear();
  revision_++;
  error_.clear();
  note(said + label);

  // Renders are by index, and a clip that came back may have none.
  forgetStems();
  fileCheckFor_.clear();
  for (SongJob& job : songJobs_) job.clip = clipOf(job.of);
  const session::Set& open = perform_.set();
  for (int i = 0; i < (int)open.clips.size(); i++) {
    const session::Clip& clip = open.clips[(size_t)i];
    if (!clip.fromSong() || !open.clipInUse(i)) continue;
    bool asked = false;
    for (const SongJob& job : songJobs_) asked = asked || job.clip == i;
    if (asked) continue;
    if (clip.songKey.empty()) askSong(i, SongJob());
    else if (!clip.stemGroups.empty() && clip.layers.empty()) askStems(i);
  }
  return true;
}

// ---- unsaved work -----------------------------------------------------------------------------------------------------

session::Set Ui::writable() const {
  session::Set copy = perform_.liveSet();
  copy.bpm = perform_.bpm();
  perform_.mixer().store(&copy);
  return copy;
}

// The file's text with the clips in the order of their pads, so that where a clip is kept makes no difference.
std::string Ui::textOf(const session::Set& set) {
  session::Set out = set;
  out.clips.clear();
  std::vector<int> moved(set.clips.size(), -1);
  for (session::Cell& c : out.cells) {
    if (c.kind != session::CellKind::Clip || c.clip < 0 || (size_t)c.clip >= set.clips.size()) continue;
    if (moved[(size_t)c.clip] < 0) {
      moved[(size_t)c.clip] = (int)out.clips.size();
      out.clips.push_back(set.clips[(size_t)c.clip]);
    }
    c.clip = moved[(size_t)c.clip];
  }
  return session::toJson(out);
}

void Ui::markSaved() {
  savedText_ = textOf(writable());
  savedSteps_ = steps_;
  revision_++;
}

// What is moved without an edit: the mixer, the tempo and the stem faders.
uint64_t Ui::faderSignature() const {
  uint64_t h = 1469598103934665603ull;
  const auto add = [&h](double v) { h = (h ^ (uint64_t)std::hash<double>()(v)) * 1099511628211ull; };
  const session::MixerState& mix = perform_.mixer();
  for (int t = 0; t < mix.trackCount(); t++) {
    for (int v : {mix.volume(t), mix.pan(t), (int)mix.mute(t), (int)mix.solo(t), (int)mix.crossfaderAssign(t), mix.eq(t, 0), mix.eq(t, 1),
                  mix.eq(t, 2), mix.filter(t), mix.send(t, 0), mix.send(t, 1), mix.echo(t)})
      add(v);
  }
  add(mix.masterVolume());
  add(mix.crossfader());
  add((int)mix.crossfaderCurve());
  add(perform_.bpm());
  const session::Set& set = perform_.set();
  for (size_t i = 0; i < set.clips.size(); i++) {
    if (set.clips[i].stemGroups.empty()) continue;
    for (int id = 0; id < session::kStemIds; id++) {
      const session::StemFader f = perform_.stemFader((int)i, id);
      add(f.level);
      add(f.lowCutHz);
      add(f.highCutHz);
    }
  }
  return h;
}

// The set is written out and compared only when something moved; for the mark in the window, a few times a second at most
// while a fader is dragged.
bool Ui::checkUnsaved(bool throttled) {
  const uint64_t signature = faderSignature();
  if (revision_ == checkedRevision_) {
    if (signature == checkedSignature_) return unsavedNow_;
    if (throttled && seconds() - checkedAt_ < 0.2) return unsavedNow_;
  }
  checkedRevision_ = revision_;
  checkedSignature_ = signature;
  checkedAt_ = seconds();
  unsavedNow_ = textOf(writable()) != savedText_;
  return unsavedNow_;
}

// ---- the question -----------------------------------------------------------------------------------------------------

void Ui::requestOpen() {
  if (chooser_ && checkUnsaved(false)) {
    setMapping(false);
    closeGroups();
    ask_ = Ask::Open;
    return;
  }
  std::string why;   // a refusal lands in error_; a cancelled dialog says nothing
  openSet(&why);
}

bool Ui::askQuit() {
  if (quitting_) return true;
  if (!checkUnsaved(false)) {
    forgetAutosave();
    quitting_ = true;
    return true;
  }
  setMapping(false);
  closeGroups();
  ask_ = Ask::Quit;
  return false;
}

void Ui::answer(Answer what) {
  const Ask asked = ask_;
  if (asked == Ask::None) return;
  if (what == Answer::Cancel) {
    ask_ = Ask::None;
    return;
  }
  std::string why;
  if (what == Answer::Save && !save(&why)) return;   // cancelled, failed, or its dialog answers later: still asking
  ask_ = Ask::None;
  if (asked == Ask::Quit) {
    forgetAutosave();
    quitting_ = true;
    return;
  }
  openSet(&why);
}

// ---- the autosave -----------------------------------------------------------------------------------------------------

namespace {
std::string ownerFile(const std::string& autosave) { return autosave + ".of"; }   // the set's own file
}  // namespace

bool Ui::autosave(const std::string& path, std::string* error) const {
  session::Set copy = writable();
  if (session::setFolderFor(path) != setFolder_) {
    const auto full = [this](std::string* stored) {
      if (stored->empty()) return;
      std::error_code failed;
      const std::string file = session::resolveSetPath(setFolder_, *stored);
      const std::filesystem::path all = std::filesystem::absolute(std::filesystem::path(file), failed);
      *stored = failed ? file : all.generic_string();
    };
    for (session::Clip& clip : copy.clips) {
      full(&clip.audio);
      full(&clip.song);
    }
  }
  return session::saveSet(copy.compacted(), path, error);
}

void Ui::setAutosave(const std::string& path, double everySeconds) {
  autosavePath_ = path;
  autosaveEvery_ = everySeconds;
  autosavedAt_ = seconds();
}

void Ui::autosaveNow() {
  if (autosavePath_.empty() || quitting_ || !checkUnsaved(false)) return;
  std::string why;
  if (session::writeFileWhole(ownerFile(autosavePath_), setPath_, &why) && autosave(autosavePath_, &why)) autosaved_ = true;
  else note("autosave: " + why);
}

void Ui::forgetAutosave() {
  autosaved_ = false;
  if (autosavePath_.empty()) return;
  std::error_code ignored;
  std::filesystem::remove(std::filesystem::path(autosavePath_), ignored);
  std::filesystem::remove(std::filesystem::path(ownerFile(autosavePath_)), ignored);
}

bool Ui::restoreAutosave(std::string* error) {
  std::error_code failed;
  if (autosavePath_.empty() || !std::filesystem::exists(std::filesystem::path(autosavePath_), failed)) return false;
  std::string owner;
  if (std::FILE* f = std::fopen(ownerFile(autosavePath_).c_str(), "rb")) {
    char b[4096];
    owner.assign(b, std::fread(b, 1, sizeof b, f));
    std::fclose(f);
  }
  if (!restore(autosavePath_, owner, error)) return false;
  autosaved_ = true;
  note("set: brought back what was not saved");
  return true;
}

}  // namespace ui
}  // namespace tp
