// The app's interface: one native window, drawn in C++ with Dear ImGui (MIT) by the platform's own renderer.
// No web view, no HTML, no JavaScript: the UI calls the performance directly, in process.
//
// The same file draws on all three targets. A shell (app/platform/<os>) owns the window, the GPU context and the
// event loop; it creates the ImGui context through `init()` and calls `Ui::frame()` between `ImGui::NewFrame()` and
// `ImGui::Render()`. The shell never draws anything itself.
//
// Phase 1's window is the clip grid: a column per track, a row per scene, a scene launch button on the left, a stop
// button per track underneath, the transport and the tempo above, and an import footer under the grid that takes a
// WAV path into the clip on the pad picked last (decision 26: the stored file is re-checked there and nowhere on the
// audio path). The footer's BROWSE asks the shell for a native file dialog (decision 28: the UI cannot open one
// itself), its SAVE writes the open set, faders included, back to its own file, and its OPEN opens a `.tpset` that came
// from somewhere else (decision 31). Under the grid is the mixer band (decision 32): volume and pan per track, each
// fader with its number, mute, solo, the crossfader side, then the crossfader and its curve. A press becomes
// `perform::Perform::press()`, which timestamps a launch at the moment the finger landed; the pads light from the
// state the audio thread published (docs/ARCHITECTURE.md, "The session in the host").
// The engine's test tone is still there, behind a small button: it is the one thing that proves the audio path end to
// end until the engine's pad start makes a clip audible.
#ifndef TP_UI_H
#define TP_UI_H

#include <cstdint>
#include <algorithm>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "file_lock.h"
#include "cache.h"   // SongRenderer: a Thunder Plus song on a pad is a render of it
#include "imgui.h"   // ImVec2: Ui::cellBox answers where a pad was drawn
#include "perform.h"
#include "tracks.h"   // the tracks a stem group is picked from

namespace tp {

class HostCore;
namespace midi {
class Input;
}

namespace ui {

// The window's background, the IDM Pink & Green skin's paper (#E9E8E3): the style's window colour, and the colour
// every shell clears its framebuffer to before ImGui draws. One value for the whole app, not a copy of three floats
// in each renderer.
inline constexpr float kBackground[3] = {0.9137f, 0.9098f, 0.8902f};

// The tempo range is the session's (`tp::session::kMinBpm`/`kMaxBpm`, 20 .. 400 BPM, in session/transport.h): one pair
// of constants for a `.tpset`, the transport and this window. The UI used to clamp 40 .. 240 and offer those, so it
// could not ask for a tempo the engine accepts and offered ones a set may refuse (phase 0 code review, "smaller
// items").

// The display the UI is drawn on: `d` is device pixels per point (Windows DPI scale, Android density, macOS
// backing scale). `unitsArePixels` says what the window's coordinates are: device pixels on Windows and Android,
// points on macOS (where the framebuffer is `d` times the window and the backend applies that itself).
struct Display {
  float d = 1.0f;
  bool unitsArePixels = true;
  std::string platform = "unknown";
  bool touch = false;
  std::string build;   // the build's number and commit, where the shell knows them (SET's small print)
};

// ---- native file dialogs ---------------------------------------------------------------------------------------
// The shared UI cannot open a file dialog itself: Win32's GetOpenFileName belongs to the window's HWND, and macOS's
// NSOpenPanel must run on the main thread with a window. So a shell installs one (app/platform/<os>) and the UI only
// asks it. A build with none — the Linux harness, a test — hides BROWSE and can still save a set that already has a
// file. Android's SAF picker is the same seam, installed by its shell (saf.cpp, decisions 29 and 31).
enum class FilePurpose {
  OpenAudio,   // a sound, or a Thunder Plus song (.thunder), for the footer's import
  OpenSet,     // a .tpset to open (a set that came from somewhere else)
  SaveSet,     // where SAVE writes the set
  KeepSet      // a copy of the saved set (FileRequest::source) wherever the person chooses; see setOpenReplaces
};

struct FileRequest {
  FilePurpose purpose = FilePurpose::OpenAudio;
  std::string title;       // the dialog's title ("Import a clip's WAV", "Save the set")
  std::string suggested;   // the name a save dialog starts on ("performance.tpset"); unused for an open
  std::string folder;      // where to start: the set's own folder ("" = the platform's last one)
  std::string source;      // KeepSet: the file to copy, which the shell does itself
};

// Returns true with `path` set when a file was chosen; false when the person cancelled (`*error` left empty) or the
// dialog failed (`*error` set). Runs on the UI thread and blocks it, which is what a modal dialog does; `user` is the
// shell's own pointer (its window), handed back on every call.
typedef bool (*FileChooser)(void* user, const FileRequest& request, std::string* path, std::string* error);

// Where a short fader's value goes beside its cap (capLo .. capHi), inside a .. b. It is at `*x` if it is clear there; else
// on the wider side of the cap, without its unit if only that fits, else it is empty: a number is never cut or covered,
// since what is left of it would read as another.
std::string placeValue(const std::string& value, float a, float b, float capLo, float capHi, float pad,
                       const std::function<float(const std::string&)>& width, float* x);

// Creates the ImGui context, the style and the fonts. Call once per context, on the thread that will build the
// frames, before the shell initialises its renderer backend (fonts must be in place for the first frame).
void init(const Display& display);

// Destroys the context (Android does this when its surface goes away).
void shutdown();

// The window. One frame is `pump()` (the host's events, the pads the audio thread decided, the meter) then the
// drawing.
class Ui {
 public:
  // Takes the host and the set the app opens with (session::starterSet() when nothing was loaded); `setFolder` is the
  // folder that set lives in, which its stored audio paths are relative to (empty for the starter set).
  explicit Ui(HostCore& host, session::Set set = session::starterSet(), std::string setFolder = {});

  // Opens the audio output (if it is not open) and starts the grid at zero: the PLAY button.
  void start();
  // The STOP button: the grid stops, and whatever the pads were told to play stops with it.
  void stopGrid();

  // The engine's own test pattern, the phase 0 proof that the audio path works. Unrelated to the grid.
  void toggleTone();
  bool tonePlaying() const { return tonePlaying_; }

  void setBpm(double bpm);
  double bpm() const { return perform_.bpm(); }

  // The host was stopped underneath the UI (Android pauses the activity, which stops the audio): the tone is gone,
  // the clock goes back to zero, and the meter falls (review finding #6).
  void onHostStopped();

