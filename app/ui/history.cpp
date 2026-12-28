// UNDO and unsaved work (decision 67): the history of the sets that were open, which clip is which in each, what SAVE
// would write against what it last wrote, the question before that is left, and the autosave. All on the window's thread.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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
          step.text.clear();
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
  // The stem faders are live: they stay where they are for a clip that has the same song's stems on both sides, for each
  // group that both have (and REST). Another song's, or a group only one side has, is as the history has it.
  const auto has = [](const session::Clip& clip, int id) {
    bool found = id == 0;
    for (const session::StemGroup& g : clip.stemGroups) found = found || g.id == id;
    return found && !clip.stemGroups.empty();
  };
  for (size_t i = 0; i < next.clips.size(); i++) {
    const int k = clipOf(ids[i]);
    if (k < 0 || k >= (int)current.clips.size()) continue;
    const session::Clip &now = current.clips[(size_t)k], &then = next.clips[i];
    if (now.song != then.song && (now.songFrom.empty() || now.songFrom != then.songFrom)) continue;
    for (int id = 0; id < session::kStemIds; id++)
      if (has(current.clips[(size_t)k], id) && has(next.clips[i], id)) next.clips[i].faders[id] = current.clips[(size_t)k].faders[id];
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
        errorSerial_++, error_ = "there is no free pad to put it back on: stop a track first";
        tell(error_);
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
    errorSerial_++, error_ = why.empty() ? "the edit was refused" : why;
    note("undo: " + why);
    tell(error_);
    return false;
  }
  for (int i = 0; i < (int)next.clips.size() && i < perform::kEnginePads; i++)
    for (int id = 0; id < session::kStemIds; id++) perform_.setStemFader(i, id, next.clips[(size_t)i].faders[id]);
  // A clip that is gone from its track stops as a cleared one does.
  for (int t = 0; t < had && t < next.trackCount(); t++) {
    const int p = playing[(size_t)t];
    if (p >= 0 && holds(prior, t, p) && !holds(next, t, p)) perform_.stopTrack(t, true);   // a queued clip ends it first
  }
  if (perform_.cuedClip() >= 0 && !next.clipInUse(perform_.cuedClip())) perform_.stopCue();

  to.push_back({std::move(current), ids_, label, std::string()});
  if (to.size() > kMaxUndo) to.pop_front();
  from.pop_back();
  ids_ = std::move(ids);
  steps_ += &from == &undo_ ? -1 : 1;
  stepKey_.clear();
  revision_++;
  error_.clear();
  tell(said + label);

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
  if (revision_ == checkedRevision_ && signature == checkedSignature_) return unsavedNow_;
  // While a finger or the mouse drags, an edit is as frequent as a fader move.
  const bool dragging = ImGui::GetCurrentContext() && ImGui::IsMouseDown(0);
  if (throttled && seconds() - checkedAt_ < 0.2 && (revision_ == checkedRevision_ || dragging)) return unsavedNow_;
  checkedRevision_ = revision_;
  checkedSignature_ = signature;
  checkedAt_ = seconds();
  unsavedNow_ = textOf(writable()) != savedText_;
  return unsavedNow_;
}

// ---- the question -----------------------------------------------------------------------------------------------------

