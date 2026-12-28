// The UI's own test: the native window is built headlessly (ImGui with no renderer backend: the frames are built
// and thrown away) and driven the way a finger would drive it — the audio starts, the tone button toggles the engine's
// test tone, the tempo moves, the log fills, and a later section presses a pad with real mouse input: a position, a
// button down, a frame, a button up, a frame, aimed at the rectangle the UI says it drew (Ui::cellBox). That one is the
// grid's own click handling — the release of a gate clip stopping it — which calling Perform::press cannot prove. The
// last sections load a set from disk, import a WAV into the picked pad through a stand-in for the shell's file dialog,
// save it, and read the file back, which is the import surviving a restart. Two more press the
// mixer band (Ui::mixBox) and SAVE (Ui::saveBox) with the mouse and read the faders back from the file (decision 32).
// No display, no GPU, no window on CI.
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dbghelp.h>
#undef near
#undef far
#endif
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "host.h"
#include "session.h"
#include "imgui.h"
#include "transport.h"   // the session's tempo range: what the UI has to clamp to
#include "ui.h"
#include "midi_in.h"

namespace {

int failures = 0;

void check(bool ok, const std::string& what) {
  std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
  if (!ok) failures++;
}

// A stand-in for a shell's native dialog (Ui::setFileChooser): the Windows and macOS panels are compiled by CI, not
// here, so this proves the UI's half of the seam — what is asked for, what a cancel is, and where the answer goes.
struct FakeDialog {
  std::string next;          // the file the dialog answers with
  bool cancel = false;       // the person closed it
  std::string failure;       // the dialog itself failed
  int calls = 0;
  tp::ui::FilePurpose lastPurpose = tp::ui::FilePurpose::OpenAudio;
  std::string lastTitle;
  std::string lastSuggested;
  std::string lastFolder;
};

bool fakeDialog(void* user, const tp::ui::FileRequest& request, std::string* path, std::string* error) {
  FakeDialog* dialog = (FakeDialog*)user;
  dialog->calls++;
  dialog->lastPurpose = request.purpose;
  dialog->lastTitle = request.title;
  dialog->lastSuggested = request.suggested;
  dialog->lastFolder = request.folder;
  if (!dialog->failure.empty()) {
    if (error) *error = dialog->failure;
    return false;
  }
  if (dialog->cancel) return false;
  if (path) *path = dialog->next;
  return true;
}

void frame(tp::ui::Ui& ui, int count = 1) {
  ImGuiIO& io = ImGui::GetIO();
  for (int i = 0; i < count; i++) {
    io.DeltaTime = 1.0f / 60.0f;
    ImGui::NewFrame();
    ui.frame();
    ImGui::Render();
  }
}

// A real WAV on disk — 16-bit mono silence, 48000 frames a second — because the import path is the same one a user's
// file takes: a header is read, the clip takes the file's length, and a missing file is refused.
void writeWav(const std::string& path, int frames48k) {
  std::vector<unsigned char> v;
  auto put16 = [&v](unsigned x) { v.push_back((unsigned char)(x & 0xff)); v.push_back((unsigned char)((x >> 8) & 0xff)); };
  auto put32 = [&v](uint32_t x) { for (int i = 0; i < 4; i++) v.push_back((unsigned char)((x >> (8 * i)) & 0xff)); };
  auto tag = [&v](const char* t) { v.insert(v.end(), t, t + 4); };
  const uint32_t dataBytes = (uint32_t)(frames48k * 2);
  tag("RIFF");
  put32(36 + dataBytes);
  tag("WAVE");
  tag("fmt ");
  put32(16);
  put16(1);        // PCM
  put16(1);        // mono
  put32(48000);
  put32(48000 * 2);
  put16(2);
  put16(16);
  tag("data");
  put32(dataBytes);
  v.insert(v.end(), dataBytes, 0);
  std::FILE* f = std::fopen(path.c_str(), "wb");
  if (f) {
    std::fwrite(v.data(), 1, v.size(), f);
    std::fclose(f);
  }
}

}  // namespace

// ---- UNDO and unsaved work (decision 67) --------------------------------------------------------------------------------
namespace undo_tests {

using tp::ui::Ui;
using Box = tp::ui::Ui::Box;

// A loop of clicks, `bpm` exactly: a sound whose tempo is heard.
void writeClicks(const std::string& path, int beats, double bpm) {
  const int beat = (int)(48000.0 * 60.0 / bpm);
  writeWav(path, beats * beat);
  std::fstream f(path, std::ios::binary | std::ios::in | std::ios::out);
  f.seekp(44);
  for (int b = 0; b < beats; b++)
    for (int i = 0; i < beat; i++) {
      const float v = i < 2000 ? 0.8f * std::exp(-(float)i / 300.0f) * std::sin((float)i * (b % 4 ? 0.13f : 0.2f)) : 0.0f;
      const unsigned u = (unsigned)(int)std::lround(v * 32767.0f) & 0xffffu;
      f.put((char)(u & 255));
      f.put((char)(u >> 8));
    }
}

// The transport by hand (Perform::anchorClock): `seconds` of blocks.
void run(Ui& ui, double seconds) {
  for (int done = 0; done < (int)(seconds * 48000.0); done += 480) ui.perform().advanceBlock(ui.perform().frame(), 480);
  ui.pump();
}

bool heard(Ui& ui) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(30);
  while (ui.detecting() && std::chrono::steady_clock::now() < end) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    ui.pump();
  }
  return !ui.detecting();
}

const tp::session::Clip* at(Ui& ui, int t, int s) { return ui.perform().set().clip(ui.perform().set().clipAt(t, s)); }
std::string name(Ui& ui, int t, int s) { return at(ui, t, s) ? at(ui, t, s)->name : std::string(); }
std::string sounding(Ui& ui, int t) {
  const tp::session::Clip* c = ui.perform().set().clip(ui.perform().playingClip(t));
  return c ? c->name : std::string();
}

bool change(Ui& ui, const char* what, const std::function<void(tp::session::Set*)>& f) {
  return ui.edit([&](tp::session::Set* s, std::string*) { f(s); return true; }, what);
}

void clickAt(Ui& ui, const Box& box) {
  ImGuiIO& io = ImGui::GetIO();
  io.AddMousePosEvent((box.min.x + box.max.x) * 0.5f, (box.min.y + box.max.y) * 0.5f);
  frame(ui);
  io.AddMouseButtonEvent(0, true);
  frame(ui);
  io.AddMouseButtonEvent(0, false);
  frame(ui, 2);
}

void touch(Ui& ui, const Box& box) {
  ui.finger(5, Ui::Touch::Down, (box.min.x + box.max.x) * 0.5f, (box.min.y + box.max.y) * 0.5f);
  ui.finger(5, Ui::Touch::Up, 0.0f, 0.0f);
  frame(ui, 2);
}

void key(Ui& ui, ImGuiKey k, bool shift) {
  ImGuiIO& io = ImGui::GetIO();
  io.AddKeyEvent(ImGuiMod_Ctrl, true);
  io.AddKeyEvent(ImGuiMod_Shift, shift);
  io.AddKeyEvent(k, true);
  frame(ui, 2);
  io.AddKeyEvent(k, false);
  io.AddKeyEvent(ImGuiMod_Ctrl, false);
  io.AddKeyEvent(ImGuiMod_Shift, false);
  frame(ui, 2);
}

// A dialog that answers on a later frame, as the phone's does.
int asked = 0;
tp::ui::FilePurpose askedFor = tp::ui::FilePurpose::OpenAudio;
bool laterDialog(void*, const tp::ui::FileRequest& request, std::string*, std::string*) {
  asked++;
  askedFor = request.purpose;
  return false;
}

void all(const std::filesystem::path& root) {
  namespace fs = std::filesystem;
  using Answer = Ui::Answer;
  using Ask = Ui::Ask;
  const fs::path dir = root / "undo";
  fs::remove_all(dir);
  fs::create_directories(dir / "media");
  writeWav((dir / "media" / "a.wav").string(), 96000);
  writeWav((dir / "media" / "b.wav").string(), 48000);
  writeClicks((dir / "media" / "clicks.wav").string(), 8, 100.0);
  const std::string wavB = (dir / "media" / "b.wav").string(), clicks = (dir / "media" / "clicks.wav").string();

  // A 3 x 3 set with "one" on the first pad and "two" below it, launched at once.
  tp::session::Set start;
  start.reset(3, 3);
  start.name = "First Set";
  start.quantize = tp::session::Quantize::None;
  tp::session::Clip clip;
  clip.name = "one";
  clip.audio = "media/a.wav";
  clip.frames = 96000;
  start.addClip(0, 0, clip);
  clip.name = "two";
  start.addClip(0, 1, clip);
  const std::string setFile = (dir / "first.tpset").string();
  std::string why;
  check(tp::session::saveSet(start, setFile, &why), "undo: a set to work on " + why);

  tp::HostOptions quiet;
  quiet.nullAudio = true;
  tp::HostCore host(quiet);
  const auto open = [&](const std::string& file) {
    auto ui = std::make_unique<Ui>(host);
    check(ui->loadSet(file, &why), "undo: it opens " + why);
    ui->perform().anchorClock(48000, 120.0);
    return ui;
  };
  ImGui::GetIO().DisplaySize = ImVec2(1280, 800);

  // ---- every kind of edit, back and forth
  {
    auto p = open(setFile);
    Ui& ui = *p;
    check(!ui.unsaved() && ui.undoDepth() == 0 && !ui.undo() && !ui.redo(), "undo: a set just opened is saved and has nothing to take back");
    ui.select(1, 0);
    check(ui.importSelected(wavB, &why) && name(ui, 1, 0) == "b" && ui.undoDepth() == 1 && ui.unsaved(), "undo: an import is a step");
    heard(ui);
    check(ui.undo() && !at(ui, 1, 0) && !ui.unsaved(), "undo: and is taken back, to the saved set");
    check(ui.redo() && name(ui, 1, 0) == "b" && ui.unsaved(), "undo: and redone");
    ui.select(0, 0);
    check(ui.clearSelected() && !at(ui, 0, 0), "undo: clear");
    bool said = false;
    for (const std::string& line : ui.log()) said |= line == "cleared one: UNDO brings it back";
    check(said && ui.undo() && name(ui, 0, 0) == "one" && ui.log().back() == "undid: cleared one", "undo: clear is taken back, and both are said");
    check(ui.redo() && !at(ui, 0, 0) && ui.undo(), "undo: clear redone and undone");
    change(ui, "colour", [](tp::session::Set* s) { s->clips[0].color = "#123456"; });
    change(ui, "loop", [](tp::session::Set* s) { s->clips[0].loop = false; });
    check(ui.undo() && at(ui, 0, 0)->loop && at(ui, 0, 0)->color == "#123456" && ui.undo() && at(ui, 0, 0)->color != "#123456" && ui.redo() && ui.redo() &&
              !at(ui, 0, 0)->loop && at(ui, 0, 0)->color == "#123456",
          "undo: colour and loop, one at a time");
    check(ui.resizeGrid(4, 4) && ui.undo() && ui.perform().set().trackCount() == 3 && ui.perform().set().sceneCount() == 3 && ui.redo() &&
              ui.perform().set().trackCount() == 4,
          "undo: the grid's size");
    change(ui, "song", [](tp::session::Set* s) { s->clips[0].song = "media/x.thunder"; });
    tp::session::StemGroup group;
    group.tracks = 1;
    check(ui.setClipStems(0, {group}, &why) && ui.undo() && at(ui, 0, 0)->stemGroups.empty() && ui.redo() && at(ui, 0, 0)->stemGroups.size() == 1,
          "undo: stem groups " + why);
    const int depth = ui.undoDepth();
    change(ui, "nothing", [](tp::session::Set*) {});
    check(ui.undoDepth() == depth, "undo: an edit that changes nothing is no step");
    for (int i = 0; i < 3; i++) change(ui, "drag", [i](tp::session::Set* s) { s->clips[0].gainDb = -1.0 - i; });
    check(ui.undoDepth() == depth + 1 && ui.undo() && at(ui, 0, 0)->gainDb == 0.0, "undo: one control in quick succession is one step");
    check(ui.redoDepth() == 1 && change(ui, "other", [](tp::session::Set* s) { s->clips[0].gainDb = 2.0; }) && ui.redoDepth() == 0, "undo: a new edit ends REDO");
    for (int i = 0; i < 60; i++) change(ui, i % 2 ? "odd" : "even", [i](tp::session::Set* s) { s->clips[0].gainDb = -0.1 * i; });
    check(ui.undoDepth() == (int)Ui::kMaxUndo, "undo: fifty steps are kept");
    check(ui.loadSet(setFile, &why) && ui.undoDepth() == 0 && ui.redoDepth() == 0 && !ui.unsaved(), "undo: another set, another history");
  }

  // ---- while it plays
  {
    auto p = open(setFile);
    Ui& ui = *p;
    change(ui, "bar", [](tp::session::Set* s) { s->quantize = tp::session::Quantize::Bar1; s->clips[0].quantize = tp::session::Quantize::None; });
    ui.perform().press(0, 0);
    run(ui, 0.1);
    change(ui, "loop", [](tp::session::Set* s) { s->clips[0].loop = false; });
    check(ui.undo() && sounding(ui, 0) == "one" && at(ui, 0, 0)->loop, "undo: the playing clip goes on");
    // CLEAR, and UNDO before the stop's line: it was never gone
    ui.select(0, 0);
    ui.clearSelected();
    run(ui, 0.1);
    check(ui.undo() && name(ui, 0, 0) == "one", "undo: a cleared clip comes back");
    run(ui, 3.0);
    check(sounding(ui, 0) == "one", "undo: and does not stop at the line CLEAR gave it");
    ui.clearSelected();
    check(ui.undo(), "undo: taken back with no audio block between");
    run(ui, 3.0);
    check(sounding(ui, 0) == "one", "undo: it plays on then too");

    // ---- the index of a cleared clip in other hands: "one" is cleared, "b" gets its number and plays
    ui.clearSelected();
    run(ui, 3.0);
    check(!ui.perform().trackPlaying(0), "undo: the cleared clip has stopped");
    ui.select(1, 1);
    check(ui.importSelected(wavB, &why) && ui.perform().set().clipAt(1, 1) == 0, "undo: a new clip takes the free number");
    heard(ui);
    ui.perform().press(1, 1);
    run(ui, 3.0);
    check(sounding(ui, 1) == "b", "undo: and plays");
    check(ui.undo() && !at(ui, 1, 1) && sounding(ui, 1) == "b" && !at(ui, 0, 0), "undo: the import undone, its track holds its own clip until the line");
    check(ui.undo() && name(ui, 0, 0) == "one", "undo: the cleared clip comes back");
    check(ui.perform().set().clipAt(0, 0) != ui.perform().playingClip(1) && sounding(ui, 1) == "b", "undo: on another number: nothing else sounds or shows as playing");
    frame(ui, 2);
    check(!ui.padMarks(0, 0).playing && !ui.padMarks(1, 1).playing, "undo: no pad is marked playing");
    run(ui, 3.0);
    check(!ui.perform().trackPlaying(1), "undo: the track of the clip that is gone stops at its line");
    check(ui.redo() && !at(ui, 0, 0) && ui.redo() && name(ui, 1, 1) == "b" && at(ui, 1, 1)->audio.find("b.wav") != std::string::npos &&
              ui.redoDepth() == 0,
          "undo: REDO is right after the numbers moved");
    check(ui.undo() && ui.undo() && name(ui, 0, 0) == "one" && ui.undo() && ui.redo(), "undo: and more UNDO");

    // the same, the new clip still playing when both are redone and undone
    ui.redo();
    ui.redo();
    ui.redo();
    while (ui.redo()) {}
    ui.perform().press(1, 1);
    run(ui, 3.0);
    check(sounding(ui, 1) == "b", "undo: playing again");
    ui.undo();
    ui.undo();
    ui.redo();
    ui.redo();
    run(ui, 3.0);
    check(sounding(ui, 1) == "b" && name(ui, 1, 1) == "b" && ui.perform().playingClip(1) == ui.perform().set().clipAt(1, 1),
          "undo: there and back with no audio block between, it goes on");
  }

  // ---- queued
  {
    auto p = open(setFile);
    Ui& ui = *p;
    change(ui, "bar", [](tp::session::Set* s) { s->quantize = tp::session::Quantize::Bar1; });
    ui.perform().press(0, 0);
    run(ui, 3.0);
    ui.select(1, 1);
    check(ui.importSelected(wavB, &why), "undo: an import");
    heard(ui);
    ui.perform().press(1, 1);
    run(ui, 0.05);
    check(ui.perform().trackQueued(1), "undo: its pad is queued");
    check(ui.undo(), "undo: taken back while it waits");
    run(ui, 3.0);
    check(!ui.perform().trackPlaying(1) && !ui.perform().trackQueued(1) && sounding(ui, 0) == "one", "undo: it never starts, and the rest plays on");
    ui.redo();
    ui.perform().press(1, 1);
    ui.undo();
    run(ui, 3.0);
    check(!ui.perform().trackPlaying(1) && !ui.perform().trackQueued(1), "undo: nor with no audio block after the press");
    // A queued pad whose number another clip wants
    ui.select(0, 0);
    ui.clearSelected();
    run(ui, 3.0);
    ui.select(2, 2);
    ui.importSelected(wavB, &why);
    heard(ui);
    ui.perform().press(2, 2);
    ui.undo();
    ui.undo();
    run(ui, 3.0);
    check(name(ui, 0, 0) == "one" && !ui.perform().trackPlaying(2) && !ui.perform().trackPlaying(0), "undo: a queued clip's number is not taken over");
  }

  // ---- the faders stay, and count as unsaved work
  {
    auto p = open(setFile);
    Ui& ui = *p;
    tp::session::MixerState& mix = ui.perform().mixer();
    change(ui, "loop", [](tp::session::Set* s) { s->clips[0].loop = false; });
    mix.setVolume(1, 90);
    mix.setCrossfader(0.8);
    ui.setBpm(133.0);
    check(ui.undo() && mix.volume(1) == 90 && std::fabs(mix.crossfader() - 0.8) < 0.002 && ui.bpm() == 133.0 && ui.perform().bpm() == 133.0,
          "undo: the faders, the crossfader and the tempo do not jump");
    check(ui.unsaved(), "unsaved: moved faders are changes");
    mix.setVolume(1, 224);
    mix.setCrossfader(0.0);
    ui.setBpm(120.0);
    check(!ui.unsaved(), "unsaved: moved back, the set is as saved");
    mix.setVolume(1, 90);
    check(ui.resizeGrid(1, 3) == false || ui.undo(), "undo: a track that cannot go stays");
    check(ui.resizeGrid(3, 4) && ui.undo(), "undo: a scene");
    mix.setVolume(2, 70);
    check(ui.resizeGrid(2, 3) && ui.undo() && ui.perform().set().trackCount() == 3 && mix.volume(2) == 70, "undo: a track that comes back has its fader");
    check(ui.save(&why) && !ui.unsaved(), "unsaved: not after SAVE " + why);
    ui.setMapping(true);
    ui.setMapping(false);
    change(ui, "midi", [](tp::session::Set* s) { s->name = "Renamed"; });
    check(ui.unsaved() && ui.undo() && !ui.unsaved() && ui.redo() && ui.unsaved(), "unsaved: UNDO back to the saved point is saved");
    check(tp::session::saveSet(start, setFile, &why), "undo: the set as it was");
  }
  {
    Ui ui(host);
    check(!ui.unsaved() && ui.askQuit() && ui.quitting(), "unsaved: the starter set untouched is not, and may close");
  }

  // ---- the tempo that is heard later is part of the import
  {
    auto p = open(setFile);
    Ui& ui = *p;
    ui.select(1, 0);
    check(ui.importSelected(clicks, &why), "undo: clicks " + why);
    check(ui.undo() && !at(ui, 1, 0), "undo: taken back before its tempo is heard");
    heard(ui);
    check(!at(ui, 1, 0) && ui.undoDepth() == 0, "undo: the answer adds no clip and no step");
    check(ui.redo() && at(ui, 1, 0) && std::fabs(at(ui, 1, 0)->bpm - 100.0) < 0.05 && at(ui, 1, 0)->sync, "undo: REDO brings it back with its tempo");
    ui.undo();
    ui.select(2, 0);
    ui.importSelected(clicks, &why);
    change(ui, "gain", [](tp::session::Set* s) { s->clips[(size_t)s->clipAt(2, 0)].gainDb = -3.0; });
    heard(ui);
    check(ui.undoDepth() == 2 && ui.undo() && at(ui, 2, 0)->gainDb == 0.0 && std::fabs(at(ui, 2, 0)->bpm - 100.0) < 0.05,
          "undo: an edit made while it listened does not take the tempo with it");
    check(ui.undo() && !at(ui, 2, 0) && ui.undoDepth() == 0, "undo: one UNDO takes back the import");
  }

  // ---- the buttons and the keys, by mouse, finger and keyboard
  for (const ImVec2 size : {ImVec2(1280, 800), ImVec2(843, 543), ImVec2(475, 694), ImVec2(694, 475)}) {
    ImGui::GetIO().DisplaySize = size;
    const std::string where = "undo " + std::to_string((int)size.x) + ": ";
    auto p = open(setFile);
    Ui& ui = *p;
    ui.setEditing(true);
    frame(ui, 2);
    const Box undo = ui.undoRedoBox(false), redo = ui.undoRedoBox(true), tab = ui.panelTab(0);
    if (size.x > 724) {
      check(undo.valid && redo.valid && undo.max.x <= redo.min.x && redo.max.x <= tab.min.x && ui.panelTab(1).max.x <= size.x && !ui.unsavedBox().valid,
            where + "UNDO and REDO in the title line, before the tabs");
    } else {   // folded: UNDO and the other tab; REDO joins them when there is something for it
      check(undo.valid && !redo.valid && !tab.valid && undo.max.x <= ui.panelTab(1).min.x && ui.panelTab(1).max.x <= size.x && !ui.unsavedBox().valid,
            where + "UNDO and SET in the title line");
    }
    change(ui, "loop", [](tp::session::Set* s) { s->clips[0].loop = false; });
    frame(ui, 2);
    clickAt(ui, ui.undoRedoBox(false));
    check(at(ui, 0, 0)->loop, where + "UNDO by the mouse");
    clickAt(ui, ui.undoRedoBox(true));
    check(!at(ui, 0, 0)->loop, where + "REDO by the mouse");
    touch(ui, ui.undoRedoBox(false));
    check(at(ui, 0, 0)->loop, where + "UNDO by a second finger, with EDIT on");
    touch(ui, ui.undoRedoBox(true));
    check(!at(ui, 0, 0)->loop, where + "REDO by a second finger");
    key(ui, ImGuiKey_Z, false);
    check(at(ui, 0, 0)->loop, where + "Ctrl+Z");
    key(ui, ImGuiKey_Z, true);
    check(!at(ui, 0, 0)->loop, where + "Ctrl+Shift+Z");
    key(ui, ImGuiKey_Z, false);
    key(ui, ImGuiKey_Y, false);
    check(!at(ui, 0, 0)->loop, where + "Ctrl+Y");

    // ---- the mark and the OPEN question
    ui.setEditing(size.x < 1100);   // a phone's panel comes with EDIT
    ui.showSet(true);
    frame(ui, 3);
    const Box mark = ui.unsavedBox();
    check(mark.valid && mark.min.x >= 0 && mark.max.x <= ui.undoRedoBox(false).min.x, where + "UNSAVED beside the name");
    FakeDialog dialog;
    dialog.next = (dir / "other.tpset").string();
    tp::session::Set other = start;
    other.name = "Other";
    check(tp::session::saveSet(other, dialog.next, &why), where + "another set");
    ui.setFileChooser(&fakeDialog, &dialog);
    frame(ui, 2);
    clickAt(ui, ui.openBox());
    const Box yes = ui.askBox(Answer::Save), no = ui.askBox(Answer::Without), cancel = ui.askBox(Answer::Cancel);
    const auto inside = [&](const Box& b) { return b.valid && b.min.x >= 0 && b.min.y >= 0 && b.max.x <= size.x && b.max.y <= size.y - 20.0f; };
    check(ui.asking() == Ask::Open && dialog.calls == 0 && inside(yes) && inside(no) && inside(cancel) && !ui.openBox().valid,
          where + "OPEN asks first, inside the window");
    clickAt(ui, ui.askBox(Answer::Cancel));
    check(ui.asking() == Ask::None && dialog.calls == 0 && ui.unsaved() && ui.openBox().valid, where + "CANCEL");
    clickAt(ui, ui.openBox());
    clickAt(ui, ui.askBox(Answer::Without));
    check(ui.asking() == Ask::None && ui.perform().set().name == "Other" && !ui.unsaved() && ui.undoDepth() == 0, where + "OPEN WITHOUT SAVING");
    tp::session::Set back;
    check(tp::session::loadSet(setFile, &back, &why) && back.clips[0].loop, where + "and nothing was written");
    change(ui, "loop", [](tp::session::Set* s) { s->clips[0].loop = false; });
    ui.setEditing(size.x < 1100);
    ui.showSet(true);
    frame(ui, 2);
    dialog.next = setFile;
    const std::string otherFile = (dir / "other.tpset").string();
    clickAt(ui, ui.openBox());
    touch(ui, ui.askBox(Answer::Save));
    check(ui.asking() == Ask::None && ui.setPath() == setFile && tp::session::loadSet(otherFile, &back, &why) && !back.clips[0].loop,
          where + "SAVE, THEN OPEN, by a second finger");
    check(tp::session::saveSet(start, setFile, &why), where + "the set as it was");
  }
  ImGui::GetIO().DisplaySize = ImVec2(1280, 800);

  // ---- a set with no file: SAVE cancelled or failed does not open; a dialog that answers later
  {
    Ui ui(host, start, dir.string());
    ui.perform().anchorClock(48000, 120.0);
    FakeDialog dialog;
    dialog.cancel = true;
    ui.setFileChooser(&fakeDialog, &dialog);
    change(ui, "loop", [](tp::session::Set* s) { s->clips[0].loop = false; });
    ui.requestOpen();
    ui.answer(Answer::Save);
    check(ui.asking() == Ask::Open && dialog.calls == 1 && ui.unsaved(), "open: a cancelled SAVE opens nothing and still asks");
    dialog.cancel = false;
    dialog.failure = "no disk";
    ui.answer(Answer::Save);
    check(ui.asking() == Ask::Open && dialog.calls == 2 && ui.error() == "no disk", "open: nor does a failed one");
    ui.setFileChooser(&laterDialog);
    asked = 0;
    ui.answer(Answer::Save);
    check(asked == 1 && askedFor == tp::ui::FilePurpose::SaveSet && ui.asking() == Ask::Open, "open: a SAVE that answers later waits");
    const std::string kept = (dir / "later.tpset").string();
    check(ui.filePicked(tp::ui::FilePurpose::SaveSet, kept, "") && asked == 2 && askedFor == tp::ui::FilePurpose::OpenSet && ui.setPath() == kept &&
              ui.asking() == Ask::None && !ui.unsaved(),
          "open: it saves, then opens");
    check(ui.filePicked(tp::ui::FilePurpose::OpenSet, setFile, "") && ui.setPath() == setFile, "open: and the set opens when it is picked");
  }

  // ---- quitting
  {
    auto p = open(setFile);
    Ui& ui = *p;
    change(ui, "loop", [](tp::session::Set* s) { s->clips[0].loop = false; });
    check(!ui.askQuit() && ui.asking() == Ask::Quit && !ui.quitting(), "quit: asks with work that is not saved");
    frame(ui, 2);
    clickAt(ui, ui.askBox(Answer::Cancel));
    check(ui.asking() == Ask::None && !ui.quitting(), "quit: CANCEL");
    ui.askQuit();
    frame(ui, 2);
    clickAt(ui, ui.askBox(Answer::Save));
    tp::session::Set back;
    check(ui.quitting() && ui.askQuit() && tp::session::loadSet(setFile, &back, &why) && !back.clips[0].loop, "quit: SAVE AND QUIT");
    check(tp::session::saveSet(start, setFile, &why), "quit: the set as it was");
    auto q = open(setFile);
    change(*q, "loop", [](tp::session::Set* s) { s->clips[0].loop = false; });
    q->askQuit();
    frame(*q, 2);
    clickAt(*q, q->askBox(Answer::Without));
    check(q->quitting() && tp::session::loadSet(setFile, &back, &why) && back.clips[0].loop, "quit: QUIT WITHOUT SAVING writes nothing");
  }

  // ---- the autosave
  {
    const fs::path profile = dir / "profile";
    fs::create_directories(profile);
    const std::string left = (profile / "autosave.tpset").string();
    const auto wait = [](Ui& ui) {
      std::this_thread::sleep_for(std::chrono::milliseconds(30));
      ui.pump();
    };
    {
      auto p = open(setFile);
      p->setAutosave(left, 0.01);
      wait(*p);
      check(!fs::exists(left), "autosave: nothing while the set is saved");
      change(*p, "loop", [](tp::session::Set* s) { s->clips[0].loop = false; });
      wait(*p);
      check(fs::exists(left), "autosave: written while it is not");
    }   // ... and the app ends without a word
    {
      Ui ui(host);
      ui.setAutosave(left, 0.01);
      check(ui.restoreAutosave(&why) && ui.setPath() == setFile && !ui.perform().set().clips[0].loop && ui.unsaved() &&
                ui.perform().set().clips[0].audio == "media/a.wav" && ui.perform().padError().empty(),
            "autosave: the next start brings it back, named from the set's own folder " + why + ui.perform().padError());
      check(ui.save(&why) && !fs::exists(left), "autosave: gone after SAVE");
      wait(ui);
      check(!fs::exists(left), "autosave: and not written again");
      change(ui, "loop", [](tp::session::Set* s) { s->clips[0].loop = true; });
      wait(ui);
      check(fs::exists(left) && !ui.askQuit(), "autosave: there again");
      ui.answer(Answer::Without);
      wait(ui);
      check(!fs::exists(left), "autosave: gone after QUIT WITHOUT SAVING");
    }
    {
      Ui ui(host, start, dir.string());   // a set with no file of its own
      ui.setAutosave(left, 0.01);
      check(!ui.restoreAutosave(), "autosave: nothing to bring back");
      change(ui, "loop", [](tp::session::Set* s) { s->clips[0].loop = false; });
      ui.autosaveNow();
    }
    {
      Ui next(host);
      next.setAutosave(left, 0.01);
      check(next.restoreAutosave(&why) && next.setPath().empty() && next.unsaved() && next.perform().padError().empty() &&
                !next.perform().set().clips[0].loop,
            "autosave: a set that was never saved comes back with its sounds " + why + next.perform().padError());
    }
    check(tp::session::saveSet(start, setFile, &why), "autosave: the set as it was");
  }

  // ---- another run's autosave is never written over or removed; a second instance has its own; a restore that dies or
  // is refused keeps the file
  {
    const fs::path profile = dir / "profile2";
    fs::create_directories(profile);
    const std::string left = (profile / "autosave.tpset").string(), old = (profile / "autosave-old.tpset").string();
    const auto noLoop = [](Ui& ui) { change(ui, "loop", [](tp::session::Set* s) { s->clips[0].loop = false; }); };
    const auto crash = [&] {
      auto p = open(setFile);
      p->setAutosave(left, 30);
      noLoop(*p);
      p->autosaveNow();
    };
    const auto text = [](const std::string& file) {
      std::ifstream f(file, std::ios::binary);
      return std::string(std::istreambuf_iterator<char>(f), {});
    };
    crash();
    const std::string lost = text(left);
    {
      auto p = open(setFile);   // as with --set: nothing is restored
      p->setAutosave(left, 30);
      check(p->askQuit() && text(left) == lost, "autosave: a clean quit leaves another run's file");
    }
    {
      auto p = open(setFile);
      p->setAutosave(left, 30);
      noLoop(*p);
      check(p->save(&why) && text(left) == lost, "autosave: so does SAVE");
      change(*p, "loop", [](tp::session::Set* s) { s->clips[0].loop = true; });
      p->autosaveNow();
      check(text(old) == lost && fs::exists(left), "autosave: it is moved aside before this run writes its own");
    }
    check(tp::session::saveSet(start, setFile, &why), "autosave: the set as it was");
    fs::remove(left);
    crash();
    {
      auto a = open(setFile);
      a->setAutosave(left, 30);   // takes the lock; the crashed one's file is there
      Ui b(host);
      b.setAutosave(left, 30);
      check(a->autosaveFile() == left && b.autosaveFile() == (profile / "autosave-2.tpset").string() && !b.restoreAutosave(&why),
            "autosave: a second instance uses its own name and restores nothing of the first's");
      noLoop(b);
      b.autosaveNow();
      b.askQuit();
      b.answer(Ui::Answer::Without);
      check(fs::exists(left) && !fs::exists(profile / "autosave-2.tpset"), "autosave: and removes only its own");
    }
    const std::string trying = (profile / "autosave.trying.tpset").string();
    fs::rename(left, trying);   // the app died while reading it
    {
      Ui ui(host);
      ui.setAutosave(left, 30);
      check(!ui.restoreAutosave(&why), "autosave: one that did not finish opening is not tried again");
      ui.pump();
      check(!fs::exists(trying) && fs::exists(profile / "autosave-old2.tpset") && ui.error().find("autosave-old2.tpset") != std::string::npos,
            "autosave: it is kept aside, and said: " + ui.error());
    }
    std::ofstream(left) << "{ nonsense";
    {
      Ui ui(host);
      ui.setAutosave(left, 30);
      check(!ui.restoreAutosave(&why), "autosave: a refused one");
      ui.askQuit();
      ui.pump();
      check(text((profile / "autosave-old3.tpset").string()) == "{ nonsense" && !ui.error().empty(), "autosave: is kept aside, not removed");
    }
  }

  // ---- what a second instance left; the guard that stays until the restored set has run; a file moved aside is said
  {
    const fs::path profile = dir / "profile3";
    fs::create_directories(profile);
    const std::string left = (profile / "autosave.tpset").string(), second = (profile / "autosave-2.tpset").string(),
                      trying = (profile / "autosave.trying.tpset").string();
    check(tp::session::saveSet(start, setFile, &why), "others: the set as it was");
    const auto crashTwo = [&] {
      auto a = open(setFile);
      a->setAutosave(left, 30);
      auto b = open(setFile);
      b->setAutosave(left, 30);
      change(*b, "loop", [](tp::session::Set* s) { s->clips[0].loop = false; });
      b->autosaveNow();
    };
    crashTwo();
    {
      auto live = open(setFile);
      live->setAutosave(second, 30);   // one that still runs holds its own
      Ui ui(host);
      ui.setAutosave(left, 30);
      check(!ui.restoreAutosave(&why) && fs::exists(second), "others: a running instance's file is left alone");
    }
    {
      Ui ui(host);
      ui.setAutosave(left, 30);
      check(ui.restoreAutosave(&why) && !ui.perform().set().clips[0].loop && ui.setPath() == setFile && !fs::exists(second),
            "others: the second instance's work comes back when there is no first " + why);
      ui.pump();
      check(fs::exists(trying) && !fs::exists(left), "trying: the guard stays before the start");
      ui.start();
      for (int i = 0; i < 40; i++) ui.pump();
      check(fs::exists(trying), "trying: and for a while after it");
      std::this_thread::sleep_for(std::chrono::milliseconds(2100));
      ui.pump();
      check(!fs::exists(trying) && fs::exists(left), "trying: then the file has its name again");
    }
    for (int leaving = 0; leaving < 2; leaving++) {   // at once: an Android pause, or SAVE
      Ui ui(host);
      ui.setAutosave(left, 30);
      check(ui.restoreAutosave(&why) && fs::exists(trying), "trying: restored again " + why);
      if (leaving == 0) {
        ui.autosaveNow();
        check(!fs::exists(trying) && fs::exists(left), "trying: an autosave finishes the rename first");
      } else {
        check(ui.save(&why) && !fs::exists(trying) && !fs::exists(left), "trying: SAVE leaves neither");
      }
    }
    check(tp::session::saveSet(start, setFile, &why), "others: the set as it was");
    crashTwo();
    fs::copy_file(second, left);
    {
      Ui ui(host);
      ui.setAutosave(left, 30);
      check(ui.restoreAutosave(&why) && !fs::exists(second) && fs::exists(profile / "autosave-old.tpset"),
            "others: beside a first file the second's is kept aside");
      ui.pump();
      check(ui.error().find("autosave-old.tpset in " + profile.string()) != std::string::npos, "others: and said " + ui.error());
      ui.autosaveNow();   // the first file has its name again
      check(fs::exists(left), "others: it stays the first instance's");
    }
    {
      Ui ui(host, start, dir.string());
      ui.setAutosave(left, 30);   // as with --set: the file there is another run's
      change(ui, "loop", [](tp::session::Set* s) { s->clips[0].loop = false; });
      ui.autosaveNow();
      ui.pump();
      check(fs::exists(profile / "autosave-old2.tpset") && ui.error().find("autosave-old2.tpset in " + profile.string()) != std::string::npos,
            "autosave: moving another run's file is said: " + ui.error());
    }
  }

  // ---- a tempo heard after SAVE
  {
    check(tp::session::saveSet(start, setFile, &why), "tempo: the set as it was");
    auto p = open(setFile);
    Ui& ui = *p;
    ui.select(1, 0);
    check(ui.importSelected((dir / "media" / "clicks.wav").string(), &why) && ui.save(&why), "tempo: an import, saved at once " + why);
    check(heard(ui) && at(ui, 1, 0)->bpm > 0.0 && ui.unsaved(), "tempo: the one found after SAVE is not saved yet");
    check(ui.save(&why) && !ui.unsaved(), "tempo: until it is saved");
    check(tp::session::saveSet(start, setFile, &why), "tempo: the set as it was");
  }

  // ---- CLEAR with another clip queued on the track
  {
    const auto begin = [&] {
      auto p = open(setFile);
      change(*p, "quantize", [](tp::session::Set* set) { set->quantize = tp::session::Quantize::Bar1; });
      p->perform().press(0, 0);
      run(*p, 3.0);
      return p;
    };
    const auto clearOne = [](Ui& ui) {
      ui.select(0, 0);
      ui.clearSelected();
      run(ui, 0.05);
    };
    {
      auto p = begin();
      p->perform().press(0, 1);
      run(*p, 0.05);
      clearOne(*p);
      check(p->perform().trackQueued(0) && p->perform().queuedClip(0) == 1, "clear: the queued launch stays");
      run(*p, 3.0);
      check(sounding(*p, 0) == "two", "clear: and starts, which ends the cleared clip");
    }
    {
      auto p = begin();
      p->perform().press(0, 1);
      run(*p, 0.05);
      clearOne(*p);
      p->undo();
      run(*p, 3.0);
      check(sounding(*p, 0) == "two", "clear, undo: the queued launch is still there");
    }
    for (int undone = 0; undone < 2; undone++) {
      auto p = begin();
      Ui& ui = *p;
      change(ui, "gate", [](tp::session::Set* s) { s->clips[1].mode = tp::session::LaunchMode::Gate; });
      clearOne(ui);
      ui.perform().press(0, 1);   // a person's gate over the CLEAR's stop
      run(ui, 0.05);
      if (undone) ui.undo();
      run(ui, 0.02);
      ui.perform().release(0, 1);
      run(ui, 3.0);
      check(sounding(ui, 0) == (undone ? "one" : ""),
            undone ? "owed stop: not once UNDO put the clip back" : "owed stop: a gate let go early still leaves the clear's stop");
    }
    {
      auto p = begin();
      Ui& ui = *p;
      change(ui, "gate", [](tp::session::Set* s) { s->clips[1].mode = tp::session::LaunchMode::Gate; });
      ui.perform().press(0, 1);   // queued first, then CLEAR: the stop is owed by the queued gate
      run(ui, 0.05);
      clearOne(ui);
      ui.perform().release(0, 1);
      run(ui, 3.0);
      check(sounding(ui, 0).empty(), "owed stop: the cleared clip stops when the queued gate is let go");
    }
  }

  // ---- OPEN where it replaces the one set (the phone): a copy first
  {
    check(tp::session::saveSet(start, setFile, &why), "keep: the set as it was");
    struct Phone {
      FakeDialog dialog;
      std::string copy, source, suggested;
      int copies = 0, opens = 0;
    } phone;
    phone.copy = (dir / "kept.tpset").string();
    const tp::ui::FileChooser chooser = [](void* user, const tp::ui::FileRequest& request, std::string*, std::string* error) {
      Phone& ph = *(Phone*)user;
      if (request.purpose == tp::ui::FilePurpose::OpenSet) ph.opens++;
      if (request.purpose != tp::ui::FilePurpose::KeepSet) return false;
      ph.copies++;
      ph.source = request.source;
      ph.suggested = request.suggested;
      if (!ph.dialog.failure.empty()) *error = ph.dialog.failure;
      if (ph.dialog.cancel || !ph.dialog.failure.empty()) return false;
      std::error_code failed;
      fs::copy_file(request.source, ph.copy, fs::copy_options::overwrite_existing, failed);
      return !failed;
    };
    for (ImVec2 size : {ImVec2(475, 694), ImVec2(843, 543)}) {
      ImGui::GetIO().DisplaySize = size;
      const std::string where = "keep " + std::to_string((int)size.x) + ": ";
      auto p = open(setFile);
      Ui& ui = *p;
      ui.setFileChooser(chooser, &phone);
      ui.setOpenReplaces(true);
      phone = Phone{FakeDialog{}, phone.copy, "", "", 0, 0};
      ui.requestOpen();
      check(ui.asking() == Ui::Ask::Open && phone.opens == 0, where + "a saved set is asked about too");
      frame(ui, 2);
      phone.dialog.cancel = true;
      clickAt(ui, ui.askBox(Ui::Answer::Save));
      check(ui.asking() == Ui::Ask::Open && phone.copies == 1 && phone.opens == 0, where + "a cancelled copy opens nothing and still asks");
      phone.dialog.cancel = false;
      phone.dialog.failure = "no room";
      clickAt(ui, ui.askBox(Ui::Answer::Save));
      check(ui.asking() == Ui::Ask::Open && phone.opens == 0 && ui.error() == "no room", where + "nor does a failed one");
      phone.dialog.failure.clear();
      clickAt(ui, ui.askBox(Ui::Answer::Save));
      tp::session::Set back;
      check(ui.asking() == Ui::Ask::None && phone.opens == 1 && phone.source == setFile && phone.suggested == "First Set.tpset" &&
                tp::session::loadSet(phone.copy, &back, &why),
            where + "the copy is made, then OPEN");
    }
    ImGui::GetIO().DisplaySize = ImVec2(1280, 800);
    auto p = open(setFile);
    Ui& ui = *p;
    ui.setOpenReplaces(true);
    ui.setFileChooser(&laterDialog);
    change(ui, "name", [](tp::session::Set* s) { s->name = "a/b: \xF0\x9F\x8E\xB5 c?"; });
    asked = 0;
    ui.requestOpen();
    ui.answer(Ui::Answer::Save);
    tp::session::Set back;
    check(asked == 1 && askedFor == tp::ui::FilePurpose::KeepSet && ui.asking() == Ui::Ask::Open && !ui.unsaved(), "keep: saved, then waits for the copy");
    check(!ui.filePicked(tp::ui::FilePurpose::KeepSet, "", "") && ui.asking() == Ui::Ask::Open && asked == 1, "keep: backed out");
    check(!ui.filePicked(tp::ui::FilePurpose::KeepSet, "", "disk full") && ui.asking() == Ui::Ask::Open && ui.error() == "disk full", "keep: failed");
    check(ui.filePicked(tp::ui::FilePurpose::KeepSet, "content://kept", "") && ui.asking() == Ui::Ask::None && asked == 2 &&
              askedFor == tp::ui::FilePurpose::OpenSet,
          "keep: copied, on to OPEN");
    Ui fresh(host);
    fresh.setOpenReplaces(true);
    fresh.setFileChooser(&laterDialog);
    asked = 0;
    fresh.requestOpen();
    check(fresh.asking() == Ui::Ask::None && asked == 1, "keep: the untouched starter set is not asked about");
    check(tp::session::saveSet(start, setFile, &why), "keep: the set as it was");
  }
  fs::remove_all(dir);
}

}  // namespace undo_tests