  // ---- out of sight (decision 70): another app, the screen off, a fold that stops the activity
  // Something is to be heard: the grid runs and a clip plays or is due, or the test tone is on.
  bool audible() const;
  // The app is being left. The autosave is written; then, with something to be heard, everything keeps running (true) and
  // pumpAway() looks after it, else the audio stops as the grid does with it (false).
  bool leave();
  static size_t sizeInLibrary();   // sizeof(Ui) as the library sees it: a test compares
  bool away() const { return away_; }   // left, and playing on
  // pump() without a window: nothing is drawn and no ImGui context is needed. Stops the host once the grid has been
  // stopped from outside.
  void pumpAway();
  // The app is in sight again, with the MIDI input the shell has. What kept running is not touched.
  void comeBack(midi::Input* input);
  void stopFromOutside();               // the notification's STOP: the grid and the tone
  // Whether the phone is to hold the app up as one that plays: it is heard, it was a moment ago, or it was left playing.
  bool playingOn();
  void letGoTouches();                  // the window is going: no lift will come for what a finger holds
  void saveAway();                      // the autosave, as leave() writes it

  // The last command's failure, "" when there is none. The UI shows it; tests read it.
  const std::string& error() const { return error_; }
  // Loads a .tpset the way a shell's `--set` does: Perform::loadSet (the audio stops first), and the folder the file
  // lives in becomes the base its stored audio paths resolve against. False with the reason in error() when the file
  // will not load; the set that was open stays open.
  bool loadSet(const std::string& path, std::string* error = nullptr);
  const std::string& setFolder() const { return setFolder_; }
  // The footer's IMPORT: `path` into the clip on the pad picked last (a pad press selects it). An empty pad
  // gets a new clip named after the file. The audio goes on playing. The reason is in error() on
  // failure. This is the same call the footer's button and Enter key make.
  // `source`: what the shell knows the picked file by, where `path` is only a copy of it (Android).
  bool importSelected(const std::string& path, std::string* error = nullptr, const std::string& source = std::string());
  // Every change a person makes to the open set goes through here: `change` works on a copy, which the performance
  // adopts while it plays (Perform::editSet). `what` starts the log line of a refusal, and it is what UNDO takes back.
  bool edit(const std::function<bool(session::Set*, std::string*)>& change, const char* what, std::string* error = nullptr) {
    return apply(change, what, Change::Step, error);
  }
  // ---- undo (decision 67) ----------------------------------------------------------------------------------------
  // The set as it was before the last edit, or before the last undo, adopted while it plays. The mixer's faders, the stem
  // faders and the tempo stay where they are. False with nothing to take back.
  bool undo() { return travel(undo_, redo_, "undid: "); }
  bool redo() { return travel(redo_, undo_, "redid: "); }
  int undoDepth() const { return (int)undo_.size(); }
  int redoDepth() const { return (int)redo_.size(); }
  static constexpr size_t kMaxUndo = 50;
  // ---- unsaved work (decision 67) --------------------------------------------------------------------------------
  // What SAVE would write differs from the file.
  bool unsaved() { return checkUnsaved(false); }
  // The OPEN button: opens, or asks first when the set has work that is not saved.
  void requestOpen();
  // A shell that is asked to close: true when it may at once. Else the window asks, and quitting() turns true once the
  // person has chosen to (the shell then closes).
  bool askQuit();
  bool quitting() const { return quitting_; }
  enum class Ask { None, Open, Quit };
  Ask asking() const { return ask_; }
  enum class Answer { Save, Without, Cancel };   // SAVE, THEN ...; ... WITHOUT SAVING; CANCEL
  void answer(Answer what);
  // Where the autosave goes. With `everySeconds` above 0, pump() writes it that often while the set is unsaved. A save, an
  // open and a quit that was allowed remove it.
  void setAutosave(const std::string& path, double everySeconds);
  // At the start: what an app that did not end by itself left. SAVE writes the file that was open then, or `setFile`.
  bool restoreAutosave(std::string* error = nullptr, const std::string* setFile = nullptr);
  void autosaveNow();                                   // the system is shutting down, or the app is being left
  const std::string& autosaveFile() const { return autosavePath_; }   // another instance holds the one asked for
  void forgetAutosave();
  // A Thunder Plus song (importSelected sends a file here that is one): the pad's clip is a render of it, made in the
  // background and kept in the app's own folder. Until it is ready a new clip is silent, and one that had a sound keeps it.
  bool importSong(const std::string& path, std::string* error = nullptr, const std::string& source = std::string());
  // How far the render for clip `index` is, 0 .. 1; -1 when none is being made.
  double songProgress(int index) const;
  // Asks for a song clip's stems (decision 61): the groups go on the clip, and once its plain render is there the layers
  // are made in the background and put on it. An empty list takes the stems away, their faders too.
  bool setClipStems(int clip, std::vector<session::StemGroup> groups, std::string* error = nullptr);
  // How far the stems for clip `index` are, 0 .. 1; -1 when none are being made.
  double stemProgress(int index) const;
  // ---- the STEMS page and the group editor (decision 62)
  // The clip the STEMS page is about, on the picked track: the stem clip playing there, else the selected song clip,
  // else a song playing there. -1: none.
  int stemClip() const;
  // The clip a controller's stem fader moves on `track`: the stem clip playing there, else the picked one if it is a
  // stem clip of that track, else the one that played or was picked there last and is still on it. -1: none.
  int stemTarget(int track) const;
  bool openGroups(int clip);   // the group editor, for a song clip; false with error() set when the song cannot be read
  void closeGroups() { groups_.clip = -1; }
  bool groupsOpen() const { return groups_.clip >= 0; }
  int trackGroup(int track) const { return track >= 0 && track < session::kMaxTracks ? groups_.of[track] : 0; }   // 0 REST
  void setTrackGroup(int track, int group);
  void nameGroup(int id, const std::string& name);
  std::vector<session::StemGroup> editedGroups() const;   // as MAKE would ask for them
  // A song with STEM groups (decision 63): the editor offers them (SONG'S STEMS) or tracks picked here (PICK TRACKS).
  bool songStemsShown() const { return groupsOpen() && !groups_.stems.groups.empty() && !groups_.pick; }
  void pickTracks(bool pick) { groups_.pick = pick; }
  bool makeStems();    // MAKE
  bool clearStems();   // CLEAR: back to the plain clip
  using TrackReader = bool (*)(const std::string& path, std::vector<SongTrack>* out, std::string* error);
  void setTrackReader(TrackReader read) { trackReader_ = read; }   // for a test, in place of the song's own
  using StemReader = bool (*)(const std::string& path, SongStems* out, std::string* error);
  void setStemReader(StemReader read) { stemReader_ = read; }      // ... and its STEM groups
  void setSongRenderer(std::unique_ptr<SongRenderer> renderer);   // for a test, in place of the engine's
  // The shell's General MIDI font, for the songs that use it. Before setProfileFolder and loadSet, which ask for renders.
  void setGmFont(FontReader read) { songOptions_.gmFontRead = std::move(read); }
  bool clearSelected(std::string* error = nullptr);   // empties the picked pad; a clip that plays there stops
  // Listens to a clip's file for its tempo, on a thread of its own; a later frame puts the answer on the clip. An import
  // does this by itself. `follow`: a file that is a whole number of beats long is set to follow the set's tempo.
  // `warp`: every beat it hears becomes a marker, and the clip is evened out by them (Clip::warp).
  void detectTempo(int clip, bool follow, bool trim = false, bool warp = false);
  void setWarp(bool on);                       // the WARP button, for the picked clip
  void zoomWave(double by, double around);     // `by` times closer (below 1: further), about a frame of the file
  // The part of the file that is the picked clip, in the file's frames (Clip::setRegion); 0, 0 is the whole file.
  bool setRegion(int64_t start, int64_t end, std::string* error = nullptr);
  bool detecting() const { return detecting_ > 0; }
  bool resizeGrid(int tracks, int scenes, std::string* error = nullptr);   // refuses to drop a track or scene with clips
  const std::vector<std::string>& log() const { return log_; }
  const std::string& news() const { return news_; }   // what the news line says (an error() stands before it)
  static float smallestType();   // of the words the last frame() drew, in points at scale 1