void Ui::requestOpen() {
  // Where OPEN replaces the one set file, a saved set is asked about too; the starter set nobody touched is not.
  if (chooser_ && (checkUnsaved(false) || (openReplaces_ && !setPath_.empty()))) {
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
  if (what == Answer::Save) {
    if (!save(&why)) return;   // cancelled, failed, or its dialog answers later: still asking
    if (openReplaces_ && asked == Ask::Open) {
      keepCopy();
      return;
    }
  }
  if (asked == Ask::Quit) {
    ask_ = Ask::None;
    forgetAutosave();
    quitting_ = true;
    return;
  }
  openAsked();
}

void Ui::openAsked() {
  ask_ = Ask::None;
  std::string why;
  openSet(&why);
}

namespace {
// The set's name as a file's: nothing a file system refuses, and nothing Java's strings cannot take as it is.
std::string copyName(const std::string& name) {
  std::string out;
  for (size_t i = 0; i < name.size() && out.size() < 80;) {
    const unsigned char c = (unsigned char)name[i];
    const size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 0;
    bool whole = n > 0 && i + n <= name.size();
    for (size_t k = 1; whole && k < n; k++) whole = ((unsigned char)name[i + k] >> 6) == 2;
    if (!whole) {
      i++;
      continue;
    }
    if (n > 1) out.append(name, i, n);
    else if (c >= 0x20 && c != 0x7f) out += std::strchr("/\\:*?\"<>|", c) ? '-' : (char)c;
    i += n;
  }
  while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
  while (!out.empty() && (out.front() == ' ' || out.front() == '.')) out.erase(out.begin());
  return (out.empty() ? std::string("performance") : out) + ".tpset";
}
}  // namespace

void Ui::keepCopy() {
  FileRequest request;
  request.purpose = FilePurpose::KeepSet;
  request.title = "Keep a copy of the set";
  request.suggested = copyName(perform_.set().name);
  request.folder = setFolder_;
  request.source = setPath_;
  std::string path, why;
  if (chooser_(chooserUser_, request, &path, &why)) openAsked();
  else if (!why.empty()) failSet(why, nullptr);   // and a shell that answers later does so through filePicked
}

// ---- the autosave -----------------------------------------------------------------------------------------------------

namespace {
std::string ownerFile(const std::string& autosave) { return autosave + ".of"; }   // the set's own file
// "autosave.tpset" and "-old": "autosave-old.tpset".
std::string named(const std::string& path, const std::string& suffix) {
  const size_t dot = path.rfind(".tpset");
  return dot == std::string::npos ? path + suffix : path.substr(0, dot) + suffix + path.substr(dot);
}
bool there(const std::string& path) {
  std::error_code failed;
  return std::filesystem::exists(std::filesystem::path(path), failed);
}
bool renamed(const std::string& from, const std::string& to) {
  std::error_code failed;
  std::filesystem::rename(std::filesystem::path(from), std::filesystem::path(to), failed);
  return !failed;
}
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

// The first instance has the name asked for; one started beside it has "-2", and so on: none touches another's.
void Ui::setAutosave(const std::string& path, double everySeconds) {
  autosaveLock_.release();
  autosavePath_.clear();
  autosaved_ = trying_ = false;
  autosaveBase_ = path;
  for (int n = 1; n <= 8 && !path.empty() && autosavePath_.empty(); n++) {
    const std::string mine = n == 1 ? path : named(path, "-" + std::to_string(n));
    if (autosaveLock_.take(mine + ".lock")) autosavePath_ = mine;
  }
  autosaveEvery_ = everySeconds;
  autosavedAt_ = seconds();
}

std::string Ui::keepAside(const std::string& file, const std::string& of) {
  for (int n = 1; n < 1000; n++) {
    const std::string to = named(autosaveBase_, n == 1 ? std::string("-old") : "-old" + std::to_string(n));
    if (there(to)) continue;
    if (!renamed(file, to)) break;
    std::error_code ignored;
    std::filesystem::copy_file(ownerFile(of), ownerFile(to), ignored);
    return to;
  }
  return std::string();
}

// The news at the start, or of a file that was moved: pump() says it, so that what is opened meanwhile does not cover it.
// The folder is named, not offered: on a phone OPEN does not reach it.
void Ui::sayAtStart(const std::string& text) { startNote_ += (startNote_.empty() ? "" : "; ") + text; }

namespace {
std::string keptAs(const std::string& to) {
  const std::filesystem::path p(to);
  return p.filename().string() + " in " + p.parent_path().string();
}
}  // namespace

void Ui::settleTrying() {
  if (trying_ && renamed(named(autosavePath_, ".trying"), autosavePath_)) trying_ = false;
}

void Ui::tickTrying() {
  if (!trying_ || !started_) return;
  if (settleAt_ <= 0.0) settleAt_ = seconds() + 2.0;
  else if (++settleFrames_ >= 30 && seconds() >= settleAt_) settleTrying();
}

// Said as an error when it starts to fail, and again only if something cleared it: not at every try.
void Ui::autosaveWrong(const std::string& why) {
  if (std::exchange(autosaveFailed_, true) && !error_.empty()) return;
  errorSerial_++, error_ = why;
  say(why);
}

void Ui::autosaveNow() {
  settleTrying();
  if (autosavePath_.empty() || quitting_ || !checkUnsaved(false)) return;
  // A file this run neither wrote nor brought back is someone's work: it is moved away, never written over.
  if (!autosaved_ && there(autosavePath_)) {
    const std::string to = keepAside(autosavePath_, autosavePath_);
    if (to.empty()) {
      autosaveWrong("unsaved work is not being kept: an older copy is in the way");
      return;
    }
    sayAtStart("older unsaved work was not written over: it is " + keptAs(to));
  }
  std::string why;
  if (session::writeFileWhole(ownerFile(autosavePath_), setPath_, &why) && autosave(autosavePath_, &why)) {
    autosaved_ = true;
    if (std::exchange(autosaveFailed_, false) && error_.rfind("unsaved work ", 0) == 0) error_.clear();
  } else {
    note("autosave: " + why);
    autosaveWrong("unsaved work could not be kept: press SAVE");
  }
}

void Ui::forgetAutosave() {
  settleTrying();
  if (!autosaved_) return;
  autosaved_ = false;
  std::error_code ignored;
  if (trying_) std::filesystem::remove(std::filesystem::path(named(autosavePath_, ".trying")), ignored);   // the rename failed
  trying_ = false;
  std::filesystem::remove(std::filesystem::path(autosavePath_), ignored);
  std::filesystem::remove(std::filesystem::path(ownerFile(autosavePath_)), ignored);
}

// "-2" and up whose lock is free were left by instances that did not end by themselves. The first one found takes the
// place of a missing first file; the others are kept aside.
void Ui::gatherOthers() {
  if (autosavePath_ != autosaveBase_) return;   // only the first instance speaks for them
  for (int n = 2; n <= 8; n++) {
    const std::string other = named(autosaveBase_, "-" + std::to_string(n)), trying = named(other, ".trying");
    if (!there(other) && !there(trying)) continue;
    FileLock lock;
    if (!lock.take(other + ".lock")) continue;   // it is running
    std::error_code ignored;
    if (there(trying)) {
      if (const std::string to = keepAside(trying, other); !to.empty()) sayAtStart("unsaved work did not open last time; it is " + keptAs(to));
    }
    if (there(other)) {
      if (!there(autosavePath_) && renamed(other, autosavePath_)) {
        std::filesystem::remove(std::filesystem::path(ownerFile(autosavePath_)), ignored);
        renamed(ownerFile(other), ownerFile(autosavePath_));
        continue;
      }
      const std::string to = keepAside(other, other);
      if (to.empty()) continue;
      sayAtStart("another window's unsaved work is " + keptAs(to));
    }
    std::filesystem::remove(std::filesystem::path(ownerFile(other)), ignored);
  }
}

bool Ui::restoreAutosave(std::string* error, const std::string* setFile) {
  if (autosavePath_.empty()) return false;
  // It goes by another name while it is read and first played: an app that dies of it does not try again at every start.
  const std::string trying = named(autosavePath_, ".trying");
  if (there(trying)) {
    if (const std::string to = keepAside(trying, autosavePath_); !to.empty()) sayAtStart("unsaved work did not open last time; it is " + keptAs(to));
  }
  gatherOthers();
  if (!there(autosavePath_)) return false;
  std::string owner;
  if (setFile) {
    owner = *setFile;
  } else if (std::FILE* f = std::fopen(ownerFile(autosavePath_).c_str(), "rb")) {
    char b[4096];
    owner.assign(b, std::fread(b, 1, sizeof b, f));
    std::fclose(f);
  }
  const bool moved = renamed(autosavePath_, trying);
  const std::string from = moved ? trying : autosavePath_;
  if (!restore(from, owner, error)) {
    if (const std::string to = keepAside(from, autosavePath_); !to.empty()) sayAtStart("unsaved work would not open; it is " + keptAs(to));
    return false;
  }
  trying_ = moved;
  settleAt_ = 0.0;
  settleFrames_ = 0;
  autosaved_ = true;
  say("brought back what was not saved");
  return true;
}

}  // namespace ui
}  // namespace tp