// ---- the phone's layout while it plays (decision 68) ----------------------------------------------------------------------
namespace phone_tests {

using tp::ui::Ui;
using Box = tp::ui::Ui::Box;
using Mix = tp::ui::Ui::MixControl;
using Target = tp::session::MidiTarget;
using Touch = tp::ui::Ui::Touch;

tp::session::Set make(int tracks, int scenes) {
  tp::session::Set set;
  set.reset(tracks, scenes);
  static const char* const kNames[4] = {"Rolling Bass", "Kick", "Supercalifragilistic", "Warm Analog Pad In D"};
  for (int s = 0; s < scenes; s++)
    for (int t = 0; t < tracks; t++) {
      tp::session::Clip c;
      c.name = kNames[(s + t) % 4];
      set.addClip(t, s, c);
    }
  return set;
}

ImVec2 mid(const Box& b) { return ImVec2((b.min.x + b.max.x) * 0.5f, (b.min.y + b.max.y) * 0.5f); }
float high(const Box& b) { return b.valid ? b.max.y - b.min.y : 0.0f; }
float border = 1.5f;   // in units: more where a point is several of them
bool over(const Box& a, const Box& b) {   // more than the border two neighbours share
  return a.valid && b.valid && std::min(a.max.x, b.max.x) - std::max(a.min.x, b.min.x) > border &&
         std::min(a.max.y, b.max.y) - std::max(a.min.y, b.min.y) > border;
}
bool same(const Box& a, const Box& b) { return a.valid == b.valid && a.min.x == b.min.x && a.min.y == b.min.y && a.max.x == b.max.x && a.max.y == b.max.y; }

void click(Ui& ui, const Box& box, int button = 0) {
  ImGuiIO& in = ImGui::GetIO();
  in.AddMousePosEvent(mid(box).x, mid(box).y);
  frame(ui);
  in.AddMouseButtonEvent(button, true);
  frame(ui);
  in.AddMouseButtonEvent(button, false);
  frame(ui, 2);
}

int tracksShown(const Ui& ui, int of) { int n = 0; for (int t = 0; t < of; t++) n += ui.cellBox(t, 0).valid; return n; }
int scenesShown(const Ui& ui, int of) { int n = 0; for (int s = 0; s < of; s++) n += ui.cellBox(0, s).valid; return n; }

// Every control that is drawn: inside the window, and none on another.
bool clear(const Ui& ui, int tracks, int scenes, ImVec2 size, ImVec2 from = ImVec2()) {
  std::vector<Box> boxes = ui.barCells();
  for (int t = 0; t < tracks; t++) {
    for (int s = 0; s < scenes; s++) boxes.push_back(ui.cellBox(t, s));
    boxes.push_back(ui.stopBox(t));
    for (Mix c : {Mix::Volume, Mix::Pan, Mix::Mute, Mix::Solo, Mix::Assign, Mix::Low, Mix::Mid, Mix::High, Mix::Filter, Mix::Repeat, Mix::Delay, Mix::Reverb, Mix::Echo})
      boxes.push_back(ui.mixBox(t, c));
  }
  for (int s = 0; s < scenes; s++) boxes.push_back(ui.targetBox(Target::Scene, 0, s));
  for (int i = 0; i < 4; i++) boxes.push_back(ui.mixBox(i, Mix::Page));
  for (int id = 0; id <= 8; id++) {
    boxes.push_back(ui.mixBox(id, Mix::StemName));
    boxes.push_back(ui.mixBox(id, Mix::StemLevel));
  }
  for (const Box& b : {ui.stopAllBox(), ui.scenePageBox(), ui.trackPageBox(), ui.mixBox(0, Mix::Crossfader), ui.mixBox(0, Mix::Curve), ui.mixBox(0, Mix::StemLow),
                       ui.mixBox(0, Mix::StemHigh), ui.viewBox(0), ui.viewBox(1), ui.stemBox(Ui::StemSpot::Groups), ui.waveBox(), ui.loopBox(), ui.saveBox(), ui.undoRedoBox(false), ui.panelTab(0), ui.panelTab(1)})
    boxes.push_back(b);
  // ... and the clip panel's cells (decision 69); LOOP and the wave are in the list already.
  for (int c = 0; c < Ui::kClipCells; c++)
    if (c != Ui::kLoop) boxes.push_back(ui.clipCell(c));
  bool fine = true;
  for (size_t i = 0; i < boxes.size(); i++) {
    const Box& a = boxes[i];
    if (!a.valid) continue;
    fine = fine && a.min.x >= from.x - 0.5f && a.min.y >= from.y - 0.5f && a.max.x <= size.x + 0.5f && a.max.y <= size.y + 0.5f && a.max.x > a.min.x && a.max.y > a.min.y;
    for (size_t j = i + 1; j < boxes.size() && fine; j++)
      if (over(a, boxes[j])) {
        std::printf("      %zu (%g %g %g %g) on %zu (%g %g %g %g)\n", i, a.min.x, a.min.y, a.max.x, a.max.y, j, boxes[j].min.x, boxes[j].min.y, boxes[j].max.x, boxes[j].max.y);
        fine = false;
      }
  }
  return fine;
}

void all(tp::HostCore& host) {
  ImGuiIO& in = ImGui::GetIO();
  const ImVec2 was = in.DisplaySize;
  in.AddMousePosEvent(-1.0f, -1.0f);

  // ---- what the two sizes of the Fold show while playing, and how large
  for (const bool folded : {false, true}) {
    const ImVec2 size = folded ? ImVec2(475, 694) : ImVec2(843, 543);
    in.DisplaySize = size;
    const std::string at = folded ? "phone folded: " : "phone unfolded: ";
    Ui ui(host, make(8, 8));
    frame(ui, 3);
    check(tracksShown(ui, 8) == (folded ? 4 : 8) && scenesShown(ui, 8) == (folded ? 6 : 5),
          at + std::to_string(tracksShown(ui, 8)) + " tracks, " + std::to_string(scenesShown(ui, 8)) + " scenes");
    check(!ui.loopBox().valid && !ui.panelTab(0).valid && !ui.undoRedoBox(false).valid && !ui.saveBox().valid, at + "no panel while it plays");
    check(high(ui.cellBox(0, 0)) >= 47.5f && high(ui.mixBox(0, Mix::Volume)) >= 44.0f && high(ui.mixBox(0, Mix::Crossfader)) >= 44.0f &&
              high(ui.mixBox(0, Mix::Mute)) >= 36.0f && high(ui.stopBox(0)) >= 32.0f && high(ui.stopAllBox()) >= 32.0f && high(ui.mixBox(0, Mix::Page)) >= 36.0f,
          at + "pad " + std::to_string((int)high(ui.cellBox(0, 0))) + ", fader " + std::to_string((int)high(ui.mixBox(0, Mix::Volume))) + ", crossfader " +
              std::to_string((int)high(ui.mixBox(0, Mix::Crossfader))) + ", tab " + std::to_string((int)high(ui.mixBox(0, Mix::Page))) + ", stop " +
              std::to_string((int)high(ui.stopBox(0))));
    check(ui.mixBox(0, Mix::Curve).max.x <= ui.mixBox(0, Mix::Crossfader).min.x, at + "CURVE is left of the crossfader");

    // Two lines where one is too short, inside the pad.
    const Ui::PadMarks two = ui.padMarks(0, 0), one = ui.padMarks(1, 0);
    check(high(two.name) > 1.6f * high(one.name) || folded, at + "a name that is too long for a line takes two");
    bool inside = true;
    for (int t = 0; t < 8; t++)
      for (int s = 0; s < 8; s++) {
        const Box cell = ui.cellBox(t, s), name = ui.padMarks(t, s).name;
        if (cell.valid) inside = inside && name.valid && name.min.x >= cell.min.x && name.max.x <= cell.max.x && name.min.y >= cell.min.y && name.max.y <= cell.max.y;
      }
    check(inside, at + "and no name leaves its pad");

    // The tabs are in one place, and PAN is on the EQ page.
    Box tabs[4];
    for (int i = 0; i < 4; i++) tabs[i] = ui.mixBox(i, Mix::Page);
    check(ui.mixBox(0, Mix::Volume).valid && !ui.mixBox(0, Mix::Pan).valid && !ui.targetBox(Target::Pan, 0, 0).valid, at + "no PAN on MIX");
    for (int page : {1, 2, 3, 4}) {
      ui.setMixPage(page);
      frame(ui, 2);
      bool still = true;
      for (int i = 0; i < 4; i++) still = still && same(tabs[i], ui.mixBox(i, Mix::Page));
      check(still && clear(ui, 8, 8, size), at + "page " + std::to_string(page) + ": the tabs stay, nothing on anything");
    }
    check(scenesShown(ui, 8) >= 3, at + "three scenes above STEMS");
    ui.setMixPage(1);
    frame(ui, 2);
    const Box pan = ui.mixBox(1, Mix::Pan), filter = ui.mixBox(1, Mix::Filter);
    check(pan.valid && filter.valid && filter.max.x <= pan.min.x && filter.min.y == pan.min.y && pan.min.y >= ui.mixBox(1, Mix::Low).max.y && high(pan) >= 36.0f,
          at + "FILTER and PAN side by side under the bands");
    tp::session::MixerState& mix = ui.perform().mixer();
    const int centre = tp::session::MixerState::kCentrePan;

    // The mouse: a press jumps nothing, a drag moves it from where it was, a double click is the middle.
    frame(ui, 30);
    in.AddMousePosEvent(pan.min.x + 3.0f, mid(pan).y);
    frame(ui);
    in.AddMouseButtonEvent(0, true);
    frame(ui);
    check(mix.pan(1) == centre, at + "a press on PAN moves nothing");
    in.AddMousePosEvent(pan.min.x + 43.0f, mid(pan).y);
    frame(ui, 2);
    in.AddMouseButtonEvent(0, false);
    frame(ui, 2);
    check(mix.pan(1) > centre + 30 && mix.pan(1) < centre + 90, at + "a drag does: " + std::to_string(mix.pan(1)));
    frame(ui, 30);
    for (int i = 0; i < 2; i++) click(ui, pan);
    check(mix.pan(1) == centre, at + "a double click centres it");

    // A second finger, the same way.
    ui.finger(1, Touch::Down, pan.min.x + 3.0f, mid(pan).y);
    check(mix.pan(1) == centre, at + "a finger's touch moves nothing");
    ui.finger(1, Touch::Move, pan.min.x - 37.0f, mid(pan).y);
    ui.finger(1, Touch::Up, 0.0f, 0.0f);
    check(mix.pan(1) < centre - 30 && mix.pan(1) > centre - 90, at + "and its drag does: " + std::to_string(mix.pan(1)));
    ui.finger(2, Touch::Down, mid(filter).x, mid(filter).y);
    ui.finger(2, Touch::Move, mid(filter).x + 40.0f, mid(filter).y);
    ui.finger(2, Touch::Up, 0.0f, 0.0f);
    check(mix.filter(1) > 300 && mix.filter(1) < 700, at + "FILTER too: " + std::to_string(mix.filter(1)));

    // The menu, and a controller, which goes on moving it from another page.
    frame(ui, 30);
    click(ui, pan, 1);
    check(ui.menuItem(0).valid && ui.menuItem(1).valid, at + "PAN's right-click menu");
    click(ui, ui.menuItem(0));
    check(mix.pan(1) == centre, at + "and its RESET");
    in.AddMousePosEvent(-1.0f, -1.0f);
    ui.setMapping(true);
    ui.setMixPage(0);
    frame(ui, 2);
    check(ui.pickAt(mid(ui.mixBox(1, Mix::Page)).x, mid(ui.mixBox(1, Mix::Page)).y), at + "a tab while mapping");
    frame(ui, 2);
    check(ui.pickAt(mid(ui.mixBox(1, Mix::Pan)).x, mid(ui.mixBox(1, Mix::Pan)).y) && ui.picked() && ui.picked()->target == Target::Pan, at + "PAN is picked");
    ui.midiMessage({0xb0, 30, 64});
    ui.setMapping(false);
    ui.setMixPage(0);
    frame(ui, 2);
    ui.midiMessage({0xb0, 30, 64});
    ui.midiMessage({0xb0, 30, 127});
    check(mix.pan(1) == 255, at + "and the knob moves it with its page away: " + std::to_string(mix.pan(1)));

    // EDIT, CUE, MIDI and a question bring the panel.
    ui.select(0, 0);
    ui.setEditing(true);
    frame(ui, 2);
    check(ui.loopBox().valid && ui.panelTab(1).valid && ui.undoRedoBox(false).valid && clear(ui, 8, 8, size), at + "EDIT brings the panel");
    check(scenesShown(ui, 8) >= 3, at + "with three scenes left");
    ui.setEditing(false);
    frame(ui, 2);
    check(!ui.loopBox().valid && !ui.panelTab(1).valid, at + "and it goes with it");
    ui.showSet(true);
    ui.setCueing(true);
    frame(ui, 2);
    check(ui.cueOutBox(0).valid && ui.panelTab(1).valid == false, at + "CUE brings it");
    ui.setCueing(false);
    ui.setMapping(true);
    frame(ui, 2);
    check(ui.midiModeBox().valid, at + "so does MIDI");
    ui.setMapping(false);
    ui.showSet(false);
    frame(ui, 2);
    check(!ui.midiModeBox().valid || !ui.loopBox().valid, at + "and it goes again");
    ui.edit([](tp::session::Set* s, std::string*) { s->name = "Changed"; return true; }, "test");
    ui.askQuit();
    frame(ui, 2);
    check(ui.askBox(Ui::Answer::Cancel).valid && ui.unsavedBox().valid, at + "a question opens it by itself");
    ui.answer(Ui::Answer::Cancel);
    frame(ui, 2);
    check(!ui.askBox(Ui::Answer::Cancel).valid && !ui.unsavedBox().valid, at + "and closes it");

    // An error lies over the track heads and moves nothing.
    const Box pad = ui.cellBox(0, 0), fade = ui.mixBox(0, Mix::Crossfader);
    check(!ui.errorBox().valid, at + "no error, no strip");
    ui.importSelected("/no/such/file.wav");
    frame(ui, 2);
    check(!ui.error().empty() && ui.errorBox().valid && ui.errorBox().max.y <= pad.min.y && ui.errorBox().min.x >= pad.min.x - 0.5f &&
              ui.errorBox().max.x <= size.x,
          at + "an error is shown over the track heads");
    check(same(pad, ui.cellBox(0, 0)) && same(fade, ui.mixBox(0, Mix::Crossfader)), at + "and nothing moves for it");
  }

  // ---- a set of four scenes fills the room with taller pads
  {
    in.DisplaySize = ImVec2(475, 694);
    Ui ui(host, make(4, 4));
    frame(ui, 3);
    check(scenesShown(ui, 4) == 4 && high(ui.cellBox(0, 0)) > 60.0f && !ui.scenePageBox().valid && !ui.trackPageBox().valid, "phone: four scenes, taller pads");
  }

  // ---- many sizes and set shapes: nothing on anything, nothing outside, sizes a finger can hit
  const ImVec2 sizes[] = {{475, 694}, {843, 543}, {344, 882}, {373, 900}, {412, 900}, {600, 900}, {694, 475}, {800, 380}, {900, 373},
                          {716, 700}, {840, 720}, {1000, 600}, {1060, 700}, {1084, 700}, {475, 560}, {1280, 800}, {1280, 600},
                          {1280, 720}, {1280, 450}, {1440, 900}, {1920, 1080}, {1100, 700}};
  for (const ImVec2& size : sizes) {
    in.DisplaySize = size;
    in.AddMousePosEvent(-1.0f, -1.0f);
    const bool phone = size.x <= 1084.0f, folded = size.x <= 724.0f;
    std::string bad;
    for (const ImVec2 shape : {ImVec2(1, 1), ImVec2(4, 4), ImVec2(8, 8), ImVec2(16, 16), ImVec2(32, 40)}) {
      const int n = (int)shape.x, m = (int)shape.y;
      Ui ui(host, make(n, m));
      Box fade, curve;   // in one place in every state (decision 69)
      for (int state = 0; state < 10; state++) {
        ui.answer(Ui::Answer::Cancel);
        ui.setEditing(state == 4);
        ui.setCueing(state == 5);
        ui.setMapping(state == 6);
        ui.showSet(state == 7);
        if (state == 7) ui.setEditing(true);
        ui.setMixPage(state < 4 ? state : state == 8 ? 4 : 0);
        if (state == 9) ui.askQuit();   // (nothing to ask about: see below)
        if (state == 9 && ui.asking() == Ui::Ask::None) {
          ui.edit([](tp::session::Set* set, std::string*) { set->name += "!"; return true; }, "test");
          ui.askQuit();
        }
        frame(ui, 2);
        const std::string where = " " + std::to_string(n) + "x" + std::to_string(m) + "/" + std::to_string(state);
        bool fine = clear(ui, n, m, size) && ui.cellBox(0, 0).valid;
        if (phone) fine = fine && high(ui.cellBox(0, 0)) >= 39.5f && tracksShown(ui, n) <= (folded ? 4 : 8);
        if (phone && state < 4) {
          fine = fine && !ui.panelTab(0).valid && high(ui.mixBox(0, Mix::Crossfader)) >= 44.0f && high(ui.stopBox(0)) >= 32.0f &&
                 high(ui.mixBox(0, Mix::Page)) >= 36.0f;
          if (state == 0) fine = fine && high(ui.mixBox(0, Mix::Volume)) >= 44.0f && high(ui.mixBox(0, Mix::Mute)) >= 36.0f;
          if (folded) fine = fine && tracksShown(ui, n) == std::min(n, 4);
        }
        if (state == 0) fade = ui.mixBox(0, Mix::Crossfader), curve = ui.mixBox(0, Mix::Curve);
        fine = fine && fade.valid && curve.valid && same(fade, ui.mixBox(0, Mix::Crossfader)) && same(curve, ui.mixBox(0, Mix::Curve));
        if (!fine) bad += where;
      }
    }
    check(bad.empty(), "layout " + std::to_string((int)size.x) + " x " + std::to_string((int)size.y) + ": every state and shape" + (bad.empty() ? std::string() : " but" + bad));
  }
  in.DisplaySize = was;
}

// A hand on a fader while the fader goes away, or something else moves it; double taps; the pages with MIDI on.
void hands(tp::HostCore& host) {
  ImGuiIO& in = ImGui::GetIO();
  const ImVec2 open(843, 543), cover(475, 694);
  const auto put = [&](float x, float y) { in.AddMousePosEvent(x, y); };
  const auto button = [&](bool down) { in.AddMouseButtonEvent(0, down); };
  in.DisplaySize = open;
  {
    Ui ui(host, make(8, 8));
    put(-1, -1);
    frame(ui, 3);
    auto& m = ui.perform().mixer();

    // Its page away and back under a finger that moves meanwhile.
    ui.setMixPage(1);
    frame(ui, 3);
    Box b = ui.mixBox(1, Mix::Low);
    ui.finger(1, Touch::Down, mid(b).x, b.min.y + 8);
    const int low = m.eq(1, 0);
    ui.setMixPage(0);
    frame(ui, 3);
    ui.finger(1, Touch::Move, mid(b).x, b.min.y + 30);
    ui.setMixPage(1);
    frame(ui, 3);
    ui.finger(1, Touch::Move, mid(b).x, b.min.y + 31);
    ui.finger(1, Touch::Up, 0, 0);
    check(std::abs(m.eq(1, 0) - low) <= 12, "a fader that comes back under a finger does not jump: " + std::to_string(low) + " -> " + std::to_string(m.eq(1, 0)));

    for (const Mix knob : {Mix::Filter, Mix::Pan}) {
      const bool pan = knob == Mix::Pan;
      const auto value = [&] { return pan ? m.pan(1) : m.filter(1); };
      if (pan) m.setPan(1, 200);
      else m.setFilter(1, 500);
      const int was = value();
      b = ui.mixBox(1, knob);
      frame(ui, 40);
      ui.finger(1, Touch::Down, mid(b).x, mid(b).y);
      ui.setMixPage(0);
      frame(ui, 3);
      ui.finger(1, Touch::Move, mid(b).x + 120, mid(b).y);
      check(value() == was, pan ? "PAN that is not on the screen does not move" : "FILT that is not on the screen does not move");
      ui.finger(1, Touch::Up, 0, 0);
      ui.finger(1, Touch::Down, mid(b).x, mid(b).y);   // over the MIX page: not a second tap
      ui.finger(1, Touch::Up, 0, 0);
      ui.setMixPage(1);
      frame(ui, 3);
      check(value() == was, "and lifting over nothing is no tap");
    }

    // Something else moves a fader that is held after it moved.
    for (int byFinger = 0; byFinger < 2; byFinger++) {
      in.DisplaySize = open;
      ui.setInsets(0, 0, 0, 0);
      ui.setMixPage(0);
      m.setVolume(1, 130);
      put(-1, -1);
      frame(ui, 40);
      b = ui.mixBox(1, Mix::Volume);
      const float x = mid(b).x, y = mid(b).y;
      if (byFinger)
        ui.finger(1, Touch::Down, x, y);
      else {
        put(x, y);
        frame(ui);
        button(true);
      }
      frame(ui, 2);
      ui.setInsets(0, 0, 0, 40);   // the fader moves under the hand
      frame(ui, 3);
      const auto move = [&](float to) {
        if (byFinger) ui.finger(1, Touch::Move, to, y);
        else put(to, y);
        frame(ui, 2);
      };
      move(x + 3);
      m.setVolume(1, 20);
      frame(ui, 2);
      move(x + 4);
      check(std::abs(m.volume(1) - 20) <= 10, std::string("a held fader goes on from where a controller put it") + (byFinger ? ", under a finger: " : ": ") + std::to_string(m.volume(1)));
      if (byFinger)
        ui.finger(1, Touch::Up, 0, 0);
      else
        button(false);
      frame(ui, 2);
    }
    ui.setInsets(0, 0, 0, 0);

    // Two taps a finger's width apart.
    m.setVolume(1, 60);
    put(-1, -1);
    frame(ui, 40);
    b = ui.mixBox(1, Mix::Volume);
    for (int tap = 0; tap < 2; tap++) {
      put(b.min.x + 30.0f + (float)tap * 10.0f, mid(b).y);
      frame(ui);
      button(true);
      frame(ui, 2);
      button(false);
      frame(ui, 2);
    }
    check(m.volume(1) == tp::session::MixerState::kUnityVolume, "two taps 10 points apart reset a fader: " + std::to_string(m.volume(1)));
  }
  for (int byFinger = 0; byFinger < 2; byFinger++) {
    in.DisplaySize = cover;
    Ui ui(host, make(8, 8));
    put(-1, -1);
    frame(ui, 3);
    ui.setMapping(true);
    frame(ui, 3);
    for (const bool tracks : {false, true}) {
      const Box page = tracks ? ui.trackPageBox() : ui.scenePageBox();
      const bool before = ui.cellBox(0, 0).valid;
      if (byFinger) {
        ui.finger(2, Touch::Down, mid(page).x, mid(page).y);
        ui.finger(2, Touch::Up, 0, 0);
        frame(ui, 3);
      } else {
        click(ui, page);
      }
      check(page.valid && before && !ui.cellBox(0, 0).valid, std::string("with MIDI on the ") + (tracks ? "track" : "scene") + " page turns" + (byFinger ? " for a finger" : " for the mouse"));
      if (byFinger) {
        for (int k = 0; k < 8 && !ui.cellBox(0, 0).valid; k++) {
          ui.finger(2, Touch::Down, mid(page).x, mid(page).y);
          ui.finger(2, Touch::Up, 0, 0);
          frame(ui, 3);
        }
      } else {
        for (int k = 0; k < 8 && !ui.cellBox(0, 0).valid; k++) click(ui, page);
      }
    }
    ui.setMapping(false);
  }
  in.DisplaySize = ImVec2(1280, 800);
}

// ---- what real fingers found (decision 68) -------------------------------------------------------------------------------

void fingers(tp::HostCore& host) {
  ImGuiIO& in = ImGui::GetIO();
  const ImVec2 open(843, 543), cover(475, 694);
  const auto put = [&](float x, float y) { in.AddMousePosEvent(x, y); };
  const auto button = [&](bool down) { in.AddMouseButtonEvent(0, down); };

  // A held fader whose box moves or changes size goes on from where it is: no jump.
  enum { Volume, Low, Cross };
  static const char* const kWhat[3] = {"volume", "EQ low", "crossfader"};
  for (int which = Volume; which <= Cross; which++)
    for (int fold = 0; fold < 2; fold++)
      for (int byFinger = 0; byFinger < 2; byFinger++) {
        in.DisplaySize = open;
        Ui ui(host, make(8, 8));
        ui.setMixPage(which == Low ? 1 : 0);
        put(-1, -1);
        frame(ui, 3);
        const Mix control = which == Volume ? Mix::Volume : which == Low ? Mix::Low : Mix::Crossfader;
        const int track = which == Cross ? 0 : 1;
        const auto value = [&] {
          const auto& m = ui.perform().mixer();
          return which == Volume ? (double)m.volume(1) : which == Low ? (double)m.eq(1, 0) : (double)m.crossfader();
        };
        const Box b = ui.mixBox(track, control);
        const ImVec2 at(which == Cross ? b.min.x + (b.max.x - b.min.x) * 0.3f : mid(b).x, which == Cross ? mid(b).y : b.min.y + (b.max.y - b.min.y) * 0.3f);
        if (byFinger)
          ui.finger(1, Touch::Down, at.x, at.y);
        else {
          put(at.x, at.y);
          frame(ui);
          button(true);
        }
        frame(ui, 2);
        const double held = value();
        if (fold)
          in.DisplaySize = cover;
        else
          ui.setCueing(true);
        frame(ui, 3);
        const bool still = value() == held;
        if (byFinger)
          ui.finger(1, Touch::Move, at.x + 1, at.y + 1);
        else
          put(at.x + 1, at.y + 1);
        frame(ui, 2);
        const double range = which == Low ? 0.06 * std::max(1.0, std::fabs(held)) + 40.0 : which == Volume ? 10.0 : 0.05;   // about a pixel's worth
        const bool near = std::fabs(value() - held) <= range;
        if (byFinger)
          ui.finger(1, Touch::Up, 0, 0);
        else
          button(false);
        frame(ui, 2);
        check(still && near, std::string(kWhat[which]) + (byFinger ? " under a finger" : " under the mouse") + (fold ? " through a fold" : " as CUE opens") +
                                 ": " + std::to_string(held) + " -> " + std::to_string(value()));
      }

  // PAN: a dead zone, a notch at centre, two taps to centre; two flicks are not two taps.
  in.DisplaySize = open;
  {
    Ui ui(host, make(8, 8));
    ui.setMixPage(1);
    put(-1, -1);
    frame(ui, 3);
    auto& m = ui.perform().mixer();
    const Box b = ui.mixBox(1, Mix::Pan);
    const ImVec2 c = mid(b);
    m.setPan(1, 60);
    put(c.x, c.y);
    frame(ui);
    button(true);
    frame(ui);
    put(c.x + 4, c.y);
    frame(ui);
    check(m.pan(1) == 60, "PAN does not move for a finger that only rolls");
    bool notched = true, centred = false;
    for (int dx = 8; dx <= 150; dx++) {
      put(c.x + (float)dx, c.y);
      frame(ui);
      notched = notched && (m.pan(1) == 128 || std::abs((int)m.pan(1) - 128) > 6);
      centred = centred || m.pan(1) == 128;
    }
    button(false);
    frame(ui, 40);
    check(notched && centred, "PAN has a notch at centre");
    for (int finger = 0; finger < 2; finger++) {
      m.setPan(1, 200);
      for (int tap = 0; tap < 2; tap++) {
        if (finger) {
          ui.finger(1, Touch::Down, c.x, c.y);
          ui.finger(1, Touch::Up, 0, 0);
          frame(ui, 3);
        } else {
          put(c.x, c.y);
          frame(ui);
          button(true);
          frame(ui, 2);
          button(false);
          frame(ui, 2);
        }
      }
      check(m.pan(1) == 128, finger ? "two taps of a second finger centre PAN" : "two taps centre PAN");
      frame(ui, 40);
    }
    m.setPan(1, 250);
    for (int flick = 0; flick < 2; flick++) {
      put(c.x, c.y);
      frame(ui);
      button(true);
      frame(ui);
      put(c.x - 30, c.y);
      frame(ui);
      button(false);
      frame(ui, 2);
    }
    check(m.pan(1) != 128 && m.pan(1) < 250, "two quick flicks do not reset PAN: " + std::to_string(m.pan(1)));
  }

  // EDIT shows the pad it is about; CUE leaves the grid its scenes; a second finger turns the pages; four tracks stay.
  for (int folded = 0; folded < 2; folded++) {
    in.DisplaySize = folded ? cover : open;
    Ui ui(host, make(8, 8));
    put(-1, -1);
    frame(ui, 4);
    const int scene = scenesShown(ui, 8) - 1;
    click(ui, ui.cellBox(0, scene));
    ui.setEditing(true);
    frame(ui, 3);
    check(ui.cellBox(0, scene).valid, "EDIT has the selected pad on the screen");
    ui.setEditing(false);
    ui.setCueing(true);
    frame(ui, 3);
    check(scenesShown(ui, 8) >= 3, "CUE leaves the grid its scenes: " + std::to_string(scenesShown(ui, 8)));
    ui.setCueing(false);
    frame(ui, 3);
    for (const bool tracks : {false, true}) {
      const Box page = tracks ? ui.trackPageBox() : ui.scenePageBox();
      if (!page.valid) continue;
      std::vector<Box> before;
      for (int i = 0; i < 8; i++) before.push_back(tracks ? ui.cellBox(i, scene) : ui.cellBox(ui.cellBox(0, i).valid ? 0 : 4, i));
      ui.finger(2, Touch::Down, mid(page).x, mid(page).y);
      ui.finger(2, Touch::Up, 0, 0);
      frame(ui, 3);
      bool moved = false;
      for (int i = 0; i < 8; i++) moved = moved || before[(size_t)i].valid != (tracks ? ui.cellBox(i, scene) : ui.cellBox(ui.cellBox(0, i).valid ? 0 : 4, i)).valid;
      check(moved, tracks ? "a second finger turns the track page" : "a second finger turns the scene page");
    }
  }
  in.DisplaySize = ImVec2(360, 694);
  {
    Ui ui(host, make(4, 8));
    frame(ui, 4);
    check(tracksShown(ui, 4) == 4, "a set of four tracks has all four on a narrow cover");
  }

  // The strip: over the track heads, gone by a tap or by itself; a refused press says why for a moment.
  in.DisplaySize = cover;
  {
    Ui ui(host, make(8, 8));
    put(-1, -1);
    frame(ui, 4);
    ui.importSelected("/no/such/file.wav");
    frame(ui, 2);
    const Box strip = ui.errorBox();
    const Box first = ui.cellBox(0, 0), pages = ui.scenePageBox();
    check(strip.valid && strip.max.y <= first.min.y && strip.min.x >= first.min.x - 0.5f && !over(strip, pages) && !over(strip, ui.trackPageBox()) &&
              high(strip) >= 26.0f,
          "an error is a strip over the track heads, clear of the pads and the page buttons");
    click(ui, strip);
    check(!ui.errorBox().valid, "a click takes the strip away");
    ui.importSelected("/no/such/again.wav");
    frame(ui, 2);
    frame(ui, 60 * 9);
    check(!ui.errorBox().valid && !ui.error().empty(), "the strip goes by itself, the error stays");
    ui.importSelected("/no/such/other.wav");
    frame(ui, 2);
    ui.finger(3, Touch::Down, mid(ui.errorBox()).x, mid(ui.errorBox()).y);
    ui.finger(3, Touch::Up, 0, 0);
    frame(ui, 2);
    check(!ui.errorBox().valid, "a tap takes the strip away");
    click(ui, ui.cellBox(1, 1));   // a clip with no sound
    check(ui.errorBox().valid, "a pad that cannot play says so in the strip");
    frame(ui, 60 * 4);
    check(!ui.errorBox().valid, "and not for long");
  }

  // The cutout and the bars: nothing is drawn there, and the layout goes by the width that is left.
  const ImVec2 sizes[] = {open, cover, ImVec2(694, 475), ImVec2(1280, 800)};
  for (const ImVec2 size : sizes) {
    in.DisplaySize = size;
    Ui ui(host, make(8, 8));
    ui.setInsets(40, 30, 20, 24);
    put(-1, -1);
    bool fine = true;
    for (int state = 0; state < 4; state++) {
      ui.setEditing(state == 1);
      ui.setCueing(state == 2);
      ui.setMapping(state == 3);
      frame(ui, 3);
      fine = fine && clear(ui, 8, 8, ImVec2(size.x - 20, size.y - 24), ImVec2(40, 30));
    }
    check(fine, "every control is inside the safe area at " + std::to_string((int)size.x) + " x " + std::to_string((int)size.y));
  }
  for (const float width : {1100.0f, 740.0f}) {
    in.DisplaySize = ImVec2(width, 694);
    Ui ui(host, make(8, 8));
    frame(ui, 4);
    const bool panBefore = ui.mixBox(0, Mix::Pan).valid;
    const int tracksBefore = tracksShown(ui, 8);
    ui.setInsets(30, 0, 30, 0);
    frame(ui, 4);
    if (width > 1000)
      check(panBefore && !ui.mixBox(0, Mix::Pan).valid, "insets that leave 1040 make it the phone's layout");
    else
      check(tracksBefore > 4 && tracksShown(ui, 8) == 4, "insets that leave 680 make it the cover's");
  }
  in.DisplaySize = ImVec2(1280, 800);
}

// EDIT and STEMS keep the crossfader (decision 69), the clip panel's groups, and the wave's edges.
void step6(tp::HostCore& host, const std::filesystem::path& root) {
  namespace fs = std::filesystem;
  ImGuiIO& in = ImGui::GetIO();
  const ImVec2 was = in.DisplaySize;
  const fs::path dir = root / "step6";
  fs::remove_all(dir);
  fs::create_directories(dir);
  const std::string wav = (dir / "clicks.wav").string();
  undo_tests::writeClicks(wav, 8, 100.0);
  const auto clip = [](Ui& ui) -> const tp::session::Clip& { return *ui.perform().set().clip(ui.perform().set().clipAt(0, 0)); };
  const auto ready = [&](Ui& ui) {
    std::string why;
    ui.select(0, 0);
    ui.importSelected(wav, &why);
    undo_tests::heard(ui);
    frame(ui, 3);
  };
  const auto put = [&](float x, float y) { in.AddMousePosEvent(x, y); };
  const auto button = [&](bool down) { in.AddMouseButtonEvent(0, down); };
  const auto drag = [&](Ui& ui, ImVec2 from, ImVec2 to) {
    frame(ui, 30);
    put(from.x, from.y);
    frame(ui);
    button(true);
    frame(ui);
    put(to.x, to.y);
    frame(ui, 2);
    button(false);
    frame(ui, 2);
  };
  const auto tapAt = [&](Ui& ui, ImVec2 at) {
    put(at.x, at.y);
    frame(ui);
    button(true);
    frame(ui);
    button(false);
    frame(ui, 2);
  };

  for (const ImVec2 size : {ImVec2(1280, 800), ImVec2(843, 543), ImVec2(475, 694)}) {
    in.DisplaySize = size;
    put(-1.0f, -1.0f);
    const bool desk = size.x > 1084.0f;
    const std::string at = "step 6, " + std::to_string((int)size.x) + ": ";
    Ui ui(host, make(8, 8));
    ready(ui);
    tp::session::MixerState& mix = ui.perform().mixer();

    // The crossfader is in one place, and the mouse and a second finger move it, whatever else is shown.
    const Box fade = ui.mixBox(0, Mix::Crossfader), curve = ui.mixBox(0, Mix::Curve);
    static const char* const kStates[6] = {"playing", "EDIT", "CUE", "MIDI", "SET", "STEMS"};
    for (int state = 0; state < 6; state++) {
      ui.setEditing(state == 1 || state == 4);
      ui.setCueing(state == 2);
      ui.showSet(state == 4);
      ui.setMixPage(state == 5 ? 4 : 0);
      mix.setCrossfader(0.5);
      frame(ui, 30);
      check(same(fade, ui.mixBox(0, Mix::Crossfader)) && same(curve, ui.mixBox(0, Mix::Curve)), at + "the crossfader keeps its place with " + kStates[state]);
      if (state == 3) continue;   // MIDI: nothing acts (below)
      click(ui, ui.mixBox(0, Mix::Crossfader));
      drag(ui, mid(fade), ImVec2(fade.max.x - 2.0f, mid(fade).y));
      check(mix.crossfader() > 0.9, at + "the mouse moves it with " + kStates[state]);
      ui.finger(1, Touch::Down, fade.min.x + 2.0f, mid(fade).y);
      ui.finger(1, Touch::Up, 0.0f, 0.0f);
      check(mix.crossfader() < 0.1, at + "a second finger too, with " + kStates[state]);
      const auto before = mix.crossfaderCurve();
      ui.finger(1, Touch::Down, mid(curve).x, mid(curve).y);
      ui.finger(1, Touch::Up, 0.0f, 0.0f);
      check(mix.crossfaderCurve() != before, at + "and CURVE, with " + kStates[state]);
      frame(ui);
    }
    ui.setMapping(true);
    frame(ui, 2);
    check(same(fade, ui.mixBox(0, Mix::Crossfader)) && ui.pickAt(mid(fade).x, mid(fade).y) && ui.picked() && ui.picked()->target == Target::Crossfader,
          at + "with MIDI it is there to be picked");
    ui.setMapping(false);
    ui.setMixPage(0);
    ui.setEditing(true);
    frame(ui, 3);
    if (!desk) check(scenesShown(ui, 8) >= 3 && !ui.mixBox(0, Mix::Volume).valid, at + "EDIT leaves three scenes");

    // Every control of the panel is there, and large enough.
    std::vector<int> cells = {Ui::kMode, Ui::kQuantize, Ui::kLegato, Ui::kLoop, Ui::kGain, Ui::kFree, Ui::kSpeed, Ui::kStretch, Ui::kFileBpm,
                              Ui::kHalf, Ui::kDouble, Ui::kFind, Ui::kWarp, Ui::kImport, Ui::kTrim, Ui::kClear, Ui::kZoomOut, Ui::kZoomIn};
    if (desk) cells.push_back(Ui::kWave);
    bool there = true;
    for (int c : cells) {
      const Box b = ui.clipCell(c);
      there = there && b.valid && b.max.x <= size.x && b.max.y <= size.y && (desk || high(b) >= 36.0f);
    }
    check(there && ui.waveBox().valid && ui.edgeBox(0).valid && ui.edgeBox(1).valid && clear(ui, 8, 8, size), at + "every control of the clip is there");
    if (!desk)
      check(ui.waveBox().max.y <= ui.clipCell(Ui::kMode).min.y && ui.clipCell(Ui::kClear).max.y <= fade.min.y && ui.undoRedoBox(false).max.y <= ui.waveBox().min.y &&
                high(ui.undoRedoBox(false)) >= 32.0f,
            at + "title, wave, groups, crossfader");

    // FREE, SPEED, STRETCH: one choice of three, by the mouse and by a finger.
    click(ui, ui.tempoBox(2));
    check(clip(ui).sync && clip(ui).keepPitch, at + "STRETCH");
    const int depth = ui.undoDepth();
    click(ui, ui.tempoBox(2));
    check(clip(ui).sync && clip(ui).keepPitch && ui.undoDepth() == depth, at + "again is no edit");
    ui.finger(2, Touch::Down, mid(ui.tempoBox(0)).x, mid(ui.tempoBox(0)).y);
    ui.finger(2, Touch::Up, 0.0f, 0.0f);
    check(!clip(ui).sync && !clip(ui).keepPitch, at + "FREE, by a second finger");
    frame(ui, 2);
    click(ui, ui.tempoBox(1));
    check(clip(ui).sync && !clip(ui).keepPitch, at + "SPEED");
    ui.finger(2, Touch::Down, mid(ui.clipCell(Ui::kLegato)).x, mid(ui.clipCell(Ui::kLegato)).y);
    ui.finger(2, Touch::Up, 0.0f, 0.0f);
    check(clip(ui).legato, at + "LEGATO by a second finger");

    // A tap on an edge picks it and moves nothing; the step buttons and the arrows move it.
    const int64_t all = clip(ui).frames, beat = all / 8;
    frame(ui, 30);
    tapAt(ui, mid(ui.edgeBox(1)));
    check(ui.pickedEdge() == 2 && clip(ui).end == 0 && clip(ui).start == 0, at + "a tap on OUT picks it");
    check(ui.stepBox(0).valid && ui.stepBox(1).valid && ui.stepBox(0).max.x <= ui.stepBox(1).min.x && ui.stepBox(0).min.x >= ui.waveBox().min.x &&
              ui.stepBox(1).max.x <= ui.waveBox().max.x && !over(ui.stepBox(1), ui.edgeBox(1)) && high(ui.stepBox(0)) >= 32.0f,
          at + "with two step buttons in the wave");
    click(ui, ui.stepBox(0));
    check(clip(ui).regionEnd() == all - beat, at + "OUT a beat earlier: " + std::to_string((long long)clip(ui).regionEnd()));
    ui.finger(3, Touch::Down, mid(ui.stepBox(1)).x, mid(ui.stepBox(1)).y);
    ui.finger(3, Touch::Up, 0.0f, 0.0f);
    check(clip(ui).regionEnd() == all, at + "and later, by a second finger");
    frame(ui, 2);
    put(-1.0f, -1.0f);
    in.AddKeyEvent(ImGuiKey_LeftArrow, true);
    frame(ui, 2);
    in.AddKeyEvent(ImGuiKey_LeftArrow, false);
    frame(ui, 2);
    check(clip(ui).regionEnd() == all - beat, at + "the arrow key too");
    ui.finger(3, Touch::Down, mid(ui.edgeBox(0)).x, mid(ui.edgeBox(0)).y);
    ui.finger(3, Touch::Up, 0.0f, 0.0f);
    frame(ui, 2);
    click(ui, ui.stepBox(1));
    check(ui.pickedEdge() == 1 && clip(ui).start == 480 && clip(ui).regionEnd() == all - beat + 480, at + "IN takes the part with it, a hundredth of a second");

    // Two taps away from the edges show all of it; one does nothing.
    const Box wave = ui.waveBox();
    const ImVec2 middle(wave.min.x + (wave.max.x - wave.min.x) * 0.3f, wave.max.y - 4.0f);
    frame(ui, 45);   // well after the last step
    tapAt(ui, middle);
    check(clip(ui).start == 480 && ui.pickedEdge() == 0, at + "one tap changes nothing");
    tapAt(ui, middle);
    check(clip(ui).start == 0 && clip(ui).end == 0, at + "a double tap shows ALL");
    frame(ui, 30);
    tapAt(ui, mid(ui.edgeBox(1)));
    tapAt(ui, mid(ui.edgeBox(1)));
    check(ui.pickedEdge() == 2 && clip(ui).end == 0, at + "two taps on an edge are two taps on an edge");

    // Zoomed in, a drag away from the edges scrolls and edits nothing.
    frame(ui, 30);
    click(ui, ui.zoomBox(1));
    click(ui, ui.zoomBox(1));
    const float had = ui.waveX(0.0);
    const int steps = ui.undoDepth();
    drag(ui, ImVec2(wave.min.x + (wave.max.x - wave.min.x) * 0.6f, wave.max.y - 24.0f), ImVec2(wave.min.x + (wave.max.x - wave.min.x) * 0.3f, wave.max.y - 24.0f));
    check(ui.waveX(0.0) < had - 20.0f && ui.undoDepth() == steps && clip(ui).start == 0 && clip(ui).end == 0, at + "a drag scrolls");
    click(ui, ui.zoomBox(0));
    click(ui, ui.zoomBox(0));

    // An edge in the hand while the wave goes, or while something else moves the part: nothing is edited.
    frame(ui, 30);
    const ImVec2 end(ui.waveBox().max.x - 3.0f, mid(ui.waveBox()).y);
    put(end.x, end.y);
    frame(ui);
    button(true);
    frame(ui);
    put(end.x - 100.0f, end.y);
    frame(ui, 2);
    ui.setEditing(false);
    frame(ui, 2);
    ui.setEditing(true);
    frame(ui, 2);
    put(end.x - 200.0f, end.y);
    frame(ui, 2);
    button(false);
    frame(ui, 2);
    check(clip(ui).end == 0 && ui.undoDepth() == steps, at + "an edge held while EDIT goes is let go of");
    frame(ui, 30);
    put(end.x, end.y);
    frame(ui);
    button(true);
    frame(ui);
    put(end.x - 100.0f, end.y);
    frame(ui, 2);
    ui.stepEdge(1, 1);
    frame(ui, 2);
    button(false);
    frame(ui, 2);
    check(clip(ui).start == 480 && clip(ui).regionEnd() == all && ui.undoDepth() == steps + 1, at + "and one whose part another hand moved");

    // WAVE, on a desk, opens and closes the wave without EDIT.
    if (desk) {
      ui.setEditing(false);
      frame(ui, 2);
      check(!ui.waveBox().valid && ui.mixBox(0, Mix::Volume).valid && !ui.zoomBox(0).valid, at + "no wave without EDIT or WAVE");
      click(ui, ui.waveButtonBox());
      check(ui.waveBox().valid && !ui.mixBox(0, Mix::Volume).valid && same(fade, ui.mixBox(0, Mix::Crossfader)), at + "WAVE opens it in the faders' place");
      ui.finger(4, Touch::Down, mid(ui.waveButtonBox()).x, mid(ui.waveButtonBox()).y);
      ui.finger(4, Touch::Up, 0.0f, 0.0f);
      frame(ui, 2);
      check(!ui.waveBox().valid && ui.mixBox(0, Mix::Volume).valid, at + "and closes it, by a second finger");
    }
  }
  in.DisplaySize = was;
  fs::remove_all(dir);
}

// The review of decision 69, with a finger on the glass: it makes the window again with touch on, so it comes last.
void step6Touch(tp::HostCore& host, const std::filesystem::path& root) {
  namespace fs = std::filesystem;
  const fs::path dir = root / "step6touch";
  fs::remove_all(dir);
  fs::create_directories(dir);
  const std::string wav = (dir / "clicks.wav").string();
  undo_tests::writeClicks(wav, 8, 100.0);
  const auto window = [](float d, ImVec2 size) {
    tp::ui::Display x;
    x.d = d;
    x.unitsArePixels = true;
    x.platform = "linux";
    x.touch = true;
    tp::ui::init(x);
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = size;
    io.Fonts->Build();
    io.Fonts->SetTexID((ImTextureID)(intptr_t)1);
    border = 1.5f * d;
  };
  const auto clip = [](Ui& ui) -> const tp::session::Clip& { return *ui.perform().set().clip(ui.perform().set().clipAt(0, 0)); };
  const auto put = [](ImVec2 at) { ImGui::GetIO().AddMousePosEvent(at.x, at.y); };
  const auto button = [](bool down) { ImGui::GetIO().AddMouseButtonEvent(0, down); };
  const auto tapAt = [&](Ui& ui, ImVec2 at) {
    put(at);
    frame(ui);
    button(true);
    frame(ui);
    button(false);
    frame(ui, 2);
  };
  const auto drag = [&](Ui& ui, ImVec2 from, float by) {
    put(from);
    frame(ui);
    button(true);
    frame(ui);
    put(ImVec2(from.x + by, from.y));
    frame(ui, 2);
    button(false);
    frame(ui, 2);
  };

  for (const ImVec2 size : {ImVec2(1280, 800), ImVec2(843, 543), ImVec2(600, 900), ImVec2(475, 694)}) {
    window(1.0f, size);
    const std::string at = "step 6 by touch, " + std::to_string((int)size.x) + ": ";
    Ui ui(host, make(8, 8));
    std::string why;
    ui.select(0, 0);
    ui.importSelected(wav, &why);
    undo_tests::heard(ui);
    ui.setEditing(true);
    frame(ui, 40);
    const int64_t all = clip(ui).frames, beat = all / 8;
    // A list opens for a second finger, as its button does for the first.
    for (const int cell : {(int)Ui::kMode, (int)Ui::kQuantize}) {
      ui.finger(2, Touch::Down, mid(ui.clipCell(cell)).x, mid(ui.clipCell(cell)).y);
      ui.finger(2, Touch::Up, 0.0f, 0.0f);
      frame(ui, 3);
      check(ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel), at + "a second finger opens a list");
      tapAt(ui, ImVec2(2.0f, 2.0f));
      frame(ui, 30);
    }
    const Box wave = ui.waveBox();
    const float wide = wave.max.x - wave.min.x;
    const ImVec2 low(wave.min.x + wide * 0.3f, wave.max.y - 4.0f);

    // The step buttons stay where they are while one edge is picked, and a tap among the steps unpicks nothing.
    tapAt(ui, mid(ui.edgeBox(1)));
    const Box earlier = ui.stepBox(0), later = ui.stepBox(1);
    bool stayed = earlier.valid && later.valid;
    for (int i = 0; i < 4; i++) {
      tapAt(ui, mid(earlier));
      frame(ui, 4);
      stayed = stayed && same(earlier, ui.stepBox(0)) && same(later, ui.stepBox(1));
    }
    check(stayed && clip(ui).regionEnd() == all - 4 * beat, at + "four quick steps under one finger");
    tapAt(ui, low);
    tapAt(ui, low);
    check(ui.pickedEdge() == 2 && clip(ui).regionEnd() == all - 4 * beat, at + "two taps that just missed are no double tap");
    tapAt(ui, mid(ui.edgeBox(0)));
    check(ui.pickedEdge() == 1 && !same(earlier, ui.stepBox(0)), at + "another pick moves them");

    // ALL is a step of UNDO of its own, also right after a drag.
    frame(ui, 45);
    ui.setRegion(0, 0);
    frame(ui, 80);
    const int depth = ui.undoDepth();
    drag(ui, ImVec2(ui.waveBox().max.x - 3.0f, mid(wave).y), -wide * 0.25f);
    tapAt(ui, low);
    tapAt(ui, low);
    check(clip(ui).end == 0 && ui.undoDepth() == depth + 2, at + "a drag and ALL are two steps: " + std::to_string(ui.undoDepth() - depth));

    // A warped clip with beats close together scrolls under a finger; zoomed in, its markers are taken.
    ui.edit([&](tp::session::Set* set, std::string*) {
      tp::session::Clip* c = set->clip(set->clipAt(0, 0));
      c->warp.clear();
      for (int i = 0; i <= 64; i++) {
        tp::session::WarpMarker m;
        m.frame = all * i / 64;
        m.beat = i;
        c->warp.push_back(m);
      }
      c->rewarp();
      return true;
    }, "warp");
    frame(ui, 40);
    const auto marks = [&] {
      std::vector<int64_t> out;
      for (const tp::session::WarpMarker& m : clip(ui).warp) out.push_back(m.frame);
      return out;
    };
    const std::vector<int64_t> were = marks();
    ui.zoomWave(2.0, (double)all * 0.5);
    frame(ui, 2);
    int scrolled = 0;
    for (int i = 0; i < 12; i++) {
      const float x0 = ui.waveX(0.0);
      drag(ui, ImVec2(wave.min.x + wide * (0.3f + 0.03f * (float)i), mid(wave).y), i % 2 ? 60.0f : -60.0f);
      scrolled += std::fabs(ui.waveX(0.0) - x0) > 20.0f;
    }
    check(scrolled == 12 && marks() == were, at + "twelve drags among close markers scroll: " + std::to_string(scrolled));
    // An edge out of sight has no tag and is not dragged from the window's side.
    check(!ui.edgeBox(0).valid && !ui.edgeBox(1).valid, at + "no tag for an edge out of view");
    drag(ui, ImVec2(wave.max.x - 6.0f, wave.max.y - 6.0f), -100.0f);
    check(clip(ui).start == 0 && clip(ui).end == 0, at + "and the corner edits nothing");
    ui.zoomWave(0.001, 0.0);
    frame(ui);
    ui.zoomWave(16.0, (double)all * 0.5);
    frame(ui, 2);
    drag(ui, ImVec2(ui.waveX((double)were[32]), mid(wave).y), 30.0f);
    check(marks() != were, at + "zoomed in, a marker is dragged");
  }

