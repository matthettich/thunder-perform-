// Phase 6, P5: a Thunder Plus song put on a pad through the window. A stand-in makes the renders, so what the pad shows
// while it waits, what it takes, and what happens when a render fails are tested exactly; ImGui draws into nothing.
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>

#include "audiofile.h"
#include "host.h"
#include "imgui.h"
#include "stem_song.h"
#include "ui.h"

namespace fs = std::filesystem;
using tp::session::Clip;

namespace {

int failures = 0;

void check(bool ok, const std::string& what) {
  std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
  if (!ok) failures++;
}

void writeAll(const fs::path& path, const std::string& bytes) {
  std::ofstream f(path, std::ios::binary);
  f.write(bytes.data(), (std::streamsize)bytes.size());
}

// A stereo float WAV of a quiet sine.
std::string wav(int rate, int frames) {
  std::string out;
  const auto le = [&out](uint32_t v, int bytes) { for (int i = 0; i < bytes; i++) out.push_back((char)((v >> (8 * i)) & 0xff)); };
  const uint32_t data = (uint32_t)frames * 8;
  out += "RIFF"; le(36 + data, 4); out += "WAVEfmt "; le(16, 4); le(3, 2); le(2, 2); le((uint32_t)rate, 4);
  le((uint32_t)rate * 8, 4); le(8, 2); le(32, 2); out += "data"; le(data, 4);
  for (int i = 0; i < frames; i++) {
    const float v = 0.2f * std::sin((float)i * 0.05f);
    for (int c = 0; c < 2; c++) out.append((const char*)&v, 4);
  }
  return out;
}

std::atomic<bool> release{false};
std::atomic<int> renders{0};

// The song's text says what happens: "wait" renders until released, "fail" fails. 8 beats at 120 BPM, or with "long" 30 s.
// Stems of the stand-in's song: a silent 16-bit layer a group, and REST.
std::atomic<int> stemRenders{0};
int seconds(const std::string& bytes) { return bytes.find("long") != std::string::npos ? 30 : 4; }
bool stems(const std::string& song, const tp::RenderOptions& o, const std::vector<tp::session::StemGroup>& groups, const std::string&,
           const std::string& prefix, const std::function<void(double)>&, const std::atomic<bool>*,
           std::vector<tp::session::StemLayer>* layers, std::string*) {
  stemRenders++;
  const uint32_t data = (uint32_t)(seconds(song) * o.sampleRate) * 4;
  std::string bytes = wav(o.sampleRate, 0).substr(0, 44) + std::string(data, '\0');
  const auto le = [&bytes](int at, uint32_t v, int n) { for (int i = 0; i < n; i++) bytes[(size_t)(at + i)] = (char)((v >> (8 * i)) & 0xff); };
  le(4, 36 + data, 4); le(20, 1, 2); le(28, (uint32_t)o.sampleRate * 4, 4); le(32, 4, 2); le(34, 16, 2); le(40, data, 4);
  for (size_t i = 0; i <= groups.size(); i++) {
    tp::session::StemLayer l;
    l.id = i < groups.size() ? groups[i].id : 0;
    writeAll(prefix + (l.id ? ".s" + std::to_string(l.id) : std::string(".rest")) + ".wav", bytes);
    layers->push_back(l);
  }
  return true;
}

std::unique_ptr<tp::SongRenderer> renderer(const fs::path& folder) {
  return std::make_unique<tp::SongRenderer>(folder.string(), [](const std::string& bytes, const tp::RenderOptions& o, const std::string& out,
      const std::function<void(double)>& progress, const std::atomic<bool>* cancel, tp::SongInfo* info, std::string* error) {
    renders++;
    progress(0.5);
    while (bytes.find("wait") != std::string::npos && !release.load() && !cancel->load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    if (cancel->load()) return false;
    if (bytes.find("fail") != std::string::npos) { *error = "No good."; return false; }
    writeAll(out, wav(o.sampleRate, seconds(bytes) * o.sampleRate));
    info->sampleRate = o.sampleRate;
    info->musicalFrames = info->fileFrames = seconds(bytes) * o.sampleRate;
    info->bpm = 120;
    info->beats = 8;
    info->peak = 0.2;
    if (bytes.find("notes") != std::string::npos) info->issues = {{"font", "Pad 01 is silent."}};
    return true;
  }, stems);
}

void frame(tp::ui::Ui& ui, int count = 1) {
  for (int i = 0; i < count; i++) {
    ImGui::GetIO().DeltaTime = 1.0f / 60.0f;
    ImGui::NewFrame();
    ui.frame();
    ImGui::Render();
  }
}

bool until(tp::ui::Ui& ui, const std::function<bool()>& done) {
  for (int i = 0; i < 4000 && !done(); i++) {
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    frame(ui);
  }
  return done();
}

void press(tp::ui::Ui& ui, const tp::ui::Ui::Box& box) {
  ImGuiIO& io = ImGui::GetIO();
  io.AddMousePosEvent((box.min.x + box.max.x) * 0.5f, (box.min.y + box.max.y) * 0.5f);
  frame(ui);
  io.AddMouseButtonEvent(0, true);
  frame(ui);
  io.AddMouseButtonEvent(0, false);
  frame(ui);
}

const Clip* at(const tp::ui::Ui& ui, int track, int scene) {
  const tp::session::Set& set = ui.perform().set();
  return set.clip(set.clipAt(track, scene));
}

// ---- A song with the STEM effect in it, on a pad (decision 63): the real engine renders ------------------------------

using Spot = tp::ui::Ui::StemSpot;
using Kind = tp::session::StemGroup::Kind;

std::string ids(const Clip* clip) {
  std::string out;
  for (const tp::session::StemGroup& g : clip->stemGroups) out += std::to_string(g.id);
  return out;
}

int saidInLog(const tp::ui::Ui& ui, const char* words) {
  int n = 0;
  for (const std::string& line : ui.log()) n += line.find(words) != std::string::npos;
  return n;
}

void testSongsOwnStems(tp::HostCore& host, const fs::path& root) {
  const fs::path home = root / "stemhome", shows = root / "stemshow", from = root / "stemsongs";
  std::error_code ec;
  for (const fs::path& p : {home, shows, from}) fs::create_directories(p, ec);
  writeAll(from / "tune.thunder", stemsong::project());
  writeAll(from / "plain.thunder", stemsong::project("[]"));
  const std::string setFile = (shows / "stems.tpset").string(), kept = (shows / "media" / "tune.thunder").string();
  const auto engine = [&home] { return std::make_unique<tp::SongRenderer>((home / "songs").string()); };
  const auto idle = [](const tp::ui::Ui& ui) {
    const int i = ui.perform().set().clipAt(0, 0);
    return ui.songProgress(i) < 0 && ui.stemProgress(i) < 0;
  };
  const auto made = [&idle](tp::ui::Ui& ui, size_t layers) {
    return until(ui, [&] { return idle(ui) && at(ui, 0, 0)->layers.size() == layers; });
  };
  const auto level = [](const tp::ui::Ui& ui, int id) { return (double)ui.perform().stemFader(ui.perform().set().clipAt(0, 0), id).level; };

  tp::session::Set set;
  set.reset(2, 2);
  std::string why;
  {
    tp::ui::Ui ui(host, set, shows.string());
    ui.perform().anchorClock(48000, 120.0);
    ui.setSongRenderer(engine());
    frame(ui);
    ui.select(0, 0);
    check(ui.importSelected((from / "tune.thunder").string(), &why), "a song with STEM is imported " + why);
    const int index = ui.perform().set().clipAt(0, 0);
    check(made(ui, 4), "its stems are made without asking");
    check(ids(at(ui, 0, 0)) == "123" && at(ui, 0, 0)->stemGroups[0].name == "DRUMS" && at(ui, 0, 0)->stemGroups[0].kind == Kind::Effect &&
              ui.perform().layered(index) && !at(ui, 0, 0)->audio.empty(),
          "the song's groups, one layered pad " + ui.perform().padError());
    check(saidInLog(ui, "Making its stems") == 1, "and one line says so");
    ui.perform().setStemFader(index, 0, {0.75, 0.0, 0.0});
    ui.perform().setStemFader(index, 1, {0.5, 0.0, 0.0});
    ui.perform().setStemFader(index, 2, {0.25, 0.0, 0.0});
    check(ui.perform().saveSet(setFile, &why), "saved " + why);
  }
  // The song changes under the set: group 2 is now group 5.
  writeAll(kept, stemsong::project(stemsong::effects(1, 5, 3)));
  {
    tp::ui::Ui ui(host);
    ui.setSongRenderer(engine());
    check(ui.loadSet(setFile, &why) && until(ui, [&] { return ids(at(ui, 0, 0)) == "135"; }) && made(ui, 4),
          "a changed file is rendered again and the clip follows its groups: " + ids(at(ui, 0, 0)));
    check(!ui.unsaved() && ui.undoDepth() == 0, "which is nothing to save and nothing to undo");
    check(level(ui, 0) == 0.75 && level(ui, 1) == 0.5 && level(ui, 2) == 1.0 && level(ui, 5) == 1.0,
          "faders of the groups that stayed are kept, the gone one's is dropped, the new one is at 0 dB");
    const int index = ui.perform().set().clipAt(0, 0);
    ui.perform().setStemFader(index, 3, {0.125, 0.0, 0.0});
    ui.perform().setStemFader(index, 5, {0.375, 0.0, 0.0});

    // Imported again over itself, with the bus's STEM gone to group 5 and group 1 renamed.
    writeAll(from / "tune.thunder", stemsong::project(stemsong::effects(1, 5, 5), R"(["Kit"])"));
    ui.select(0, 0);
    check(ui.importSelected((from / "tune.thunder").string(), &why) && until(ui, [&] { return ids(at(ui, 0, 0)) == "15"; }) && made(ui, 3),
          "imported again, the clip follows: " + ids(at(ui, 0, 0)));
    check(at(ui, 0, 0)->stemGroups[0].name == "Kit" && level(ui, 0) == 0.75 && level(ui, 1) == 0.5 && level(ui, 5) == 0.375 &&
              level(ui, 3) == 1.0,
          "with the new name, and the same rule for the faders");

    check(ui.openGroups(index) && ui.songStemsShown(), "the editor opens on the song's stems");
    frame(ui, 2);
    check(ui.stemBox(Spot::FromSong).valid && ui.stemBox(Spot::PickTracks).valid && ui.stemBox(Spot::Name, 1).valid &&
              ui.stemBox(Spot::Name, 5).valid && !ui.stemBox(Spot::TrackRow, 0).valid && ui.editedGroups().size() == 2,
          "their names, and the choice");
    press(ui, ui.stemBox(Spot::PickTracks));
    frame(ui);
    check(!ui.songStemsShown() && ui.stemBox(Spot::TrackRow, 0).valid && ui.editedGroups().empty(), "PICK TRACKS lists the tracks");
    press(ui, ui.stemBox(Spot::FromSong));
    frame(ui);
    check(ui.songStemsShown(), "and back");
    press(ui, ui.stemBox(Spot::Clear));
    check(at(ui, 0, 0)->stemGroups.empty() && at(ui, 0, 0)->stemsOff && !ui.perform().layered(index) && level(ui, 1) == 1.0,
          "CLEAR goes back to the plain clip");
    check(ui.perform().saveSet(setFile, &why), "saved cleared " + why);
  }
  {
    tp::ui::Ui ui(host);
    ui.setSongRenderer(engine());
    check(ui.loadSet(setFile, &why) && until(ui, [&] { return idle(ui); }), "opened again " + why);
    frame(ui, 5);
    check(at(ui, 0, 0)->stemGroups.empty() && at(ui, 0, 0)->stemsOff && idle(ui), "it stays off");
    // Picked tracks on this song stay picked tracks.
    const int index = ui.perform().set().clipAt(0, 0);
    ui.select(0, 0);
    check(ui.openGroups(index) && ui.songStemsShown(), "SONG'S STEMS is offered first again");
    frame(ui, 2);
    press(ui, ui.stemBox(Spot::Make));
    check(ids(at(ui, 0, 0)) == "15" && !at(ui, 0, 0)->stemsOff && made(ui, 3), "MAKE brings them back");
    tp::session::StemGroup picked;
    picked.tracks = 1;
    check(ui.setClipStems(index, {picked}, &why) && made(ui, 2) && ui.openGroups(index) && !ui.songStemsShown(),
          "a clip with picked tracks opens on those " + why);
    ui.closeGroups();
    check(ui.perform().saveSet(setFile, &why), "saved with picked tracks " + why);
  }
  {
    tp::ui::Ui ui(host);
    ui.setSongRenderer(engine());
    check(ui.loadSet(setFile, &why) && made(ui, 2) && ids(at(ui, 0, 0)) == "1" && at(ui, 0, 0)->stemGroups[0].kind == Kind::Tracks,
          "and the song's groups do not replace them");
    // Over a clip with the song's groups, a song without STEM leaves none.
    const int index = ui.perform().set().clipAt(0, 0);
    ui.select(0, 0);
    check(ui.openGroups(index), "open");
    ui.pickTracks(false);
    check(ui.makeStems() && made(ui, 3), "the song's again");
    ui.perform().setStemFader(index, 1, {0.5, 0.0, 0.0});
    check(ui.importSelected((from / "plain.thunder").string(), &why) && until(ui, [&] { return idle(ui); }), "a song without STEM " + why);
    check(at(ui, 0, 0)->stemGroups.empty() && at(ui, 0, 0)->layers.empty() && level(ui, 1) == 1.0 && at(ui, 0, 0)->faders[1].flat() &&
              !ui.perform().layered(index),
          "has no stems and no faders");
    check(ui.openGroups(index) && !ui.songStemsShown(), "and the editor is as it was before STEM");
    frame(ui, 2);
    check(!ui.stemBox(Spot::FromSong).valid && !ui.stemBox(Spot::PickTracks).valid, "with no choice at the top");
  }
}

// Decision 67 with decision 63: the stems a song makes by itself are no step of UNDO, and UNDO and REDO neither lose
// them nor bring back what CLEAR took off.
void testOwnStemsAndUndo(tp::HostCore& host, const fs::path& root) {
  const fs::path home = root / "undohome", shows = root / "undoshow", from = root / "undosongs";
  std::error_code ec;
  for (const fs::path& p : {home, shows, from}) fs::create_directories(p, ec);
  writeAll(from / "tune.thunder", stemsong::project());
  const auto idle = [](const tp::ui::Ui& ui) {
    const int i = ui.perform().set().clipAt(0, 0);
    return ui.songProgress(i) < 0 && ui.stemProgress(i) < 0;
  };
  const auto made = [&idle](tp::ui::Ui& ui) { return until(ui, [&] { return idle(ui) && at(ui, 0, 0) && at(ui, 0, 0)->layers.size() == 4; }); };
  tp::session::Set set;
  set.reset(2, 2);
  std::string why;
  tp::ui::Ui ui(host, set, shows.string());
  ui.perform().anchorClock(48000, 120.0);
  ui.setSongRenderer(std::make_unique<tp::SongRenderer>((home / "songs").string()));
  frame(ui);
  ui.select(0, 0);
  check(ui.importSelected((from / "tune.thunder").string(), &why) && made(ui), "a song with STEM is imported " + why);
  check(ui.undoDepth() == 1, "the import is the only step: " + std::to_string(ui.undoDepth()));
  check(ui.undo() && !at(ui, 0, 0) && ui.undoDepth() == 0, "one UNDO takes the import back, stems and all");
  const bool back = ui.redo() && made(ui);
  check(back && ids(at(ui, 0, 0)) == "123" && ui.perform().layered(ui.perform().set().clipAt(0, 0)), "REDO brings the clip back with its stems");
  check(ui.undoDepth() == 1 && ui.redoDepth() == 0, "and no step more");

  // CLEAR is a step of a person's: UNDO gives the stems back, REDO takes them off again, for good.
  check(ui.setClipStems(ui.perform().set().clipAt(0, 0), {}, &why) && at(ui, 0, 0)->stemsOff && ui.undoDepth() == 2, "CLEAR is a step " + why);
  check(ui.undo() && made(ui) && !at(ui, 0, 0)->stemsOff, "UNDO of CLEAR gives the stems back");
  check(ui.redo() && until(ui, [&] { return idle(ui); }), "REDO of CLEAR");
  frame(ui, 5);
  check(at(ui, 0, 0)->stemsOff && at(ui, 0, 0)->stemGroups.empty() && at(ui, 0, 0)->layers.empty(), "and they stay off");

  // Stems that land while there is something to REDO leave it there.
  check(ui.undo() && ui.undo() && !at(ui, 0, 0), "back to before the import");
  check(ui.redo() && made(ui) && ui.redoDepth() == 1, "the stems landing keep REDO");

  // The names list of the editor, for a song's own groups.
  check(ui.openGroups(ui.perform().set().clipAt(0, 0)) && ui.songStemsShown(), "the editor, on the song's groups");
  const auto names = ui.editedGroups();
  check(names.size() == 3 && names[0].name == "DRUMS" && names[1].name == "Bass" && !names[2].name.empty(),
        "the song's name, else what the track is called");
  frame(ui, 2);
  check(ui.stemBox(Spot::Name, 1).valid && ui.stemBox(Spot::Name, 2).valid && ui.stemBox(Spot::Name, 3).valid &&
            !ui.stemBox(Spot::GroupButton, 0).valid && !ui.stemBox(Spot::ListItem, 1).valid,
        "are listed, with no group buttons to change them by");
  ui.closeGroups();
}

// A clip's plain sound comes before any clip's stems: with a budget that one 30 s song of 8 stems nearly fills, two plain
// songs beside it are heard, on a set opened again and when they are imported later.
void testPlainBeforeStems(tp::HostCore& host, const fs::path& root) {
  const fs::path home = root / "roomhome", shows = root / "roomshow", from = root / "roomsongs";
  std::error_code ec;
  for (const fs::path& p : {home, shows, from}) fs::create_directories(p, ec);
  for (const char* name : {"big", "one", "two"}) writeAll(from / (std::string(name) + ".thunder"), std::string("{long ") + name + "}");
  const uint64_t budget = 60ull << 20;   // plain: 11 MB each; big's nine layers: 52
  const std::string alone = (shows / "alone.tpset").string(), all = (shows / "all.tpset").string();
  std::vector<tp::session::StemGroup> eight;
  for (int id = 1; id <= 8; id++) eight.push_back({"", id, Kind::Tracks, 1u << (id - 1)});
  const auto engine = [&home] { return renderer(home / "songs"); };
  const auto idle = [](const tp::ui::Ui& ui) {
    bool done = true;
    for (int s = 0; s < 3; s++) {
      const int i = ui.perform().set().clipAt(0, s);
      done = done && (i < 0 || (ui.songProgress(i) < 0 && ui.stemProgress(i) < 0));
    }
    return done;
  };
  const auto import = [&](tp::ui::Ui& ui, int scene, const char* name) {
    std::string why;
    ui.select(0, scene);
    const bool ok = ui.importSelected((from / (std::string(name) + ".thunder")).string(), &why);
    check(ok && until(ui, [&] { return idle(ui); }), std::string("imported ") + name + " " + why);
  };
  const auto heard = [](const tp::ui::Ui& ui, int scene) { return ui.perform().deadClip(ui.perform().set().clipAt(0, scene)).empty(); };
  const auto layered = [](const tp::ui::Ui& ui) { return ui.perform().layered(ui.perform().set().clipAt(0, 0)); };
  tp::session::Set set;
  set.reset(1, 3);
  std::string why;
  {
    // With room to spare: the stems are made, and the set is saved with big alone and with all three.
    tp::ui::Ui ui(host, set, shows.string());
    ui.perform().anchorClock(48000, 120.0);
    ui.setSongRenderer(engine());
    frame(ui);
    import(ui, 0, "big");
    check(ui.setClipStems(ui.perform().set().clipAt(0, 0), eight, &why) && until(ui, [&] { return idle(ui); }) && layered(ui),
          "big has its eight stems " + why);
    check(ui.perform().saveSet(alone, &why), "saved alone " + why);
    import(ui, 1, "one");
    import(ui, 2, "two");
    check(ui.perform().saveSet(all, &why), "saved all three " + why);
  }
  {
    tp::ui::Ui ui(host, set, shows.string());
    ui.perform().enginePads()->setPadBudget(budget);
    ui.perform().anchorClock(48000, 120.0);
    ui.setSongRenderer(engine());
    check(ui.loadSet(all, &why) && until(ui, [&] { return idle(ui); }), "opened with little room " + why);
    frame(ui, 3);
    check(heard(ui, 0) && heard(ui, 1) && heard(ui, 2), "all three sound");
    check(!layered(ui) && ui.perform().padError().find("big: there is no room for its stems") == 0,
          "the song with stems plays as one file and says so: " + ui.perform().padError());
  }
  {
    tp::ui::Ui ui(host, set, shows.string());
    ui.perform().enginePads()->setPadBudget(budget);
    check(ui.perform().play(&why), "playing " + why);
    ui.setSongRenderer(engine());
    check(ui.loadSet(alone, &why) && until(ui, [&] { return idle(ui); }) && layered(ui), "alone, big keeps its stems " + why);
    import(ui, 1, "one");
    import(ui, 2, "two");
    frame(ui, 3);
    check(heard(ui, 0) && heard(ui, 1) && heard(ui, 2) && !layered(ui), "plain imports win over its stems: " + ui.perform().padError());
    ui.perform().stop();
  }
  const auto why_dead = [](const tp::ui::Ui& ui, int scene) { return ui.perform().deadClip(ui.perform().set().clipAt(0, scene)); };
  const std::string plain = (shows / "plain.tpset").string();
  for (const char* name : {"red", "green", "blue"}) writeAll(from / (std::string(name) + ".thunder"), std::string("{long ") + name + "}");
  {
    tp::ui::Ui ui(host, set, shows.string());
    ui.perform().anchorClock(48000, 120.0);
    ui.setSongRenderer(engine());
    frame(ui);
    import(ui, 0, "red");
    import(ui, 1, "green");
    import(ui, 2, "blue");
    check(ui.perform().saveSet(plain, &why), "saved three plain songs " + why);
  }
  for (const bool running : {true, false}) {
    tp::ui::Ui ui(host, set, shows.string());
    ui.perform().enginePads()->setPadBudget(budget);
    check(ui.perform().play(&why), "playing " + why);
    ui.setSongRenderer(engine());
    check(ui.loadSet(alone, &why) && until(ui, [&] { return idle(ui); }) && layered(ui), "big, layered " + why);
    if (!running) host.stop();
    check(ui.loadSet(plain, &why) && until(ui, [&] { return idle(ui); }), "another set opened over it " + why);
    frame(ui, 3);
    check(heard(ui, 0) && heard(ui, 1) && heard(ui, 2),
          std::string("has all the room, the audio ") + (running ? "running: " : "off: ") + ui.perform().padError());
    ui.perform().stop();
  }
  {
    // With the audio off nothing is freed, so no stems are taken off to make room: that would lose both.
    tp::ui::Ui ui(host, set, shows.string());
    ui.perform().enginePads()->setPadBudget(budget);
    check(ui.perform().play(&why), "playing " + why);
    ui.setSongRenderer(engine());
    check(ui.loadSet(alone, &why) && until(ui, [&] { return idle(ui); }) && layered(ui), "big, layered " + why);
    host.stop();
    import(ui, 1, "one");
    frame(ui, 3);
    check(layered(ui) && heard(ui, 0) && why_dead(ui, 1) == "there is no room for it. Clear a pad, then import it again",
          "audio off: big keeps its stems and the import says why it is silent: " + why_dead(ui, 1));
    ui.select(0, 0);
    ui.clearSelected();
    check(ui.perform().play(&why), "PLAY, with a pad cleared " + why);
    frame(ui, 3);
    ui.perform().press(0, 1);
    check(heard(ui, 1) && until(ui, [&] { return ui.perform().playingClip(0) == ui.perform().set().clipAt(0, 1); }),
          "the refused pad is loaded and plays: " + why_dead(ui, 1));
    ui.perform().stop();
  }
  {
    tp::ui::Ui ui(host, set, shows.string());
    ui.perform().enginePads()->setPadBudget(budget);
    check(ui.perform().play(&why), "playing " + why);
    ui.setSongRenderer(engine());
    check(ui.loadSet(alone, &why) && until(ui, [&] { return idle(ui); }) && layered(ui), "big, layered " + why);
    ui.perform().press(0, 0);
    check(until(ui, [&] { return ui.perform().playingClip(0) == ui.perform().set().clipAt(0, 0); }), "big plays");
    import(ui, 1, "one");
    frame(ui, 3);
    check(layered(ui) && heard(ui, 0) && why_dead(ui, 1) == "there is no room for it. Stop big, then import it again",
          "a playing song is not cut, and the import says what to stop: " + why_dead(ui, 1));
    ui.perform().stop();
  }
}

// Stems of several songs ready at the same moment: every one of them lands.
void testStemsAtOnce(tp::HostCore& host, const fs::path& root) {
  const fs::path home = root / "oncehome", shows = root / "onceshow", from = root / "oncesongs";
  std::error_code ec;
  for (const fs::path& p : {home, shows, from}) fs::create_directories(p, ec);
  for (const int songs : {2, 3}) {
    tp::session::Set set;
    set.reset(1, 3);
    std::string why;
    tp::ui::Ui ui(host, set, shows.string());
    ui.perform().anchorClock(48000, 120.0);
    ui.setSongRenderer(renderer(home / std::to_string(songs)));
    frame(ui);
    const auto idle = [songs](const tp::ui::Ui& ui) {
      bool done = true;
      for (int s = 0; s < songs; s++) {
        const int i = ui.perform().set().clipAt(0, s);
        done = done && i >= 0 && ui.songProgress(i) < 0 && ui.stemProgress(i) < 0;
      }
      return done;
    };
    for (int s = 0; s < songs; s++) {
      const std::string name = "at" + std::to_string(songs) + std::to_string(s);
      writeAll(from / (name + ".thunder"), "{long " + name + "}");
      ui.select(0, s);
      check(ui.importSelected((from / (name + ".thunder")).string(), &why), "imports " + name + " " + why);
    }
    check(until(ui, [&] { return idle(ui); }), "the plain renders land");
    for (int s = 0; s < songs; s++)
      check(ui.setClipStems(ui.perform().set().clipAt(0, s), {{"", 1, Kind::Tracks, 1u}}, &why), "stems asked for " + why);
    bool all = until(ui, [&] { return idle(ui); });
    for (int s = 0; all && s < songs; s++) all = ui.perform().layered(ui.perform().set().clipAt(0, s));
    check(all, std::to_string(songs) + " songs' stems, ready at once, all land");
  }
}

// Faders and CLEAR belong to a song: another song has neither, the same one keeps both.
void testFadersAndSongs(tp::HostCore& host, const fs::path& root) {
  const fs::path home = root / "fadehome", shows = root / "fadeshow", from = root / "fadesongs";
  std::error_code ec;
  for (const fs::path& p : {home, shows, from}) fs::create_directories(p, ec);
  writeAll(from / "tune.thunder", stemsong::project());
  writeAll(from / "other.thunder", stemsong::project(stemsong::effects(1, 5, 3)));
  const auto idle = [](const tp::ui::Ui& ui) {
    const int i = ui.perform().set().clipAt(0, 0);
    return ui.songProgress(i) < 0 && ui.stemProgress(i) < 0;
  };
  tp::session::Set set;
  set.reset(2, 2);
  std::string why;
  tp::ui::Ui ui(host, set, shows.string());
  ui.perform().anchorClock(48000, 120.0);
  ui.setSongRenderer(std::make_unique<tp::SongRenderer>((home / "songs").string()));
  frame(ui);
  const auto import = [&](const char* file) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));   // (a second import at once would be the same step)
    ui.select(0, 0);
    check(ui.importSelected((from / file).string(), &why), std::string("imports ") + file + " " + why);
  };
  const auto landed = [&] { return until(ui, [&] { return idle(ui) && !at(ui, 0, 0)->layers.empty(); }); };
  const auto index = [&] { return ui.perform().set().clipAt(0, 0); };
  const auto level = [&](int id) { return (double)ui.perform().stemFader(index(), id).level; };
  import("tune.thunder");
  check(landed(), "tune's stems");
  ui.perform().setStemFader(index(), 1, {0.5, 0.0, 0.0});
  ui.perform().setStemFader(index(), 2, {0.25, 0.0, 0.0});

  import("other.thunder");
  check(landed() && level(1) == 1.0 && level(5) == 1.0, "another song takes no fader by its group's number");
  check(ui.undo() && until(ui, [&] { return idle(ui); }) && level(1) == 0.5 && level(2) == 0.25,
        "UNDO gives tune its faders back");

  import("tune.thunder");
  import("tune.thunder");   // before the one above has landed
  check(landed() && level(1) == 0.5 && level(2) == 0.25, "imported twice at once, the faders stay");

  check(ui.setClipStems(index(), {}, &why), "CLEAR " + why);
  import("tune.thunder");
  check(until(ui, [&] { return idle(ui); }), "the same song again");
  frame(ui, 5);
  check(at(ui, 0, 0)->stemsOff && at(ui, 0, 0)->stemGroups.empty(), "it keeps CLEAR");
  import("other.thunder");
  check(landed() && !at(ui, 0, 0)->stemsOff && ids(at(ui, 0, 0)) == "135", "another song has its own stems");

  // The same song is the same picked file, whatever the set's copy is called.
  import("tune.thunder");
  check(landed(), "tune again");
  ui.perform().setStemFader(index(), 1, {0.5, 0.0, 0.0});
  writeAll(from / "tune-2.thunder", stemsong::project(stemsong::effects(1, 2, 2)));
  import("tune-2.thunder");
  check(landed() && level(1) == 1.0, "a file called tune-2 is another song");
  fs::create_directories(from / "b", ec);
  writeAll(from / "b" / "tune.thunder", stemsong::project(stemsong::effects(1, 2, 3)));
  import("tune.thunder");
  check(landed(), "tune once more");
  ui.perform().setStemFader(index(), 1, {0.5, 0.0, 0.0});
  import("b/tune.thunder");
  check(landed() && level(1) == 1.0, "so is the same name in another folder");

  // Edited and imported again, the copy is tune-2 or later: still the same song, for the import and for UNDO.
  import("tune.thunder");
  check(landed(), "tune, before the edit");
  const std::string before = at(ui, 0, 0)->song;
  ui.perform().setStemFader(index(), 1, {0.5, 0.0, 0.0});
  writeAll(from / "tune.thunder", stemsong::project(stemsong::effects(1, 2, 3), R"(["Kit"])"));
  import("tune.thunder");
  check(landed() && at(ui, 0, 0)->song != before && level(1) == 0.5, "the edited file keeps the faders: " + at(ui, 0, 0)->song);
  ui.perform().setStemFader(index(), 1, {0.75, 0.0, 0.0});
  check(ui.undo() && until(ui, [&] { return idle(ui); }) && at(ui, 0, 0)->song == before && level(1) == 0.75,
        "UNDO of that import leaves the fader where it was moved");

  const std::string saved = (shows / "from.tpset").string(), picked = at(ui, 0, 0)->songFrom;
  check(picked.size() == 16 && picked.find_first_not_of("0123456789abcdef") == std::string::npos && ui.perform().saveSet(saved, &why) && ui.loadSet(saved, &why) && until(ui, [&] { return idle(ui); }) &&
            at(ui, 0, 0)->songFrom == picked,
        "the set file keeps which file the song was picked from, as a hash: " + picked + " " + why);
}

}  // namespace