  // The shell's file dialog (see FileChooser), installed once before the first frame. `user` is handed back unchanged
  // to every call and is never owned here.
  void setFileChooser(FileChooser chooser, void* user = nullptr);
  bool hasFileChooser() const { return chooser_ != nullptr; }
  // A shell that keeps one set file, which OPEN replaces (Android): the window then offers a copy first, also of a set
  // that is saved.
  void setOpenReplaces(bool replaces) { openReplaces_ = replaces; }
  // The footer's BROWSE: asks the shell for a WAV and imports it into the pad picked last, exactly as the typed path
  // does. False with error() set when the dialog or the import refused it; false with error() empty when the person
  // closed the dialog (a cancelled dialog is not an error).
  bool browseImport(std::string* error = nullptr);
  // OPEN: asks the shell for a .tpset and opens it exactly as a `--set` path is opened — the audio stops, the folder it
  // lives in becomes the base its stored audio paths resolve against, and SAVE then writes that file. False with error()
  // set when the dialog or the file refused it; false with error() empty when the person closed the dialog.
  bool openSet(std::string* error = nullptr);
  // A dialog that cannot answer at once (the phone's is another activity) returns false with no error, and its shell
  // brings the answer here on a later frame: what browseImport() and openSet() do with a path. `error`: why there is none.
  bool filePicked(FilePurpose purpose, const std::string& path, const std::string& why,
                  const std::string& source = std::string());
  // The phone can end the app whenever it is out of sight: the set as it is, into a file of its own. In another folder
  // than the set's, its files are named in full.
  bool autosave(const std::string& path, std::string* error = nullptr) const;
  // Opens an autosave; SAVE goes on writing `path`, and the set counts as unsaved where it differs from that file.
  bool restore(const std::string& autosaved, const std::string& path, std::string* error = nullptr);
  // SAVE: writes the open set — its imports and the tempo the transport is at — to the file it came from, or, for a
  // set that has none yet, to the path the shell's save dialog names, and adopts that path. A set saved into another
  // folder carries its stored audio paths with it (decision 28). False with error() set on a refusal; false with
  // error() empty when the save dialog was cancelled.
  bool save(std::string* error = nullptr);
  // The file the open set came from, "" for the starter set.
  const std::string& setPath() const { return setPath_; }

  perform::Perform& perform() { return perform_; }
  const perform::Perform& perform() const { return perform_; }

  // A rectangle the window drew, in window coordinates, as of the last frame(). Two controls answer with one: a pad
  // (`cellBox`) and a mixer control (`mixBox`). A test with real mouse input, and a future controller's pointer, ask
  // the thing that drew it rather than repeating its arithmetic. `valid` is false before the first frame and for a
  // cell or a track the set has not got.
  struct Box {
    bool valid = false;
    ImVec2 min{0.0f, 0.0f};
    ImVec2 max{0.0f, 0.0f};
    bool contains(const ImVec2& p) const { return valid && p.x >= min.x && p.x < max.x && p.y >= min.y && p.y < max.y; }
  };
  using CellBox = Box;   // the grid's name for it
  Box undoRedoBox(bool redo) const { return undoBox_[redo ? 1 : 0]; }   // UNDO and REDO, in the panel's title line
  Box openBox() const { return openBox_; }           // OPEN, in the SET panel
  Box askBox(Answer which) const { return askBox_[(int)which]; }
  Box unsavedBox() const { return unsavedBox_; }     // the UNSAVED mark beside the set's name

  // Where the STEMS page's GROUPS (or MAKE STEMS) button and the group editor's controls were drawn: TrackRow by the
  // song's track, Name by group id. GroupButton (by track) opens the list of the groups, whose rows are ListItem by id, 0 REST. The page's strips and cuts are mixBox()'s.
  enum class StemSpot { Groups, Make, Cancel, Clear, TrackRow, Name, Pages, GroupButton, ListItem, FromSong, PickTracks };
  Box stemBox(StemSpot which, int index = 0) const;

  CellBox cellBox(int track, int scene) const;
  // What the last frame put on a pad (decision 65). Playing is the pink look, so a clip with no sound never has it. Queued
  // waits to start, ending plays with a change due; either has a block with the beats left, 0 when no number is known.
  struct PadMarks {
    bool playing = false, queued = false, ending = false;
    int beats = 0;
    Box block, name, about, tag;   // tag: the controller's, over the pad while controls are mapped
  };
  PadMarks padMarks(int track, int scene) const;
  int runningScene() const { return markedScene_; }   // the row whose button is marked, -1 none