  // The Fold's screens, with what the system covers: the crossfader stays, nothing lies on anything, the faders are capped.
  const auto stemmed = [] {
    tp::session::Set set = make(8, 8);
    tp::session::Clip& c = set.clips[(size_t)set.clipAt(0, 0)];
    c.song = "x.json";
    std::vector<tp::session::StemGroup> groups;
    for (int i = 0; i < 8; i++) {
      tp::session::StemGroup g;
      g.id = i + 1;
      g.name = "Percussion and noises";
      g.tracks = 1u << i;
      groups.push_back(g);
    }
    c.setStemGroups(groups);
    return set;
  };
  struct Screen {
    float d, w, h, least, scenes;
  };
  for (const Screen s : {Screen{2.625f, 1080, 2520, 165, 3}, Screen{2.625f, 2520, 1080, 30, 1}, Screen{2.625f, 2184, 1968, 165, 3},
                         Screen{2.625f, 1968, 2184, 165, 3}, Screen{1, 1280, 800, 165, 6}, Screen{1, 1280, 600, 145, 2},
                         Screen{1, 800, 380, 89, 1}, Screen{1, 694, 475, 40, 1}}) {
    const ImVec2 size(s.w, s.h);
    window(s.d, size);
    const std::string at = "step 6 by touch, " + std::to_string((int)s.w) + "x" + std::to_string((int)s.h) + ": ";
    Ui ui(host, stemmed());
    ui.select(0, 0);
    if (s.d > 1.0f) ui.setInsets(0, 100, 0, 60);
    const ImVec2 to(s.w, s.h - (s.d > 1.0f ? 60.0f : 0.0f)), from(0.0f, s.d > 1.0f ? 100.0f : 0.0f);
    frame(ui, 3);
    const Box fade = ui.mixBox(0, Mix::Crossfader);
    static const char* const kStates[4] = {"playing", "EDIT", "STEMS", "STEMS with CUE"};
    for (int state = 0; state < 4; state++) {
      ui.setEditing(state == 1);
      ui.setCueing(state == 3);
      ui.setMixPage(state >= 2 ? 4 : 0);
      frame(ui, 3);
      check(same(fade, ui.mixBox(0, Mix::Crossfader)) && clear(ui, 8, 8, to, from), at + "crossfader and no overlap, " + kStates[state]);
      if (state == 2) {
        const float fader = high(ui.mixBox(1, Mix::StemLevel)) / s.d;
        check(fader >= s.least && fader <= 205.0f && (float)scenesShown(ui, 8) >= s.scenes,
              at + "stem faders " + std::to_string((int)fader) + ", scenes " + std::to_string(scenesShown(ui, 8)));
      }
      if (state == 3) check(scenesShown(ui, 8) >= (s.w == 2520 ? 1 : 2), at + "CUE leaves pads to press");
    }
  }
  border = 1.5f;
  fs::remove_all(dir);
}

// ---- the desk's mixer on one page, and the green marks (decision 71) -----------------------------------------------------
void step7(tp::HostCore& host) {
  ImGuiIO& in = ImGui::GetIO();
  const ImVec2 was = in.DisplaySize;
  const auto size = [&](Ui& ui, float w, float h) {
    in.DisplaySize = ImVec2(w, h);
    in.AddMousePosEvent(-1.0f, -1.0f);
    frame(ui, 3);
  };
  const auto tapWith = [&](Ui& ui, const Box& b) {
    ui.finger(2, Touch::Down, mid(b).x, mid(b).y);
    ui.finger(2, Touch::Up, 0.0f, 0.0f);
    frame(ui, 2);
  };
  const Mix kAll[] = {Mix::Volume, Mix::Pan, Mix::Low, Mix::Mid, Mix::High, Mix::Filter, Mix::Delay, Mix::Reverb, Mix::Echo, Mix::Mute, Mix::Solo, Mix::Assign};
  const auto every = [&](const Ui& ui, int tracks) {
    bool all = ui.mixBox(0, Mix::Crossfader).valid && ui.mixBox(0, Mix::Curve).valid && ui.viewBox(0).valid && ui.viewBox(1).valid;
    for (int t = 0; t < tracks; t++)
      for (Mix c : kAll) all = all && ui.mixBox(t, c).valid;
    return all;
  };
  Ui ui(host, make(8, 8));
  tp::session::MixerState& mix = ui.perform().mixer();
  for (const ImVec2 s : {ImVec2(1280, 800), ImVec2(1280, 720), ImVec2(1100, 700), ImVec2(1440, 900), ImVec2(1920, 1080)}) {
    size(ui, s.x, s.y);
    const std::string at = "one page, " + std::to_string((int)s.x) + "x" + std::to_string((int)s.y) + ": ";
    check(ui.onePage() && every(ui, 8) && clear(ui, 8, 8, s) && scenesShown(ui, 8) >= 4, at + "every control at once, on no other, inside");
    check(!ui.mixBox(0, Mix::Page).valid && !ui.mixBox(2, Mix::Page).valid && !ui.mixBox(0, Mix::Repeat).valid, at + "no tabs, and the repeat is shut");
    check(high(ui.cellBox(0, 0)) >= 33.5f, at + "pads of 34");
  }
  size(ui, 1280, 800);
  check(scenesShown(ui, 8) == 8, "one page, 1280x800: all eight scenes, as the mockup");

  // Each control, by the mouse or a second finger, the menu and the controller.
  const Box vol = ui.mixBox(1, Mix::Volume);
  click(ui, ui.mixBox(1, Mix::Mute));
  tapWith(ui, ui.mixBox(2, Mix::Mute));
  click(ui, ui.mixBox(1, Mix::Solo));
  tapWith(ui, ui.mixBox(2, Mix::Solo));
  check(mix.mute(1) && mix.mute(2) && mix.solo(1) && mix.solo(2), "one page: M and S, mouse and second finger");
  const auto side = mix.crossfaderAssign(3);
  click(ui, ui.mixBox(3, Mix::Assign));
  const auto once = mix.crossfaderAssign(3);
  tapWith(ui, ui.mixBox(3, Mix::Assign));
  check(once != side && mix.crossfaderAssign(3) != once, "one page: the side, mouse and second finger");
  const int echo = mix.echo(0);
  click(ui, ui.mixBox(0, Mix::Echo));
  tapWith(ui, ui.mixBox(0, Mix::Echo));
  check(mix.echo(0) == (echo + 2) % 4, "one page: the delay's time, mouse and second finger");
  for (const Mix c : {Mix::Volume, Mix::Pan, Mix::Low, Mix::Mid, Mix::High, Mix::Filter, Mix::Delay, Mix::Reverb}) {
    const Box b = ui.mixBox(4, c);
    const auto value = [&] {
      return c == Mix::Volume ? mix.volume(4) : c == Mix::Pan ? mix.pan(4) : c == Mix::Filter ? mix.filter(4)
             : c == Mix::Delay ? mix.send(4, 0) : c == Mix::Reverb ? mix.send(4, 1) : mix.eq(4, (int)c - (int)Mix::Low);
    };
    const bool upright = c == Mix::Low || c == Mix::Mid || c == Mix::High;
    const int before = value();
    ui.finger(2, Touch::Down, upright ? mid(b).x : b.min.x + (b.max.x - b.min.x) * 0.8f, upright ? b.max.y - 3.0f : mid(b).y);
    ui.finger(2, Touch::Up, 0.0f, 0.0f);
    frame(ui, 2);
    const std::string which = "one page: control " + std::to_string((int)c);
    check(value() != before, which + " moves for a second finger");
    frame(ui, 30);
    click(ui, b, 1);
    check(ui.menuItem(0).valid && ui.menuItem(1).valid, which + " has its menu");
    click(ui, ui.menuItem(0));
    ui.setMapping(true);
    frame(ui, 2);
    check(ui.pickAt(mid(b).x, mid(b).y) && ui.picked() && ui.picked()->track == 4 && same(ui.targetBox(ui.picked()->target, 4, 0), ui.mixBox(4, c)), which + " is picked for MIDI");
    ui.setMapping(false);
    frame(ui, 2);
  }

  // CUE, MIDI, SET and the question take nothing of the mixer.
  const auto boxes = [&] {
    std::vector<Box> out = {ui.mixBox(0, Mix::Crossfader), ui.mixBox(0, Mix::Curve), ui.viewBox(0), ui.viewBox(1), ui.cellBox(0, 0), ui.cellBox(7, 7)};
    for (int t = 0; t < 8; t++)
      for (Mix c : kAll) out.push_back(ui.mixBox(t, c));
    return out;
  };
  frame(ui, 3);
  const std::vector<Box> playing = boxes();
  for (int state = 0; state < 4; state++) {
    ui.setCueing(state == 0);
    ui.setMapping(state == 1);
    ui.showSet(state == 2);
    if (state == 3) {
      ui.edit([](tp::session::Set* s, std::string*) { s->name += "!"; return true; }, "test");
      ui.askQuit();
    }
    frame(ui, 3);
    const std::vector<Box> then = boxes();
    bool still = true;
    for (size_t i = 0; i < then.size(); i++) still = still && same(then[i], playing[i]);
    const Box its = state == 0 ? ui.cueOutBox(1) : state == 1 ? ui.midiModeBox() : state == 2 ? ui.saveBox() : ui.askBox(Ui::Answer::Cancel);
    check(still && its.valid && its.min.y >= ui.mixBox(0, Mix::Crossfader).max.y && its.max.y <= 800.0f && clear(ui, 8, 8, in.DisplaySize),
          std::string("one page: the mixer stays, with ") + (state == 0 ? "CUE" : state == 1 ? "MIDI" : state == 2 ? "SET" : "the question") + " under it");
    ui.answer(Ui::Answer::Cancel);
    ui.showSet(false);
  }
  ui.setCueing(false);
  ui.setMapping(false);
  frame(ui, 3);

  // REPEAT and STEMS open where the rows are, and close.
  click(ui, ui.viewBox(0));
  check(ui.mixBox(0, Mix::Repeat).valid && ui.mixBox(7, Mix::Repeat).valid && !ui.mixBox(0, Mix::Volume).valid && !ui.mixBox(0, Mix::Delay).valid &&
            ui.mixBox(0, Mix::Mute).valid && clear(ui, 8, 8, in.DisplaySize), "one page: REPEAT in the rows' place");
  const Box pads = ui.mixBox(0, Mix::Repeat);
  ui.finger(1, Touch::Down, pads.min.x + 4.0f, pads.min.y + 4.0f);
  frame(ui);
  check(ui.perform().repeat(0) == 1.0, "one page: a finger holds a repeat");
  tapWith(ui, ui.viewBox(0));
  check(ui.perform().repeat(0) == 0.0 && same(ui.mixBox(1, Mix::Volume), vol), "one page: REPEAT again, by a second finger: the rows are back and the repeat is let go");
  ui.finger(1, Touch::Up, 0.0f, 0.0f);
  tapWith(ui, ui.viewBox(1));
  check(!ui.mixBox(0, Mix::Volume).valid && ui.viewBox(1).valid && clear(ui, 8, 8, in.DisplaySize), "one page: STEMS in the rows' place");
  click(ui, ui.viewBox(1));
  check(every(ui, 8), "one page: and closed");
  ui.setMapping(true);
  frame(ui, 2);
  check(ui.pickAt(mid(ui.viewBox(0)).x, mid(ui.viewBox(0)).y), "one page: REPEAT opens with MIDI on");
  frame(ui, 2);
  const Box step = ui.targetBox(Target::Repeat, 0, 0);
  check(step.valid && ui.pickAt(mid(step).x, mid(step).y), "one page: and its steps are picked");
  ui.setMapping(false);
  ui.setMixPage(0);

  // A short fader's value is whole, without its unit, or not there: never under the cap.
  {
    const auto wide = [](const std::string& t) { return 6.0f * (float)t.size(); };
    const auto place = [&](const char* value, float cap, float width, float* x) {
      *x = width - wide(value) - 8.0f;
      return tp::ui::placeValue(value, 0.0f, width, cap - 3.0f, cap + 3.0f, 1.0f, wide, x);
    };
    float x = 0.0f;
    check(place("35%", 9.0f, 100.0f, &x) == "35%" && x == 74.0f, "value: at the far end when that is clear");
    check(place("35%", 16.0f, 31.0f, &x) == "35" || place("35%", 16.0f, 31.0f, &x).empty(), "value: no room for the unit");
    check(place("35%", 12.0f, 31.0f, &x) == "35" && x >= 15.0f && x + 12.0f <= 30.0f, "value: without its unit, beside the cap");
    check(place("100%", 15.0f, 31.0f, &x).empty(), "value: nothing rather than a cut number");
    check(place("35%", 40.0f, 48.0f, &x) == "35%" && x + 18.0f <= 37.0f, "value: before the cap");
  }

  // The EQ's tab counts PAN only where PAN is on that page.
  mix.setPan(6, 30);
  size(ui, 1280, 560);
  check(!ui.onePage() && ui.tabMarks() == 0 && ui.headMarks(6).eq, "marks: a low desk's EQ tab has no PAN, its head says EQ");
  size(ui, 843, 543);
  check(ui.tabMarks() == 2, "marks: a phone's EQ tab has its PAN");
  mix.setPan(6, tp::session::MixerState::kCentrePan);

  // A phone holds a repeat through a change of page.
  ui.setMixPage(2);
  frame(ui, 3);
  const Box hold = ui.mixBox(0, Mix::Repeat);
  ui.finger(1, Touch::Down, hold.min.x + 4.0f, hold.min.y + 4.0f);
  frame(ui);
  ui.setMixPage(3);
  frame(ui, 3);
  check(ui.mixBox(0, Mix::Delay).valid && ui.perform().repeat(0) == 1.0, "a phone's repeat stays held while its send is up");
  ui.finger(1, Touch::Up, 0.0f, 0.0f);
  frame(ui);
  check(ui.perform().repeat(0) == 0.0, "and goes with the finger");
  ui.setMixPage(0);

  // 1280x600 has the one page, for eight scenes too.
  size(ui, 1280, 600);
  check(ui.onePage() && every(ui, 8) && clear(ui, 8, 8, in.DisplaySize) && scenesShown(ui, 8) >= 4 && high(ui.cellBox(0, 0)) >= 33.5f,
        "1280x600: one page, " + std::to_string(scenesShown(ui, 8)) + " scenes");
  size(ui, 1280, 800);

  // Too low for it: pages, on the page the person had; a hand on a fader keeps its value through the change.
  ui.setMixPage(1);
  size(ui, 1280, 560);
  check(!ui.onePage() && ui.mixBox(1, Mix::Page).valid && ui.mixBox(0, Mix::Low).valid && !ui.mixBox(0, Mix::Volume).valid && !ui.viewBox(0).valid &&
            clear(ui, 8, 8, in.DisplaySize), "1280x560: pages, on the EQ page as before");
  size(ui, 1280, 800);
  check(ui.onePage() && every(ui, 8), "1280x800 again: one page");
  size(ui, 1280, 560);
  check(ui.mixBox(0, Mix::Low).valid && !ui.mixBox(0, Mix::Volume).valid, "1280x560 again: still the EQ page");
  ui.setMixPage(0);
  size(ui, 1280, 800);
  mix.setVolume(5, 180);
  frame(ui, 30);
  const Box held = ui.mixBox(5, Mix::Volume);
  in.AddMousePosEvent(mid(held).x, mid(held).y);
  frame(ui);
  in.AddMouseButtonEvent(0, true);
  frame(ui, 2);
  const int under = mix.volume(5);
  in.DisplaySize = ImVec2(1280, 560);
  frame(ui, 3);
  check(!ui.onePage() && std::abs(mix.volume(5) - under) <= 1, "a held fader keeps its value into pages: " + std::to_string(under) + " -> " + std::to_string(mix.volume(5)));
  in.DisplaySize = ImVec2(1280, 800);
  frame(ui, 3);
  check(std::abs(mix.volume(5) - under) <= 1, "and back");
  in.AddMouseButtonEvent(0, false);
  frame(ui, 2);

  // The marks: a track's on its head, any track's on a phone's and a low desk's tabs.
  Ui far(host, make(32, 8));
  tp::session::MixerState& m = far.perform().mixer();
  for (const ImVec2 s : {ImVec2(1280, 800), ImVec2(1280, 560), ImVec2(843, 543), ImVec2(475, 694)}) {
    const std::string at = "marks, " + std::to_string((int)s.x) + "x" + std::to_string((int)s.y) + ": ";
    size(far, s.x, s.y);
    check(far.tabMarks() == 0 && !far.headMarks(0).eq && !far.headMarks(0).fx && !far.headMarks(0).mark.valid, at + "none at rest");
    m.setEq(30, 1, 200);
    frame(far, 2);
    const bool tabs = !far.onePage();
    check(far.tabMarks() == (tabs ? 2 : 0) && !far.headMarks(0).eq, at + "a track off the page marks the EQ tab alone");
    m.setSend(31, 1, 20);
    frame(far, 2);
    check(far.tabMarks() == (tabs ? 6 : 0), at + "and FX");
    m.setEq(30, 1, 255);
    m.setSend(31, 1, 0);
    m.setFilter(0, 300);
    m.setSend(0, 0, 5);
    m.setPan(1, 10);
    far.perform().setRepeat(2, 0.25);
    m.setSolo(0, true);
    frame(far, 1);
    bool fine = far.headMarks(0).eq && far.headMarks(0).fx && far.headMarks(1).eq && !far.headMarks(1).fx;
    for (int t = 0; t < 3; t++) {
      const Ui::HeadMarks h = far.headMarks(t);
      if (t == 2 && !h.fx) continue;   // (the frame lets a repeat go that nothing holds)
      fine = fine && h.mark.valid && (!h.name.valid || h.name.max.x <= h.mark.min.x) && h.mark.max.x <= far.cellBox(t, 0).max.x + 0.5f;
    }
    check(fine, at + "heads say EQ and FX, clear of the name");
    far.perform().setRepeat(2, 0.0);
    m.setFilter(0, 0);
    m.setSend(0, 0, 0);
    m.setPan(1, tp::session::MixerState::kCentrePan);
    m.setSolo(0, false);
    frame(far, 2);
    check(far.tabMarks() == 0 && !far.headMarks(0).mark.valid, at + "and they go");
  }
  in.DisplaySize = was;
}

}  // namespace phone_tests