int main() {
  std::error_code ec;
  const fs::path root = fs::temp_directory_path() / ("tp_song_ui_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  const fs::path home = root / "home", shows = root / "show", from = root / "songs";
  for (const fs::path& p : {home, shows, from}) fs::create_directories(p, ec);
  writeAll(from / "wait.thunder", "{\"wait\":1}");
  writeAll(from / "good.thunder", " \n{\"good\":1}");
  writeAll(from / "notes.thunder", "{\"notes\":1}");
  writeAll(from / "fail.thunder", "{\"fail\":1}");
  writeAll(from / "tone.wav", wav(48000, 24000));

  tp::HostOptions options;
  options.nullAudio = true;
  options.platform = "test";
  options.enginePin = "test";
  tp::HostCore host(options);
  tp::ui::init(tp::ui::Display());
  ImGuiIO& io = ImGui::GetIO();
  io.DisplaySize = ImVec2(1280, 800);
  io.Fonts->Build();
  io.Fonts->SetTexID((ImTextureID)(intptr_t)1);

  tp::session::Set set;
  set.reset(3, 3);
  std::string why;
  const std::string setFile = (shows / "show.tpset").string();
  {
    tp::ui::Ui ui(host, set, shows.string());
    ui.perform().anchorClock(48000, 120.0);
    frame(ui);
    ui.select(0, 0);
    check(!ui.importSelected((from / "good.thunder").string(), &why) && !why.empty() && ui.perform().set().clipAt(0, 0) < 0,
          "with nowhere to render to, a song is refused and the pad stays empty: " + why);
    ui.setSongRenderer(renderer(home / "songs"));

    check(ui.importSelected((from / "wait.thunder").string(), &why), "a song goes on an empty pad " + why);
    const int index = ui.perform().set().clipAt(0, 0);
    check(at(ui, 0, 0) && at(ui, 0, 0)->name == "wait" && at(ui, 0, 0)->song == "media/wait.thunder" && fs::exists(shows / "media" / "wait.thunder"),
          "named after its file, which is copied into the set's media folder");
    check(until(ui, [&] { return ui.songProgress(index) == 0.5; }) && at(ui, 0, 0)->audio.empty(), "and the pad says how far the render is");
    release = true;
    check(until(ui, [&] { return ui.songProgress(index) < 0; }) && !at(ui, 0, 0)->audio.empty(), "ready: the clip has its sound");
    check(at(ui, 0, 0)->beats() == 8.0 && at(ui, 0, 0)->bpm == 120.0 && at(ui, 0, 0)->sync, "8 beats at the song's own tempo, following the set's");
    check(!ui.detecting(), "and nobody listened for a tempo that was written in it");
    check(ui.perform().padError().empty(), "the engine took it " + ui.perform().padError());
    release = false;

    // Stems: the clip plays on as it is, and becomes layers when they are there.
    tp::session::StemGroup group;
    group.tracks = 1;
    check(ui.setClipStems(index, {group}, &why) && at(ui, 0, 0)->stemGroups.size() == 1, "stems are asked for " + why);
    check(ui.songProgress(index) < 0, "the pad shows no render for them");
    check(until(ui, [&] { return ui.stemProgress(index) < 0 && at(ui, 0, 0)->layers.size() == 2; }) && ui.perform().layered(index) &&
              ui.perform().padError().empty(),
          "one layered pad " + ui.perform().padError());
    check(!ui.setClipStems(index, {group, group}, &why), "a bad list is refused");

    // The group editor (decision 62), with a stand-in for the song's tracks.
    {
      using Spot = tp::ui::Ui::StemSpot;
      ui.setTrackReader([](const std::string&, std::vector<tp::SongTrack>* out, std::string*) {
        *out = {{0, "Drums", "Kick, Snare", false}, {1, "", "Lead", false}, {5, "Drums", "", true}};
        return true;
      });
      const uint32_t before = at(ui, 0, 0)->stemGroups[0].tracks;
      check(ui.openGroups(index) && ui.groupsOpen() && ui.trackGroup(0) == 1 && ui.trackGroup(1) == 0, "it opens on what the clip has");
      frame(ui, 2);
      check(ui.stemBox(Spot::TrackRow, 0).valid && ui.stemBox(Spot::TrackRow, 5).valid && ui.stemBox(Spot::Make).valid &&
                ui.stemBox(Spot::Clear).valid && !ui.stemBox(Spot::TrackRow, 2).valid,
            "a row a track with something on it, and MAKE, CANCEL, CLEAR");
      const auto pick = [&](int track, int group) {   // the button, then the name in its list
        press(ui, ui.stemBox(Spot::GroupButton, track));
        press(ui, ui.stemBox(Spot::ListItem, group));
      };
      pick(5, 1);
      check(ui.trackGroup(5) == 1 && !ui.stemBox(Spot::ListItem, 1).valid, "a group is picked from the list, which closes");
      std::vector<tp::session::StemGroup> edited = ui.editedGroups();
      check(edited.size() == 1 && edited[0].tracks == (1u | 1u << 5) && edited[0].name == "Drums", "tracks of one name name their group");
      pick(1, 2);
      edited = ui.editedGroups();
      check(edited.size() == 2 && edited[1].id == 2 && edited[1].tracks == 2u && edited[1].name == "Lead", "a track with no name gives its first sound");
      {   // a drag to the side goes through them
        const tp::ui::Ui::Box row = ui.stemBox(Spot::TrackRow, 1);
        const float y = (row.min.y + row.max.y) * 0.5f, x = row.min.x + 60.0f;
        io.AddMousePosEvent(x, y);
        frame(ui);
        io.AddMouseButtonEvent(0, true);
        frame(ui);
        io.AddMousePosEvent(x + 60.0f, y);
        frame(ui);
        io.AddMouseButtonEvent(0, false);
        frame(ui);
        check(ui.trackGroup(1) == 5, "a drag too: " + std::to_string(ui.trackGroup(1)));
      }
      ui.nameGroup(5, "Keys");
      check(ui.editedGroups()[1].name == "Keys", "a typed name");
      press(ui, ui.stemBox(Spot::Cancel));
      check(!ui.groupsOpen() && at(ui, 0, 0)->stemGroups.size() == 1 && at(ui, 0, 0)->stemGroups[0].tracks == before, "CANCEL changes nothing");

      // Live faders go with the clip through an edit (a copy of it takes them).
      ui.perform().setStemFader(index, 0, {0.5, 100.0, 0.0});
      ui.perform().setStemFader(index, 1, {0.25, 0.0, 0.0});
      check(ui.edit([](tp::session::Set* s, std::string*) { s->scenes[0].name = "one"; return true; }, "test") &&
                at(ui, 0, 0)->faders[0].level == 0.5 && at(ui, 0, 0)->faders[1].level == 0.25,
            "an edit takes the faders as they are");

      check(ui.openGroups(index), "open again");
      ui.setTrackGroup(0, 0);
      ui.setTrackGroup(1, 3);
      frame(ui, 2);
      press(ui, ui.stemBox(Spot::Make));
      check(!ui.groupsOpen() && at(ui, 0, 0)->stemGroups.size() == 1 && at(ui, 0, 0)->stemGroups[0].id == 3 &&
                at(ui, 0, 0)->stemGroups[0].tracks == 2u,
            "MAKE puts the groups on the clip");
      check(ui.perform().stemFader(index, 1).level == 1.0 && ui.perform().stemFader(index, 0).level == 0.5,
            "a group that is gone leaves no fader; REST keeps its own");
      check(until(ui, [&] { return ui.stemProgress(index) < 0 && at(ui, 0, 0)->layers.size() == 2; }), "and they are made");
      check(ui.openGroups(index), "open for CLEAR");
      frame(ui, 2);
      press(ui, ui.stemBox(Spot::Clear));
      check(!ui.groupsOpen() && at(ui, 0, 0)->stemGroups.empty() && at(ui, 0, 0)->layers.empty() && !ui.perform().layered(index) &&
                ui.perform().stemFader(index, 0).flat() && at(ui, 0, 0)->faders[0].flat(),
            "CLEAR goes back to the plain clip");
      check(ui.setClipStems(index, {group}, &why) && until(ui, [&] { return ui.stemProgress(index) < 0 && at(ui, 0, 0)->layers.size() == 2; }),
            "and again " + why);
    }

    // A song that fails leaves the pad as it was.
    const Clip before = *at(ui, 0, 0);
    check(ui.importSelected((from / "fail.thunder").string(), &why), "another song on the same pad");
    check(at(ui, 0, 0)->audio == before.audio, "which plays what it had while it waits");
    check(until(ui, [&] { return ui.songProgress(index) < 0; }) && at(ui, 0, 0)->song == before.song && at(ui, 0, 0)->songKey == before.songKey &&
              at(ui, 0, 0)->audio == before.audio && ui.error().find("No good.") != std::string::npos,
          "it failed: the pad has its old song back, and the reason is said");
    ui.select(1, 0);
    check(ui.importSelected((from / "fail.thunder").string(), &why) && until(ui, [&] { return !at(ui, 1, 0); }), "on an empty pad: it is empty again");

    // Taken off its pad, or replaced by a sound, while it is made.
    check(ui.importSelected((from / "wait.thunder").string(), &why) && until(ui, [&] { return at(ui, 1, 0) && !at(ui, 1, 0)->audio.empty(); }), "the same song again is there at once");
    writeAll(from / "wait2.thunder", "{\"wait\":2}");
    ui.select(2, 0);
    check(ui.importSelected((from / "wait2.thunder").string(), &why) && ui.clearSelected(&why), "CLEAR while it renders");
    check(until(ui, [&] { return ui.songProgress(2) < 0; }) && !at(ui, 2, 0), "ends the render");
    check(ui.importSelected((from / "wait2.thunder").string(), &why) && ui.importSelected((from / "tone.wav").string(), &why), "a sound over a song that is being made");
    release = true;
    frame(ui, 30);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    frame(ui, 5);
    check(at(ui, 2, 0) && !at(ui, 2, 0)->fromSong() && at(ui, 2, 0)->frames == 24000, "stays the sound");
    until(ui, [&] { return !ui.detecting(); });

    // What is missing is in the panel.
    ui.select(2, 1);
    check(ui.importSelected((from / "notes.thunder").string(), &why) && until(ui, [&] { return at(ui, 2, 1) && !at(ui, 2, 1)->audio.empty(); }), "a song that is not whole here");
    check(at(ui, 2, 1)->songNotes.size() == 1 && at(ui, 2, 1)->songNotes[0] == "Pad 01 is silent.", "says what is missing");
    frame(ui);
    check(ui.songBox().valid, "SONG is in the panel");
    press(ui, ui.songBox());
    check(ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel), "and opens the list");
    io.AddKeyEvent(ImGuiKey_Escape, true);
    frame(ui);
    io.AddKeyEvent(ImGuiKey_Escape, false);
    frame(ui);
    // On a phone, folded and open.
    for (const ImVec2& size : {ImVec2(412, 900), ImVec2(840, 720)}) {
      io.DisplaySize = size;
      ui.setEditing(true);   // a phone's clip panel comes with EDIT
      frame(ui, 2);
      check(ui.songBox().valid && ui.songBox().max.x <= size.x && ui.songBox().max.y <= size.y, "SONG fits a phone");
    }
    io.DisplaySize = ImVec2(1280, 800);
    ui.setEditing(false);
    frame(ui);
    check(ui.perform().saveSet(setFile, &why), "the set is saved " + why);
  }

  const int made0 = stemRenders;
  // Opened again: from the cache, with nothing rendered; without the cache, rendered again; without the song, as it was.
  {
    const int made = renders;
    tp::ui::Ui ui(host);
    ui.setSongRenderer(renderer(home / "songs"));
    check(ui.loadSet(setFile, &why) && until(ui, [&] { return ui.songProgress(ui.perform().set().clipAt(0, 0)) < 0 && ui.songProgress(ui.perform().set().clipAt(2, 1)) < 0; }), "the set opens " + why);
    check(renders == made && at(ui, 0, 0)->sync && fs::exists(at(ui, 0, 0)->audio), "with its songs from the cache");
    const int index = ui.perform().set().clipAt(0, 0);
    check(until(ui, [&] { return ui.stemProgress(index) < 0; }) && stemRenders == made0 && at(ui, 0, 0)->layers.size() == 2,
          "and its stems");
  }
  fs::remove_all(home / "songs", ec);
  {
    tp::ui::Ui ui(host);
    ui.setSongRenderer(renderer(home / "elsewhere"));
    check(ui.loadSet(setFile, &why) && until(ui, [&] { return fs::exists(at(ui, 0, 0)->audio); }), "on another machine they are made again");
    check(at(ui, 0, 0)->audio.find("elsewhere") != std::string::npos && at(ui, 0, 0)->beats() == 8.0, "in that machine's own folder");
    check(until(ui, [&] { return stemRenders == made0 + 1 && ui.stemProgress(ui.perform().set().clipAt(0, 0)) < 0 && at(ui, 0, 0)->layers.size() == 2 &&
                                  at(ui, 0, 0)->layers[0].file.find("elsewhere") != std::string::npos; }),
          "and so are the stems");
    check(ui.perform().saveSet(setFile, &why), "saved there");
  }
  fs::remove(shows / "media" / "wait.thunder", ec);
  {
    tp::ui::Ui ui(host);
    ui.setSongRenderer(renderer(home / "elsewhere"));
    check(ui.loadSet(setFile, &why), "with its song file gone the set opens");
    const int index = ui.perform().set().clipAt(0, 0);
    check(until(ui, [&] { return ui.songProgress(index) < 0; }) && at(ui, 0, 0) && fs::exists(at(ui, 0, 0)->audio) && at(ui, 0, 0)->fromSong(),
          "and the clip keeps the sound it had");
  }

  // UNDO and a render that lands later (decision 67)
  {
    tp::ui::Ui ui(host, set);
    ui.setSongRenderer(renderer(home / "undo-songs"));
    release = false;
    ui.select(0, 0);
    check(ui.importSelected((from / "wait.thunder").string(), &why) && ui.undo() && !at(ui, 0, 0), "undo: a song is taken back while it renders " + why);
    release = true;
    ui.pump();
    check(ui.redo() && at(ui, 0, 0) && until(ui, [&] { return at(ui, 0, 0) && !at(ui, 0, 0)->audio.empty(); }), "undo: REDO renders it again");
    check(ui.undo() && !at(ui, 0, 0), "undo: and the render was no step of its own");
    release = false;
    ui.select(1, 0);
    check(ui.importSelected((from / "wait.thunder").string(), &why), "undo: a song again " + why);
    check(ui.edit([](tp::session::Set* s, std::string*) { s->tracks[0].name = "Changed"; return true; }, "name"), "undo: an edit while it renders");
    release = true;
    check(until(ui, [&] { return at(ui, 1, 0) && !at(ui, 1, 0)->audio.empty(); }) && ui.undo() && ui.perform().set().tracks[0].name != "Changed" &&
              at(ui, 1, 0) && !at(ui, 1, 0)->audio.empty(),
          "undo: taking the edit back does not take the render with it");
    release = false;
    ui.select(2, 0);
    check(ui.importSelected((from / "fail.thunder").string(), &why) && until(ui, [&] { return !at(ui, 2, 0); }) && ui.undoDepth() == 1,
          "undo: a song that fails leaves no step");
  }

  // A set with no file yet: its songs are copied when it is saved.
  {
    tp::ui::Ui ui(host, set);
    ui.setSongRenderer(renderer(home / "songs"));
    ui.select(0, 0);
    check(ui.importSelected((from / "good.thunder").string(), &why) && until(ui, [&] { return at(ui, 0, 0) && !at(ui, 0, 0)->audio.empty(); }), "a song in a set with no file");
    static std::string target;
    target = (root / "later" / "new.tpset").string();
    fs::create_directories(root / "later", ec);
    ui.setFileChooser([](void*, const tp::ui::FileRequest&, std::string* path, std::string*) { *path = target; return true; });
    check(ui.save(&why) && at(ui, 0, 0)->song == "media/good.thunder" && fs::exists(root / "later" / "media" / "good.thunder"), "saving it takes the song along " + why);
  }

  testSongsOwnStems(host, root);
  testOwnStemsAndUndo(host, root);
  testPlainBeforeStems(host, root);
  testStemsAtOnce(host, root);
  testFadersAndSongs(host, root);

  tp::ui::shutdown();
  fs::remove_all(root, ec);
  std::printf("%s\n", failures == 0 ? "PASS" : "FAIL");
  return failures == 0 ? 0 : 1;
}