  // The mixer band's controls (decision 32). One per track, except the crossfader and its curve, which are the band's
  // own; ask for those with any track. Where each was drawn, so a test can press it with real mouse input.
  enum class MixControl { Volume, Pan, Mute, Solo, Assign, Crossfader, Curve, Low, Mid, High, Filter, Repeat, Delay, Reverb, Echo,
                          StemLevel, StemName, StemLow, StemHigh, Page };
  // Page is the band's tabs: `track` 0 is volume and pan, 1 the EQ, 2 the effects (a second press: beat repeat or the
  // delay and reverb), 3 the stems. StemLevel and StemName are a strip of the STEMS page, `track` its group id (0 REST);
  // StemLow and StemHigh are the picked strip's cuts, `track` 0.
  Box mixBox(int track, MixControl which) const;
  // Every finger after the first (the first is ImGui's mouse: it has only one). A touch shell calls this as the touch
  // arrives; it acts at once on what the last frame drew there: a pad, a scene, a stop, a control of the mixer band.
  // `id` is the shell's name for the finger from Down to Up. Cancel lets go of all of them. The window's thread.
  enum class Touch { Down, Move, Up, Cancel };
  void finger(int id, Touch what, float x, float y);
  Box stopBox(int track) const;   // the grid's STOP under a track
  // Where the footer's SAVE button was drawn (the file the open set came from, written with the faders).
  Box saveBox() const { return saveBox_; }
  // CUE, at the crossfader's left: a pad press goes to the headphones and not to the room. Off stops what they hear.
  void setCueing(bool on);
  Box cueBox() const { return cueBox_; }
  Box cueOutBox(int which) const { return which >= 0 && which < 3 ? cueOutBox_[which] : Box(); }   // off, split, 3 / 4
  Box editBox() const { return editBox_; }   // EDIT, in the bar
  // A desk with the height for it has the whole mixer on one page (decision 71): no tabs, and REPEAT (0) and STEMS (1) open
  // where its rows are.
  bool onePage() const { return oneDesk_; }
  Box viewBox(int which) const { return which >= 0 && which < 2 ? viewBox_[which] : Box(); }
  // The green marks: what a track's head says is not at rest, and where (`name`: what is left of its name), and the tabs
  // with a mark (bit 1 EQ, bit 2 FX).
  struct HeadMarks {
    bool eq = false, fx = false;
    Box name, mark;
  };
  HeadMarks headMarks(int track) const { return track >= 0 && track < (int)headMarks_.size() ? headMarks_[(size_t)track] : HeadMarks(); }
  int tabMarks() const { return tabMarks_; }
  Box stopAllBox() const { return stopAllBox_; }   // STOP ALL, under the scenes (decision 66)
  // The grid's corner: the next scenes, the next tracks. Each is there only with more than one page.
  Box scenePageBox() const { return scenePageBox_; }
  Box trackPageBox() const { return trackPageBox_; }
  // The bar's cells as they were drawn, left to right and top to bottom: play, BAR, BPM -, BPM, BPM +, TAP, the nudges,
  // LAUNCH, OUT; then MASTER, SET, EDIT, CUE, MIDI on a desk and CUE, MIDI, EDIT on a phone (decisions 64, 66).
  const std::vector<Box>& barCells() const { return barCells_; }
  Box outBox() const { return outBox_; }         // the bar's OUT meter
  // A track's level in its VOL trough (decision 73), as the last frame drew it: after the fader, so no valid box when
  // the track is not heard. `bar` is what is filled or ticked, `pink` over the hot point.
  struct LevelBar {
    Box bar;
    bool pink = false;
  };
  LevelBar levelBar(int track) const { return track >= 0 && track < session::kMaxTracks ? levelBars_[track] : LevelBar(); }
  // One frame of a track's level: `peak` is what has come in since the last (0: nothing), `still` the time since one
  // reached the level. Public so that a test can give it a steady peak at any frame rate.
  static void followPeak(float peak, float dt, float* level, float* hold, float* still);
  // SPEED TEST in SET (on Android): what the audio costs with the levels on and off, in turn, while the set plays. A
  // second press stops it.
  void toggleSpeedTest();
  bool speedTesting() const { return speed_.window >= 0; }
  const std::string& speedLine(int i) const { return speed_.line[i ? 1 : 0]; }   // the last result, "" before one
  Box speedBox() const { return speedBox_; }
  // For tests: windows of `seconds`, the first `skip` thrown away, and the button on any platform.
  void setSpeedTest(double seconds, double skip) { speed_.seconds = seconds, speed_.skip = skip, speed_.offered = true; }
  // Where error() is shown: the line of news, or, on a phone without that line, a strip over the track heads, which also
  // says for a moment why a press did nothing. A tap or a few seconds take the strip away; error() stays.
  Box errorBox() const { return errorBox_; }
  // What the system keeps of the window's edges (a camera cutout, bars that stay), in pixels: nothing is drawn there.
  void setInsets(float left, float top, float right, float bottom) {
    inset_[0] = std::max(0.0f, left), inset_[1] = std::max(0.0f, top), inset_[2] = std::max(0.0f, right), inset_[3] = std::max(0.0f, bottom);
  }
  Box masterBox() const { return masterBox_; }   // MASTER: in the bar on a desk, else in the SET panel
  Box setBox() const { return setBox_; }         // the desk's SET
  // 0 MIX, 1 EQ, 2 and 3 FX, 4 STEMS. On one page 2 is REPEAT open, 4 STEMS open and the rest the page itself.
  void setMixPage(int page) { mixPage_ = page; }
  int stemPicked() const { return stemPick_; }
  void showSet(bool on) { setPanel_ = on; }   // the panel's SET tab: the file, the grid's size, the test tone, the log
  Box panelTab(int which) const { return which >= 0 && which < 2 ? panelTab_[which] : Box(); }   // CLIP, SET
  void setEditing(bool on) { editing_ = waveOpen_ = on; }   // the EDIT button
  void select(int track, int scene) { selectedTrack_ = track; selectedScene_ = scene; }   // as a pad press picks it
  Box waveBox() const { return waveBox_; }   // the wave EDIT (a desk: WAVE) shows; an edge is dragged on it
  // The wave's IN and OUT marks (0 IN, 1 OUT): a tap picks that edge, and the arrow keys or the two step buttons beside
  // it (0 earlier, 1 later) move it (decision 69).
  Box edgeBox(int which) const { return which >= 0 && which < 2 ? edgeBox_[which] : Box(); }
  Box stepBox(int which) const { return which >= 0 && which < 2 ? stepBox_[which] : Box(); }
  int pickedEdge() const { return pickedEdge_; }   // 0 none, 1 IN, 2 OUT
  void pickEdge(int edge);                          // of the picked clip
  void stepEdge(int edge, int way);                 // way: -1 earlier, 1 later
  Box zoomBox(int which) const { return which >= 0 && which < 2 ? zoomBox_[which] : Box(); }   // ZOOM - and +
  Box waveButtonBox() const { return waveButtonBox_; }   // a desk's WAVE
  Box trimBox() const { return trimBox_; }
  Box clipCell(int which) const { return which >= 0 && which < kClipCells ? clipCell_[which] : Box(); }
  // The clip panel's cells (decision 69), in three groups: PLAY, TEMPO, FILE.
  enum ClipCell { kMode, kQuantize, kLegato, kLoop, kGain, kFree, kSpeed, kStretch, kFileBpm, kHalf, kDouble, kFind,
                  kWarp, kWave, kImport, kTrim, kClear, kZoomOut, kZoomIn, kClipCells };
  Box warpBox() const { return warpBox_; }
  // Where a frame of the picked clip's file is on the wave, as of the last frame(); for a test's mouse.
  float waveX(double frame) const {
    return waveBox_.min.x + (float)((frame - viewFrom_) / std::max(1.0, viewTo_ - viewFrom_)) * (waveBox_.max.x - waveBox_.min.x);
  }
  Box tempoBox(int which) const { return clipCell(which >= 0 && which < 3 ? kFree + which : -1); }   // FREE, SPEED, STRETCH
  Box loopBox() const { return loopBox_; }   // the clip panel's LOOP
  Box songBox() const { return songBox_; }   // the clip panel's SONG: what its render leaves out