// ---- out of sight and the panels over the grid (decision 70) -----------------------------------------------------------
namespace away_tests {

using phone_tests::make;
using phone_tests::same;
using phone_tests::scenesShown;
using tp::ui::Ui;
using Box = tp::ui::Ui::Box;
using Mix = tp::ui::Ui::MixControl;
using Target = tp::session::MidiTarget;

struct FakeInput : tp::midi::Input {
  bool plugged = true;
  std::vector<std::string> devices() const override { return plugged ? std::vector<std::string>{"fake"} : std::vector<std::string>(); }
  unsigned generation() const override { return 1; }
  void send(int status, int number, int value) { queue_.push({(uint8_t)status, (uint8_t)number, (uint8_t)value}); }
};

// pumpAway() as the phone calls it, with no ImGui context, until `done`. The cap is far over what is waited for (two seconds
// of audio at the most): a loaded runner is slow, not wrong.
bool awayUntil(Ui& ui, const std::function<bool()>& done) {
  ImGuiContext* context = ImGui::GetCurrentContext();
  ImGui::SetCurrentContext(nullptr);
  bool ok = false;
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(15);
  while (!ok && std::chrono::steady_clock::now() < end) {
    ui.pumpAway();
    ok = done();
    if (!ok) std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  ImGui::SetCurrentContext(context);
  return ok;
}

void away(tp::HostCore& host, const std::filesystem::path& root) {
  namespace fs = std::filesystem;
  ImGuiIO& in = ImGui::GetIO();
  const ImVec2 was = in.DisplaySize;
  in.DisplaySize = ImVec2(475, 694);
  in.AddMousePosEvent(-1.0f, -1.0f);
  const fs::path dir = root / "away";
  fs::remove_all(dir);
  fs::create_directories(dir);
  const std::string wav = (dir / "clicks.wav").string();
  undo_tests::writeClicks(wav, 8, 400.0);
  {
    Ui ui(host, make(4, 4));
    for (int t = 0; t < 2; t++)
      for (int s = 0; s < 2; s++) {
        ui.select(t, s);
        ui.importSelected(wav);
      }
    undo_tests::heard(ui);
    ui.setBpm(400.0);
    ui.edit([](tp::session::Set* s, std::string*) {
      tp::session::MidiBinding b;
      if (tp::session::midiLearn({0x90, 40, 100}, Target::Pad, 1, 0, &b)) s->midi.push_back(b);
      if (tp::session::midiLearn({0x90, 41, 100}, Target::Play, 0, 0, &b)) s->midi.push_back(b);
      return true;
    }, "test");
    FakeInput keys;
    ui.setMidiInput(&keys);
    ui.start();
    frame(ui, 2);

    check(host.running() && !ui.audible(), "away: a grid that runs with nothing on it is not heard");
    check(!ui.leave() && !host.running() && !ui.away(), "away: ... so leaving stops the audio, as before");
    ui.comeBack(&keys);
    check(host.running() && ui.perform().playing(), "away: and coming back starts it again");

    ui.perform().press(0, 0);
    check(ui.audible() && ui.playingOn(), "away: a queued launch is something to hear");
    check(awayUntil(ui, [&] { return ui.perform().playingClip(0) >= 0; }), "away: it starts");
    frame(ui, 2);
    const int clip = ui.perform().playingClip(0);
    check(ui.leave() && ui.away() && host.running() && ui.playingOn(), "away: leaving a set that plays keeps it playing");
    const int64_t left = host.frames();
    check(awayUntil(ui, [&] { return host.frames() > left + 96000; }), "away: the clock goes on");
    check(ui.perform().playingClip(0) == clip, "away: and the clip");

    // A launch queued by hand before, and one from the controller while away.
    ui.perform().press(0, 1);
    keys.send(0x90, 40, 100);
    check(awayUntil(ui, [&] { return ui.perform().playingClip(0) != clip && ui.perform().playingClip(1) >= 0; }),
          "away: a queued launch lands, and the controller launches");
    keys.send(0x80, 40, 0);
    const int64_t before = host.frames();
    const int now = ui.perform().playingClip(0);
    ui.comeBack(&keys);
    frame(ui, 3);
    check(!ui.away() && host.running() && host.frames() >= before && before > 96000 && ui.perform().playingClip(0) == now,
          "away: coming back restarts nothing");
    check(host.reopenOutput() && host.running() && host.frames() >= before, "away: an output opened again keeps the frames");
    const int64_t reopened = host.frames();
    check(awayUntil(ui, [&] { return host.frames() > reopened + 4800; }) && ui.perform().playingClip(0) == now && !host.revive(),
          "away: ... and the clock and the clip go on");

    // A second leave (APP_CMD_STOP after the pause) changes nothing, and silence is not kept up. (With a controller there it
    // is, for some minutes: it may launch the next clip. Android's input is there with no controller too.)
    keys.plugged = false;
    check(ui.leave() && ui.leave() && ui.away(), "away: leaving twice");
    for (int track = 0; track < 4; track++) ui.perform().stopTrack(track);
    check(awayUntil(ui, [&] { return !ui.audible(); }) && host.running(), "away: silent, and still up for a moment");
    bool down = false;
    for (int i = 0; i < 5 && !down; i++) down = awayUntil(ui, [&] { return !host.running(); });
    check(down && !ui.away() && !ui.playingOn(), "away: after some seconds of nothing the audio stops");
    check(!ui.leave() && !host.running(), "away: a leave after that leaves it stopped");
    ui.comeBack(&keys);
    check(host.running() && ui.perform().playing(), "away: and coming back starts the grid");

    // An output that asks for nothing is opened again.
    const int64_t had = host.frames();
    check(awayUntil(ui, [&] { return host.frames() > had + 4800; }), "away: it runs");
    host.closeOutputForTest();
    const int64_t stuck = host.frames();
    bool again = false;
    for (int i = 0; i < 4 && !again; i++) again = awayUntil(ui, [&] { return host.frames() > stuck + 4800; });
    check(again, "away: a silent output is opened again, and the clock goes on");
    ui.perform().press(0, 0);

    // STOP from the notification.
    check(ui.leave(), "away: left again");
    ui.stopFromOutside();
    check(awayUntil(ui, [&] { return !host.running(); }) && !ui.away() && !ui.playingOn(), "away: STOP from outside stops the audio");
    keys.send(0x90, 40, 100);
    awayUntil(ui, [] { return true; });
    check(!host.running(), "away: and a pad on the controller does not start it");
    ui.comeBack(&keys);
    frame(ui, 3);
    check(!host.running() && !ui.perform().playing(), "away: what stopped stays stopped");

    // PLAY on the controller stops it too.
    ui.start();
    ui.perform().press(0, 0);
    check(ui.leave(), "away: left with a launch that is only queued");
    keys.send(0x90, 41, 100);
    check(awayUntil(ui, [&] { return !host.running(); }) && !ui.away(), "away: the controller's PLAY stops it");
    ui.comeBack(&keys);

    // Stopped before it is left: nothing changes.
    check(!ui.leave() && !host.running(), "away: a stopped grid is left stopped");
    ui.comeBack(&keys);
    check(!host.running(), "away: and comes back stopped");

    // STOP from outside with the app in sight is the STOP button.
    ui.start();
    ui.perform().press(0, 0);
    ui.stopFromOutside();
    check(host.running() && !ui.perform().playing() && !ui.playingOn(), "away: STOP from outside, in sight");
    ui.setMidiInput(nullptr);
    host.stop();
    ui.onHostStopped();
  }
  in.DisplaySize = was;
  fs::remove_all(dir);
}

// CUE and MIDI on a phone: between the grid and the mixer, which does not move, and no pad does.
void panels(tp::HostCore& host) {
  ImGuiIO& in = ImGui::GetIO();
  const ImVec2 was = in.DisplaySize;
  in.AddMousePosEvent(-1.0f, -1.0f);
  struct Window { float w, h, l, t, r, b; };
  for (const Window win : {Window{843, 543, 0, 0, 0, 0}, Window{475, 694, 0, 0, 0, 0}, Window{411, 960, 0, 0, 0, 0}, Window{390, 880, 0, 0, 0, 0},
                           Window{832, 750, 0, 0, 0, 0}, Window{411, 960, 0, 38, 0, 0}, Window{843, 543, 30, 0, 30, 12}, Window{475, 694, 0, 38, 0, 0}}) {
    in.DisplaySize = ImVec2(win.w, win.h);
    const std::string at = "panels, " + std::to_string((int)win.w) + "x" + std::to_string((int)win.h) + (win.t + win.l > 0 ? " inset" : "") + ": ";
    for (const int scenes : {4, 8}) {
      Ui ui(host, make(8, scenes));
      ui.setInsets(win.l, win.t, win.r, win.b);
      frame(ui, 3);
      const auto mixer = [&] {
        std::vector<Box> out;
        for (int t = 0; t < 8; t++)
          for (Mix c : {Mix::Volume, Mix::Mute, Mix::Solo, Mix::Assign}) out.push_back(ui.mixBox(t, c));
        for (int i = 0; i < 4; i++) out.push_back(ui.mixBox(i, Mix::Page));
        out.push_back(ui.mixBox(0, Mix::Crossfader));
        out.push_back(ui.mixBox(0, Mix::Curve));
        return out;
      };
      const std::vector<Box> playing = mixer();
      std::vector<Box> pads;
      for (int t = 0; t < 8; t++)
        for (int s = 0; s < scenes; s++) pads.push_back(ui.cellBox(t, s));
      const int shown = scenesShown(ui, scenes);
      static const char* const kStates[2] = {"CUE", "MIDI"};
      for (int state = 0; state < 2; state++) {
        ui.setCueing(state == 0);
        ui.setMapping(state == 1);
        frame(ui, 3);
        const std::vector<Box> then = mixer();
        bool still = true;
        for (size_t i = 0; i < then.size(); i++) still = still && same(then[i], playing[i]);
        for (int t = 0; t < 8; t++)
          for (int s = 0; s < scenes; s++)
            if (ui.cellBox(t, s).valid) still = still && same(ui.cellBox(t, s), pads[(size_t)(t * scenes + s)]);
        const int left = scenesShown(ui, scenes);
        const int want = std::min(shown, win.w > 700 && win.l + win.b <= 0.0f ? 3 : 2);   // (three do not fit with the camera hole kept clear)
        if (!still) {
          for (size_t i = 0; i < then.size(); i++) if (!same(then[i], playing[i])) { printf("   mix %zu valid %d/%d y %g %g -> %g %g\n", i, then[i].valid, playing[i].valid, then[i].min.y, then[i].max.y, playing[i].min.y, playing[i].max.y); break; }
          for (int t = 0; t < 8; t++) for (int s = 0; s < scenes; s++) if (ui.cellBox(t, s).valid && !same(ui.cellBox(t, s), pads[(size_t)(t * scenes + s)])) { Box a = ui.cellBox(t,s), b = pads[(size_t)(t*scenes+s)]; printf("   pad %d %d: %g %g %g %g was %g %g %g %g\n", t, s, a.min.x, a.min.y, a.max.x, a.max.y, b.min.x, b.min.y, b.max.x, b.max.y); t = 8; break; }
        }
        check(still && left >= want && ui.cellBox(0, 0).valid == pads[0].valid,
              at + kStates[state] + " moves nothing, " + std::to_string(left) + " of " + std::to_string(shown) + " scenes");
        const Box in0 = state == 0 ? ui.cueOutBox(0) : ui.midiModeBox();
        check(in0.valid && in0.min.y >= ui.stopBox(0).max.y && in0.max.y <= playing[0].min.y && phone_tests::clear(ui, 8, scenes, in.DisplaySize),
              at + kStates[state] + " is between the stops and the mixer");
      }
      ui.setCueing(false);
      ui.setMapping(false);
      frame(ui, 3);
      check(scenesShown(ui, scenes) == shown, at + "and the grid is whole again");

      // Closing CUE puts the first scene back, unless a page was turned under it.
      if (shown < scenes) {
        const auto first = [&] { int s = 0; while (s < scenes && !ui.cellBox(0, s).valid) s++; return s; };
        phone_tests::click(ui, ui.scenePageBox());
        const int was = first();
        ui.setCueing(true);
        frame(ui, 3);
        const bool kept = first() == was;
        ui.setCueing(false);
        frame(ui, 3);
        check(kept && first() == was, at + "CUE and back keeps the page");
        ui.setCueing(true);
        frame(ui, 3);
        phone_tests::click(ui, ui.scenePageBox());
        const int turned = first();
        ui.setCueing(false);
        frame(ui, 3);
        check(turned != was && first() == std::min(turned, scenes - shown), at + "a page turned under CUE stays: " + std::to_string(first()));
      }
    }
  }
  in.DisplaySize = was;
}

}  // namespace away_tests

// Design plan step 8: the group editor's list by name, the news line in a person's words, and nothing under 10 points.
namespace words_tests {

using phone_tests::click;
using undo_tests::key;
using undo_tests::touch;
using undo_tests::writeClicks;
using phone_tests::make;
using phone_tests::mid;
using tp::ui::Ui;
using Box = tp::ui::Ui::Box;
using Spot = tp::ui::Ui::StemSpot;
using Touch = tp::ui::Ui::Touch;
using Mix = tp::ui::Ui::MixControl;

bool tracksOfASong(const std::string&, std::vector<tp::SongTrack>* out, std::string*) {
  for (int t = 0; t < 32; t++) out->push_back({t, t % 3 ? "A track with a very long name indeed" : "Hat", "Hat open", t > 29});
  return true;
}

// The first pad's clip as a song with two groups; nothing renders it here.
void songed(Ui& ui) {
  ui.setTrackReader(&tracksOfASong);
  ui.edit([](tp::session::Set* set, std::string*) {
    tp::session::Clip* c = set->clip(set->clipAt(0, 0));
    c->song = "a.thunder";
    return c->setStemGroups({{"Percussion and every other little noise", 4, tp::session::StemGroup::Kind::Tracks, 2u},
                             {"Low", 1, tp::session::StemGroup::Kind::Tracks, 1u}});
  }, "test");
}

bool listOpen(const Ui& ui) { return ui.stemBox(Spot::ListItem, 0).valid; }

void list(tp::HostCore& host) {
  ImGuiIO& in = ImGui::GetIO();
  const ImVec2 was = in.DisplaySize;
  struct Window { float w, h, l, t, r, b; };
  for (const Window win : {Window{475, 694, 0, 0, 0, 0}, Window{843, 543, 0, 0, 0, 0}, Window{694, 475, 0, 0, 0, 0}, Window{411, 960, 0, 38, 0, 20},
                           Window{1280, 800, 0, 0, 0, 0}, Window{843, 373, 30, 0, 30, 12}}) {
    in.DisplaySize = ImVec2(win.w, win.h);
    in.AddMousePosEvent(-1.0f, -1.0f);
    const std::string at = "list, " + std::to_string((int)win.w) + "x" + std::to_string((int)win.h) + ": ";
    Ui ui(host, make(4, 4));
    ui.setInsets(win.l, win.t, win.r, win.b);
    songed(ui);
    ui.openGroups(ui.perform().set().clipAt(0, 0));
    frame(ui, 3);
    const auto button = [&](int t) { return ui.stemBox(Spot::GroupButton, t); };
    // Every row's list that is on the page stays in the window.
    bool inside = true, all = true;
    for (int t = 0; t < 32; t++) {
      if (!button(t).valid) continue;
      click(ui, button(t));
      all = all && listOpen(ui);
      for (int id = 0; id <= 8; id++) {
        const Box b = ui.stemBox(Spot::ListItem, id);
        inside = inside && b.valid && b.min.x >= win.l && b.min.y >= win.t && b.max.x <= win.w - win.r + 0.5f && b.max.y <= win.h - win.b + 0.5f && phone_tests::high(b) >= 30.0f;
      }
      click(ui, button(t));   // the second press of its button
      all = all && !listOpen(ui) && ui.groupsOpen();
    }
    check(all, at + "a button opens its list and a second press closes it");
    check(inside, at + "all nine rows are inside the window");

    click(ui, button(0));
    click(ui, ui.stemBox(Spot::ListItem, 6));
    check(ui.trackGroup(0) == 6 && !listOpen(ui), at + "the mouse picks a group");
    // A press outside closes it and nothing under it hears it: CANCEL, a row, the second finger on MAKE.
    click(ui, button(0));
    Box away = ui.stemBox(Spot::Cancel);
    for (int id = 0; id <= 8; id++)
      if (ui.stemBox(Spot::ListItem, id).contains(mid(away))) away = ui.stemBox(Spot::Make);
    click(ui, away);
    check(ui.groupsOpen() && !listOpen(ui), at + "a press outside closes it and presses nothing");
    click(ui, button(0));
    key(ui, ImGuiKey_Escape, false);
    check(ui.groupsOpen() && !listOpen(ui), at + "Escape closes the list, not the editor");
    frame(ui);

    // The second finger.
    touch(ui, button(1));
    frame(ui, 2);
    check(listOpen(ui), at + "a second finger opens it");
    touch(ui, ui.stemBox(Spot::ListItem, 3));
    frame(ui, 2);
    check(ui.trackGroup(1) == 3 && !listOpen(ui), at + "and picks");
    touch(ui, button(1));
    frame(ui, 2);
    touch(ui, button(1));
    frame(ui, 2);
    check(!listOpen(ui) && ui.trackGroup(1) == 3, at + "and closes it at the button");

    // A first finger held on a row while the list opens and closes.
    const Box row = ui.stemBox(Spot::TrackRow, 2);
    in.AddMousePosEvent(row.min.x + 8.0f, mid(row).y);
    frame(ui);
    in.AddMouseButtonEvent(0, true);
    frame(ui);
    const int before = ui.trackGroup(2);
    touch(ui, button(1));
    frame(ui, 2);
    in.AddMousePosEvent(row.min.x + 90.0f, mid(row).y);
    frame(ui);
    touch(ui, button(1));
    frame(ui, 2);
    in.AddMouseButtonEvent(0, false);
    frame(ui, 2);
    check(ui.trackGroup(2) == before && !listOpen(ui), at + "a held finger drags nothing from under it");

    // MAKE is one step of UNDO, in plain words.
    click(ui, ui.stemBox(Spot::Make));
    const bool made = !ui.groupsOpen();
    const bool undone = ui.undo();
    check(made && undone && ui.news() == "undid: the stem groups of Rolling Bass",
          at + "MAKE is undone as one step: " + std::to_string(made) + std::to_string(undone) + " " + ui.news() + " " + ui.error());
  }
  in.DisplaySize = was;
}

void news(tp::HostCore& host) {
  ImGuiIO& in = ImGui::GetIO();
  const ImVec2 was = in.DisplaySize;
  in.DisplaySize = ImVec2(1280, 800);
  in.AddMousePosEvent(-1.0f, -1.0f);
  Ui ui(host, make(4, 4));
  const auto said = [&](const std::string& want, const std::string& of) { check(ui.news() == want, "news, " + of + ": " + ui.news()); };
  said("press a pad or PLAY", "the start");
  frame(ui, 3);
  click(ui, ui.mixBox(0, Mix::Mute));
  const std::string track = ui.perform().set().tracks[0].name;
  said(track + " muted", "M");
  click(ui, ui.mixBox(0, Mix::Mute));
  said(track + " unmuted", "M again");
  click(ui, ui.mixBox(0, Mix::Solo));
  said(track + " soloed", "S");
  click(ui, ui.mixBox(0, Mix::Assign));
  check(ui.news().find(track + " is ") == 0 && ui.news().find("crossfader") != std::string::npos, "news, the side: " + ui.news());
  click(ui, ui.mixBox(0, Mix::Curve));
  check(ui.news().find("crossfader curve: ") == 0, "news, the curve: " + ui.news());
  ui.start();
  const std::string held = ui.news();
  check(held.find("Hz") == std::string::npos, "news, PLAY says nothing of the device: " + held);
  ui.perform().press(1, 1);
  for (const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(15); !ui.perform().trackPlaying(1) && std::chrono::steady_clock::now() < end;) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    frame(ui);
  }
  frame(ui, 3);
  said(held, "a launch leaves it");
  ui.stopGrid();
  said("stopped", "STOP");
  ui.select(0, 0);
  ui.clearSelected();
  said("cleared Rolling Bass: UNDO brings it back", "CLEAR");
  ui.undo();
  said("undid: cleared Rolling Bass", "UNDO");
  ui.redo();
  said("redid: cleared Rolling Bass", "REDO");
  ui.resizeGrid(5, 4);
  said("5 tracks, 4 scenes", "the grid");
  check(std::find(ui.log().begin(), ui.log().end(), ui.news()) != ui.log().end(), "news is in the log too");

  // Files: an import, SAVE and OPEN.
  namespace fs = std::filesystem;
  std::error_code ec;
  const fs::path dir = fs::temp_directory_path(ec) / "tp-ui-news-test";
  fs::remove_all(dir, ec);
  fs::create_directories(dir, ec);
  writeClicks((dir / "clicks.wav").string(), 8, 100.0);
  tp::session::Set set = make(2, 2);
  set.name = "News";
  std::string why;
  check(tp::session::saveSet(set, (dir / "news.tpset").string(), &why), "news: a set to open " + why);
  check(ui.loadSet((dir / "news.tpset").string(), &why), "news: it opens " + why);
  said("opened News", "OPEN");
  ui.select(1, 1);
  check(ui.importSelected((dir / "clicks.wav").string(), &why), "news: an import " + why);
  said("imported Supercalifragilistic", "IMPORT");
  for (const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(30); ui.detecting() && std::chrono::steady_clock::now() < end;) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    frame(ui);
  }
  said("imported Supercalifragilistic: 8 beats at 100 BPM", "the tempo");
  check(ui.save(&why), "news: SAVE " + why);
  said("saved news.tpset", "SAVE");
  fs::remove_all(dir, ec);
  in.DisplaySize = was;
}

// What goes wrong is said where it is seen.
void wrong(tp::HostCore& host) {
  namespace fs = std::filesystem;
  ImGuiIO& in = ImGui::GetIO();
  const ImVec2 was = in.DisplaySize;
  std::error_code ec;
  const fs::path dir = fs::temp_directory_path(ec) / "tp-ui-wrong-test", other = dir / "other";
  fs::remove_all(dir, ec);
  fs::create_directories(other, ec);
  { std::ofstream((dir / "bad.wav").string()) << "not a sound"; }
  host.stop();
  in.AddMousePosEvent(-1.0f, -1.0f);
  std::string why;
  const auto wait = [](Ui& ui, const std::function<bool()>& done) {
    for (const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(15); std::chrono::steady_clock::now() < end;) {
      if (done()) return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
      frame(ui);
    }
    return false;
  };

  // Pads whose files are missing or do not load.
  for (const ImVec2 size : {ImVec2(475, 694), ImVec2(1280, 800)}) {
    in.DisplaySize = size;
    const std::string at = "dead pads, " + std::to_string((int)size.x) + ": ";
    tp::session::Set set = make(2, 3);
    const auto clip = [&set](int t, int s) { return set.clip(set.clipAt(t, s)); };
    clip(0, 0)->audio = "gone.wav";
    clip(1, 0)->audio = "bad.wav";
    const std::string gone = clip(0, 0)->name, bad = clip(1, 0)->name, unfilled = clip(0, 1)->name;
    check(tp::session::saveSet(set, (dir / "dead.tpset").string(), &why), at + "a set " + why);
    Ui ui(host, make(2, 3));
    check(ui.loadSet((dir / "dead.tpset").string(), &why), at + "it opens " + why);
    frame(ui, 3);
    check(ui.news() == gone + " cannot play: its file is missing", at + "said at open: " + ui.news());
    click(ui, ui.cellBox(0, 0));
    check(ui.news() == gone + " cannot play: its file is missing" && !ui.perform().playing() && !ui.perform().trackQueued(0),
          at + "a press on it refuses and starts nothing: " + ui.news());
    check(size.x > 1000.0f || ui.errorBox().valid, at + "in the strip");
    click(ui, ui.cellBox(1, 0));
    frame(ui, 3);
    check(ui.news() == bad + " cannot play: its file did not load" && !ui.perform().trackQueued(1), at + "one that does not load: " + ui.news());
    click(ui, ui.targetBox(tp::session::MidiTarget::Scene, 0, 0));
    check(ui.news() == gone + " cannot play: its file is missing", at + "a scene says it too: " + ui.news());
    click(ui, ui.cellBox(0, 1));
    check(ui.news() == unfilled + " has no sound yet: EDIT, then IMPORT", at + "a pad not filled is as before: " + ui.news());
    ui.stopGrid();
    host.stop();
    ui.onHostStopped();
    clip(1, 0)->audio = "gone too.wav";
    check(tp::session::saveSet(set, (dir / "dead.tpset").string(), &why) && ui.loadSet((dir / "dead.tpset").string(), &why), at + "two " + why);
    check(ui.news() == "2 pads cannot play their files: " + gone + " and 1 more", at + "how many: " + ui.news());
  }

  // CUE, STORE and RECALL on a phone.
  in.DisplaySize = ImVec2(475, 694);
  {
    tp::session::Set set = make(2, 2);
    set.clip(set.clipAt(1, 1))->audio = "bad.wav";
    check(tp::session::saveSet(set, (dir / "cue.tpset").string(), &why), "phone: a set " + why);
    Ui ui(host, make(2, 2));
    check(ui.loadSet((dir / "cue.tpset").string(), &why), "phone: it opens " + why);
    ui.start();
    frame(ui, 3);
    ui.storeMidi();
    frame(ui, 2);
    check(ui.news().find("the MIDI map was not stored: ") == 0 && ui.errorBox().valid, "phone: STORE failed shows: " + ui.news());
    click(ui, ui.errorBox());
    ui.recallMidi();
    frame(ui, 2);
    check(ui.news().find("no MIDI map to recall: ") == 0 && ui.errorBox().valid, "phone: nothing to RECALL shows: " + ui.news());
    click(ui, ui.errorBox());
    ui.setCueing(true);
    frame(ui, 3);
    click(ui, ui.cueOutBox(1));
    click(ui, ui.cellBox(1, 1));
    const bool told = wait(ui, [&] { return ui.news().find("cue: bad.wav") == 0; });
    frame(ui);
    check(told && ui.errorBox().valid, "phone: CUE on an unreadable file shows: " + ui.news());
    host.setCueOut(tp::CueOut::None);
    ui.stopGrid();
  }

  // SAVE where a song was not copied.
  for (const int songs : {1, 2}) {
    Ui ui(host, make(2, 2));
    const std::string name = ui.perform().set().clips[0].name;
    ui.edit([&](tp::session::Set* s, std::string*) {
      for (int i = 0; i < songs; i++) s->clips[(size_t)i].song = (dir / "lost.thunder").string();
      return true;
    }, "test");
    FakeDialog dialog;
    dialog.next = (other / "b.tpset").string();
    ui.setFileChooser(fakeDialog, &dialog);
    check(ui.save(&why), "save: " + why);
    frame(ui, 3);
    const std::string want = songs == 1 ? "saved b.tpset, but " + name + " was not copied" : "saved b.tpset, but 2 songs were not copied: " + name + " and 1 more";
    check(ui.news() == want && ui.errorBox().valid, "save: said and seen: " + ui.news());
  }

  // A desk's line: the newer of an error and the news, and a click puts an error away.
  in.DisplaySize = ImVec2(1280, 800);
  {
    Ui ui(host, make(4, 4));
    frame(ui, 3);
    check(!ui.loadSet((dir / "no.tpset").string()), "line: a set that is not there");
    frame(ui, 2);
    const std::string error = ui.error();
    check(!error.empty() && ui.errorBox().valid, "line: the error is up: " + error);
    click(ui, ui.mixBox(0, Mix::Mute));
    check(!ui.errorBox().valid && ui.error() == error, "line: newer news stands before it");
    ui.loadSet((dir / "no.tpset").string());
    frame(ui, 2);
    check(ui.errorBox().valid, "line: and a newer error before the news");
    click(ui, ui.errorBox());
    check(!ui.errorBox().valid && ui.error() == error, "line: a click puts it away");

    // The output goes.
    ui.start();
    const bool runs = wait(ui, [&] { return host.frames() > 4800; });
    check(runs, "sound: it runs");
    host.closeOutputForTest();
    const std::string lost = "the sound output is gone: trying again";
    const bool said = wait(ui, [&] { return ui.error() == lost; });
    check(said && ui.news() == lost, "sound: said that it is gone: " + ui.news());
    const bool back = wait(ui, [&] { return ui.news() == "the sound is back"; });
    check(back && ui.error().empty(), "sound: and that it is back: " + ui.news() + " " + ui.error());
    for (int i = 0; i < 100; i++) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
      frame(ui);
    }
    const auto times = [&](const std::string& line) { return std::count(ui.log().begin(), ui.log().end(), line); };
    check(times(lost) == 1 && times("the sound is back") == 1, "sound: each once");
    ui.stopGrid();
  }

  // A file that goes after it was loaded: the engine still has it, through an edit too.
  host.stop();
  {
    writeClicks((dir / "goes.wav").string(), 8, 120.0);
    tp::session::Set set = make(2, 2);
    tp::session::Clip* c = set.clip(set.clipAt(0, 0));
    c->audio = "goes.wav", c->rate = 48000, c->frames = 192000;
    check(tp::session::saveSet(set, (dir / "goes.tpset").string(), &why), "gone later: a set " + why);
    Ui ui(host, make(2, 2));
    check(ui.loadSet((dir / "goes.tpset").string(), &why), "gone later: it opens " + why);
    ui.start();
    frame(ui, 3);
    ui.stopGrid();
    fs::remove(dir / "goes.wav", ec);
    std::string e;
    check(ui.perform().press(0, 0, &e) >= 0, "gone later: still pressed: " + e);
    ui.stopGrid();
    ui.edit([](tp::session::Set* s, std::string*) { s->quantize = tp::session::Quantize::Quarter; return true; }, "quantize");
    frame(ui, 2);
    e.clear();
    check(ui.perform().press(0, 0, &e) >= 0 && ui.perform().deadClip(ui.perform().set().clipAt(0, 0)).empty(), "gone later: and after an edit: " + e);
    ui.stopGrid();
  }

  // A dismissed error is off the line; what the app says by itself does not take a standing one's place.
  in.DisplaySize = ImVec2(1280, 800);
  {
    Ui ui(host, make(2, 2));
    ui.start();
    frame(ui, 2);
    ui.select(0, 0);
    ui.importSelected((dir / "no.wav").string());
    frame(ui, 2);
    const std::string error = ui.error();
    struct Plugged : away_tests::FakeInput {
      unsigned count = 1;
      unsigned generation() const override { return count; }
    } keys;
    ui.setMidiInput(&keys);
    frame(ui, 2);
    keys.count++;
    frame(ui, 3);
    check(!error.empty() && ui.news() == "controller: fake" && ui.error() == error && ui.errorBox().valid, "standing: a controller leaves it: " + ui.news());
    click(ui, ui.errorBox());
    check(!ui.errorBox().valid && ui.news() != error, "dismissed: the line no longer says it: " + ui.news());
    ui.setMidiInput(nullptr);
    ui.importSelected((dir / "no.wav").string());
    frame(ui, 2);
    click(ui, ui.errorBox());
    check(!ui.errorBox().valid && ui.news().empty(), "dismissed: an error that was the news leaves nothing: " + ui.news());

    // A lost output that cannot be opened: its error stays under what a person does, and across another set.
    const std::string lost = "the sound output is gone: trying again";
    const bool runs = wait(ui, [&] { return host.frames() > 4800; });
    host.closeOutputForTest(true);
    const bool said = wait(ui, [&] { return ui.error() == lost; });
    ui.storeMidi();
    frame(ui, 2);
    check(runs && said && ui.error() == lost && ui.errorBox().valid, "lost: stays under a person's news: " + ui.news());
    check(ui.loadSet((dir / "goes.tpset").string(), &why), "lost: a set opens " + why);
    // Opening a set restarts the host, which opens a good output again: closed once more, or its first block says "back".
    host.closeOutputForTest(true);
    const bool kept = wait(ui, [&] { return ui.error() == lost; });
    frame(ui, 2);
    check(kept && ui.errorBox().valid && ui.news() != "the sound is back", "lost: and is still said: " + ui.error());
    host.mendOutputForTest();
    const bool back = wait(ui, [&] { return ui.news() == "the sound is back"; });
    check(back && ui.error().empty(), "lost: back after a set opened meanwhile: " + ui.news());
    host.closeOutputForTest(true);
    const bool again = wait(ui, [&] { return ui.error() == lost; });
    frame(ui, 2);
    click(ui, ui.errorBox());
    for (int i = 0; i < 20; i++) frame(ui);
    check(again && !ui.errorBox().valid, "lost: the next loss is said, and a click puts it away for good");
    host.mendOutputForTest();
    wait(ui, [&] { return ui.news() == "the sound is back"; });
    ui.stopGrid();
  }

  // "press a pad" goes once one has been pressed.
  {
    Ui ui(host, make(4, 4));
    ui.start();
    frame(ui, 2);
    check(ui.news() == "press a pad to play it", "first launch: before it: " + ui.news());
    ui.perform().press(1, 1);
    const bool went = wait(ui, [&] { return ui.perform().trackPlaying(1); });
    frame(ui, 3);
    check(went && ui.news().empty(), "first launch: the line goes: " + ui.news());
    ui.stopGrid();
  }

  // Mute and solo say so however they are pressed.
  in.DisplaySize = ImVec2(475, 694);
  {
    Ui ui(host, make(4, 4));
    const std::string track = ui.perform().set().tracks[0].name;
    frame(ui, 3);
    touch(ui, ui.mixBox(0, Mix::Mute));
    check(ui.perform().mixer().mute(0) && ui.news() == track + " muted", "M by a second finger: " + ui.news());
    touch(ui, ui.mixBox(0, Mix::Solo));
    check(ui.perform().mixer().solo(0) && ui.news() == track + " soloed", "S by a second finger: " + ui.news());
    ui.edit([](tp::session::Set* s, std::string*) {
      tp::session::MidiBinding b;
      if (tp::session::midiLearn({0x90, 50, 100}, tp::session::MidiTarget::Mute, 0, 0, &b)) s->midi.push_back(b);
      if (tp::session::midiLearn({0x90, 51, 100}, tp::session::MidiTarget::Solo, 0, 0, &b)) s->midi.push_back(b);
      return true;
    }, "test");
    away_tests::FakeInput keys;
    ui.setMidiInput(&keys);
    frame(ui, 2);
    for (const int note : {50, 51}) {
      keys.send(0x90, note, 100);
      frame(ui, 2);
      keys.send(0x80, note, 0);
      frame(ui, 2);
      const bool on = note == 50 ? ui.perform().mixer().mute(0) : ui.perform().mixer().solo(0);
      check(ui.news() == track + (note == 50 ? (on ? " muted" : " unmuted") : (on ? " soloed" : " solo off")), "from the controller: " + ui.news());
    }
    ui.setMidiInput(nullptr);
  }

  // Escape in a group's name leaves the field; the next one leaves the editor.
  in.DisplaySize = ImVec2(1280, 800);
  {
    Ui ui(host, make(4, 4));
    songed(ui);
    ui.openGroups(ui.perform().set().clipAt(0, 0));
    frame(ui, 3);
    click(ui, ui.stemBox(Spot::Name, 1));
    check(in.WantTextInput, "Escape: a name is typed in");
    in.AddKeyEvent(ImGuiKey_Escape, true);
    frame(ui);
    in.AddKeyEvent(ImGuiKey_Escape, false);
    frame(ui, 3);
    check(ui.groupsOpen() && !in.WantTextInput, "Escape: leaves the field, not the editor");
    in.AddKeyEvent(ImGuiKey_Escape, true);
    frame(ui);
    in.AddKeyEvent(ImGuiKey_Escape, false);
    frame(ui, 2);
    check(!ui.groupsOpen(), "Escape: and then the editor");
  }
  in.DisplaySize = was;
  fs::remove_all(dir, ec);
}