  // ---- a controller (decision 47)
  // The platform's MIDI input, owned by the shell; null for none. Detach it (null) before it goes away.
  void setMidiInput(midi::Input* input);
  // Where the app keeps its own files. MIDI's STORE writes the map there, and a set that has no map of its own takes it.
  void setProfileFolder(const std::string& folder);
  // MIDI: the controls wait to be picked, and the next thing that moves on the controller is the one that moves the picked
  // one from then on. Nothing on the screen or the controller acts until it is off again.
  void setMapping(bool on);
  bool mapping() const { return mapping_; }
  bool pickAt(float x, float y);   // the control under a point (or a tab, which opens); false when there is none
  const session::MidiBinding* picked() const { return hasPicked_ ? &picked_ : nullptr; }
  // One message, as pump() takes them from the input. For a test; the window's thread.
  void midiMessage(const session::MidiMessage& m);
  Box targetBox(session::MidiTarget target, int track, int index) const;   // where a control that can be mapped was drawn
  // What the control menu does, for it and for a test. False for a control that has no value, or a number that is none.
  bool typeValue(const session::MidiBinding& target, const std::string& text);
  bool resetValue(const session::MidiBinding& target);
  void learnControl(const session::MidiBinding& target);   // MIDI on, with this control picked
  Box menuItem(int which) const { return which >= 0 && which < 3 ? menuBox_[which] : Box(); }   // RESET, LEARN, FORGET
  Box midiBox() const { return midiBox_; }
  Box midiModeBox() const { return midiModeBox_; }
  bool storeMidi(std::string* error = nullptr);
  bool recallMidi(std::string* error = nullptr);

  void pump();    // host events, pad events and the meter; frame() calls it first, the tests call it themselves
  void frame();   // one frame of the whole window

 private:
  // Step: a person's edit, which UNDO takes back. Render: a render that landed, which does not make a saved set unsaved.
  // App: what else the app does by itself (a tempo it heard), which does. Aside: the controller's map, saved, never undone.
  enum class Change { Step, Render, App, Aside };
  bool apply(const std::function<bool(session::Set*, std::string*)>& change, const char* what, Change kind, std::string* error);
  // A set that was open, and which clip is which in it: an index is reused, an identity never (not written to the file).
  struct Step {
    session::Set set;
    std::vector<uint32_t> ids;
    std::string label;   // the edit that came after it, in words
    std::string text;    // textOf(set), kept from the edit; "" when the set has changed since
  };
  std::deque<Step> undo_, redo_;
  std::vector<uint32_t> ids_;   // the open set's, by clip index
  uint32_t nextId_ = 1;
  void syncIds(const session::Set* before, const session::Set& after);
  int clipOf(uint32_t id) const;   // the index that identity has in the open set, -1 none
  uint32_t idOf(int clip);
  // A background result, put into every set of the history that has the clip: `f` checks that it still applies.
  void fold(uint32_t id, const std::function<void(session::Set*, int)>& f);
  bool travel(std::deque<Step>& from, std::deque<Step>& to, const char* said);
  void resetHistory();
  std::string stepKey_;   // edits of one kind on one pad in quick succession are one step
  double stepAt_ = 0.0;
  unsigned stepPress_ = 0, presses_ = 0;
  // Unsaved: what SAVE would write, as it was at the last save, against what it would write now.
  session::Set writable() const;        // the live set, as SAVE has it
  static std::string textOf(const session::Set& set);
  void markSaved();
  bool checkUnsaved(bool throttled);
  uint64_t faderSignature() const;
  std::string savedText_;
  uint64_t revision_ = 1, checkedRevision_ = 0, checkedSignature_ = 0;
  double checkedAt_ = 0.0;
  bool unsavedNow_ = false;
  int steps_ = 0, savedSteps_ = 0;   // how many edits from the start; -1 saved: not one of them
  Ask ask_ = Ask::None;
  bool quitting_ = false;
  bool openReplaces_ = false;
  void keepCopy();    // of the set just saved, before OPEN replaces it
  void openAsked();   // the question is answered: on to the OPEN
  bool saveTo(const std::string& path, std::string* error);
  bool failSet(const std::string& why, std::string* error);
  std::string autosavePath_;
  double autosaveEvery_ = 0.0, autosavedAt_ = 0.0;
  bool autosaved_ = false;   // the file there is this run's: only then may it be written over or removed
  FileLock autosaveLock_;
  std::string startNote_;    // what the start has to say, once the window is up
  // Renames what is not to be lost, its sidecar (that of `of`) with it; the new name, "" when it cannot.
  std::string keepAside(const std::string& file, const std::string& of);
  void gatherOthers();   // what instances beside this one left
  void sayAtStart(const std::string& text);
  // While what was restored has not run for a while, it keeps the name that stops the next start from trying it again.
  void tickTrying();   // pump()'s
  void settleTrying();
  std::string autosaveBase_;   // the name that was asked for
  bool trying_ = false, started_ = false;   // started_: start() has run
  double settleAt_ = 0.0;
  int settleFrames_ = 0;
  Box undoBox_[2], openBox_, askBox_[3], unsavedBox_;
  void askPanel(const ImVec2& at, float width, float height);
  void handleLine(const std::string& line);
  void note(const std::string& text);   // the log's: developers' words and what happens all the time
  void tell(const std::string& text);   // the news line's and the log's: what changed, in a person's words
  std::string news_;
  std::string stepName_;   // what UNDO calls the clip of the edit being made, when it is not the picked pad's
  std::string send(const std::string& command);
  void notePads();   // what the audio thread decided since the last frame, into the log

  // The grid's own layout, recorded by frame() and read by cellBox(): the top-left pad's origin plus the step between
  // pads, so both use one arithmetic and neither can drift from the other.
  ImVec2 padOrigin(int track, int scene) const;
  float gridX_ = 0.0f, gridY_ = 0.0f;   // the top-left pad's corner (the scene column starts a step to its left)
  float padStepX_ = 0.0f, padStepY_ = 0.0f;
  float padW_ = 0.0f, padH_ = 0.0f;
  int gridTracks_ = 0, gridScenes_ = 0;

  // Where the mixer band drew each of its controls, by control and track (MixControl has the column, the track the
  // row). Cleared at the top of every band, so a track the set has not got answers with no box.
  int mixPage_ = 0;   // 0 volume, pan and M / S / side; 1 EQ and filter; 2 beat repeat; 3 delay and reverb; 4 stems
  void pressTab(int tab);
  bool oneDesk_ = false, deskNarrow_ = false;   // narrow: the delay's time has a row of its own
  int pageBack_ = 0;                            // the page REPEAT or STEMS was opened from
  float waveRowY_ = 0.0f;                       // one page: the wave's own cells
  static constexpr float kDeskCell = 38.0f;     // one page's panel row
  float deskStrip(float width, int tracks) const;
  float deskRows() const;
  void toggleView(int page);
  void turnSide(int track);
  bool shaped(int track, bool pan) const;   // EQ or filter not at rest, or (with `pan`) pan
  bool sent(int track) const;     // a send or a repeat
  Box viewBox_[2];
  std::vector<HeadMarks> headMarks_;
  int tabMarks_ = 0;
  // The phone's layout (decision 68): a window no wider than the desk's bar. folded_: its cover, under 700. compact_: too
  // low for the usual heights.
  bool phone_ = false, folded_ = false, compact_ = false;
  float gridHead() const;
  float gridStop() const;
  float gridRoom(int scenes) const;
  float padHeight(float top, float end, float least, int scenes, int* shown) const;   // of `scenes` between the two
  float mixerHeight(float row, float buttons) const;
  void phoneTabs(float left, float top, float width, float row, float buttons);
  float inset_[4] = {0.0f, 0.0f, 0.0f, 0.0f};
  ImVec2 safeMax_{0.0f, 0.0f};
  unsigned errorSerial_ = 0, stripSerial_ = 0, stripGone_ = 0;   // which error_ is up, since when, and which was tapped away
  double stripAt_ = 0.0, refusalAt_ = 0.0;
  bool stripShown_ = false, wasEditing_ = false;
  std::string refusal_;
  void refuse(const std::string& why);   // tell(), for a press that did nothing
  // The pads that cannot play what they hold (Perform::deadClip), as one line, or "".
  std::string deadPads() const;
  std::string deadSaid_;
  // What the app says by itself. tell() is a person's action's, and news of that kind takes a standing error's place.
  void say(const std::string& text);
  // The news line shows the error until a person's news or a newer error; a click hides it.
  bool errorShown() const;
  unsigned errorPassed_ = 0;    // the errorSerial_ that tell() has taken the place of
  bool goneDismissed_ = false;  // the lost output's error was put away
  bool autosaveFailed_ = false;
  void autosaveWrong(const std::string& why);
  bool soundLost_ = false;      // said that the output is gone, not yet that it is back
  int64_t lostFrames_ = 0;
  void setMute(int track, bool on);   // and say it, when it changes
  void setSolo(int track, bool on);
  void dismissStrip();
  void turnScenes();
  void turnTracks();
  float midiHelpHeight(float width) const;
  float midiPanelHigh(float width, int lines) const;   // under its title; `lines` as midiPanel's
  // The mouse's slider, followed so that it does not jump when its box does.
  struct Held {
    unsigned id = 0;
    Box box;
    bool relative = false;
    float value = 0.0f, wrote = 0.0f;
  };
  Held held_;
  bool heldSlider(bool vertical, float lo, float hi, float before, float* v, bool changed);
  void heldWrote(float value);
  bool heldInt(bool vertical, int lo, int hi, int before, int* v, bool changed);
  // A phone's FILT or PAN in the hand (key 1 + 2 * track, + 1 for PAN; 0 none), and the last tap on one.
  struct Turn {
    int key = 0;
    float x0 = 0.0f, y0 = 0.0f, from = 0.0f;
    bool moved = false, stale = false;   // stale: its page went away under the hand
  };
  struct Tap {
    int key = 0;
    double at = 0.0;
    float x = 0.0f, y = 0.0f;
  };
  Turn turn_;
  Tap tap_;
  void turnStart(Turn& t, int track, bool pan, float x, float y);
  bool turnShown(const Turn& t) const;
  void turnMove(Turn& t, float x);
  void turnEnd(Turn& t);
  Box errorBox_, headsBox_;
  int fxPage_ = 2;    // the one of the two the FX tab opens
  // A finger beyond the first and what it came down on. A pad is held by it, a slider follows it, a repeat lasts as long.
  struct Finger {
    int id = -1;   // -1: free
    int track = -1;
    int clip = -1;   // the pad's
    bool pad = false;
    bool slider = false;
    bool master = false;             // MASTER is dragged, not placed: a touch must not jump the output
    bool relative = false;           // a slider that moved under the finger: by how far it goes from here (x0, y0, from)
    Box box;                         // the slider as it was when the finger last moved
    float y0 = 0.0f, lx = 0.0f, ly = 0.0f;
    Turn turn;                       // a phone's FILT or PAN
    float wrote = 0.0f;              // what it last made the value
    float x0 = 0.0f, from = 0.0f;    // ... from where the finger came down, and the value then
    MixControl control = MixControl::Volume;
    double repeat = 0.0;
  };
  Finger fingers_[10];
  int mousePad_ = -1, mouseClip_ = -1;   // the track and clip of the pad the first finger holds
  double mouseRepeat_[session::kMaxTracks] = {};   // what the first finger, or the mouse, holds
  void slide(Finger& f, float x, float y);
  float sliderValue(const Finger& f, float* lo, float* hi) const;
  void sliderPut(const Finger& f, float value);
  double repeatAt(int track, float x, float y) const;   // the step of the repeat pad under a point (held to its edges)
  void applyRepeats();
  float stopY_ = 0.0f, stopH_ = 0.0f, sceneX_ = 0.0f, sceneW_ = 0.0f;   // the stop row and the scene column
  std::vector<PadMarks> padMarks_;   // the pads on the page, a row after another
  PadMarks* marksOf(int track, int scene);
  // Beats left for each track's queued change, with the frame and the tempo they were counted from.
  struct Count {
    int64_t at = -1;
    double perBeat = 0.0;
    int beats = 0;
  } count_[session::kMaxTracks];
  void noteCounts();
  // The running scene: the button used last, once it has started.
  int askedScene_ = -1, runScene_ = -1, markedScene_ = -1;
  int64_t askedDead_ = -1;   // since when nothing of the asked row is queued or playing
  void launchScene(int scene);
  void stopAll();
  Box stopAllBox_, scenePageBox_, trackPageBox_;
  void noteScene();
  Box mixBox_[(int)MixControl::Page + 1][session::kMaxTracks];