// Nothing is drawn under 10 points, in any state, at the sizes of the plan.
void type(tp::HostCore& host) {
  ImGuiIO& in = ImGui::GetIO();
  const ImVec2 was = in.DisplaySize;
  in.AddMousePosEvent(-1.0f, -1.0f);
  float least = 1000.0f;
  std::string where;
  for (const ImVec2 size : {ImVec2(1280, 800), ImVec2(843, 543), ImVec2(475, 694), ImVec2(694, 475), ImVec2(411, 960), ImVec2(800, 380), ImVec2(1100, 600), ImVec2(344, 882)}) {
    in.DisplaySize = size;
    for (const int tracks : {4, 16}) {
      for (int state = 0; state < 11; state++) {
        Ui ui(host, make(tracks, state == 10 ? 40 : 8));
        ui.start();
        songed(ui);
        ui.select(0, 0);
        ui.perform().press(1, 1);
        ui.perform().mixer().setEq(0, 0, 0);
        ui.perform().mixer().setSend(1, 0, 100);
        if (state == 1 || state == 2 || state == 3) ui.setMixPage(state);
        if (state == 4) ui.setMixPage(4);
        if (state == 5) ui.setEditing(true);
        if (state == 6) ui.setMapping(true);
        if (state == 7) ui.setCueing(true);
        if (state == 8) ui.askQuit(), ui.resizeGrid(tracks + 1, 8), ui.askQuit();
        if (state == 9) ui.openGroups(ui.perform().set().clipAt(0, 0));
        frame(ui, 3);
        float small = Ui::smallestType();
        if (state == 9) {
          click(ui, ui.stemBox(Spot::GroupButton, 0));
          small = std::min(small, Ui::smallestType());
        }
        if (small < least) least = small, where = std::to_string((int)size.x) + "x" + std::to_string((int)size.y) + ", " + std::to_string(tracks) + " tracks, state " + std::to_string(state);
        ui.stopGrid();
      }
    }
  }
  check(least >= 9.999f, "type: the smallest is " + std::to_string(least) + " (" + where + ")");
  in.DisplaySize = was;
}

}  // namespace words_tests

#if defined(_WIN32)
// A crash on the CI's Windows says where: there is no debugger to look with afterwards.
static LONG WINAPI sayCrash(EXCEPTION_POINTERS* info) {
  HANDLE process = GetCurrentProcess();
  SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME);
  SymInitialize(process, nullptr, TRUE);
  std::printf("CRASH %08lx at %p\n", info->ExceptionRecord->ExceptionCode, info->ExceptionRecord->ExceptionAddress);
  if (info->ExceptionRecord->NumberParameters >= 2)
    std::printf("CRASH   %s %p\n", info->ExceptionRecord->ExceptionInformation[0] ? "writing" : "reading", (void*)info->ExceptionRecord->ExceptionInformation[1]);
  {
    const CONTEXT& c = *info->ContextRecord;
    const struct { const char* name; DWORD64 value; } registers[] = {
        {"rax", c.Rax}, {"rbx", c.Rbx}, {"rcx", c.Rcx}, {"rdx", c.Rdx}, {"rsi", c.Rsi}, {"rdi", c.Rdi}, {"rbp", c.Rbp}, {"rsp", c.Rsp},
        {"r8", c.R8},   {"r9", c.R9},   {"r10", c.R10}, {"r11", c.R11}, {"r12", c.R12}, {"r13", c.R13}, {"r14", c.R14}, {"r15", c.R15}};
    std::printf("CRASH   rsp %% 16 = %u\n", (unsigned)(c.Rsp % 16));
    for (const auto& r : registers) std::printf("CRASH   %s %016llx\n", r.name, (unsigned long long)r.value);
    unsigned char code[16] = {};
    SIZE_T got = 0;
    ReadProcessMemory(process, reinterpret_cast<const void*>(c.Rip), code, sizeof code, &got);
    std::printf("CRASH   at rip:");
    for (SIZE_T i = 0; i < got; i++) std::printf(" %02x", code[i]);
    std::printf("\n");
  }
  CONTEXT context = *info->ContextRecord;
  STACKFRAME64 at = {};
  at.AddrPC.Offset = context.Rip, at.AddrFrame.Offset = context.Rbp, at.AddrStack.Offset = context.Rsp;
  at.AddrPC.Mode = at.AddrFrame.Mode = at.AddrStack.Mode = AddrModeFlat;
  for (int i = 0; i < 24 && StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, GetCurrentThread(), &at, &context, nullptr,
                                        SymFunctionTableAccess64, SymGetModuleBase64, nullptr) && at.AddrPC.Offset; i++) {
    alignas(SYMBOL_INFO) char room[sizeof(SYMBOL_INFO) + 256] = {};
    SYMBOL_INFO* symbol = reinterpret_cast<SYMBOL_INFO*>(room);
    symbol->SizeOfStruct = sizeof(SYMBOL_INFO), symbol->MaxNameLen = 255;
    IMAGEHLP_LINE64 line = {};
    line.SizeOfStruct = sizeof line;
    DWORD64 off = 0;
    DWORD column = 0;
    const bool named = SymFromAddr(process, at.AddrPC.Offset, &off, symbol) != FALSE;
    const bool lined = SymGetLineFromAddr64(process, at.AddrPC.Offset, &column, &line) != FALSE;
    std::printf("CRASH   %s  %s:%lu\n", named ? symbol->Name : "?", lined ? line.FileName : "?", lined ? line.LineNumber : 0ul);
  }
  std::fflush(stdout);
  return EXCEPTION_EXECUTE_HANDLER;
}
#endif

namespace level_tests {

using tp::ui::Ui;
using Box = tp::ui::Ui::Box;
using Mix = tp::ui::Ui::MixControl;
using phone_tests::click;
using phone_tests::make;

// What the last frame left on top at a point: the colour of the last triangle drawn over it.
ImU32 colorAt(float x, float y) {
  ImU32 seen = 0;
  const ImDrawData* all = ImGui::GetDrawData();
  for (int n = 0; n < all->CmdListsCount; n++) {
    const ImDrawList* dl = all->CmdLists[n];
    for (const ImDrawCmd& cmd : dl->CmdBuffer) {
      if (x < cmd.ClipRect.x || y < cmd.ClipRect.y || x >= cmd.ClipRect.z || y >= cmd.ClipRect.w) continue;
      for (unsigned i = 0; i + 2 < cmd.ElemCount; i += 3) {
        const ImDrawVert* v[3];
        for (int k = 0; k < 3; k++) v[k] = &dl->VtxBuffer[(int)(cmd.VtxOffset + dl->IdxBuffer[(int)(cmd.IdxOffset + i) + k])];
        float side[3];
        for (int k = 0; k < 3; k++) {
          const ImVec2 a = v[k]->pos, b = v[(k + 1) % 3]->pos;
          side[k] = (b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x);
        }
        const bool in = (side[0] > 0 && side[1] > 0 && side[2] > 0) || (side[0] < 0 && side[1] < 0 && side[2] < 0);
        if (in && (v[0]->col >> IM_COL32_A_SHIFT) > 0x80) seen = v[0]->col;
      }
    }
  }
  return seen;
}

// The share of the trough's width along the bar's row where pink is what is seen: not under the cap.
float pinkSeen(const Ui& ui, int t) {
  const Box b = ui.levelBar(t).bar, v = ui.mixBox(t, Mix::Volume);
  if (!b.valid) return 0.0f;
  const float y = std::floor((b.min.y + b.max.y) * 0.5f) + 0.37f;
  int pink = 0, all = 0;
  for (float x = v.min.x + 0.43f; x < v.max.x; x += 1.0f, all++) pink += colorAt(x, y) == IM_COL32(0xFF, 0x2D, 0x8A, 0xFF);
  return (float)pink / (float)all;
}

// The envelope, given a steady peak every 32 ms at a window's frame rates.
void envelope() {
  for (const int fps : {60, 120}) {
    const float dt = 1.0f / (float)fps;
    float level = 0.0f, hold = 0.0f, still = 0.0f, low = 1.0f;
    double now = 0.0, next = 0.0;
    for (; now < 2.0; now += dt) {
      const bool record = now >= next;
      if (record) next += 0.032;
      Ui::followPeak(record ? 0.8f : 0.0f, dt, &level, &hold, &still);
      low = std::min(low, level);
    }
    const std::string at = "levels, " + std::to_string(fps) + " fps: ";
    check(low == 0.8f && level == 0.8f, at + "a steady peak does not sag (" + std::to_string(low) + ")");
    Ui::followPeak(0.8f, dt, &level, &hold, &still);
    for (float t = 0.0f; t < 0.03f; t += dt) Ui::followPeak(0.0f, dt, &level, &hold, &still);
    check(level == 0.8f, at + "it stands a moment after the last");
    for (float t = 0.0f; t < 0.3f; t += dt) Ui::followPeak(0.0f, dt, &level, &hold, &still);
    check(level < 0.3f && level > 0.1f && hold > level, at + "then falls, the tick behind it (" + std::to_string(level) + ")");
    for (float t = 0.0f; t < 0.5f; t += dt) {
      next -= dt;
      const bool record = next <= now;
      if (record) next += 0.032;
      Ui::followPeak(record ? 0.1f : 0.0f, dt, &level, &hold, &still);
    }
    check(level > 0.095f && level < 0.105f, at + "a quieter steady sound is come down to (" + std::to_string(level) + ")");
  }
}

// A level a track in the VOL trough (decision 73): a loud, a middling and a silent clip, on the null device.
void levels(tp::HostCore& host, const std::filesystem::path& root) {
  envelope();
  const std::filesystem::path dir = root / "levels";
  std::filesystem::create_directories(dir / "media");
  const char* const kFiles[4] = {"mid", "hot", "silent", "mid"};
  const float kPeaks[3] = {0.25f, 0.95f, 0.0f};
  for (int i = 0; i < 3; i++) {
    const std::string file = (dir / "media" / (std::string(kFiles[i]) + ".wav")).string();
    writeWav(file, 96000);
    std::fstream f(file, std::ios::binary | std::ios::in | std::ios::out);
    f.seekp(44);
    for (int k = 0; k < 96000; k++) {
      const unsigned v = (unsigned)(int)std::lround(kPeaks[i] * 32767.0f * std::sin((float)k * 0.0575f)) & 0xffffu;
      f.put((char)(v & 255));
      f.put((char)(v >> 8));
    }
  }
  tp::session::Set set;
  set.reset(8, 4);
  set.name = "levels";
  set.quantize = tp::session::Quantize::None;
  for (int t = 0; t < 4; t++) {
    tp::session::Clip c;
    c.name = kFiles[t];
    c.audio = std::string("media/") + kFiles[t] + ".wav";
    c.frames = 96000;
    c.rate = 48000;
    c.loop = true;
    set.addClip(t, 0, c);
  }
  const std::string path = (dir / "levels.tpset").string();
  std::string why;
  check(tp::session::saveSet(set, path, &why), "levels: a set " + why);

  ImGuiIO& in = ImGui::GetIO();
  const ImVec2 was = in.DisplaySize;
  in.DisplaySize = ImVec2(1280, 800);
  in.AddMousePosEvent(-1.0f, -1.0f);
  {
    Ui ui(host, make(8, 4));
    check(ui.loadSet(path, &why), "levels: it opens " + why);
    frame(ui, 3);
    check(!ui.levelBar(0).bar.valid && !ui.levelBar(1).bar.valid, "levels: nothing before anything sounds");
    for (int t = 0; t < 4; t++) ui.perform().press(t, 0);
    const auto until = [&](const std::function<bool()>& done) {
      const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(15);
      while (!done() && std::chrono::steady_clock::now() < end) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        frame(ui);
      }
      return done();
    };
    const auto width = [&](int t) {
      const Box b = ui.levelBar(t).bar, v = ui.mixBox(t, Mix::Volume);
      return b.valid ? (b.max.x - b.min.x) / (v.max.x - v.min.x) : 0.0f;
    };
    check(until([&] { return width(0) > 0.65f && ui.levelBar(1).pink && ui.levelBar(3).bar.valid; }), "levels: the clips that sound have a bar");
    check(width(0) > 0.65f && width(0) < 0.8f && !ui.levelBar(0).pink, "levels: -12 dB is three quarters of the way, in ink (" + std::to_string(width(0)) + ")");
    check(ui.levelBar(1).pink && width(1) > 0.93f, "levels: over -3 dB it turns pink (" + std::to_string(width(1)) + ")");
    check(!ui.levelBar(2).bar.valid && !ui.levelBar(4).bar.valid, "levels: a silent clip and a silent track have none");

    // Inside the bottom of the trough on every layout, under the value's line.
    for (const ImVec2 size : {ImVec2(1280, 800), ImVec2(1280, 560), ImVec2(843, 543), ImVec2(475, 694), ImVec2(694, 475)}) {
      in.DisplaySize = size;
      frame(ui, 3);
      const std::string at = "levels, " + std::to_string((int)size.x) + "x" + std::to_string((int)size.y) + ": ";
      const bool shown = until([&] { return ui.levelBar(0).bar.valid; });
      const Box b = ui.levelBar(0).bar, v = ui.mixBox(0, Mix::Volume);
      check(shown && v.valid && b.min.x >= v.min.x && b.max.x <= v.max.x && b.max.y <= v.max.y && b.min.y > (v.min.y + v.max.y) * 0.5f + 5.0f &&
                b.max.y - b.min.y < 5.0f,
            at + "the bar is inside the bottom of VOL (" + std::to_string(b.min.y) + " in " + std::to_string(v.min.y) + " .. " + std::to_string(v.max.y) + ")");
    }
    in.DisplaySize = ImVec2(1280, 800);
    frame(ui, 3);

    // After the fader, and at once: one frame, not a decay.
    check(until([&] { return width(0) > 0.65f && width(1) > 0.93f; }), "levels: both are up");
    ui.perform().mixer().setVolume(0, tp::session::MixerState::kUnityVolume / 2);   // a quarter of the gain: -12 dB
    frame(ui);
    check(ui.levelBar(0).bar.valid && width(0) > 0.4f && width(0) < 0.55f, "levels: a fader pulled down takes the level with it (" + std::to_string(width(0)) + ")");
    ui.perform().mixer().setVolume(0, tp::session::MixerState::kUnityVolume);
    frame(ui);
    check(width(0) > 0.65f, "levels: and back up, it is there again");
    ui.perform().mixer().setMute(0, true);
    ui.perform().mixer().setVolume(1, 0);
    frame(ui);
    check(!ui.levelBar(0).bar.valid && !ui.levelBar(1).bar.valid, "levels: muted or with its fader down, a track shows nothing, tick and all");
    ui.perform().mixer().setMute(0, false);
    ui.perform().mixer().setCrossfaderAssign(0, tp::session::CrossfaderAssign::A);
    ui.perform().mixer().setCrossfader(1.0f);
    frame(ui);
    check(!ui.levelBar(0).bar.valid && ui.levelBar(3).bar.valid, "levels: crossfaded away is nothing too");
    ui.perform().mixer().setCrossfader(0.0f);
    ui.perform().mixer().setSolo(3, true);
    frame(ui);
    check(!ui.levelBar(0).bar.valid && ui.levelBar(3).bar.valid, "levels: and so is soloed out");
    ui.perform().mixer().setSolo(3, false);

    // The level is the peak times the track's gain: on the meter's scale, 48 dB to the trough.
    ui.perform().mixer().setCrossfader(0.0f);
    ui.perform().mixer().setCrossfaderAssign(0, tp::session::CrossfaderAssign::Off);
    check(until([&] { return width(0) > 0.65f; }), "levels: up again");
    const float full = width(0);
    const auto follows = [&](const std::string& what) {
      const double gain = ui.perform().mixer().trackGain(0);
      const float want = full + (float)(20.0 * std::log10(gain) / 48.0);
      check(gain > 0.05 && gain < 0.95 && until([&] { return std::fabs(width(0) - want) < 0.02f; }),
            "levels: " + what + " is the peak times the gain (" + std::to_string(width(0)) + " for " + std::to_string(want) + ")");
    };
    ui.perform().mixer().setVolume(0, tp::session::MixerState::kUnityVolume / 2);
    follows("a fader half way");
    ui.perform().mixer().setVolume(0, tp::session::MixerState::kUnityVolume);
    ui.perform().mixer().setCrossfaderAssign(0, tp::session::CrossfaderAssign::A);
    ui.perform().mixer().setCrossfader(0.8f);
    follows("part way across the crossfader");
    ui.perform().mixer().setCrossfader(1.0f);
    check(until([&] { return !ui.levelBar(0).bar.valid; }), "levels: all the way across is nothing");
    ui.perform().mixer().setCrossfader(0.0f);

    // Hot under the cap: the whole bar is pink, and most of it is in sight.
    for (const ImVec2 size : {ImVec2(1280, 800), ImVec2(475, 694)}) {
      in.DisplaySize = size;
      for (const int volume : {tp::session::MixerState::kUnityVolume, 255}) {
        ui.perform().mixer().setVolume(1, volume);
        frame(ui, 3);
        const std::string at = "levels, hot, " + std::to_string((int)size.x) + ", fader " + std::to_string(volume) + ": ";
        check(until([&] { return ui.levelBar(1).pink && pinkSeen(ui, 1) > 0.6f; }), at + "pink is seen (" + std::to_string(pinkSeen(ui, 1)) + ")");
      }
      check(until([&] { return ui.levelBar(0).bar.valid; }) && !ui.levelBar(0).pink && pinkSeen(ui, 0) < 0.1f,
            "levels, " + std::to_string((int)size.x) + ": a track under the hot point is in ink (" + std::to_string(pinkSeen(ui, 0)) + ")");
    }
    in.DisplaySize = ImVec2(1280, 800);
    frame(ui, 3);
    ui.setMixPage(1);
    frame(ui, 2);
    ui.perform().stop();
    check(until([&] { return !ui.levelBar(0).bar.valid && !ui.levelBar(1).bar.valid && !ui.levelBar(3).bar.valid; }), "levels: stopped, they fall to nothing");
    ui.perform().press(3, 0);
    check(until([&] { return ui.levelBar(3).bar.valid; }), "levels: and come back");
    host.stop();
    ui.onHostStopped();
    frame(ui, 2);
    check(!ui.levelBar(3).bar.valid, "levels: a host that stopped leaves none");
  }
  in.DisplaySize = was;
}

// The speed test: the accounting, then the button on the set the levels used.
void speed(tp::HostCore& host, const std::filesystem::path& root) {
  {
    tp::HostOptions quiet;
    quiet.nullAudio = true;
    quiet.platform = "test";
    quiet.sampleRate = 48000;
    tp::HostCore one(quiet);
    std::string why;
    check(one.start(&why), "speed: a host " + why);
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    one.closeOutputForTest(true);   // no callback from here on
    const tp::HostCore::Load ran = one.takeLoad();
    check(ran.frames > 0 && ran.ns > 0 && ran.worst > 0.0, "speed: the callback is timed");
    check(one.takeLoad().frames == 0, "speed: and reading takes it");
    one.noteLoad(1000000, 480);    // 1 ms of 10
    one.noteLoad(15000000, 480);   // 15 ms of 10: late
    one.noteLoad(2000000, 480);
    const tp::HostCore::Load l = one.takeLoad();
    check(l.ns == 18000000 && l.frames == 1440 && l.late == 1 && std::fabs(l.worst - 1.5) < 1e-4,
          "speed: the sums, the worst block's share and the late ones (" + std::to_string(l.worst) + ", " + std::to_string(l.late) + ")");
    one.stop();
  }

  const std::string path = (root / "levels" / "levels.tpset").string();
  ImGuiIO& in = ImGui::GetIO();
  const ImVec2 was = in.DisplaySize;
  in.AddMousePosEvent(-1.0f, -1.0f);
  for (const ImVec2 size : {ImVec2(843, 543), ImVec2(475, 694)}) {
    in.DisplaySize = size;
    const std::string at = "speed, " + std::to_string((int)size.x) + "x" + std::to_string((int)size.y) + ": ";
    Ui ui(host, make(8, 4));
    std::string why;
    check(ui.loadSet(path, &why), at + "a set " + why);
    ui.setEditing(true);   // a phone has its panel with EDIT on
    ui.showSet(true);
    frame(ui, 3);
    check(!ui.speedBox().valid, at + "no button off Android");
    ui.setSpeedTest(0.15, 0.03);
    frame(ui, 3);
    const Box b = ui.speedBox();
    check(b.valid && b.min.x >= 0 && b.min.y >= 0 && b.max.x <= size.x && b.max.y <= size.y, at + "the button is in the window");

    click(ui, ui.speedBox());
    check(!ui.speedTesting() && ui.speedLine(0).empty(), at + "with nothing playing it does not run");

    const auto pumpFor = [&](const std::function<bool()>& done) {
      const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(15);
      while (!done() && std::chrono::steady_clock::now() < end) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        frame(ui);
      }
      return done();
    };
    const auto play = [&] {
      ui.perform().press(0, 0);
      ui.perform().press(1, 0);
      return pumpFor([&] { return ui.perform().playingClip(0) >= 0 && ui.perform().playingClip(1) >= 0; });
    };
    const tp::perform::EnginePads* pads = ui.perform().enginePads();
    check(play(), at + "clips play");

    const int64_t before = host.frames();
    click(ui, ui.speedBox());
    check(ui.speedTesting(), at + "it starts");
    bool offSeen = false, onAfter = false;
    check(pumpFor([&] {
            const bool on = pads->watchingLevels();
            offSeen = offSeen || !on;
            onAfter = onAfter || (offSeen && on);
            return !ui.speedTesting();
          }),
          at + "and ends");
    check(offSeen && onAfter && pumpFor([&] { return pads->watchingLevels(); }) && ui.perform().playingClip(0) >= 0 && host.frames() > before,
          at + "the levels went off and on, are on again, and the set played on");
    check(ui.speedLine(0).rfind("speed: levels on ", 0) == 0 && ui.speedLine(0).find("of a block") != std::string::npos &&
              ui.speedLine(1).rfind("worst block on ", 0) == 0 && ui.speedLine(1).find("late ") != std::string::npos,
          at + "two lines of result: " + ui.speedLine(0) + " / " + ui.speedLine(1));
    const std::string kept = ui.speedLine(0);

    click(ui, ui.speedBox());
    check(ui.speedTesting() && pumpFor([&] { return !pads->watchingLevels(); }), at + "again, into an off window");
    click(ui, ui.speedBox());
    check(!ui.speedTesting() && pumpFor([&] { return pads->watchingLevels(); }) && ui.speedLine(0) == kept,
          at + "a second press stops it: levels on, the last result kept");

    // It runs with SET closed, and another set opening ends it.
    ui.toggleSpeedTest();
    ui.showSet(false);
    check(pumpFor([&] { return !pads->watchingLevels(); }), at + "with SET closed it runs");
    check(ui.loadSet(path, &why) && !ui.speedTesting(), at + "another set opening ends it");
    check(play() && pads->watchingLevels(), at + "with the levels on");

    ui.toggleSpeedTest();
    ui.perform().stop();
    check(pumpFor([&] { return !ui.speedTesting(); }), at + "the music stopping ends it");
    check(play(), at + "clips again");
    ui.toggleSpeedTest();
    ui.leave();
    check(!ui.speedTesting(), at + "leaving the app ends it");
    ui.comeBack(nullptr);
    check(pumpFor([&] { return pads->watchingLevels(); }), at + "with the levels on again");
    ui.toggleSpeedTest();
    check(ui.speedTesting(), at + "it starts after a return");
    host.stop();
    frame(ui);
    check(!ui.speedTesting(), at + "the audio stopping ends it");
    ui.onHostStopped();
  }
  in.DisplaySize = was;
}

}  // namespace level_tests