  // The STEMS page.
  int stemPick_ = 1;                              // the strip whose cuts are shown
  int lastStem_[session::kMaxTracks];             // stemTarget()'s memory, -1 none
  int pickedSeen_ = -1;                           // the pad that was picked when noteStems() last looked
  std::map<int, std::string> stemFail_;           // why a clip's stems could not be made
  void noteStems();
  void forgetStems();
  bool stemClipOn(int clip, int track) const;     // a stem clip that a pad of that track holds
  bool hasGroup(int clip, int id) const;
  // `aside`: the cuts in a column right of the strips. `over`: folded and low, the cuts in a row over the tabs, the
  // strips under them.
  void stemsBand(float left, float top, float width, float tabsY, float bottom, float row, float buttons, bool aside, bool over);
  double stemPlace(int clip, session::MidiTarget target, int id) const;   // where its fader is, 0 .. 1
  void stemPut(int clip, session::MidiTarget target, int id, double place);
  // The group editor.
  struct Groups {
    int clip = -1;   // -1: closed
    std::string song, why;
    std::vector<SongTrack> tracks;
    int of[session::kMaxTracks] = {};   // each track's group, 0 REST
    std::string names[session::kMaxStemGroups + 1];   // typed; "": the automatic one
    int page = 0;
    SongStems stems;     // the song's own groups; none: tracks are picked, as for any song
    bool pick = false;
    int list = -1;    // the track whose list of groups is open
    int want = -2;    // what a second finger asked of it: a track to open it for, -1 to close it, -2 nothing
  } groups_;
  std::string autoName(int id) const;
  void groupsEditor(const ImVec2& origin, float width, float height);
  std::string groupLabel(int id) const;   // "REST", "4 Percussion", or "Group 4" while it has no name
  void groupList(const ImVec2& origin, float width, float height, int want);
  void groupsTouch(const ImVec2& at);     // a finger beyond the first came down on the editor
  Box groupBox_[session::kMaxTracks], listBox_[session::kMaxStemGroups + 1];
  TrackReader trackReader_ = &listSongTracks;
  StemReader stemReader_ = &listSongStems;
  // Puts the song's STEM groups on a clip that follows them. True when that gave it stems to make.
  bool followStems(int clip, const std::vector<session::StemGroup>& song);
  Box fromSongBox_, pickBox_;
  Box groupsBox_, makeBox_, cancelBox_, clearBox_, pagesBox_, rowBox_[session::kMaxTracks], nameBox_[session::kMaxStemGroups + 1];
  int dragRow_ = -1, dragFrom0_ = 0;
  bool dragged_ = false;

  // The controller.
  midi::Input* midi_ = nullptr;
  unsigned midiGeneration_ = 0;
  session::MidiMapper mapper_;
  std::string profileFolder_;
  bool mapping_ = false, hasPicked_ = false, askClear_ = false;
  session::MidiBinding picked_;   // its target, track and index; the rest once it is learned
  std::string heard_;             // the last message, in words
  float rangeLow_ = 0.0f, rangeHigh_ = 100.0f;   // the range sliders while one is dragged
  bool rangeHeld_ = false;
  struct HeldPad { int track, scene, clip; };
  std::vector<HeldPad> midiPads_;                 // pads a controller holds down
  double midiRepeat_[session::kMaxTracks] = {};   // and its repeats
  unsigned char midiSteps_[session::kMaxTracks] = {};   // the steps held on each, a bit to a step
  bool midiSlower_ = false, midiFaster_ = false;
  bool slower_ = false, faster_ = false;          // the window's own nudge buttons
  Box menuBox_[3];
  Box midiBox_, midiModeBox_, playBox_, tapBox_, nudgeBox_[2];
  void addDemo();
  std::string midiMapPath() const;
  void readMidi();
  void letGoMidi();
  void act(const session::MidiAction& a);
  void actButton(const session::MidiBinding& b, bool down);
  double faderNow(const session::MidiBinding& b) const;   // 0 .. 1; -1 when it is not there
  void setFader(const session::MidiBinding& b, double value);
  int padDown(int track, int scene);   // a pad under a finger or a controller; the clip to release, or -1
  void applyNudge() { perform_.setNudge(slower_ || midiSlower_ ? 0.96 : faster_ || midiFaster_ ? 1.04 : 1.0); }
  const session::MidiBinding* bindingFor(const session::MidiBinding& target) const;
  bool changeMap(const std::function<void(std::vector<session::MidiBinding>*)>& change);
  std::string targetText(const session::MidiBinding& b) const;
  // The right mouse button on a control (not a pad: there it picks): its value to type, RESET, LEARN and FORGET.
  bool targetAt(float x, float y, session::MidiBinding* out) const;
  void controlMenu();
  double shownValue(const session::MidiBinding& b) const;            // as it is typed: dB, percent, -100 .. 100
  session::MidiBinding menuFor_;
  char typed_[24] = "";
  bool menuOpened_ = false;
  void drawMidiMarks(ImDrawList* dl);
  // `lines`: 3 what was heard, what is picked and the help; 2 no help; 1 only what is picked; 0 the buttons alone (the title
  // then says it). A phone takes what leaves the grid its scenes (decision 70).
  void midiPanel(float width, int lines = 3);

  HostCore& host_;
  perform::Perform perform_;
  double bpm_ = 120.0;          // what the tempo controls show (the transport's request)
  std::string setPath_;         // the file the open set came from, "" until it has one
  std::string setFolder_;       // the folder the open set lives in; its stored audio paths resolve against it
  FileChooser chooser_ = nullptr;   // the shell's native dialog, when it has one
  void* chooserUser_ = nullptr;     // the shell's pointer, handed back to every call
  int selectedTrack_ = -1;      // the pad picked last (a press selects it): the footer imports into its clip
  int selectedScene_ = -1;
  char importPath_[512] = "";   // the footer's path field, kept between frames
  // The answers of detectTempo()'s threads. Shared with them, so a window that closes does not wait for a long file.
  struct Found {
    int clip = -1;
    uint32_t id = 0;     // ... by identity: an undo may move it
    std::string audio;   // the stored path that was listened to: an answer for a clip that has another file is dropped
    double bpm = 0.0;
    bool exact = false, follow = false;
    bool warp = false;
    std::vector<int64_t> beats;        // for WARP: where each one is
    bool trim = false;                 // TRIM: make the clip the whole beats from the first downbeat
    int64_t downbeat = 0;
    int loopBeats = 0;
    int rate = 48000;
    std::vector<float> peaks;          // low, high for each of kPeaks slices: the picture of the file
  };
  struct Inbox {
    std::mutex lock;
    std::vector<Found> found;
  };
  std::shared_ptr<Inbox> inbox_ = std::make_shared<Inbox>();
  int detecting_ = 0;
  void takeTempos();
  static constexpr int kPeaks = 16384;   // enough for the wave zoomed in to 1/32 of a file
  void askPeaks(const std::string& audio);
  // The songs being rendered for a clip. One is dropped as soon as no pad has its clip, or the clip has another song.
  struct SongJob {
    SongRenderer::Id id = 0;
    int clip = -1;
    uint32_t of = 0;         // the clip's identity
    std::string song;        // as the clip stores it
    bool import = false;     // a person just put it there: when it fails, the pad goes back to what it was
    bool stems = false;      // the clip's layers, after its plain render
    bool fresh = false;      // ... which was empty
    session::Clip before;    // ... or this
    double progress = 0.0;
  };
  SongRenderer* songs();     // made when first needed; null without a folder of our own
  bool askSong(int clip, SongJob job);
  void askStems(int clip);
  void askSongs();           // every song in the set: a render that is there already costs a file read
  void takeSongs();
  void dropSongs();
  std::unique_ptr<SongRenderer> songs_;
  RenderOptions songOptions_;   // what every song is rendered with
  std::vector<SongJob> songJobs_;
  void waveBand(float left, float top, float width, float height);   // the picked clip's wave
  void zoomStep(double by);                                          // ZOOM - and +
  bool waveShown() const { return phone_ ? editing_ : waveOpen_; }   // on a desk WAVE opens it as EDIT does
  bool waveOpen_ = false;
  bool tightDesk_ = false;   // a desk under 480 high
  int openCell_ = -1, opening_ = -1;   // the clip panel's list a second finger asked for; the one this frame opens
  // Buttons a finger beyond the first can press, as the last frame drew them.
  struct Spot {
    Box box;
    std::function<void()> act;
  };
  std::vector<Spot> spots_;
  void spot(const Box& box, std::function<void()> act) { spots_.push_back({box, std::move(act)}); }
  int pickedEdge_ = 0, pickedEdgeClip_ = -1;
  Box edgeBox_[2], stepBox_[2], zoomBox_[2], waveButtonBox_, trimBox_, clipCell_[kClipCells];
  // What a press on the wave is so far: nothing changes until it has moved, and a press that did not is a tap.
  struct Press {
    ImVec2 at{0.0f, 0.0f};
    Box box;
    int clip = -1, edge = 0;   // edge: the one that was tapped, 0 none
    int64_t start = 0, end = 0;
    bool moved = false, grabbed = false;   // grabbed: an edge, which goes by how far the finger goes
  } press_;
  double tapAt_ = -1.0;   // the last tap away from the edges, for a double tap
  double steppedAt_ = -10.0;   // the last step of an edge
  double frameAt_ = 0.0;       // ImGui's clock at the last frame
  // Where the step buttons were put (from the wave's left), and what for: the edge, the view, the wave's width.
  int stepFor_ = 0;
  float stepLeft_ = 0.0f, stepWave_ = 0.0f;
  double stepViewFrom_ = 0.0, stepViewTo_ = 0.0;
  ImVec2 tapPos_{0.0f, 0.0f};
  int tapClip_ = -1;
  void crossRow(float left, float width, float sceneW, float y, float height);   // CURVE and the crossfader
  void turnCurve();
  std::map<std::string, std::vector<float>> peaks_;   // by stored path; an empty one is on its way (or cannot be read)
  int dragEdge_ = 0;            // while a finger holds one: 1 the start, 2 the end, 3 a warp marker, 4 the view
  int dragMark_ = -1;
  int64_t dragFrame_ = 0;       // where that marker is now
  double dragFrom_ = 0.0;       // the view's frame under the finger
  double viewFrom_ = 0.0, viewTo_ = 1.0, focus_ = 0.0;   // the part of the file the wave shows, and the place touched last
  std::string viewFor_;         // the file it is for: another one is shown whole
  Box warpBox_;
  int64_t dragStart_ = 0, dragEnd_ = 0;
  Box waveBox_;
  float clipBpm_ = 0.0f;        // the tempo field while it is dragged
  bool clipBpmHeld_ = false;
  bool editing_ = false;        // EDIT is on: a pad press picks and does not launch
  void toggleEdit();
  void masterCell(const ImVec2& at, const ImVec2& size);
  float masterDrag_ = 0.0f;     // MASTER while it is dragged, before the catch at 0 dB
  bool masterHeld_ = false;
  std::vector<Box> barCells_;
  Box outBox_, masterBox_, setBox_;
  float gainDb_ = 0.0f;         // the gain slider while it is dragged
  bool gainHeld_ = false;
  Box editBox_, loopBox_, songBox_;
  bool cueing_ = false;
  Box cueBox_, cueOutBox_[3];
  // The window's parts, from the top (decision 48).
  void topBar(const ImVec2& origin, float width, float height, bool mapping);
  // Where the parts below the bar are: the grid ends at `end`, the faders are at mixY, the crossfader's row at xfadeY.
  struct Bands {
    float end, mixY, mixRow, mixBtn, fadersEnd, stemsTop, xfadeY, xfadeH;
    bool faders;
    bool cutsAside, cutsOver;   // STEMS: where its cuts are (stemsBand)
    float cut;   // a phone's CUE or MIDI lies from here down to the mixer: the grid stays above it; 0 none
  };
  void gridAndMixer(const ImVec2& origin, float width, const Bands& b);
  void pageTab(int tab, const ImVec2& at, const ImVec2& size);
  void clipPanel(const ImVec2& at, float width, float cellH, bool wave);
  void setPanel(const ImVec2& at, float width, float cellH, float bottom);
  bool setPanel_ = false;        // the panel is about the set, not about a clip
  Box panelTab_[2];
  int firstTrack_ = 0, firstScene_ = 0, shownTracks_ = 1, shownScenes_ = 1;   // the page of the grid that is drawn
  void cuePad(int track, int scene);
  void cuePanel(float width, bool helped = true);
  Box saveBox_;                  // the footer's SAVE button, as of the last frame()
  std::string padErrorSaid_;    // the engine's pad error the log has already said ("" = none yet)
  std::string fileCheckFor_;    // the stored path the footer's file check last ran on ("" = never)
  int fileCheckState_ = 0;      // 0 = not checked, 1 = the file is there, 2 = it is gone
  bool tonePlaying_ = false;
  bool away_ = false, restart_ = false;   // left playing on; left with a grid that runs, which comeBack() starts again
  double heardAt_ = -10.0, revivedAt_ = 0.0, reopenedAt_ = -10.0;
  double silentSince_ = -1.0;   // left playing on, but nothing to be heard since then; -1: something is
  void watchOutput(double now);   // pump()'s: an output that has died, or gone quiet, is opened again
  int64_t seenFrames_ = 0;
  double movedAt_ = 0.0, watchedAt_ = -10.0;
  int cueFirst_ = -1;   // the first scene shown when CUE was opened, -1 once a page was turned under it
  float level_ = 0.0f;          // the meter, fast attack and a slow decay
  float hold_ = 0.0f;           // the peak tick, slower still
  double lastMeter_ = 0.0;
  // The same pair for each track (decision 73), and what the last frame drew of them.
  float trackLevel_[session::kMaxTracks] = {};
  float trackHold_[session::kMaxTracks] = {};
  float trackStill_[session::kMaxTracks] = {};
  LevelBar levelBars_[session::kMaxTracks];
  void meterTracks(double gap, float dt);
  struct Speed {
    int window = -1;   // of eight, -1 when no test runs
    bool measuring = false, offered = false;
    double from = 0.0, heardAt = 0.0, seconds = 2.5, skip = 0.3;
    HostCore::Load sum[2];   // off, on
    std::string line[2];
  };
  Speed speed_;
  Box speedBox_;
  bool clipsOn(bool queuedToo) const;
  void tickSpeed(double now);
  void endSpeed(const char* why);   // levels back on; `why` is said unless null
  std::string error_;
  std::vector<std::string> log_;   // oldest first, at most 8
};

}  // namespace ui
}  // namespace tp
#endif