int main() {
#if defined(_WIN32)
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  std::printf("Ui is %zu bytes here and %zu in its library\n", sizeof(tp::ui::Ui), tp::ui::Ui::sizeInLibrary());
  SetUnhandledExceptionFilter(&sayCrash);
#endif
  // A temporary folder of this run's own: the tests name their folders by what they test, and a second run on the same
  // machine (another build) removed them from under the first.
  const std::filesystem::path own = std::filesystem::temp_directory_path() /
                                    ("tp-ui-run-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  std::filesystem::create_directories(own);
#if defined(_WIN32)
  _putenv_s("TMP", own.string().c_str());
#else
  setenv("TMPDIR", own.c_str(), 1);
#endif
  tp::HostOptions options;
  options.nullAudio = true;
  options.platform = "test";
  options.enginePin = "test";
  tp::HostCore host(options);

  // ---- the display scaling (review finding #1): the atlas is points x d device pixels, once
  // On macOS the window's coordinates are points and the framebuffer is `d` times bigger, so the atlas is built at
  // `d` and drawn at 1/d. On Windows and Android the coordinates are already pixels, so the atlas is the coordinate
  // size. Both want 15 px * d; multiplying S() by the density a second time asked for 15 px * d * d.
  {
    tp::ui::Display mac;
    mac.d = 2.0f;
    mac.unitsArePixels = false;
    mac.platform = "test";
    tp::ui::init(mac);
    ImGuiIO& m = ImGui::GetIO();
    m.Fonts->Build();   // the atlas carries each font's pixel size; it is known once it is built
    check(m.FontGlobalScale == 0.5f, "a points display draws the atlas at 1/d");
    const std::string sizes = "fonts: " + std::to_string(m.Fonts->Fonts.Size) + " -> " +
                              std::to_string(m.Fonts->Fonts[0]->FontSize) + " px, " +
                              std::to_string(m.Fonts->Fonts[2]->FontSize) + " px";
    check(m.Fonts->Fonts.Size == 3 && m.Fonts->Fonts[0]->FontSize == 30.0f && m.Fonts->Fonts[2]->FontSize == 50.0f,
          "a 15 pt body and a 25 pt heading are a 30 px and a 50 px atlas at d=2 (" + sizes + ")");
  }
  {
    tp::ui::Display win;
    win.d = 2.0f;
    win.unitsArePixels = true;
    win.platform = "test";
    tp::ui::init(win);
    ImGuiIO& w = ImGui::GetIO();
    w.Fonts->Build();
    check(w.FontGlobalScale == 1.0f, "a pixels display draws the atlas as it is");
    const std::string sizes = "fonts: " + std::to_string(w.Fonts->Fonts.Size) + " -> " +
                              std::to_string(w.Fonts->Fonts[0]->FontSize) + " px, " +
                              std::to_string(w.Fonts->Fonts[2]->FontSize) + " px";
    check(w.Fonts->Fonts.Size == 3 && w.Fonts->Fonts[0]->FontSize == 30.0f && w.Fonts->Fonts[2]->FontSize == 50.0f,
          "and asks for 15 px x d, not 15 px x d x d (" + sizes + ")");
  }

  tp::ui::Display display;
  display.d = 1.0f;
  display.unitsArePixels = true;
  display.platform = "linux";
  display.touch = false;
  tp::ui::init(display);

  ImGuiIO& io = ImGui::GetIO();
  io.DisplaySize = ImVec2(1280, 800);
  // A renderer backend would build the atlas and hand out a texture id in its first NewFrame; there is none here.
  io.Fonts->Build();
  io.Fonts->SetTexID((ImTextureID)(intptr_t)1);

  tp::ui::Ui ui(host);
  ui.start();
  check(host.running(), "the UI starts the audio");
  check(host.sampleRate() > 0, "the host reports the device's sample rate");

  frame(ui, 3);
  // The null output paces itself like a device: the first block arrives a moment after the device opens.
  for (int i = 0; i < 40 && host.frames() == 0; i++) {
    frame(ui);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  check(host.frames() > 0, "frames reach the engine's audio path");

  bool sawHello = false;
  for (const std::string& line : ui.log()) {
    if (line.find("\"t\":\"hello\"") != std::string::npos) sawHello = true;
  }
  check(sawHello, "the host's hello line reached the log");

  ui.toggleTone();
  check(ui.tonePlaying(), "the tone button starts the test tone" + (ui.error().empty() ? std::string() : ": " + ui.error()));
  for (int i = 0; i < 20; i++) {
    frame(ui);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  const int64_t playingFrames = host.frames();
  check(playingFrames > 0, "the engine renders while the tone plays");

  ui.setBpm(200);
  check(ui.bpm() == 200.0, "the tempo moves");
  ui.setBpm(500);
  check(ui.bpm() == tp::session::kMaxBpm, "the UI clamps to the session's range (400), not 240");
  ui.setBpm(10);
  check(ui.bpm() == tp::session::kMinBpm, "and to its floor (20), not 40");
  ui.setBpm(200);
  check(ui.error().empty(), "no error from the tempo command");

  ui.toggleTone();
  frame(ui, 3);
  check(!ui.tonePlaying(), "the tone button stops the test tone");

  // ---- the grid: a press is the performance's, and the launch comes back into the log with its frame
  {
    ui.setBpm(400);   // a bar is 600 ms at 400 BPM: the press lands inside this test's patience
    std::string why;
    const int64_t at = ui.perform().press(0, 0, &why);
    check(at >= 0, "a press on the grid is accepted" + (why.empty() ? std::string() : ": " + why));
    const int64_t framesBefore = host.frames();
    for (int i = 0; i < 400 && !ui.perform().trackPlaying(0); i++) {
      frame(ui);
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    check(host.frames() > framesBefore, "the audio clock runs while the grid waits for its boundary");
    check(ui.perform().trackPlaying(0), "the pad lights when the launch lands");
    check(ui.perform().playingClip(0) == 0, "with the clip the cell holds");
    // The launch lands between two UI frames as often as not: the pad lights from a published atomic, the log line
    // comes from the pad ring, which the next pump drains. Two frames is the UI's own delay, not a missing event.
    frame(ui, 2);
    bool sawLaunch = false;
    for (const std::string& line : ui.log()) {
      if (line.find("DRUMS / Intro Beat") != std::string::npos) sawLaunch = true;
    }
    check(sawLaunch, "and the launch is in the log with its frame");
    check(ui.perform().padEventsDropped() == 0, "no pad event was dropped");
  }

  check(!ui.log().empty(), "the log has the commands in it");

  // ---- the host stopped underneath the UI: Android's pause destroys the engine (review finding #6)
  ui.toggleTone();
  check(ui.tonePlaying(), "the tone plays again before the host is stopped");
  host.stop();
  ui.onHostStopped();
  check(!ui.tonePlaying(), "a host stop puts the tone back to off instead of a stale ON");

  // ---- a real mouse press on a pad: the grid's own click handling, not Perform::press
  //
  // The section above presses through the performance, which proves the timing but not the grid. This one drives
  // ImGui's input the way a platform backend does — a position, a button down, a frame; a button up, another frame —
  // and asks the UI where it drew the pad (Ui::cellBox) instead of repeating the layout arithmetic here. The clock is
  // anchored offline, so the blocks below are this thread's and every frame is exact.
  {
    using tp::session::Clip;
    using tp::session::LaunchMode;

    tp::session::Set set;
    set.reset(2, 2);
    set.name = "pointer";
    set.bpm = 120.0;
    set.quantize = tp::session::Quantize::Bar1;
    Clip gate;
    gate.name = "hold me";
    gate.frames = 96000;
    gate.rate = 48000;
    gate.mode = LaunchMode::Gate;
    const int gateClip = set.addClip(1, 0, gate);
    set.setStopCell(0, 1);

    tp::ui::Ui pointer(host, set);
    pointer.perform().anchorClock(48000, 120.0);
    frame(pointer);   // one frame, so the grid has a layout to ask about

    const tp::ui::Ui::CellBox box = pointer.cellBox(1, 0);
    check(box.valid && box.max.x > box.min.x && box.max.y > box.min.y,
          "the UI says where it drew a pad, so a test can aim at it");
    const ImVec2 middle((box.min.x + box.max.x) * 0.5f, (box.min.y + box.max.y) * 0.5f);
    check(box.contains(middle), "and the middle of that box is inside it");

    ImGuiIO& in = ImGui::GetIO();
    in.AddMousePosEvent(middle.x, middle.y);
    frame(pointer);   // the pointer moves over the pad
    in.AddMouseButtonEvent(0, true);
    frame(pointer);   // and presses it

    check(pointer.perform().trackQueued(1), "a mouse press on the pad queues its launch");
    check(pointer.perform().queuedClip(1) == gateClip, "and it is the clip the cell holds");
    check(!pointer.perform().trackPlaying(1), "nothing plays before the boundary");
    check(pointer.error().empty(), "the grid's own press reported no error");

    auto run = [&](int blocks) {
      for (int i = 0; i < blocks; i++) pointer.perform().advanceBlock(pointer.perform().frame(), 128);
    };
    std::vector<tp::perform::PadEvent> pads;
    auto drain = [&]() {
      tp::perform::PadEvent events[16];
      const int n = pointer.perform().drainPadEvents(events, 16);
      for (int i = 0; i < n; i++) pads.push_back(events[i]);
    };

    run(2);   // the first block of the bar
    drain();
    check(pointer.perform().trackPlaying(1), "the press landed and the track plays");
    bool launchedAtZero = false;
    for (const tp::perform::PadEvent& e : pads) {
      if (e.kind == tp::session::Launcher::EventKind::Launch && e.track == 1 && e.clip == gateClip && e.frame == 0) {
        launchedAtZero = true;
      }
    }
    check(launchedAtZero, "on the bar line the press named (frame 0 of a fresh clock)");

    // The finger comes up: a gate stops at its next line, which is the next bar, 96000 frames at this tempo. A release
    // is not a queued change the grid could show yet — it cannot be undone, and the scheduler has not seen it — so the
    // pad reads playing and not queued until the audio thread has applied it.
    in.AddMouseButtonEvent(0, false);
    frame(pointer);
    check(pointer.perform().trackPlaying(1) && !pointer.perform().trackQueued(1),
          "letting go is not a queued change until the scheduler has seen it");

    run(1);
    drain();
    check(pointer.perform().trackQueued(1) && pointer.perform().queuedClip(1) == -1,
          "one block later the gate's stop is queued, and the queued entry is a stop, not a clip");

    for (int i = 0; i < 1000 && pointer.perform().trackPlaying(1); i++) run(1);
    pads.clear();
    drain();
    check(!pointer.perform().trackPlaying(1), "and the gate is silent at the bar line");
    bool stoppedAtBar = false;
    for (const tp::perform::PadEvent& e : pads) {
      if (e.kind == tp::session::Launcher::EventKind::Stop && e.track == 1 && e.frame == 96000) stoppedAtBar = true;
    }
    check(stoppedAtBar, "with its stop reported at frame 96000");
    check(pointer.perform().frameMismatches() == 0, "and the clock never left the block's timeline");
  }

  // ---- loading a set from disk: what a shell's --set does (Perform::loadSet, the folder kept for stored paths)
  {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) / "tp-ui-import-test";
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "media", ec);

    tp::session::Set diskSet;
    diskSet.reset(2, 2);
    diskSet.name = "disk";
    diskSet.bpm = 100.0;
    tp::session::Clip dc;
    dc.name = "from disk";
    dc.frames = 48000;
    dc.rate = 48000;
    diskSet.addClip(0, 0, dc);
    const std::string setPath = (dir / "show.tpset").string();
    std::string why;
    const bool saved = tp::session::saveSet(diskSet, setPath, &why);
    check(saved, "the test writes a set to disk" + (why.empty() ? std::string() : ": " + why));

    tp::ui::Ui fromDisk(host);
    check(fromDisk.setFolder().empty(), "a starter-set UI has no folder");
    const bool loaded = fromDisk.loadSet(setPath, &why);
    check(loaded, "the set on disk loads the way --set loads it" + (why.empty() ? std::string() : ": " + why));
    // generic_string: the UI keeps a folder with forward slashes, and a Windows temp path arrives with backslashes.
    check(fromDisk.setFolder() == dir.generic_string(), "and the folder it lives in is kept for its stored paths");
    check(fromDisk.perform().set().name == "disk" && fromDisk.perform().set().trackCount() == 2,
          "the loaded set is the open one");
    check(!fromDisk.loadSet((dir / "nope.tpset").string(), &why), "a missing set is refused");
    check(!why.empty() && !fromDisk.error().empty(), "with the reason said out loud");
    check(fromDisk.perform().set().name == "disk", "and the set that was open stays open");

    // ---- the import footer's call: the file goes into the pad picked last
    writeWav((dir / "media" / "loop.wav").string(), 24000);   // half a second at 48 kHz mono

    tp::session::Set set;
    set.reset(2, 2);
    set.name = "import";
    set.bpm = 120.0;
    tp::session::Clip clip;
    clip.name = "loop";
    clip.frames = 48000;   // the starter-set placeholder: the import must overwrite it with the file's length
    clip.rate = 48000;
    const int clipIndex = set.addClip(0, 0, clip);

    tp::ui::Ui imp(host, set, dir.string());
    imp.perform().anchorClock(48000, 120.0);
    frame(imp);

    check(!imp.importSelected((dir / "media" / "loop.wav").string(), &why),
          "an import with no pad picked is refused before any file is touched");
    check(!why.empty(), "and says so");

    // pick the pad with a real mouse press, the way the footer's user does
    const tp::ui::Ui::CellBox box = imp.cellBox(0, 0);
    check(box.valid, "the pad to import into is where the UI drew it");
    const ImVec2 middle((box.min.x + box.max.x) * 0.5f, (box.min.y + box.max.y) * 0.5f);
    ImGuiIO& in = ImGui::GetIO();
    in.AddMousePosEvent(middle.x, middle.y);
    frame(imp);
    in.AddMouseButtonEvent(0, true);
    frame(imp);
    in.AddMouseButtonEvent(0, false);
    frame(imp);

    const bool imported = imp.importSelected((dir / "media" / "loop.wav").string(), &why);
    check(imported, "the import lands in the picked pad" + (why.empty() ? std::string() : ": " + why));
    const tp::session::Clip* now = imp.perform().set().clip(clipIndex);
    check(now && now->frames == 24000 && now->rate == 48000,
          "the clip takes the file's length and rate, not the placeholder's");
    check(now && now->audio == "media/loop.wav",
          "and the set stores the path relative to its folder (" + (now ? now->audio : std::string("?")) + ")");

    check(!imp.importSelected((dir / "media" / "gone.wav").string(), &why), "a file that is not there is refused");
    check(!why.empty(), "with a reason to show");
    check(imp.perform().set().clip(clipIndex)->frames == 24000,
          "and the clip keeps the length the last good file gave it");

    // an empty cell picks as a pad but holds no clip to import into
    const tp::ui::Ui::CellBox empty = imp.cellBox(1, 1);
    in.AddMousePosEvent((empty.min.x + empty.max.x) * 0.5f, (empty.min.y + empty.max.y) * 0.5f);
    frame(imp);
    in.AddMouseButtonEvent(0, true);
    frame(imp);
    in.AddMouseButtonEvent(0, false);
    frame(imp);
    check(imp.importSelected((dir / "media" / "loop.wav").string(), &why),
          "an empty pad takes a file as a new clip" + (why.empty() ? std::string() : ": " + why));
    {
      const tp::session::Set& s = imp.perform().set();
      const tp::session::Clip* made = s.clip(s.clipAt(1, 1));
      check(made && made->name == "loop" && made->frames == 24000, "named after its file, with its length");
      auto press = [&](const tp::ui::Ui::Box& box) {
        in.AddMousePosEvent((box.min.x + box.max.x) * 0.5f, (box.min.y + box.max.y) * 0.5f);
        frame(imp);
        in.AddMouseButtonEvent(0, true);
        frame(imp);
        in.AddMouseButtonEvent(0, false);
        frame(imp);
      };
      imp.perform().hostStopped();   // this Ui's clock was the test's own so far: from here the device drives it
      check(imp.perform().press(0, 0) >= 0, "a clip is launched");
      for (int i = 0; i < 1200 && !imp.perform().trackPlaying(0); i++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        frame(imp);
      }
      check(imp.perform().trackPlaying(0), "and plays");
      const int64_t before = host.frames();
      press(imp.editBox());
      press(imp.cellBox(1, 1));
      check(!imp.perform().trackQueued(1) && !imp.perform().trackPlaying(1), "with EDIT on, a pad press picks and does not launch");
      press(imp.loopBox());
      check(made && !imp.perform().set().clip(imp.perform().set().clipAt(1, 1))->loop, "and LOOP in the panel changes that clip");
      check(imp.resizeGrid(5, 5, &why) && imp.perform().set().trackCount() == 5, "the grid grows");
      check(imp.perform().mixer().trackCount() == 5, "with a mixer strip for the new track");
      check(imp.clearSelected(&why) && imp.perform().set().cell(1, 1).kind == tp::session::CellKind::Empty, "CLEAR empties the pad");
      check(host.running() && host.frames() >= before && imp.perform().trackPlaying(0),
            "and through every edit the audio ran and the first clip played on");
      frame(imp);   // the grid was resized: EDIT has moved
      press(imp.editBox());
      imp.perform().stop();

      // The tempo of an imported loop: 8 beats of clicks at 100 BPM, exactly. It is heard on a thread of its own.
      {
        const int beat = 48000 * 60 / 100;
        std::vector<float> clicks((size_t)(8 * beat), 0.0f);
        for (int b = 0; b < 8; b++)
          for (int i = 0; i < 2400; i++)
            clicks[(size_t)(b * beat + i)] = 0.8f * std::exp(-(float)i / 300.0f) * std::sin((float)i * (b % 4 ? 0.13f : 0.2f));
        const std::string file = (dir / "media" / "clicks.wav").string();
        std::vector<unsigned char> w;
        auto u32 = [&](unsigned v) { for (int i = 0; i < 4; i++) w.push_back((unsigned char)(v >> (8 * i))); };
        auto u16 = [&](unsigned v) { w.push_back((unsigned char)v); w.push_back((unsigned char)(v >> 8)); };
        auto tag = [&](const char* t) { w.insert(w.end(), t, t + 4); };
        tag("RIFF"); u32(36 + (unsigned)clicks.size() * 2); tag("WAVE"); tag("fmt "); u32(16); u16(1); u16(1); u32(48000); u32(96000); u16(2); u16(16);
        tag("data"); u32((unsigned)clicks.size() * 2);
        for (float v : clicks) u16((unsigned)(int)std::lround(v * 32767.0f) & 0xffffu);
        if (FILE* f = std::fopen(file.c_str(), "wb")) { std::fwrite(w.data(), 1, w.size(), f); std::fclose(f); }
        press(imp.cellBox(1, 1));
        check(imp.importSelected(file, &why) && imp.detecting(), "an import starts listening for the tempo" + (why.empty() ? std::string() : ": " + why));
        for (int i = 0; i < 2000 && imp.detecting(); i++) {
          std::this_thread::sleep_for(std::chrono::milliseconds(5));
          frame(imp);
        }
        const tp::session::Clip* heard = imp.perform().set().clip(imp.perform().set().clipAt(1, 1));
        check(heard && std::fabs(heard->bpm - 100.0) < 0.05 && heard->sync && heard->beats() == 8.0,
              "it finds 100 BPM and 8 beats, and the loop follows the set (" + std::to_string(heard ? heard->bpm : 0.0) + ")");
        press(imp.tempoBox(2));   // STRETCH, then FREE: one choice of three
        heard = imp.perform().set().clip(imp.perform().set().clipAt(1, 1));
        check(heard && heard->sync && heard->keepPitch, "STRETCH keeps the pitch");
        press(imp.tempoBox(0));
        heard = imp.perform().set().clip(imp.perform().set().clipAt(1, 1));
        check(heard && !heard->sync && heard->bpm > 0.0, "FREE turns that off and keeps the tempo");
        press(imp.tempoBox(1));
        // the mixer band's EQ page: LOW pulled to the bottom, and the page put back
        {
          using C = tp::ui::Ui::MixControl;
          press(imp.mixBox(1, C::Page));
          frame(imp);
          const tp::ui::Ui::Box lowBand = imp.mixBox(0, C::Low);
          const float bx = (lowBand.min.x + lowBand.max.x) * 0.5f;
          in.AddMousePosEvent(bx, lowBand.max.y - 2.0f);
          frame(imp);
          in.AddMouseButtonEvent(0, true);
          frame(imp);
          in.AddMouseButtonEvent(0, false);
          frame(imp);
          check(imp.perform().mixer().eq(0, 0) < 10 && imp.perform().mixer().eq(0, 1) == 255, "LOW on the EQ page is pulled down");
          tp::session::Set stored = imp.perform().set();
          imp.perform().mixer().store(&stored);
          check(stored.tracks[0].eq[0] < 10 && stored.tracks[0].eq[2] == 255, "and the set keeps it");
          press(imp.mixBox(0, C::Page));
          check(imp.mixBox(0, C::Volume).max.x > 0.0f, "and the volume page comes back");
          // beat repeat, opened by REPEAT: held by the mouse, slid to another step, let go
          press(imp.viewBox(0));
          frame(imp);
          const tp::ui::Ui::Box rep = imp.mixBox(0, C::Repeat), rep1 = imp.mixBox(1, C::Repeat);
          in.AddMousePosEvent(rep.min.x + 4.0f, rep.min.y + 4.0f);
          frame(imp);
          in.AddMouseButtonEvent(0, true);
          frame(imp);
          check(imp.perform().repeat(0) == 1.0, "the FX page's first step repeats every 1/4 while it is held");
          in.AddMousePosEvent(rep.max.x - 4.0f, rep.max.y - 4.0f);
          frame(imp);
          check(imp.perform().repeat(0) == 0.125, "sliding to the last one makes it 1/32");
          // a second finger holds another track's, a third plays a pad: three at once
          using T = tp::ui::Ui::Touch;
          imp.finger(7, T::Down, rep1.max.x - 4.0f, rep1.min.y + 4.0f);
          check(imp.perform().repeat(1) == 0.5 && imp.perform().repeat(0) == 0.125, "a second finger holds a repeat of its own");
          const tp::ui::Ui::CellBox pad = imp.cellBox(1, 1);
          imp.finger(8, T::Down, (pad.min.x + pad.max.x) * 0.5f, (pad.min.y + pad.max.y) * 0.5f);
          // (or already playing: the audio thread may have taken the press before this line reads it)
          check(imp.perform().trackQueued(1) || imp.perform().trackPlaying(1), "a third finger launches a pad");
          frame(imp);
          check(imp.perform().repeat(1) == 0.5, "and the frame after keeps what the fingers hold");
          imp.finger(8, T::Up, 0.0f, 0.0f);
          imp.finger(7, T::Move, rep1.min.x + 4.0f, rep1.min.y + 4.0f);
          check(imp.perform().repeat(1) == 1.0, "a second finger slides too");
          imp.finger(7, T::Up, 0.0f, 0.0f);
          in.AddMouseButtonEvent(0, false);
          frame(imp);
          frame(imp);
          check(imp.perform().repeat(0) == 0.0 && imp.perform().repeat(1) == 0.0, "every one let go, nothing repeats");
          const tp::ui::Ui::Box stop = imp.stopBox(1);
          imp.finger(7, T::Down, stop.min.x + 4.0f, stop.min.y + 4.0f);
          imp.finger(7, T::Up, 0.0f, 0.0f);
          imp.finger(7, T::Down, rep.min.x + 4.0f, rep.min.y + 4.0f);
          imp.finger(0, T::Cancel, 0.0f, 0.0f);
          check(imp.perform().repeat(0) == 0.0, "a cancelled touch lets go");
          press(imp.viewBox(0));   // REPEAT again: the rows are back
          frame(imp);
          const tp::ui::Ui::Box hi = imp.mixBox(0, C::High), fil = imp.mixBox(1, C::Filter);
          imp.finger(3, T::Down, (hi.min.x + hi.max.x) * 0.5f, hi.max.y - 1.0f);
          imp.finger(4, T::Down, fil.min.x + 1.0f, (fil.min.y + fil.max.y) * 0.5f);
          check(imp.perform().mixer().eq(0, 2) == 0 && imp.perform().mixer().filter(1) == -1000, "two fingers move two sliders");
          imp.finger(3, T::Move, hi.min.x, hi.min.y);
          imp.finger(4, T::Move, (fil.min.x + fil.max.x) * 0.5f, fil.min.y);
          check(imp.perform().mixer().eq(0, 2) == 255 && imp.perform().mixer().filter(1) == 0, "and bring them back");
          imp.finger(3, T::Up, 0.0f, 0.0f);
          imp.finger(4, T::Up, 0.0f, 0.0f);
          // delay and reverb: two sliders by two fingers, the delay's time, and the set keeps them
          const tp::ui::Ui::Box dly = imp.mixBox(0, C::Delay), rev = imp.mixBox(1, C::Reverb);
          check(dly.valid && rev.valid && !imp.mixBox(0, C::Repeat).valid, "the delay and reverb are on the page");
          imp.finger(3, T::Down, dly.max.x - 1.0f, (dly.min.y + dly.max.y) * 0.5f);
          imp.finger(4, T::Down, rev.max.x - 1.0f, (rev.min.y + rev.max.y) * 0.5f);
          imp.finger(3, T::Up, 0.0f, 0.0f);
          imp.finger(4, T::Up, 0.0f, 0.0f);
          press(imp.mixBox(0, C::Echo));
          tp::session::Set sent = imp.perform().set();
          imp.perform().mixer().store(&sent);
          check(sent.tracks[0].sends[0] == 255 && sent.tracks[1].sends[1] == 255 && sent.tracks[0].echo == 2, "both sliders and the time are in the set");
          imp.perform().mixer().setSend(0, 0, 0);
          imp.perform().mixer().setSend(1, 1, 0);
          // a gate pad held while another finger switches CUE on is still let go of
          {
            tp::session::Set gated = imp.perform().set();
            const int gate = gated.clipAt(1, 1);
            std::string no;
            imp.edit([&](tp::session::Set* set, std::string*) { set->clip(gate)->mode = tp::session::LaunchMode::Gate; set->clip(gate)->quantize = tp::session::Quantize::None; return true; }, "test", &no);
            frame(imp);
            const auto settle = [&] { std::this_thread::sleep_for(std::chrono::milliseconds(60)); frame(imp); };
            const tp::ui::Ui::CellBox pad = imp.cellBox(1, 1);
            in.AddMousePosEvent((pad.min.x + pad.max.x) * 0.5f, (pad.min.y + pad.max.y) * 0.5f);
            frame(imp);
            in.AddMouseButtonEvent(0, true);
            frame(imp);
            settle();
            check(imp.perform().playingClip(1) == gate, "a held gate plays");
            const tp::ui::Ui::Box cue = imp.cueBox();
            imp.finger(5, T::Down, cue.min.x + 3.0f, cue.min.y + 3.0f);
            imp.finger(5, T::Up, 0.0f, 0.0f);
            frame(imp);
            in.AddMouseButtonEvent(0, false);
            frame(imp);
            for (int i = 0; i < 60 && imp.perform().trackPlaying(1); i++) settle();   // the stop is on the set's own grid
            check(!imp.perform().trackPlaying(1), "and stops when its finger lifts, with CUE on by then");
            press(imp.cueBox());
            frame(imp);
          }
          // CUE: a pad is heard in the headphones and does not launch; nowhere to send it is said, not guessed
          frame(imp);
          imp.perform().stopTrack(1);
          press(imp.cueBox());
          frame(imp);
          const int playingBefore = imp.perform().playingClip(1);
          const auto tap = [&](int t, int sc) {
            const tp::ui::Ui::CellBox b = imp.cellBox(t, sc);
            in.AddMousePosEvent((b.min.x + b.max.x) * 0.5f, (b.min.y + b.max.y) * 0.5f);
            frame(imp);
            in.AddMouseButtonEvent(0, true);
            frame(imp);
            in.AddMouseButtonEvent(0, false);
            frame(imp);
          };
          tap(1, 1);
          check(imp.perform().cuedClip() < 0 && imp.log().back().find("pick an output") != std::string::npos, "a cue with no output says to pick one");
          press(imp.cueOutBox(1));
          tap(1, 1);
          check(imp.perform().cuedClip() == imp.perform().set().clipAt(1, 1), "with SPLIT on, a pad goes to the headphones");
          check(!imp.perform().trackQueued(1) || imp.perform().queuedClip(1) < 0, "and is not launched");
          check(imp.perform().playingClip(1) == playingBefore || imp.perform().playingClip(1) < 0, "nor does it play in the room");
          tap(1, 1);
          check(imp.perform().cuedClip() < 0, "a second press takes it out again");
          tap(1, 1);
          press(imp.cueBox());
          check(imp.perform().cuedClip() < 0, "and so does leaving CUE");
          frame(imp);
        }
        // EDIT shows the wave; its end is dragged to the middle and lands on a whole beat, then ALL-by-call puts it back
        press(imp.editBox());
        frame(imp);
        const tp::ui::Ui::Box wave = imp.waveBox();
        const float y = (wave.min.y + wave.max.y) * 0.5f;
        in.AddMousePosEvent(wave.max.x - 3.0f, y);
        frame(imp);
        in.AddMouseButtonEvent(0, true);
        frame(imp);
        in.AddMousePosEvent(wave.min.x + (wave.max.x - wave.min.x) * 0.51f, y);
        frame(imp);
        in.AddMouseButtonEvent(0, false);
        frame(imp);
        frame(imp);
        heard = imp.perform().set().clip(imp.perform().set().clipAt(1, 1));
        check(heard && heard->start == 0 && heard->end == 4 * beat && heard->beats() == 4.0,
              "the end dragged on the wave snaps to 4 beats (" + std::to_string(heard ? (long long)heard->end : -1) + ")");
        press(imp.editBox());
        const std::string kept = (dir / "tempo.tpset").string();
        tp::session::Set back;
        check(imp.perform().saveSet(kept, &why) && tp::session::loadSet(kept, &back, &why), "the set saves with it");
        bool stored = false;
        for (const tp::session::Clip& c : back.clips) stored |= c.name == "clicks" && c.sync && std::fabs(c.bpm - 100.0) < 0.05 && c.end == 4 * beat;
        check(stored, "and the file keeps the tempo, SYNC and the end");
      }
    }

    // ---- the shell's file dialog and SAVE (decision 28): an import is not lost when the app restarts
    {
      // `fromDisk` opened show.tpset through --set's path, so it has a file of its own and a folder to resolve against.
      frame(fromDisk);   // one frame, so the grid has a layout the press below can aim at
      check(!fromDisk.hasFileChooser(), "a UI whose shell installed no dialog knows it has none");
      check(!fromDisk.browseImport(&why) && fromDisk.error().find("no file dialog") != std::string::npos,
            "and BROWSE says so instead of doing nothing");

      FakeDialog dialog;
      dialog.next = (dir / "media" / "loop.wav").string();
      fromDisk.setFileChooser(&fakeDialog, &dialog);
      check(fromDisk.hasFileChooser(), "an installed shell dialog is what the footer asks");
      {
        // the first save of a set that has no file, while it plays: the music goes on, and what is imported next is heard
        namespace fs = std::filesystem;
        const fs::path home = dir / "firstsave";
        fs::remove_all(home);
        fs::create_directories(home / "media");
        fs::copy_file(dir / "media" / "loop.wav", home / "media" / "kick.wav");
        tp::HostOptions quiet;
        quiet.nullAudio = true;
        tp::HostCore own(quiet);
        tp::session::Set blank;
        blank.reset(2, 2);
        tp::session::Clip hold;
        hold.name = "hold";
        hold.frames = 960000;
        hold.quantize = tp::session::Quantize::None;
        blank.addClip(1, 0, hold);
        tp::ui::Ui first(own, blank);
        FakeDialog where;
        where.next = (home / "performance.tpset").string();
        first.setFileChooser(&fakeDialog, &where);
        first.start();
        first.perform().press(1, 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        first.pump();
        check(first.perform().trackPlaying(1) && first.save(&why), "a new set saves while it plays " + why);
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        check(first.perform().trackPlaying(1) && first.perform().playing(), "and goes on playing");
        first.select(0, 0);
        check(first.importSelected((home / "media" / "kick.wav").string(), &why) && first.perform().padError().empty() &&
                  first.perform().enginePads()->loadedPads() == 1,
              "an import after it is found and loaded: " + first.perform().padError());
        // the phone's picker answers on a later frame; what is open is kept in a file of its own, and comes back
        check(!first.filePicked(tp::ui::FilePurpose::OpenAudio, "", "") && first.error().empty(), "backing out of a picker is not an error");
        first.select(1, 1);
        check(first.filePicked(tp::ui::FilePurpose::OpenAudio, (home / "media" / "kick.wav").string(), ""), "a late answer imports");
        check(!first.filePicked(tp::ui::FilePurpose::OpenAudio, "", "it was not audio") && first.error() == "it was not audio", "a late refusal is said");
        const std::string kept = (home / "autosave.tpset").string();
        check(first.autosave(kept, &why) && first.restore(kept, where.next, &why) && first.setPath() == where.next &&
                  first.perform().set().clipAt(1, 1) >= 0,
              "an autosave brings back what was not saved, and SAVE still writes the set's own file");
        // WARP: a drummer who drifts by 5 % either way, evened out by the button; the wave zoomed, a marker dragged
        {
          std::vector<double> hits;
          std::vector<float> song(48000 * 30, 0.0f);
          uint32_t seed = 9;
          int k = 0;
          for (double at = 0.4; at < 29.5; k++) {
            hits.push_back(at);
            for (int i = 0; i < 9000 && (size_t)(at * 48000.0) + (size_t)i < song.size(); i++) {
              const float noise = (float)((seed = seed * 1664525u + 1013904223u) >> 8) / 8388608.0f - 1.0f;
              song[(size_t)(at * 48000.0) + (size_t)i] += k % 2 ? 0.4f * noise * std::exp(-(float)i / 1200.0f) : 0.7f * std::sin((float)i * 0.0075f) * std::exp(-(float)i / 2500.0f);
            }
            at += 60.0 / (110.0 * (1.0 + 0.05 * std::sin(at / 3.0)));
          }
          const std::string file = (home / "media" / "drift.wav").string();
          {
            std::ofstream f(file, std::ios::binary);
            const auto u32 = [&](unsigned v) { for (int i = 0; i < 4; i++) f.put((char)(v >> (8 * i) & 255)); };
            const auto u16 = [&](unsigned v) { f.put((char)(v & 255)); f.put((char)(v >> 8 & 255)); };
            f << "RIFF"; u32(36 + (unsigned)song.size() * 2); f << "WAVEfmt "; u32(16); u16(1); u16(1); u32(48000); u32(96000); u16(2); u16(16);
            f << "data"; u32((unsigned)song.size() * 2);
            for (float v : song) u16((unsigned)(int)std::lround(std::max(-1.0f, std::min(1.0f, v)) * 32000.0f) & 0xffffu);
          }
          ImGuiIO& mouse = ImGui::GetIO();
          const auto until = [&](const std::function<bool()>& done) {
            for (int i = 0; i < 1500 && !done(); i++) { std::this_thread::sleep_for(std::chrono::milliseconds(5)); frame(first); }
            return done();
          };
          const auto tap = [&](const tp::ui::Ui::Box& b) {
            mouse.AddMousePosEvent((b.min.x + b.max.x) * 0.5f, (b.min.y + b.max.y) * 0.5f);
            frame(first);
            mouse.AddMouseButtonEvent(0, true);
            frame(first);
            mouse.AddMouseButtonEvent(0, false);
            frame(first);
            frame(first);
          };
          const auto clip = [&]() -> const tp::session::Clip& { return *first.perform().set().clip(first.perform().set().clipAt(0, 1)); };
          first.select(0, 1);
          check(first.importSelected(file, &why) && until([&] { return !first.detecting(); }), "a drifting recording imports " + why);
          first.setEditing(true);
          frame(first);
          frame(first);
          tap(first.warpBox());
          check(until([&] { return clip().warped(); }), "WARP finds its beats");
          double worst = 0.0;
          for (const tp::session::WarpMarker& m : clip().warp) {
            double near = 1e9;
            for (double h : hits) near = std::min(near, std::fabs((double)m.frame / 48000.0 - h));
            if ((double)m.frame / 48000.0 >= hits.front() - 0.1 && (double)m.frame / 48000.0 <= hits.back() + 0.1) worst = std::max(worst, near);
          }
          check(clip().warp.size() + 4 > hits.size() && worst < 0.01, "a marker on every hit (" + std::to_string(clip().warp.size()) + " for " + std::to_string(hits.size()) + ", " + std::to_string(worst * 1000.0) + " ms at worst)");
          check(clip().stretched() && std::fmod(clip().beats(), 4.0) == 0.0, "and the clip is whole bars that follow the set, pitch kept (" + std::to_string(clip().beats()) + ")");
          check(until([&] { return !first.perform().stretching() && first.perform().enginePads()->padScale(first.perform().set().clipAt(0, 1)) != 1.0; }), "its samples are made for the set's tempo");
          // close in on the ninth marker and drag it 20 ms later
          const tp::session::WarpMarker was = clip().warp[8];
          while (first.waveX((double)clip().warp[9].frame) - first.waveX((double)was.frame) < 60.0f) first.zoomWave(2.0, (double)was.frame);
          frame(first);
          const float y = (first.waveBox().min.y + first.waveBox().max.y) * 0.5f;
          mouse.AddMousePosEvent(first.waveX((double)was.frame) + 1.0f, y);
          frame(first);
          mouse.AddMouseButtonEvent(0, true);
          frame(first);
          mouse.AddMousePosEvent(first.waveX((double)was.frame + 960.0), y);
          frame(first);
          mouse.AddMouseButtonEvent(0, false);
          frame(first);
          frame(first);
          check(std::llabs(clip().warp[8].frame - was.frame - 960) < 250 && clip().warp[8].beat == was.beat, "a marker is dragged on the zoomed wave (" + std::to_string((long long)(clip().warp[8].frame - was.frame)) + ")");
          const size_t marks = clip().warp.size();
          const double tempo = clip().bpm;
          check(first.autosave(kept, &why) && first.restore(kept, where.next, &why) && clip().warp.size() == marks && std::fabs(clip().bpm - tempo) < 1e-6 && clip().warp[8].frame != was.frame,
                "and the set keeps the markers " + why);
          first.select(0, 1);
          frame(first);
          tap(first.warpBox());
          check(!clip().warped() && clip().bpm > 100.0, "WARP again takes them away and leaves the average tempo");
          first.setEditing(false);
        }
        own.stop();
      }

      const tp::ui::Ui::CellBox pad = fromDisk.cellBox(0, 0);
      check(pad.valid, "the pad to import into is where the UI drew it");
      ImGuiIO& pick = ImGui::GetIO();
      pick.AddMousePosEvent((pad.min.x + pad.max.x) * 0.5f, (pad.min.y + pad.max.y) * 0.5f);
      frame(fromDisk);
      pick.AddMouseButtonEvent(0, true);
      frame(fromDisk);
      pick.AddMouseButtonEvent(0, false);
      frame(fromDisk);

      const bool browsed = fromDisk.browseImport(&why);
      check(browsed, "BROWSE imports the file the shell chose" + (why.empty() ? std::string() : ": " + why));
      check(dialog.calls == 1 && dialog.lastPurpose == tp::ui::FilePurpose::OpenAudio,
            "the dialog was asked for an audio file");
      // generic_string: the folder the UI suggests keeps forward slashes, as the set's stored paths do.
      check(dialog.lastFolder == dir.generic_string(), "and started in the set's own folder");
      const tp::session::Clip* picked = fromDisk.perform().set().clip(0);
      check(picked && picked->audio == "media/loop.wav" && picked->frames == 24000,
            "the clip takes the file's length, the same as a typed path");

      dialog.cancel = true;
      check(!fromDisk.browseImport(&why) && why.empty() && fromDisk.error().empty(),
            "a cancelled dialog imports nothing and is not an error");
      const tp::session::Clip* still = fromDisk.perform().set().clip(0);
      check(still && still->frames == 24000, "and the clip keeps what the last import gave it");

      dialog.cancel = false;
      dialog.failure = "the dialog is unavailable";
      check(!fromDisk.browseImport(&why) && fromDisk.error() == dialog.failure,
            "a dialog that failed is said out loud");
      dialog.failure.clear();

      fromDisk.setBpm(96.0);
      const int asksSoFar = dialog.calls;
      const bool savedOwn = fromDisk.save(&why);
      check(savedOwn, "SAVE writes the imported set to its own file" + (why.empty() ? std::string() : ": " + why));
      check(fromDisk.setPath() == setPath, "and the set keeps the path it came from");
      check(dialog.calls == asksSoFar, "without asking for one");
      tp::session::Set reopened;
      check(tp::session::loadSet(setPath, &reopened, &why), "the saved file reads back");
      const tp::session::Clip* survived = reopened.clip(0);
      check(survived && survived->audio == "media/loop.wav" && survived->frames == 24000,
            "with the import in it: the set survives a restart");
      check(reopened.bpm == 96.0, "and the tempo the transport was at");

      // A starter set has no file yet: SAVE asks the shell where, adopts the answer, and does not ask twice.
      {
        tp::ui::Ui fresh(host);
        FakeDialog where;
        where.next = (dir / "performance.tpset").string();
        fresh.setFileChooser(&fakeDialog, &where);
        check(fresh.setPath().empty(), "a starter set has no file yet");
        const bool savedFresh = fresh.save(&why);
        check(savedFresh, "SAVE on a starter set saves it" + (why.empty() ? std::string() : ": " + why));
        check(where.calls == 1 && where.lastPurpose == tp::ui::FilePurpose::SaveSet,
              "by asking the shell for a path to save to");
        check(where.lastSuggested == "performance.tpset", "offering a name for the file");
        check(fresh.setPath() == (dir / "performance.tpset").string(),
              "and adopts it, so the next SAVE needs no dialog");
        check(fresh.save(&why) && where.calls == 1, "a second SAVE writes the same file");
        check(fs::exists(dir / "performance.tpset"), "which is on disk");
      }

      // OPEN: a .tpset from somewhere else goes through the same load a --set path does, and SAVE then writes that file
      // (decision 31).
      {
        tp::session::Set brought;
        brought.reset(2, 2);
        brought.name = "brought in";
        brought.bpm = 88.0;
        const std::string other = (dir / "brought.tpset").string();
        check(tp::session::saveSet(brought, other, &why),
              "the test writes a second set to open" + (why.empty() ? std::string() : ": " + why));

        FakeDialog pickSet;
        pickSet.next = other;
        fromDisk.setFileChooser(&fakeDialog, &pickSet);
        const bool opened = fromDisk.openSet(&why);
        check(opened, "OPEN loads the set the dialog chose" + (why.empty() ? std::string() : ": " + why));
        check(pickSet.calls == 1 && pickSet.lastPurpose == tp::ui::FilePurpose::OpenSet,
              "the dialog was asked for a set, not a WAV");
        check(fromDisk.perform().set().name == "brought in" && fromDisk.bpm() == 88.0,
              "the set that opens is the file's, at the tempo the file has");
        check(fromDisk.setPath() == other && fromDisk.setFolder() == dir.generic_string(),
              "and SAVE writes back to the file it came from");

        pickSet.cancel = true;
        check(!fromDisk.openSet(&why) && why.empty() && fromDisk.perform().set().name == "brought in",
              "a cancelled OPEN keeps the set that was open, and is not an error");

        pickSet.cancel = false;
        const std::string notASet = (dir / "notaset.tpset").string();
        std::FILE* f = std::fopen(notASet.c_str(), "wb");
        if (f) {
          std::fputs("not a set", f);
          std::fclose(f);
        }
        check(f != nullptr, "the test writes a file that is not a set");
        pickSet.next = notASet;
        check(!fromDisk.openSet(&why) && !why.empty() && fromDisk.perform().set().name == "brought in",
              "a file that is not a set is refused with a reason, and the set that was open stays open");
      }

      // A build with no dialog cannot save a set that has no file, and says why instead of writing somewhere.
      {
        tp::ui::Ui lonely(host);
        check(!lonely.save(&why) && lonely.error().find("no file dialog") != std::string::npos,
              "a build with no dialog refuses to save a set with no file, with a reason");
      }
    }

    fs::remove_all(dir, ec);
  }

  // ---- the mixer band: real mouse presses on the strip the window drew (decision 32)
  //
  // Like the grid's section above, this aims at boxes the UI answers for (Ui::mixBox) instead of repeating layout
  // arithmetic: a click at a fraction of a control's box is a position, a button down, a frame, a button up, a frame.
  // The values are the mixer's, and the rules checked here — mute, solo, a track's side of the crossfader — are the
  // ones the engine reads in phase 3, so they are checked once, in the model, not re-derived by each caller.
  {
    tp::session::Set set;
    set.reset(2, 2);
    set.name = "mixer";
    set.bpm = 120.0;
    set.tracks[0].name = "A";
    set.tracks[1].name = "B";

    tp::ui::Ui mixUi(host, set);
    mixUi.perform().anchorClock(48000, 120.0);
    frame(mixUi);

    tp::session::MixerState& mix = mixUi.perform().mixer();
    check(mix.trackCount() == 2, "the mixer takes the set's track count");
    check(mix.volume(0) == tp::session::MixerState::kUnityVolume &&
              mix.pan(0) == tp::session::MixerState::kCentrePan,
          "a fresh mixer opens at the set's own positions (224, centre)");
    check(mix.audible(0) && mix.audible(1), "and every track is heard");

    ImGuiIO& in = ImGui::GetIO();
    auto pressAt = [&](const tp::ui::Ui::Box& box, float fracX, float fracY) {
      if (!box.valid) return;
      in.AddMousePosEvent(box.min.x + (box.max.x - box.min.x) * fracX,
                          box.min.y + (box.max.y - box.min.y) * fracY);
      frame(mixUi);
      in.AddMouseButtonEvent(0, true);
      frame(mixUi);
      in.AddMouseButtonEvent(0, false);
      frame(mixUi);
    };

    const tp::ui::Ui::Box volume = mixUi.mixBox(0, tp::ui::Ui::MixControl::Volume);
    check(volume.valid, "the UI says where it drew a volume slider");
    pressAt(volume, 0.97f, 0.5f);
    check(mix.volume(0) >= 245, "a click at the fader's right end opens the track up (" + std::to_string(mix.volume(0)) + ")");
    pressAt(volume, 0.03f, 0.5f);
    check(mix.volume(0) <= 10, "and one at its left end closes it (" + std::to_string(mix.volume(0)) + ")");
    mix.setVolume(0, tp::session::MixerState::kUnityVolume);

    const tp::ui::Ui::Box pan = mixUi.mixBox(0, tp::ui::Ui::MixControl::Pan);
    pressAt(pan, 0.02f, 0.5f);
    check(mix.pan(0) <= 10, "a click at the pan rail's left end pans hard left (" + std::to_string(mix.pan(0)) + ")");
    mix.setPan(0, tp::session::MixerState::kCentrePan);

    const tp::ui::Ui::Box mute = mixUi.mixBox(0, tp::ui::Ui::MixControl::Mute);
    pressAt(mute, 0.5f, 0.5f);
    check(mix.mute(0), "the M button mutes the track");
    check(!mix.audible(0) && mix.trackGain(0) == 0.0, "a muted track has no gain");
    pressAt(mute, 0.5f, 0.5f);
    check(!mix.mute(0) && mix.audible(0), "and a second press unmutes it");

    const tp::ui::Ui::Box solo = mixUi.mixBox(1, tp::ui::Ui::MixControl::Solo);
    pressAt(solo, 0.5f, 0.5f);
    check(mix.solo(1), "the S button solos track 1");
    check(!mix.audible(0) && mix.audible(1), "solo silences every track that is not soloed");
    check(mix.trackGain(0) == 0.0, "with no gain on the one it silences");
    pressAt(solo, 0.5f, 0.5f);
    check(!mix.solo(1) && mix.audible(0) && mix.audible(1), "and solo off brings them back");

    const tp::ui::Ui::Box assign = mixUi.mixBox(0, tp::ui::Ui::MixControl::Assign);
    pressAt(assign, 0.5f, 0.5f);
    check(mix.crossfaderAssign(0) == tp::session::CrossfaderAssign::A, "the XF button puts the track on side A");
    pressAt(assign, 0.5f, 0.5f);
    check(mix.crossfaderAssign(0) == tp::session::CrossfaderAssign::B, "one press later it is on side B");
    pressAt(assign, 0.5f, 0.5f);
    check(mix.crossfaderAssign(0) == tp::session::CrossfaderAssign::Off, "and one more takes it off the crossfader");
    mix.setCrossfaderAssign(0, tp::session::CrossfaderAssign::A);

    double ga = 1.0, gb = 1.0;
    const tp::ui::Ui::Box xfade = mixUi.mixBox(0, tp::ui::Ui::MixControl::Crossfader);
    check(xfade.valid, "the UI says where it drew the crossfader");
    pressAt(xfade, 0.995f, 0.5f);
    check(mix.crossfader() >= 0.97, "a click at the crossfader's B end moves it there (" +
                                       std::to_string(mix.crossfader()) + ")");
    mix.gains(&ga, &gb);
    check(gb > 0.99 && ga < 0.06, "where side B is at unity and side A is shut");
    check(mix.trackGain(0) < 0.06, "so a track assigned to A is silent while the crossfader is on B");
    check(mix.trackGain(1) > 0.99, "and a track assigned to neither side is untouched");

    pressAt(xfade, 0.5f, 0.5f);
    mix.gains(&ga, &gb);
    check(mix.crossfader() > 0.48 && mix.crossfader() < 0.52, "a click in the middle puts it halfway");
    check(std::abs(ga - gb) < 0.01 && ga > 0.69 && ga < 0.73,
          "and the constant-power law gives each side 0.707 there");

    const tp::ui::Ui::Box curve = mixUi.mixBox(0, tp::ui::Ui::MixControl::Curve);
    check(curve.valid, "the curve button is a control too");
    pressAt(curve, 0.5f, 0.5f);
    check(mix.crossfaderCurve() == tp::session::CrossfaderCurve::Sharp, "and it cycles to the sharp cut");

    check(mixUi.error().empty(), "the mixer band reported no error");

    // ---- what a save carries: the faders are not in the launcher's set until they are written (decision 32)
    {
      namespace fs = std::filesystem;
      std::error_code ec;
      const fs::path dir = fs::temp_directory_path(ec) / "tp-ui-mixer-test";
      fs::remove_all(dir, ec);
      fs::create_directories(dir, ec);
      const std::string path = (dir / "mix.tpset").string();

      mix.setVolume(0, 200);
      mix.setPan(0, 40);
      mix.setMute(0, true);
      mix.setSolo(1, true);
      mix.setCrossfaderAssign(1, tp::session::CrossfaderAssign::B);
      mix.setCrossfader(0.75);
      mix.setCrossfaderCurve(tp::session::CrossfaderCurve::Smooth);

      std::string why;
      check(mixUi.perform().saveSet(path, &why), "the performance saves the set with the mixer's values" +
                                                     (why.empty() ? std::string() : ": " + why));
      tp::session::Set loaded;
      check(tp::session::loadSet(path, &loaded, &why), "and the file reads back");
      check(loaded.tracks[0].volume == 200 && loaded.tracks[0].pan == 40 && loaded.tracks[0].mute,
          "with track 0's volume, pan and mute as the band had them");
      check(loaded.tracks[1].solo && loaded.tracks[1].crossfader == tp::session::CrossfaderAssign::B,
          "and track 1's solo and crossfader side");
      check(std::abs(loaded.crossfader - 0.75) < 0.001 && loaded.crossfaderCurve == tp::session::CrossfaderCurve::Smooth,
          "and the crossfader with its curve");
      fs::remove_all(dir, ec);
    }

    check(!mixUi.mixBox(5, tp::ui::Ui::MixControl::Volume).valid, "a track the set has not got has no box");
  }

  // ---- SAVE: the faders reach the file the set came from
  //
  // The band's values are the mixer's and not the set's (decision 32), so SAVE is the control that puts them on disk.
  // This drives it with real mouse input — a position, a button down, a frame, a button up, a frame — after moving a
  // fader the same way, and then reads the `.tpset` back with the session's own loader: what a person would see after
  // a restart.
  {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) / "tp-ui-save-test";
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    tp::session::Set onDisk;
    onDisk.reset(2, 1);
    onDisk.name = "save me";
    onDisk.bpm = 120.0;
    tp::session::Clip clip;
    clip.name = "one";
    clip.frames = 48000;
    clip.rate = 48000;
    onDisk.addClip(0, 0, clip);
    const std::string path = (dir / "show.tpset").string();
    std::string why;
    check(tp::session::saveSet(onDisk, path, &why), "the test writes a set for SAVE to write back to" +
                                                        (why.empty() ? std::string() : ": " + why));

    tp::ui::Ui saver(host);
    ImGuiIO& in = ImGui::GetIO();
    auto pressBox = [&](tp::ui::Ui& ui, const tp::ui::Ui::Box& box, float fracX = 0.5f, float fracY = 0.5f) {
      if (!box.valid) return;
      in.AddMousePosEvent(box.min.x + (box.max.x - box.min.x) * fracX,
                          box.min.y + (box.max.y - box.min.y) * fracY);
      frame(ui);
      in.AddMouseButtonEvent(0, true);
      frame(ui);
      in.AddMouseButtonEvent(0, false);
      frame(ui);
    };

    saver.showSet(true);   // SAVE is on the panel's SET tab
    frame(saver);
    check(saver.saveBox().valid, "the footer says where it drew SAVE");
    check(saver.setPath().empty(), "a starter set has no file yet");
    check(!saver.save(&why) && !saver.error().empty(),
          "SAVE with no set file and no dialog says why instead of inventing a path (" + saver.error() + ")");
    check(!fs::exists(dir / "Untitled.tpset", ec), "and it writes nothing");

    check(saver.loadSet(path, &why), "the set loads the way --set loads it" +
                                         (why.empty() ? std::string() : ": " + why));
    check(saver.setPath() == path, "and the app remembers the file it came from");

    // The loaded set has two tracks, not four, so the strips moved: the boxes below come from a frame drawn with the
    // new set, as a person's next look at the window would.
    frame(saver);

    // The fader moves by a real click, then SAVE is a real click, and the file is the proof.
    pressBox(saver, saver.mixBox(0, tp::ui::Ui::MixControl::Volume), 0.4f, 0.5f);
    const int moved = saver.perform().mixer().volume(0);
    check(moved < tp::session::MixerState::kUnityVolume - 10,
          "a click on the volume slider moves the track's fader (" + std::to_string(moved) + ")");
    pressBox(saver, saver.saveBox());
    check(saver.error().empty(), "SAVE reported no error" + (saver.error().empty() ? std::string() : ": " + saver.error()));

    tp::session::Set after;
    check(tp::session::loadSet(path, &after, &why), "the saved file reads back" +
                                                      (why.empty() ? std::string() : ": " + why));
    check(after.tracks[0].volume == moved,
          "and holds the fader's value, not the one the set was opened with (" +
              std::to_string(after.tracks[0].volume) + ")");

    fs::remove_all(dir, ec);
  }

  // ---- the bar (decision 64): cells that share the width, OUT and MASTER of their own, EDIT in it on a phone
  {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) / "tp-ui-bar-test";
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    ImGuiIO& in = ImGui::GetIO();
    const ImVec2 was = in.DisplaySize;
    using Box = tp::ui::Ui::Box;
    using Mix = tp::ui::Ui::MixControl;
    using Target = tp::session::MidiTarget;
    in.AddMousePosEvent(-1.0f, -1.0f);
    const auto over = [](const Box& a, const Box& b) {   // more than the border two neighbours share
      return a.valid && b.valid && std::min(a.max.x, b.max.x) - std::max(a.min.x, b.min.x) > 1.5f &&
             std::min(a.max.y, b.max.y) - std::max(a.min.y, b.min.y) > 1.5f;
    };
    const auto mid = [](const Box& b) { return ImVec2((b.min.x + b.max.x) * 0.5f, (b.min.y + b.max.y) * 0.5f); };

    struct Size { float w, h; };
    for (const Size z : {Size{1280, 800}, Size{843, 543}, Size{475, 694}, Size{700, 700}, Size{701, 700}, Size{1060, 700}, Size{1061, 700},
                         Size{716, 700}, Size{717, 700}, Size{1076, 700}, Size{1077, 700}, Size{344, 882}})
      for (int grid : {4, 8}) {
        in.DisplaySize = ImVec2(z.w, z.h);
        tp::ui::Ui ui(host);
        if (grid != 4) ui.resizeGrid(grid, grid);
        frame(ui, 2);
        const std::string at = "bar " + std::to_string((int)z.w) + " x " + std::to_string((int)z.h) + ", " + std::to_string(grid) + ": ";
        const std::vector<Box> cells = ui.barCells();
        const bool desk = ui.masterBox().valid;
        check(cells.size() == (desk ? 15u : 13u) && ui.setBox().valid == desk && (z.w > 1100.0f) <= desk && (z.w < 1061.0f) <= !desk, at + "its cells");
        bool fine = true;
        for (size_t i = 0; i < cells.size(); i++) {
          const Box& c = cells[i];
          fine = fine && c.valid && c.min.x >= 0.0f && c.min.y >= 0.0f && c.max.x <= z.w && c.max.y <= z.h && c.max.x - c.min.x >= 24.0f;
          for (size_t j = i + 1; j < cells.size(); j++) fine = fine && !over(c, cells[j]);
          fine = fine && !over(c, ui.cellBox(0, 0));
          if (i == 0 || cells[i - 1].min.y != c.min.y) continue;
          const float gap = c.min.x - cells[i - 1].max.x;   // none but the desk's two
          fine = fine && (desk && (i == 9 || i == 11) ? gap > 5.0f && gap < 20.0f : gap <= 0.0f && gap >= -1.5f);
        }
        const bool two = cells.back().min.y > cells.front().min.y;
        if (two) fine = fine && cells[7].max.x == cells.back().max.x && cells[0].min.x == cells[8].min.x;
        check(fine, at + "valid, inside, side by side and no hole");
        check(!over(ui.outBox(), cells[8]) && ui.outBox().min.x >= cells[8].max.x - 1.5f, at + "OUT does not touch LAUNCH");
        const Box edit = ui.editBox();
        const size_t mine = desk ? 12 : cells.size() - 1;   // SET, EDIT, CUE, MIDI on a desk
        check(edit.valid && cells.size() > mine && edit.min.x == cells[mine].min.x && edit.min.y == cells[mine].min.y, at + "EDIT is in the bar");
        ui.showSet(true);
        ui.setEditing(!desk);   // a phone's panel comes with EDIT
        frame(ui, 2);
        const Box master = ui.masterBox();
        check(master.valid && master.max.x <= z.w && master.max.y <= z.h && !over(master, ui.saveBox()), at + "MASTER is there with SET open");
      }

    const auto click = [&](tp::ui::Ui& ui, const Box& box) {
      in.AddMousePosEvent(mid(box).x, mid(box).y);
      frame(ui);
      in.AddMouseButtonEvent(0, true);
      frame(ui);
      in.AddMouseButtonEvent(0, false);
      frame(ui, 2);
    };

    // EDIT in the bar, by the mouse and by a second finger.
    {
      in.DisplaySize = ImVec2(475, 694);
      tp::ui::Ui ui(host);
      frame(ui, 2);
      click(ui, ui.editBox());
      check(!ui.mixBox(0, Mix::Volume).valid, "EDIT in the bar turns on");
      click(ui, ui.editBox());
      check(ui.mixBox(0, Mix::Volume).valid, "and off");
      using T = tp::ui::Ui::Touch;
      for (int i = 0; i < 2; i++) {
        ui.finger(5, T::Down, mid(ui.editBox()).x, mid(ui.editBox()).y);
        ui.finger(5, T::Up, 0.0f, 0.0f);
        frame(ui, 2);
        check(ui.mixBox(0, Mix::Volume).valid == (i == 1), i ? "a second finger turns EDIT off again" : "a second finger turns EDIT on");
      }
    }

    // MASTER: dragged, touched, typed, reset, saved with the set, and learned by a controller.
    {
      in.DisplaySize = ImVec2(1280, 800);
      tp::ui::Ui ui(host);
      tp::session::MixerState& mix = ui.perform().mixer();
      frame(ui, 2);
      const ImVec2 c = mid(ui.masterBox());
      in.AddMousePosEvent(c.x, c.y);
      frame(ui);
      in.AddMouseButtonEvent(0, true);
      frame(ui);
      check(mix.masterVolume() == 224, "a press on MASTER moves nothing");
      in.AddMousePosEvent(c.x - 100.0f, c.y);
      frame(ui, 2);
      in.AddMouseButtonEvent(0, false);
      frame(ui, 2);
      const int low = mix.masterVolume();
      check(low < 200 && low > 100 && tp::session::MixerState::faderGain(low) < 0.8, "a drag turns the output down (" + std::to_string(low) + ")");
      frame(ui, 30);   // long enough that the next press is not a double click
      in.AddMousePosEvent(c.x, c.y);
      for (int i = 0; i < 2; i++) {
        frame(ui);
        in.AddMouseButtonEvent(0, true);
        frame(ui);
        in.AddMouseButtonEvent(0, false);
        frame(ui);
      }
      check(mix.masterVolume() == 224, "a double click is 0 dB");

      frame(ui, 30);
      in.AddMousePosEvent(c.x, c.y);
      frame(ui);
      in.AddMouseButtonEvent(0, true);
      frame(ui);
      in.AddMousePosEvent(c.x + 200.0f, c.y);
      frame(ui, 2);
      in.AddMouseButtonEvent(0, false);
      frame(ui, 2);
      check(mix.masterVolume() == 224, "a drag goes no further than 0 dB (" + std::to_string(mix.masterVolume()) + ")");

      using T = tp::ui::Ui::Touch;
      ui.setEditing(true);
      frame(ui, 2);
      ui.finger(3, T::Down, c.x + 20.0f, c.y);
      check(mix.masterVolume() == 224, "a second finger does not jump it");
      ui.finger(3, T::Move, c.x + 100.0f, c.y);
      check(mix.masterVolume() == 224, "nor does a finger's");
      ui.finger(3, T::Move, c.x - 40.0f, c.y);
      ui.finger(3, T::Up, 0.0f, 0.0f);
      check(mix.masterVolume() == 194, "and drags it, EDIT on or not (" + std::to_string(mix.masterVolume()) + ")");
      ui.setEditing(false);

      const tp::session::MidiBinding master{Target::Master};
      check(ui.typeValue(master, "-6") && std::abs(20.0 * std::log10(tp::session::MixerState::faderGain(mix.masterVolume())) + 6.0) < 0.3, "MASTER: -6 dB typed");
      check(ui.resetValue(master) && mix.masterVolume() == 224, "MASTER: reset to 0 dB");
      check(ui.typeValue(master, "+3") && mix.masterVolume() == 224, "MASTER: +3 typed is 0 dB");

      ui.setMapping(true);
      frame(ui, 2);
      check(ui.pickAt(c.x, c.y) && ui.picked() && ui.picked()->target == Target::Master, "MASTER can be picked");
      ui.midiMessage({0xb0, 9, 127});
      ui.setMapping(false);
      frame(ui);
      check(ui.perform().set().midi.size() == 1 && ui.perform().set().midi[0].target == Target::Master, "and learned");
      ui.midiMessage({0xb0, 9, 0});
      check(mix.masterVolume() == 224, "MASTER waits for the knob to meet it");
      ui.midiMessage({0xb0, 9, 127});
      ui.midiMessage({0xb0, 9, 64});
      check(mix.masterVolume() == 113, "and follows it, its top at 0 dB (" + std::to_string(mix.masterVolume()) + ")");

      const std::string file = (dir / "master.tpset").string();
      std::string why;
      check(ui.perform().saveSet(file, &why), "MASTER is saved" + (why.empty() ? std::string() : ": " + why));
      tp::ui::Ui again(host);
      check(again.loadSet(file) && again.perform().mixer().masterVolume() == 113 && again.perform().set().midi.size() == 1 &&
                again.perform().set().midi[0].target == Target::Master,
            "and loaded, with its binding");
    }

    // A phone: MASTER is in the SET panel, SET's desk button is not there, and OUT stands for MASTER while mapping.
    {
      in.DisplaySize = ImVec2(475, 694);
      tp::ui::Ui ui(host);
      frame(ui, 2);
      check(!ui.masterBox().valid && !ui.targetBox(Target::Master, 0, 0).valid, "no MASTER on a phone until SET is open");
      ui.setMapping(true);
      frame(ui, 2);
      check(ui.pickAt(mid(ui.outBox()).x, mid(ui.outBox()).y) && ui.picked() && ui.picked()->target == Target::Master, "OUT picks MASTER while mapping");
    }

    // MASTER's right-click menu, where it is in the SET panel.
    for (const Size z : {Size{843, 543}, Size{475, 694}}) {
      in.DisplaySize = ImVec2(z.w, z.h);
      in.AddMousePosEvent(-1.0f, -1.0f);
      tp::ui::Ui ui(host);
      ui.showSet(true);
      ui.setEditing(true);
      frame(ui, 2);
      ui.perform().mixer().setMasterVolume(100);
      in.AddMousePosEvent(mid(ui.masterBox()).x, mid(ui.masterBox()).y);
      frame(ui);
      in.AddMouseButtonEvent(1, true);
      frame(ui);
      in.AddMouseButtonEvent(1, false);
      frame(ui, 3);
      const Box reset = ui.menuItem(0);
      const std::string at = "bar " + std::to_string((int)z.w) + ": ";
      check(reset.valid && ui.menuItem(1).valid, at + "a right click on MASTER opens its menu");
      if (reset.valid) click(ui, reset);
      check(ui.perform().mixer().masterVolume() == 224 && !ui.menuItem(0).valid, at + "and RESET is 0 dB");
    }

    // SET on the STEMS page: the set's panel is shown, and the page's faders stay above it.
    {
      in.DisplaySize = ImVec2(1280, 800);
      in.AddMousePosEvent(-1.0f, -1.0f);
      tp::ui::Ui ui(host);
      ui.edit([](tp::session::Set* s, std::string*) {
        tp::session::Clip clip;
        clip.name = "STEMS";
        clip.song = "x.thunder";
        std::vector<tp::session::StemGroup> list;
        for (int id = 1; id <= 8; id++) list.push_back({"G", id, tp::session::StemGroup::Kind::Tracks, 1u << (id - 1)});
        clip.setStemGroups(std::move(list));
        s->setCell(0, 0, tp::session::Cell());
        return s->addClip(0, 0, clip) >= 0;
      }, "test");
      ui.select(0, 0);
      ui.setMixPage(4);
      frame(ui, 2);
      check(!ui.saveBox().valid && ui.mixBox(1, Mix::StemLevel).valid, "STEMS takes the panel's room");
      click(ui, ui.setBox());
      bool fits = ui.saveBox().valid;
      for (int id = 1; id <= 8; id++) {
        const Box f = ui.mixBox(id, Mix::StemLevel);
        fits = fits && f.valid && f.max.y - f.min.y >= 30.0f && f.max.y < ui.saveBox().min.y;
      }
      check(fits, "SET shows the set's panel under the STEMS faders");
    }

    // The desk's SET opens the panel's SET tab and closes it again.
    {
      in.DisplaySize = ImVec2(1280, 800);
      tp::ui::Ui ui(host);
      frame(ui, 2);
      click(ui, ui.setBox());
      check(ui.saveBox().valid && !ui.loopBox().valid, "SET opens the set's panel");
      click(ui, ui.setBox());
      check(!ui.saveBox().valid && ui.loopBox().valid, "and again goes back to the clip");
    }
    in.DisplaySize = was;
    fs::remove_all(dir, ec);
  }

  // ---- the window at the sizes it is used at: every control is inside it, and no two pads or strips overlap
  {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) / "tp-ui-size-test";
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    ImGuiIO& in = ImGui::GetIO();
    const ImVec2 was = in.DisplaySize;
    struct Size { float w, h; int tracks, scenes; };
    for (const Size z : {Size{1280, 800, 4, 4}, Size{373, 900, 4, 4}, Size{344, 882, 8, 8}, Size{900, 760, 8, 8}, Size{900, 373, 4, 4}, Size{1920, 1080, 32, 40}, Size{960, 600, 8, 16}}) {
      const std::string at = std::to_string((int)z.w) + " x " + std::to_string((int)z.h) + ": ";
      in.DisplaySize = ImVec2(z.w, z.h);
      in.AddMousePosEvent(-1.0f, -1.0f);
      tp::ui::Ui ui(host);
      if (z.tracks != 4) ui.resizeGrid(z.tracks, z.scenes);
      using Mix = tp::ui::Ui::MixControl;
      const auto inside = [&](const tp::ui::Ui::Box& b) { return b.valid && b.min.x >= 0.0f && b.min.y >= 0.0f && b.max.x <= z.w + 0.5f && b.max.y <= z.h; };
      frame(ui, 2);
      const bool side = z.h < 480.0f;   // a phone on its side: no panel until it is asked for
      const bool phone = z.w <= 1084.0f;   // ... and on a phone none at all while it plays
      check(inside(ui.midiBox()) && inside(ui.cueBox()) && inside(ui.editBox()), at + "the bar is inside the window");
      if (!side && !phone) check(inside(ui.loopBox()) && inside(ui.tempoBox(0)) && inside(ui.panelTab(1)), at + "and the panel");
      if (!side && !phone) check(ui.loopBox().min.y >= ui.panelTab(1).max.y && ui.panelTab(1).min.y >= ui.mixBox(0, Mix::Crossfader).max.y, at + "below the mixer");
      if (phone) check(!ui.loopBox().valid && !ui.panelTab(1).valid, at + "no panel while it plays");
      int seenTracks = 0, seenScenes = 0;
      bool ok = true;
      for (int t = 0; t < z.tracks; t++) {
        if (!ui.cellBox(t, 0).valid) continue;
        seenTracks++;
        ok = ok && inside(ui.stopBox(t)) && ui.stopBox(t).max.y <= ui.mixBox(t, Mix::Volume).min.y;
        for (Mix c : {Mix::Volume, Mix::Pan, Mix::Mute, Mix::Solo, Mix::Assign})
          if (!phone || c != Mix::Pan) ok = ok && inside(ui.mixBox(t, c)) && ui.mixBox(t, c).max.x <= ui.cellBox(t, 0).max.x + 1.0f;
      }
      for (int s = 0; s < z.scenes; s++) {
        if (!ui.cellBox(0, s).valid) continue;
        seenScenes++;
        ok = ok && inside(ui.cellBox(0, s)) && ui.cellBox(0, s).max.y <= ui.stopBox(0).min.y;
      }
      check(ok && seenTracks > 0 && seenScenes > 0, at + "so are the grid and the mixer (" + std::to_string(seenTracks) + " tracks and " + std::to_string(seenScenes) + " scenes at a time)");
      check(ui.cellBox(0, 0).max.y - ui.cellBox(0, 0).min.y >= 24.0f, at + "with pads a finger can hit");
      if (seenTracks < z.tracks) {   // the corner turns the page
        in.AddMousePosEvent(ui.cellBox(0, 0).min.x - (ui.cellBox(0, 0).min.x - 8.0f) * 0.5f, ui.cellBox(0, 0).min.y - 12.0f);
        frame(ui);
        in.AddMouseButtonEvent(0, true);
        frame(ui);
        in.AddMouseButtonEvent(0, false);
        frame(ui, 2);
        check(!ui.cellBox(0, 0).valid && ui.cellBox(seenTracks, 0).valid && ui.mixBox(seenTracks, Mix::Volume).valid && !ui.mixBox(0, Mix::Volume).valid, at + "the next tracks are a press away");
      }
      ui.showSet(true);
      frame(ui, 2);
      if (side || phone) check(!ui.saveBox().valid, at + "no panel until it is asked for");
      if (side || phone) {
        ui.showSet(false);
        ui.setEditing(true);
        frame(ui, 2);
        const int shown = seenTracks < z.tracks ? seenTracks : 0;   // the page was turned above
        check(inside(ui.loopBox()) && inside(ui.tempoBox(0)) && inside(ui.panelTab(1)) && ui.cellBox(shown, 0).valid && ui.stopBox(shown).max.y <= ui.loopBox().min.y,
              at + "and with EDIT it is under the grid");
        ui.showSet(true);
        frame(ui, 2);
      }
      check(inside(ui.saveBox()), at + "and SAVE");
    }
    in.DisplaySize = was;

    // The first set has sounds as soon as there is a folder for them, and they are left alone from then on.
    tp::ui::Ui ui(host);
    ui.setProfileFolder(dir.string());
    const tp::session::Set& demo = ui.perform().set();
    bool all = true;
    for (size_t i = 0; i < demo.clips.size() && i < 12; i++) all = all && fs::file_size(demo.clips[i].audio, ec) == 192044 && demo.clips[i].sync && demo.clips[i].beats() == 4.0;
    check(all && demo.clips.size() == 16 && demo.sceneCount() == 5 && ui.perform().padError().empty(), "demo: twelve loops of one bar are on the pads");
    // The test row: what the app hears in a file is what the pad says, and WARP finds the drummer's beats.
    for (int t = 0; t < 4; t++) {
      const tp::session::Clip c = *demo.clip(demo.clipAt(t, 4));
      ui.select(t, 4);
      ui.detectTempo(demo.clipAt(t, 4), false, false, t == 3);
      for (int i = 0; i < 1000 && ui.detecting(); i++) {
        ui.pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      const tp::session::Clip heard = *demo.clip(demo.clipAt(t, 4));
      const double ratio = t < 3 ? heard.bpm / c.bpm : heard.bpm / 104.0;
      check(std::abs(ratio - 1.0) < 0.02 || std::abs(ratio - 2.0) < 0.04 || std::abs(ratio - 0.5) < 0.01, "demo: " + c.name + " is heard at " + std::to_string(heard.bpm));
      if (t == 3) check(heard.warped() && heard.beats() == 8.0, "demo: and evened out over " + std::to_string(heard.beats()) + " beats");
    }
    ui.edit([](tp::session::Set* s, std::string*) { s->quantize = tp::session::Quantize::None; return true; }, "test");
    host.takePeak();
    ui.perform().press(0, 1);
    float peak = 0.0f;
    for (int i = 0; i < 200 && peak < 0.05f; i++) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      ui.perform().collect();
      peak = std::max(peak, host.takePeak());
    }
    check(peak >= 0.05f, "demo: and a press is heard (" + std::to_string(peak) + ")");
    ui.stopGrid();
    fs::remove_all(dir, ec);
  }

  // ---- the STEMS page and the group editor (decision 62): nine strips at every size, a finger and a controller
  {
    using tp::session::MidiTarget;
    using Mix = tp::ui::Ui::MixControl;
    using Spot = tp::ui::Ui::StemSpot;
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) / "tp-ui-stem-test";
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const std::string wav = (dir / "bar.wav").string();
    writeWav(wav, 96000);
    ImGuiIO& in = ImGui::GetIO();
    const ImVec2 was = in.DisplaySize;
    // Two song clips with eight groups on the first track; nothing renders them here.
    const auto stemmed = [&](tp::ui::Ui& ui) {
      std::string why;
      for (int s = 0; s < 2; s++) {
        ui.select(0, s);
        check(ui.importSelected(wav, &why), "stems: a clip " + why);
      }
      check(ui.edit([](tp::session::Set* set, std::string*) {
        set->quantize = tp::session::Quantize::None;
        for (int s = 0; s < 2; s++) {
          tp::session::Clip* c = set->clip(set->clipAt(0, s));
          c->song = "a.thunder";
          std::vector<tp::session::StemGroup> groups;
          for (int id = 1; id <= 8; id++)
            groups.push_back({id == 3 ? "Percussion and noises" : "Group " + std::to_string(id), id, tp::session::StemGroup::Kind::Tracks, 1u << id});
          if (!c->setStemGroups(groups)) return false;
        }
        return true;
      }, "test"), "stems: with eight groups");
      ui.select(0, 0);
      ui.setMixPage(4);
    };
    const auto click = [&](tp::ui::Ui& ui, const tp::ui::Ui::Box& box, float fracX = 0.5f, float fracY = 0.5f) {
      in.AddMousePosEvent(box.min.x + (box.max.x - box.min.x) * fracX, box.min.y + (box.max.y - box.min.y) * fracY);
      frame(ui);
      in.AddMouseButtonEvent(0, true);
      frame(ui);
      in.AddMouseButtonEvent(0, false);
      frame(ui);
    };
    struct Size { float w, h; int tracks, scenes; };
    for (const Size z : {Size{1280, 800, 4, 4}, Size{373, 900, 4, 4}, Size{344, 882, 8, 8}, Size{900, 760, 8, 8}, Size{900, 373, 4, 4}, Size{1920, 1080, 32, 40}, Size{960, 600, 8, 16}}) {
      const std::string where = "stems " + std::to_string((int)z.w) + " x " + std::to_string((int)z.h) + ": ";
      in.DisplaySize = ImVec2(z.w, z.h);
      in.AddMousePosEvent(-1.0f, -1.0f);
      tp::ui::Ui ui(host);
      if (z.tracks != 4) ui.resizeGrid(z.tracks, z.scenes);
      stemmed(ui);
      frame(ui, 2);
      std::vector<tp::ui::Ui::Box> boxes = {ui.stemBox(Spot::Groups), ui.mixBox(0, Mix::StemLow), ui.mixBox(0, Mix::StemHigh)};
      for (int id = 0; id <= 8; id++) {
        boxes.push_back(ui.mixBox(id, Mix::StemName));
        boxes.push_back(ui.mixBox(id, Mix::StemLevel));
      }
      // (one page has REPEAT and STEMS where a low desk and a phone have the tabs)
      for (int i = 0; i < 4 && !ui.onePage(); i++) boxes.push_back(ui.mixBox(i, Mix::Page));
      for (int i = 0; i < 2 && ui.onePage(); i++) boxes.push_back(ui.viewBox(i));
      bool inside = true, apart = true;
      for (size_t i = 0; i < boxes.size(); i++) {
        const tp::ui::Ui::Box& a = boxes[i];
        inside = inside && a.valid && a.min.x >= 0.0f && a.min.y >= ui.stopBox(0).max.y && a.max.x <= z.w + 0.5f && a.max.y <= z.h + 0.5f;
        for (size_t j = i + 1; j < boxes.size(); j++) {
          const tp::ui::Ui::Box& b = boxes[j];
          apart = apart && !(a.min.x < b.max.x - 0.5f && b.min.x < a.max.x - 0.5f && a.min.y < b.max.y - 0.5f && b.min.y < a.max.y - 0.5f);
        }
      }
      const tp::ui::Ui::Box fader = ui.mixBox(1, Mix::StemLevel);
      check(inside, where + "nine strips, their cuts, GROUPS and the tabs are inside the window");
      check(apart, where + "and none on another");
      check(fader.max.x - fader.min.x >= 32.0f && fader.max.y - fader.min.y >= 40.0f,
            where + "faders a finger can hit: " + std::to_string(fader.max.x - fader.min.x) + " x " + std::to_string(fader.max.y - fader.min.y));
      check(ui.cellBox(0, 0).valid && ui.cellBox(0, 0).max.y - ui.cellBox(0, 0).min.y >= 24.0f, where + "and the pads are still there");

      // The group editor, with every one of a song's tracks in it.
      ui.setTrackReader([](const std::string&, std::vector<tp::SongTrack>* out, std::string*) {
        for (int t = 0; t < 32; t++) out->push_back({t, t % 3 ? "A track with a long name" : "", "Kick, Snare, Clap", t > 29});
        return true;
      });
      click(ui, ui.stemBox(Spot::Groups));
      frame(ui, 2);
      check(ui.groupsOpen(), where + "GROUPS opens the editor");
      std::vector<tp::ui::Ui::Box> in2 = {ui.stemBox(Spot::Make), ui.stemBox(Spot::Cancel), ui.stemBox(Spot::Clear)};
      for (int t = 0; t < 32; t++)
        if (ui.stemBox(Spot::TrackRow, t).valid) in2.push_back(ui.stemBox(Spot::TrackRow, t));
      for (int id = 1; id <= 8; id++) in2.push_back(ui.stemBox(Spot::Name, id));
      if (ui.stemBox(Spot::Pages).valid) in2.push_back(ui.stemBox(Spot::Pages));
      inside = apart = true;
      for (size_t i = 0; i < in2.size(); i++) {
        const tp::ui::Ui::Box& a = in2[i];
        inside = inside && a.valid && a.min.x >= 0.0f && a.min.y >= 0.0f && a.max.x <= z.w + 0.5f && a.max.y <= z.h + 0.5f;
        for (size_t j = i + 1; j < in2.size(); j++) {
          const tp::ui::Ui::Box& b = in2[j];
          apart = apart && !(a.min.x < b.max.x - 0.5f && b.min.x < a.max.x - 0.5f && a.min.y < b.max.y - 0.5f && b.min.y < a.max.y - 0.5f);
        }
      }
      check(inside && apart, where + "the editor is inside the window, nothing on anything");
      check(ui.stemBox(Spot::TrackRow, 0).valid && (ui.stemBox(Spot::TrackRow, 31).valid || ui.stemBox(Spot::Pages).valid), where + "every track is shown or a page away");
      click(ui, ui.stemBox(Spot::Cancel));
      check(!ui.groupsOpen(), where + "CANCEL closes it");

      // A song with STEM groups of its own (decision 63): all eight, one inside another's bus.
      ui.setStemReader([](const std::string&, tp::SongStems* out, std::string*) {
        for (int id = 1; id <= 8; id++)
          out->groups.push_back({"Percussion and noises", id, tp::session::StemGroup::Kind::Effect, 1u << id});
        out->inner = 3, out->outer = 2;
        return true;
      });
      ui.select(0, 0);
      const int picked = ui.perform().set().clipAt(0, 0);
      check(ui.openGroups(picked), where + "open for a song with STEM");
      ui.pickTracks(false);
      frame(ui, 2);
      std::vector<tp::ui::Ui::Box> own = {ui.stemBox(Spot::FromSong), ui.stemBox(Spot::PickTracks), ui.stemBox(Spot::Make),
                                          ui.stemBox(Spot::Cancel), ui.stemBox(Spot::Clear)};
      for (int id = 1; id <= 8; id++) own.push_back(ui.stemBox(Spot::Name, id));
      inside = apart = true;
      for (size_t i = 0; i < own.size(); i++) {
        const tp::ui::Ui::Box& a = own[i];
        inside = inside && a.valid && a.min.x >= 0.0f && a.min.y >= 0.0f && a.max.x <= z.w + 0.5f && a.max.y <= z.h + 0.5f;
        for (size_t j = i + 1; j < own.size(); j++) {
          const tp::ui::Ui::Box& b = own[j];
          apart = apart && !(a.min.x < b.max.x - 0.5f && b.min.x < a.max.x - 0.5f && a.min.y < b.max.y - 0.5f && b.min.y < a.max.y - 0.5f);
        }
      }
      check(inside && apart, where + "SONG'S STEMS: the choice, eight names and the buttons, nothing on anything");
      click(ui, ui.stemBox(Spot::PickTracks));
      frame(ui);
      check(!ui.songStemsShown() && ui.stemBox(Spot::TrackRow, 0).valid &&
                ui.stemBox(Spot::TrackRow, 0).min.y >= ui.stemBox(Spot::PickTracks).max.y,
            where + "PICK TRACKS: the tracks, under the choice");
      click(ui, ui.stemBox(Spot::FromSong));
      frame(ui);
      check(ui.songStemsShown(), where + "and SONG'S STEMS again");
      click(ui, ui.stemBox(Spot::Cancel));
      check(!ui.groupsOpen(), where + "CANCEL closes that too");
    }

    // A song with no stems yet: the page offers to make them.
    for (const ImVec2& size : {ImVec2(344, 882), ImVec2(900, 373)}) {
      in.DisplaySize = size;
      tp::ui::Ui plain(host);
      plain.edit([](tp::session::Set* set, std::string*) {
        tp::session::Clip c;
        c.song = "a.thunder";
        set->setCell(0, 0, tp::session::Cell());
        return set->addClip(0, 0, c) >= 0;
      }, "test");
      plain.select(0, 0);
      plain.setMixPage(4);
      frame(plain, 2);
      const tp::ui::Ui::Box make = plain.stemBox(Spot::Groups);
      check(make.valid && make.max.x <= size.x && make.max.y <= plain.mixBox(0, Mix::Page).min.y + (size.x > 600 ? size.y : 0) &&
                make.max.y - make.min.y >= 26.0f && !plain.mixBox(0, Mix::StemLevel).valid,
            "stems: MAKE STEMS for a song that has none, at " + std::to_string((int)size.x));
    }

    in.DisplaySize = ImVec2(344, 882);
    tp::ui::Ui ui(host);
    stemmed(ui);
    frame(ui, 2);
    const int first = ui.perform().set().clipAt(0, 0), second = ui.perform().set().clipAt(0, 1);
    const auto level = [&](int clip, int id) { return (double)ui.perform().stemFader(clip, id).level; };
    check(ui.stemClip() == first, "stems: the page is about the picked clip");

    // The mouse, then two fingers.
    click(ui, ui.mixBox(1, Mix::StemLevel), 0.5f, 0.995f);
    check(level(first, 1) == 0.0, "stems: down to the bottom is off");
    click(ui, ui.mixBox(1, Mix::StemLevel), 0.5f, 0.02f);
    check(std::abs(level(first, 1) - 1.995) < 0.01, "stems: the top is +6 dB: " + std::to_string(level(first, 1)));
    const auto mid = [](const tp::ui::Ui::Box& b) { return ImVec2((b.min.x + b.max.x) * 0.5f, (b.min.y + b.max.y) * 0.5f); };
    const tp::ui::Ui::Box two = ui.mixBox(2, Mix::StemLevel), rest = ui.mixBox(0, Mix::StemLevel);
    ui.finger(1, tp::ui::Ui::Touch::Down, mid(two).x, mid(two).y);
    ui.finger(2, tp::ui::Ui::Touch::Down, mid(rest).x, rest.max.y - 1.0f);
    check(level(first, 2) < 0.7 && level(first, 2) > 0.0 && level(first, 0) == 0.0, "stems: two fingers, two faders");
    ui.finger(1, tp::ui::Ui::Touch::Move, mid(two).x, two.min.y);
    check(level(first, 2) > 1.9, "stems: and a finger drags");
    ui.finger(1, tp::ui::Ui::Touch::Up, 0, 0);
    ui.finger(2, tp::ui::Ui::Touch::Up, 0, 0);

    // A strip's name picks it for the cuts.
    click(ui, ui.mixBox(2, Mix::StemName));
    check(ui.stemPicked() == 2, "stems: a name picks its strip");
    click(ui, ui.mixBox(0, Mix::StemLow), 0.5f, 0.5f);
    click(ui, ui.mixBox(0, Mix::StemHigh), 0.5f, 0.5f);
    const tp::session::StemFader cut = ui.perform().stemFader(first, 2);
    check(cut.lowCutHz > 300 && cut.lowCutHz < 1500 && cut.highCutHz > 300 && cut.highCutHz < 1500,
          "stems: the middle of a cut is the middle by octaves: " + std::to_string(cut.lowCutHz) + " and " + std::to_string(cut.highCutHz));
    click(ui, ui.mixBox(0, Mix::StemLow), 0.0f, 0.5f);
    click(ui, ui.mixBox(0, Mix::StemHigh), 0.995f, 0.5f);
    check(ui.perform().stemFader(first, 2).lowCutHz == 0.0 && ui.perform().stemFader(first, 2).highCutHz == 0.0, "stems: off at their ends");

    // A controller, learned on the page: track 1, group 1.
    ui.learnControl({MidiTarget::StemLevel, 0, 1});
    frame(ui, 2);
    check(ui.targetBox(MidiTarget::StemLevel, 0, 1).valid, "stems: the fader is on the screen to be mapped");
    ui.midiMessage({0xb0, 40, 100});
    check(ui.picked() && ui.perform().set().midi.size() == 1 && ui.perform().set().midi[0].target == MidiTarget::StemLevel &&
              ui.perform().set().midi[0].index == 1,
          "stems: a knob is learned");
    ui.setMapping(false);
    ui.perform().setStemFader(first, 1, {1.0, 0.0, 0.0});
    ui.perform().setStemFader(second, 1, {0.0, 0.0, 0.0});
    const auto knob = [&](int v) { ui.midiMessage({0xb0, 40, (uint8_t)v}); };
    knob(20);
    check(level(first, 1) == 1.0, "stems: pickup, nothing jumps");
    knob(120);
    check(level(first, 1) > 1.2, "stems: and moves once it has met the fader");
    knob(100);
    const double left = level(first, 1);
    const auto play = [&](int scene) {
      ui.perform().press(0, scene);
      for (int i = 0; i < 400 && ui.perform().playingClip(0) != ui.perform().set().clipAt(0, scene); i++) {
        frame(ui);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
      frame(ui, 2);
    };
    play(1);
    check(ui.stemTarget(0) == second && ui.stemClip() == second, "stems: the playing clip takes the page and the knob");
    knob(90);
    check(level(second, 1) == 0.0 && level(first, 1) == left, "stems: the knob has to meet the other clip's fader");
    knob(0);
    knob(60);
    check(level(second, 1) > 0.0 && level(first, 1) == left, "stems: and then moves it");
    ui.select(1, 0);
    ui.perform().stopTrack(0);
    for (int i = 0; i < 400 && ui.perform().playingClip(0) >= 0; i++) {
      frame(ui);
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    frame(ui, 2);
    check(ui.stemTarget(0) == second, "stems: the one that played last keeps the knob");
    ui.select(0, 0);
    frame(ui, 2);
    check(ui.stemTarget(0) == first && ui.stemClip() == first, "stems: until another is picked");
    ui.select(1, 0);
    frame(ui, 2);
    check(ui.stemTarget(0) == first, "stems: which is then the one remembered");

    // Typed and reset, and kept in the set.
    check(ui.typeValue({MidiTarget::StemLevel, 0, 4}, "-6") && std::abs(level(first, 4) - 0.501) < 0.01, "stems: -6 dB typed");
    check(ui.typeValue({MidiTarget::StemLowCut, 0, 4}, "200") && ui.perform().stemFader(first, 4).lowCutHz == 200.0, "stems: 200 Hz typed");
    check(ui.resetValue({MidiTarget::StemLevel, 0, 4}) && std::abs(level(first, 4) - 1.0) < 1e-6, "stems: reset to 0 dB");
    const std::string setFile = (dir / "stems.tpset").string();
    std::string why;
    check(ui.perform().saveSet(setFile, &why), "stems: saved " + why);
    tp::session::Set back;
    check(tp::session::loadSet(setFile, &back, &why) && back.midi == ui.perform().set().midi &&
              back.clips[(size_t)back.clipAt(0, 0)].faders[4].lowCutHz == 200.0,
          "stems: with the faders and the map " + why);
    in.DisplaySize = was;
    fs::remove_all(dir, ec);
  }

  // ---- a controller: a control is picked on the screen, the controller is moved, and from then on it moves the control
  {
    using tp::session::MidiTarget;
    using Mix = tp::ui::Ui::MixControl;
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) / "tp-ui-midi-test";
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const std::string wav = (dir / "bar.wav").string();
    writeWav(wav, 96000);

    tp::ui::Ui ui(host);
    ui.setProfileFolder(dir.string());
    std::string why;
    ui.select(0, 0);
    check(ui.importSelected(wav, &why), "midi: a clip to launch " + why);
    ui.edit([](tp::session::Set* s, std::string*) {
      s->quantize = tp::session::Quantize::None;
      s->clip(s->clipAt(0, 0))->mode = tp::session::LaunchMode::Gate;
      return true;
    }, "test");
    ImGuiIO& in = ImGui::GetIO();
    const auto click = [&](const tp::ui::Ui::Box& box) {
      in.AddMousePosEvent((box.min.x + box.max.x) * 0.5f, (box.min.y + box.max.y) * 0.5f);
      frame(ui);
      in.AddMouseButtonEvent(0, true);
      frame(ui);
      in.AddMouseButtonEvent(0, false);
      frame(ui);
    };
    const auto send = [&](int status, int a, int b) { ui.midiMessage({(uint8_t)status, (uint8_t)a, (uint8_t)b}); };
    const auto until = [&](const std::function<bool()>& done) {
      for (int i = 0; i < 400 && !done(); i++) {
        frame(ui);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
      return done();
    };
    frame(ui);
    tp::session::MixerState& mix = ui.perform().mixer();
    ui.start();
    click(ui.midiBox());
    check(ui.mapping(), "midi: the MIDI button turns mapping on");

    const auto learn = [&](MidiTarget t, int track, int index, int status, int a, int b) {
      click(ui.targetBox(t, track, index));
      const bool right = ui.picked() && ui.picked()->target == t && ui.picked()->track == track && ui.picked()->index == index;
      check(right, std::string("midi: a press picks ") + tp::session::midiTargetName(t));
      send(status, a, b);
    };
    learn(MidiTarget::Pad, 0, 0, 0x90, 36, 100);
    check(ui.perform().playingClip(0) < 0 && !ui.perform().trackQueued(0), "midi: and does not launch it");
    learn(MidiTarget::Scene, 0, 1, 0x90, 37, 100);
    learn(MidiTarget::Stop, 1, 0, 0x90, 38, 100);
    learn(MidiTarget::Volume, 1, 0, 0xb0, 20, 5);
    learn(MidiTarget::Mute, 1, 0, 0x90, 39, 100);
    learn(MidiTarget::Crossfader, 0, 0, 0xb0, 21, 5);
    learn(MidiTarget::Play, 0, 0, 0x90, 40, 100);
    learn(MidiTarget::NudgeUp, 0, 0, 0x90, 41, 100);
    learn(MidiTarget::Filter, 0, 0, 0xb0, 22, 5);
    learn(MidiTarget::Low, 0, 0, 0xb0, 23, 5);
    click(ui.viewBox(0));   // REPEAT still opens
    learn(MidiTarget::Repeat, 0, 3, 0x90, 42, 100);
    click(ui.viewBox(0));
    learn(MidiTarget::Reverb, 0, 0, 0xb0, 24, 5);
    check(ui.perform().set().midi.size() == 12, "midi: twelve controls are mapped (" + std::to_string(ui.perform().set().midi.size()) + ")");
    check(mix.volume(1) == 224 && !mix.mute(1) && ui.perform().playing(), "midi: and none of them moved while it was learned");
    click(ui.targetBox(MidiTarget::Reverb, 0, 0));
    click(ui.midiModeBox());
    check(ui.perform().set().midi.back().mode == tp::session::MidiMode::Jump, "midi: the mode button changes the picked one");
    check(ui.storeMidi(&why), "midi: the map is stored " + why);
    click(ui.midiBox());
    check(!ui.mapping(), "midi: and off again");

    send(0x90, 36, 90);
    check(until([&] { return ui.perform().playingClip(0) >= 0; }), "midi: the note launches its pad, on a page that shows something else");
    send(0x90, 42, 90);
    check(ui.perform().repeat(0) == 0.125, "midi: a repeat is held");
    frame(ui, 3);
    check(ui.perform().repeat(0) == 0.125, "midi: and stays held from frame to frame");
    ui.midiMessage({0x90, 42, 0});
    ui.midiMessage({0x90, 42, 90});
    send(0x80, 42, 0);
    check(ui.perform().repeat(0) == 0.0, "midi: until it is let go");
    send(0x80, 36, 0);
    check(until([&] { return ui.perform().playingClip(0) < 0; }), "midi: a gate clip stops when the note does");

    send(0xb0, 20, 112);
    check(mix.volume(1) == tp::session::MixerState::kUnityVolume, "midi: a knob finds 0 dB");
    send(0xb0, 20, 60);
    check(mix.volume(1) == 120, "midi: and moves the fader (" + std::to_string(mix.volume(1)) + ")");
    send(0x90, 39, 100);
    send(0x80, 39, 0);
    check(mix.mute(1), "midi: a mute stays on after the lift");
    send(0xb0, 21, 0);
    send(0xb0, 21, 127);
    check(mix.crossfader() == 1.0, "midi: the crossfader goes over");
    send(0xb0, 22, 64);
    check(mix.filter(0) == 0, "midi: a knob in the middle is the filter's off");
    send(0xb0, 22, 0);
    check(mix.filter(0) == -1000, "midi: and closes it");
    send(0xb0, 23, 127);
    send(0xb0, 23, 0);
    check(mix.eq(0, 0) == 0, "midi: a band goes out");
    send(0xb0, 24, 127);
    check(mix.send(0, 1) == 255, "midi: and the reverb jumps in");

    send(0x90, 36, 90);
    until([&] { return ui.perform().playingClip(0) >= 0; });
    ui.setMidiInput(nullptr);   // the controller goes away with a pad held
    check(until([&] { return ui.perform().playingClip(0) < 0; }), "midi: a pad held on a controller that goes away is let go");
    send(0x90, 40, 100);
    check(!ui.perform().playing(), "midi: PLAY / STOP stops");

    // The right mouse button on a control: type, reset, learn, forget. On a pad it still picks the pad.
    {
      const auto right = [&](const tp::ui::Ui::Box& box) {
        in.AddMousePosEvent((box.min.x + box.max.x) * 0.5f, (box.min.y + box.max.y) * 0.5f);
        frame(ui);
        in.AddMouseButtonEvent(1, true);
        frame(ui);
        in.AddMouseButtonEvent(1, false);
        frame(ui, 3);
      };
      const auto key = [&](ImGuiKey k) {
        in.AddKeyEvent(k, true);
        frame(ui);
        in.AddKeyEvent(k, false);
        frame(ui, 2);
      };
      const size_t mapped = ui.perform().set().midi.size();
      click(ui.mixBox(0, Mix::Page));
      right(ui.mixBox(1, Mix::Volume));
      in.AddInputCharactersUTF8("-6");
      frame(ui, 2);
      key(ImGuiKey_Enter);
      check(std::abs(20.0 * std::log10(tp::session::MixerState::faderGain(mix.volume(1))) + 6.0) < 0.3, "menu: a volume is typed in dB (" + std::to_string(mix.volume(1)) + ")");
      right(ui.mixBox(1, Mix::Volume));
      click(ui.menuItem(0));
      check(mix.volume(1) == tp::session::MixerState::kUnityVolume, "menu: RESET puts it back");
      right(ui.mixBox(1, Mix::Volume));
      click(ui.menuItem(2));
      check(ui.perform().set().midi.size() == mapped - 1, "menu: FORGET takes its knob away");
      right(ui.mixBox(1, Mix::Solo));
      check(!ui.menuItem(0).valid && ui.menuItem(1).valid && !ui.menuItem(2).valid, "menu: a button has only LEARN");
      click(ui.menuItem(1));
      check(ui.mapping() && ui.picked() && ui.picked()->target == MidiTarget::Solo && ui.picked()->track == 1, "menu: which turns MIDI on with it picked");
      ui.setMapping(false);
      right(ui.cellBox(2, 1));
      check(!ui.menuItem(1).valid, "menu: not on a pad");
      tp::session::MidiBinding pan;
      pan.target = MidiTarget::Pan;
      check(ui.typeValue(pan, "-50,5") && mix.pan(0) == 63 && !ui.typeValue(pan, "loud") && !ui.typeValue(pan, "nan") && mix.pan(0) == 63, "menu: a comma is a point, and a word is nothing");
      ui.resetValue(pan);
      ui.storeMidi();
    }

    ui.resizeGrid(4, 4);
    tp::ui::Ui other(host);
    other.setProfileFolder(dir.string());
    check(other.perform().set().midi == ui.perform().set().midi, "midi: a set without a map takes the stored one");
    frame(ui);
    fs::remove_all(dir, ec);
  }

  // ---- pads and marks (decision 65): queued and ending pads count the beats, a silent one stays silent, the running row
  {
    namespace fs = std::filesystem;
    using Box = tp::ui::Ui::Box;
    using Target = tp::session::MidiTarget;
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) / "tp-ui-pads-test";
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    writeWav((dir / "bar.wav").string(), 96000);
    host.stop();   // the blocks below are this thread's
    ImGuiIO& in = ImGui::GetIO();
    const ImVec2 was = in.DisplaySize;
    in.DisplaySize = ImVec2(1280, 800);
    in.AddMousePosEvent(-1.0f, -1.0f);

    // n x n, a clip on every pad of the first rows; the last row is left empty.
    const auto make = [](int n) {
      tp::session::Set set;
      set.reset(n, n);
      set.bpm = 120.0;
      set.quantize = tp::session::Quantize::Bar1;
      for (int s = 0; s < n - 1; s++)
        for (int t = 0; t < n; t++) {
          tp::session::Clip c;
          c.name = "A rather long clip name";
          c.audio = "bar.wav";
          c.frames = 96000;
          c.rate = 48000;
          c.bpm = 120.0;
          set.addClip(t, s, c);
        }
      return set;
    };
    const auto mid = [](const Box& b) { return ImVec2((b.min.x + b.max.x) * 0.5f, (b.min.y + b.max.y) * 0.5f); };
    const auto down = [&](tp::ui::Ui& ui, const Box& b, int button = 0) {
      in.AddMousePosEvent(mid(b).x, mid(b).y);
      frame(ui);
      in.AddMouseButtonEvent(button, true);
      frame(ui);
    };
    const auto up = [&](tp::ui::Ui& ui, int button = 0) {
      in.AddMouseButtonEvent(button, false);
      frame(ui);
    };
    const auto click = [&](tp::ui::Ui& ui, const Box& b) { down(ui, b); up(ui); };
    const auto run = [](tp::ui::Ui& ui, int blocks) {   // 50 blocks are a beat at 120
      for (int i = 0; i < blocks; i++) ui.perform().advanceBlock(ui.perform().frame(), 480);
      frame(ui);
    };

    {
      tp::session::Set set = make(4);
      set.clip(set.clipAt(2, 0))->audio.clear();                              // no sound
      set.clip(set.clipAt(3, 2))->mode = tp::session::LaunchMode::Repeat;     // held: it re-triggers itself
      set.clip(set.clipAt(3, 2))->quantize = tp::session::Quantize::Quarter;
      tp::ui::Ui ui(host, set, dir.string());
      ui.perform().anchorClock(48000, 120.0);
      frame(ui);
      check(ui.runningScene() == -1, "pads: nothing runs at first");
      click(ui, ui.cellBox(0, 0));
      click(ui, ui.cellBox(1, 0));
      click(ui, ui.cellBox(2, 0));
      run(ui, 2);
      check(ui.padMarks(0, 0).playing && !ui.padMarks(0, 0).queued && !ui.padMarks(0, 0).ending && !ui.padMarks(0, 0).block.valid,
            "pads: a playing pad has no block");
      check(ui.perform().playingClip(2) >= 0 && !ui.padMarks(2, 0).playing && ui.padMarks(2, 0).about.valid,
            "pads: a clip with no sound never looks like playing, and says so");

      run(ui, 48);   // beat 1
      click(ui, ui.cellBox(0, 1));
      check(ui.padMarks(0, 1).queued && ui.padMarks(0, 1).block.valid && ui.padMarks(0, 1).beats == 3,
            "pads: queued at one bar, three beats left on the press (" + std::to_string(ui.padMarks(0, 1).beats) + ")");
      check(ui.padMarks(0, 0).ending && !ui.padMarks(0, 0).queued && ui.padMarks(0, 0).beats == 3,
            "pads: and the one that plays on that track is ending");
      check(ui.padMarks(1, 0).playing && !ui.padMarks(1, 0).ending, "pads: the other track is not");
      down(ui, ui.cellBox(0, 1), 1);
      up(ui, 1);
      check(ui.padMarks(0, 1).queued && ui.padMarks(0, 1).beats == 3, "pads: the right button picks it and changes nothing");

      ui.perform().setBpm(240.0);
      frame(ui);
      check(ui.padMarks(0, 1).beats == 3, "pads: a new tempo does not count the old frame (" + std::to_string(ui.padMarks(0, 1).beats) + ")");
      run(ui, 1);
      check(ui.padMarks(0, 1).beats == 3, "pads: and the retimed one says the same beats (" + std::to_string(ui.padMarks(0, 1).beats) + ")");
      run(ui, 25);   // a beat at 240
      check(ui.padMarks(0, 1).beats == 2, "pads: which count down at the new tempo (" + std::to_string(ui.padMarks(0, 1).beats) + ")");
      bool sane = true;
      for (int i = 0; i < 200 && ui.perform().playingClip(0) != ui.perform().set().clipAt(0, 1); i++) {
        run(ui, 1);
        const tp::ui::Ui::PadMarks m = ui.padMarks(0, 1);
        if (m.queued) sane = sane && m.beats >= 1 && m.beats <= 2;
      }
      check(sane && ui.padMarks(0, 1).playing && !ui.padMarks(0, 1).block.valid && !ui.padMarks(0, 0).ending, "pads: never nought, and it lands");

      click(ui, ui.cellBox(0, 1));   // the same clip again: a restart is not a change to a person
      check(ui.perform().trackQueued(0) && ui.padMarks(0, 1).playing && !ui.padMarks(0, 1).queued && !ui.padMarks(0, 1).ending,
            "pads: pressed again it just plays");
      run(ui, 110);
      click(ui, ui.stopBox(0));
      frame(ui);   // the stop row is drawn after the pads
      check(ui.padMarks(0, 1).ending && ui.padMarks(0, 1).beats >= 1, "pads: a queued stop ends it");

      down(ui, ui.cellBox(3, 2));
      run(ui, 120);
      check(ui.perform().trackQueued(3) && ui.padMarks(3, 2).playing && !ui.padMarks(3, 2).queued && !ui.padMarks(3, 2).ending,
            "pads: a held repeat just plays");
      up(ui);
      run(ui, 120);

      ui.perform().stop();
      frame(ui);
      click(ui, ui.targetBox(Target::Scene, 0, 1));
      check(ui.padMarks(0, 1).queued && ui.padMarks(0, 1).beats == 0, "pads: with the transport stopped there is no number");
    }

    {
      tp::ui::Ui ui(host, make(4), dir.string());
      ui.perform().anchorClock(48000, 120.0);
      frame(ui);
      click(ui, ui.targetBox(Target::Scene, 0, 0));
      run(ui, 2);
      check(ui.runningScene() == 0, "scene: the launched row is marked");
      run(ui, 48);
      click(ui, ui.targetBox(Target::Scene, 0, 1));
      check(ui.runningScene() == 0, "scene: a queued one is not yet");
      run(ui, 100);
      check(ui.runningScene() == 0, "scene: nor a beat before its line");
      run(ui, 60);
      check(ui.runningScene() == 1, "scene: it is when it starts");
      click(ui, ui.cellBox(0, 2));
      run(ui, 220);
      check(ui.runningScene() == 1, "scene: and stays while one track plays its clip");
      for (int t = 1; t < 4; t++) click(ui, ui.stopBox(t));
      run(ui, 220);
      check(ui.runningScene() == -1, "scene: cleared when its clips have stopped");
      for (int t = 1; t < 4; t++) click(ui, ui.cellBox(t, 2));
      run(ui, 220);
      check(ui.runningScene() == 2, "scene: a row pressed pad by pad runs too");

      const Box row = ui.targetBox(Target::Scene, 0, 0);
      ui.finger(1, tp::ui::Ui::Touch::Down, mid(row).x, mid(row).y);
      ui.finger(1, tp::ui::Ui::Touch::Up, 0, 0);
      run(ui, 220);
      check(ui.runningScene() == 0, "scene: launched by a second finger");
      ui.learnControl({Target::Scene, 0, 1});
      frame(ui);
      ui.midiMessage({0x90, 60, 100});
      ui.setMapping(false);
      ui.midiMessage({0x90, 60, 100});
      run(ui, 220);
      check(ui.runningScene() == 1, "scene: and by a controller");

      std::string why;
      check(ui.resizeGrid(4, 6, &why), "scene: rows are added " + why);
      frame(ui);
      check(ui.runningScene() == 1, "scene: and the mark stays on its row");
      ui.edit([](tp::session::Set* s, std::string*) {
        for (int t = 0; t < 4; t++) s->setCell(t, 1, tp::session::Cell());
        return true;
      }, "test");
      frame(ui);
      check(ui.runningScene() == -1, "scene: a row that was emptied is not marked");
      click(ui, ui.targetBox(Target::Scene, 0, 2));
      run(ui, 2);
      click(ui, ui.stopBox(0));   // ... and one asked for but stopped before its line is forgotten
      for (int t = 1; t < 4; t++) click(ui, ui.stopBox(t));
      run(ui, 220);
      run(ui, 20);
      click(ui, ui.cellBox(0, 2));
      run(ui, 220);
      check(ui.runningScene() == -1, "scene: a launch that was called off does not mark its row later");
    }

    // A lift that calls nothing off changes nothing, also in the moment before the audio thread has taken it.
    {
      using Touch = tp::ui::Ui::Touch;
      tp::ui::Ui ui(host, make(4), dir.string());
      ui.perform().anchorClock(48000, 120.0);
      frame(ui);
      ui.perform().press(0, 0);
      run(ui, 50);   // beat 1
      const auto still = [&](const std::string& what) {
        const tp::ui::Ui::PadMarks next = ui.padMarks(0, 1), old = ui.padMarks(0, 0);
        check(next.queued && next.beats == 3 && old.ending && old.beats == 3, "pads: " + what + " leaves it queued and the old one ending");
      };
      const Box pad = ui.cellBox(0, 1);
      ui.finger(1, Touch::Down, mid(pad).x, mid(pad).y);
      run(ui, 1);
      ui.finger(1, Touch::Up, 0, 0);
      frame(ui);
      still("a finger lifted");
      ui.learnControl({Target::Pad, 0, 1});
      frame(ui);
      ui.midiMessage({0x90, 60, 100});
      ui.setMapping(false);
      ui.midiMessage({0x90, 60, 100});
      run(ui, 1);
      ui.midiMessage({0x80, 60, 0});
      frame(ui);
      still("a note let go");

      run(ui, 200);
      ui.perform().press(0, 2);
      run(ui, 220);
      const Box held = ui.cellBox(0, 2), row = ui.targetBox(Target::Scene, 0, 2);
      ui.finger(1, Touch::Down, mid(held).x, mid(held).y);
      run(ui, 220);
      ui.finger(2, Touch::Down, mid(row).x, mid(row).y);
      ui.finger(1, Touch::Up, 0, 0);
      frame(ui);
      check(ui.perform().playingClip(0) == ui.perform().set().clipAt(0, 2) && ui.runningScene() != 2,
            "scene: a finger lifted off its playing pad does not mark the row early");
      ui.finger(2, Touch::Up, 0, 0);
      run(ui, 220);
      check(ui.runningScene() == 2, "scene: which is marked when it starts");
    }

    // The block, the words and a controller's tag keep off one another at the three sizes.
    for (const ImVec2& size : {ImVec2(1280, 800), ImVec2(843, 543), ImVec2(475, 694)})
      for (int n : {4, 8}) {
        in.DisplaySize = size;
        in.AddMousePosEvent(-1.0f, -1.0f);
        const std::string at = "pads " + std::to_string((int)size.x) + ", " + std::to_string(n) + ": ";
        tp::ui::Ui ui(host, make(n), dir.string());
        ui.perform().anchorClock(48000, 120.0);
        frame(ui);
        ui.perform().launchScene(0);
        run(ui, 2);
        ui.perform().press(0, 1);
        ui.perform().stopTrack(1);
        frame(ui);
        for (int t = 0; t < 2; t++)
          for (int s = 0; s < 2; s++) {
            ui.learnControl({Target::Pad, t, s});
            frame(ui);
            ui.midiMessage({0x99, (uint8_t)(36 + s * 4 + t), 100});
          }
        frame(ui);
        const auto over = [](const Box& a, const Box& b) {
          return a.valid && b.valid && a.min.x < b.max.x - 0.5f && b.min.x < a.max.x - 0.5f && a.min.y < b.max.y - 0.5f && b.min.y < a.max.y - 0.5f;
        };
        const auto within = [](const Box& a, const Box& b) {
          return !a.valid || (a.min.x >= b.min.x - 0.5f && a.min.y >= b.min.y - 0.5f && a.max.x <= b.max.x + 0.5f && a.max.y <= b.max.y + 0.5f);
        };
        bool fine = true;
        for (int t = 0; t < n; t++)
          for (int s = 0; s < n; s++) {
            const Box cell = ui.cellBox(t, s);
            if (!cell.valid) continue;
            const tp::ui::Ui::PadMarks m = ui.padMarks(t, s);
            const Box window{true, ImVec2(0, 0), size};
            fine = fine && within(cell, window) && within(m.block, cell) && within(m.name, cell) && within(m.about, cell) && within(m.tag, cell) &&
                   !over(m.block, m.name) && !over(m.block, m.about) && !over(m.tag, m.name) && !over(m.tag, m.block) && !over(m.name, m.about);
          }
        check(ui.padMarks(0, 1).block.valid && ui.padMarks(0, 0).block.valid && ui.padMarks(1, 0).block.valid && ui.padMarks(0, 0).tag.valid &&
                  ui.padMarks(0, 0).tag.min.y == ui.cellBox(0, 0).min.y && ui.padMarks(0, 0).tag.min.x > ui.cellBox(0, 0).min.x,
              at + "blocks on the queued and ending pads, the tag in the top corner");
        check(fine, at + "nothing on anything, nothing out of its pad");
      }

    in.DisplaySize = was;
    fs::remove_all(dir, ec);
  }

  // ---- STOP ALL (decision 66): every track stops at its line and the clock runs on; the grid's corner turns both pages
  {
    namespace fs = std::filesystem;
    using Box = tp::ui::Ui::Box;
    using Touch = tp::ui::Ui::Touch;
    using Target = tp::session::MidiTarget;
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) / "tp-ui-stopall-test";
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    writeWav((dir / "bar.wav").string(), 96000);
    host.stop();   // the blocks below are this thread's
    ImGuiIO& in = ImGui::GetIO();
    const ImVec2 was = in.DisplaySize;
    in.DisplaySize = ImVec2(1280, 800);
    in.AddMousePosEvent(-1.0f, -1.0f);

    const auto make = [](int tracks, int scenes) {
      tp::session::Set set;
      set.reset(tracks, scenes);
      set.bpm = 120.0;
      set.quantize = tp::session::Quantize::Bar1;
      for (int s = 0; s < 2; s++)
        for (int t = 0; t < tracks; t++) {
          tp::session::Clip c;
          c.name = "Loop";
          c.audio = "bar.wav";
          c.frames = 96000;
          c.rate = 48000;
          c.bpm = 120.0;
          set.addClip(t, s, c);
        }
      return set;
    };
    const auto mid = [](const Box& b) { return ImVec2((b.min.x + b.max.x) * 0.5f, (b.min.y + b.max.y) * 0.5f); };
    const auto click = [&](tp::ui::Ui& ui, const Box& b, int button = 0) {
      in.AddMousePosEvent(mid(b).x, mid(b).y);
      frame(ui);
      in.AddMouseButtonEvent(button, true);
      frame(ui);
      in.AddMouseButtonEvent(button, false);
      frame(ui, 2);
    };
    const auto run = [](tp::ui::Ui& ui, int blocks) {   // 50 blocks are a beat at 120
      for (int i = 0; i < blocks; i++) ui.perform().advanceBlock(ui.perform().frame(), 480);
      frame(ui);
    };
    const auto silent = [](tp::ui::Ui& ui) {
      bool all = true;
      for (int t = 0; t < 4; t++) all = all && ui.perform().playingClip(t) < 0 && !ui.perform().trackQueued(t);
      return all;
    };

    for (int how = 0; how < 3; how++) {   // the mouse, a second finger, a controller
      const std::string at = how == 0 ? "stop all, mouse: " : how == 1 ? "stop all, finger: " : "stop all, MIDI: ";
      tp::session::Set set = make(5, 4);
      set.clip(set.clipAt(1, 0))->mode = tp::session::LaunchMode::Gate;
      set.clip(set.clipAt(2, 0))->mode = tp::session::LaunchMode::Repeat;
      tp::ui::Ui ui(host, set, dir.string());
      ui.perform().anchorClock(48000, 120.0);
      frame(ui);
      if (how == 2) {
        ui.learnControl({Target::StopAll});
        frame(ui);
        ui.midiMessage({0x90, 62, 100});
        ui.setMapping(false);
        ui.midiMessage({0x80, 62, 0});
      }
      ui.finger(1, Touch::Down, mid(ui.cellBox(1, 0)).x, mid(ui.cellBox(1, 0)).y);   // the gate and the repeat stay held
      ui.finger(2, Touch::Down, mid(ui.cellBox(2, 0)).x, mid(ui.cellBox(2, 0)).y);
      ui.perform().press(0, 0);
      run(ui, 50);
      check(ui.perform().playingClip(0) >= 0 && ui.perform().playingClip(1) >= 0 && ui.perform().playingClip(2) >= 0, at + "three clips play");
      ui.perform().press(3, 1);
      run(ui, 2);
      const auto stopAll = [&] {
        if (how == 0) click(ui, ui.stopAllBox());
        else if (how == 1) {
          ui.finger(7, Touch::Down, mid(ui.stopAllBox()).x, mid(ui.stopAllBox()).y);
          ui.finger(7, Touch::Up, 0, 0);
        } else {
          ui.midiMessage({0x90, 62, 100});
          ui.midiMessage({0x80, 62, 0});
        }
        frame(ui);
      };
      const double before = ui.perform().beat();
      stopAll();
      bool due = true;
      for (int t = 0; t < 4; t++) due = due && ui.perform().trackQueued(t) && ui.perform().queuedClip(t) < 0;
      check(due && !ui.perform().trackQueued(4), at + "a stop on each track that plays or waits, none on an empty one");
      check(ui.perform().playingClip(0) >= 0 && ui.padMarks(0, 0).ending && ui.padMarks(0, 0).beats >= 2, at + "at the line, not at once");
      run(ui, 2);
      check(ui.perform().playingClip(0) >= 0 && !ui.perform().trackQueued(4), at + "still playing before it");
      run(ui, 160);
      check(silent(ui), at + "all silent after it, the queued one never started");
      check(ui.perform().playing() && ui.perform().beat() > before + 2.0, at + "and the clock goes on");
      ui.finger(1, Touch::Up, 0, 0);
      ui.finger(2, Touch::Up, 0, 0);
      run(ui, 220);
      check(silent(ui), at + "lifting the held pads starts nothing");

      // A launch the audio thread has not taken yet is stopped as well.
      const Box pad = ui.cellBox(0, 0);
      ui.finger(3, Touch::Down, mid(pad).x, mid(pad).y);
      ui.finger(3, Touch::Up, 0, 0);
      stopAll();
      run(ui, 220);
      check(silent(ui), at + "a press with no block since is stopped too");
      click(ui, ui.targetBox(Target::Scene, 0, 0));
      stopAll();
      run(ui, 220);
      check(silent(ui) && ui.runningScene() == -1, at + "and a scene just launched");
    }

    // With EDIT on; the controller's binding is saved, loaded and tagged; the right button's menu.
    {
      tp::ui::Ui ui(host, make(4, 4), dir.string());
      ui.perform().anchorClock(48000, 120.0);
      frame(ui);
      ui.perform().press(0, 0);
      run(ui, 120);
      ui.setEditing(true);
      frame(ui);
      ui.finger(1, Touch::Down, mid(ui.stopAllBox()).x, mid(ui.stopAllBox()).y);
      ui.finger(1, Touch::Up, 0, 0);
      run(ui, 220);
      check(silent(ui), "stop all: a second finger with EDIT on");
      ui.setEditing(false);
      frame(ui);

      click(ui, ui.stopAllBox(), 1);
      check(ui.menuItem(1).valid && !ui.menuItem(0).valid, "stop all: the right button has LEARN and no value");
      click(ui, ui.menuItem(1));
      check(ui.mapping() && ui.picked() && ui.picked()->target == Target::StopAll, "stop all: LEARN picks it");
      ui.midiMessage({0xb0, 40, 127});
      ui.setMapping(false);
      check(ui.perform().set().midi.size() == 1 && ui.perform().set().midi[0].target == Target::StopAll, "stop all: learned");
      const std::string file = (dir / "stop.tpset").string();
      std::string why;
      check(ui.perform().saveSet(file, &why), "stop all: saved " + why);
      tp::ui::Ui again(host);
      check(again.loadSet(file) && again.perform().set().midi.size() == 1 && again.perform().set().midi[0].target == Target::StopAll &&
                again.targetBox(Target::StopAll, 0, 0).valid == false,
            "stop all: and loaded, with no box before a frame");
      again.setMapping(true);
      frame(again, 2);
      check(again.targetBox(Target::StopAll, 0, 0).valid && again.pickAt(mid(again.stopAllBox()).x, mid(again.stopAllBox()).y) &&
                again.picked()->target == Target::StopAll,
            "stop all: picked on the screen while mapping");
    }

    // A full press queue refuses, and the news says so once.
    {
      tp::ui::Ui ui(host, make(4, 4), dir.string());
      ui.perform().anchorClock(48000, 120.0);
      frame(ui);
      for (int t = 0; t < 4; t++) ui.perform().press(t, 0);
      for (int i = 0; i < 300; i++) ui.perform().press(0, 0);
      const size_t lines = ui.log().size();
      click(ui, ui.stopAllBox());
      int said = 0;
      for (size_t i = lines; i < ui.log().size(); i++) said += ui.log()[i].find("STOP ALL") != std::string::npos;
      check(said == 1, "stop all: a full queue is said once (" + std::to_string(said) + ")");
    }

    // The layout with no paging, with more scenes, more tracks, and both.
    const auto over = [](const Box& a, const Box& b) {
      return a.valid && b.valid && std::min(a.max.x, b.max.x) - std::max(a.min.x, b.min.x) > 1.5f &&
             std::min(a.max.y, b.max.y) - std::max(a.min.y, b.min.y) > 1.5f;
    };
    struct Grid { int tracks, scenes; };
    for (const ImVec2& size : {ImVec2(1280, 800), ImVec2(843, 543), ImVec2(475, 694), ImVec2(344, 882), ImVec2(1061, 700)})
      for (const Grid g : {Grid{4, 4}, Grid{8, 8}, Grid{4, 40}, Grid{32, 4}, Grid{32, 40}}) {
        in.DisplaySize = size;
        in.AddMousePosEvent(-1.0f, -1.0f);
        const std::string at = "corner " + std::to_string((int)size.x) + ", " + std::to_string(g.tracks) + "x" + std::to_string(g.scenes) + ": ";
        tp::ui::Ui ui(host, make(g.tracks, g.scenes), dir.string());
        frame(ui, 2);
        int tracks = 0, scenes = 0;
        for (int t = 0; t < g.tracks; t++) tracks += ui.cellBox(t, 0).valid;
        for (int s = 0; s < g.scenes; s++) scenes += ui.cellBox(0, s).valid;
        const Box stop = ui.stopAllBox(), sp = ui.scenePageBox(), tpage = ui.trackPageBox();
        check(sp.valid == (scenes < g.scenes) && tpage.valid == (tracks < g.tracks), at + "a page button only with pages");
        const auto inside = [&](const Box& b) { return !b.valid || (b.min.x >= 0 && b.min.y >= 0 && b.max.x <= size.x && b.max.y <= size.y); };
        const Box row = ui.targetBox(Target::Scene, 0, 0), pad = ui.cellBox(0, 0);
        bool fine = stop.valid && inside(stop) && inside(sp) && inside(tpage) && stop.max.x <= pad.min.x && stop.min.y == ui.stopBox(0).min.y &&
                    stop.max.y == ui.stopBox(0).max.y && !over(sp, tpage) && !over(sp, row) && !over(tpage, row) && !over(sp, pad) && !over(tpage, pad) &&
                    !over(stop, ui.cellBox(0, scenes - 1)) && !over(stop, ui.targetBox(Target::Scene, 0, scenes - 1)) && !over(stop, ui.mixBox(0, tp::ui::Ui::MixControl::Volume));
        for (const Box& c : ui.barCells()) fine = fine && !over(c, sp) && !over(c, tpage);
        check(fine, at + "STOP ALL and the corner overlap nothing");
        if (sp.valid) {
          click(ui, sp);
          check(!ui.cellBox(0, 0).valid && ui.cellBox(0, scenes).valid, at + "the next scenes");
          in.AddMousePosEvent(mid(ui.cellBox(0, scenes)).x, mid(ui.cellBox(0, scenes)).y);
          frame(ui);
          in.AddMouseWheelEvent(0.0f, 1.0f);
          frame(ui, 3);
          check(ui.cellBox(0, scenes - 1).valid, at + "and the wheel still turns them");
        }
        if (tpage.valid) {
          click(ui, ui.trackPageBox());
          check(!ui.cellBox(0, scenes - 1).valid && ui.cellBox(tracks, scenes - 1).valid, at + "the next tracks");
        }
      }

    in.DisplaySize = was;
    fs::remove_all(dir, ec);
  }

  {
    std::error_code ec;
    const std::filesystem::path root = std::filesystem::temp_directory_path() / ("tp_ui_undo_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(root, ec);
    undo_tests::all(root);
    std::filesystem::remove_all(root, ec);
  }

  phone_tests::all(host);
  phone_tests::fingers(host);
  phone_tests::hands(host);
  phone_tests::step6(host, std::filesystem::temp_directory_path() / "tp-ui-step6-test");
  phone_tests::step7(host);
  away_tests::away(host, std::filesystem::temp_directory_path() / "tp-ui-away-test");
  away_tests::panels(host);
  words_tests::list(host);
  words_tests::news(host);
  words_tests::wrong(host);
  words_tests::type(host);
  level_tests::levels(host, std::filesystem::temp_directory_path() / "tp-ui-levels-test");
  level_tests::speed(host, std::filesystem::temp_directory_path() / "tp-ui-levels-test");
  phone_tests::step6Touch(host, std::filesystem::temp_directory_path() / "tp-ui-step6-test");

  tp::ui::shutdown();
  std::error_code gone;
  std::filesystem::remove_all(own, gone);

  std::printf("%s\n", failures == 0 ? "PASS" : "FAIL");
  return failures == 0 ? 0 : 1;
}
