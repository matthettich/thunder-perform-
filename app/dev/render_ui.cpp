// A developer tool, not part of the app: builds the app's window headlessly and writes it to a PPM image, so the
// layout and the text can be looked at on a machine with no display (CI, a Linux box, the agent that wrote it).
//
//   thunder_perform_shot --out shot.ppm [--playing] [--seconds N] [--set FILE.tpset] [--stems SONG [--groups [--list] [--pick]]]
//                        [--home DIR --grid TRACKS SCENES] [--queue] [--unsaved] [--ask-open] [--ask-quit] [--one-set] [--saved]
//                        [--edit-on] [--error] [--long] [--levels]
//                        [--speed | --speed-run]
//
// `--set` opens a .tpset instead of the starter set; its folder is what the set's stored audio paths are relative to.
//
// It is a small software rasteriser for ImGui's draw lists (triangles, vertex colours, the font atlas): exactly what
// the GPU backends do, in a few hundred lines of C++.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "host.h"
#include "imgui.h"
#include "ui.h"

// Both come from the build, as they do for the shells: the platform from CMake (app/CMakeLists.txt) and the engine
// commit from tp_host, which looks it up in the submodule. No copy of either is written here.
#ifndef TP_APP_PLATFORM
#define TP_APP_PLATFORM "unknown"
#endif
#ifndef TP_ENGINE_PIN
#define TP_ENGINE_PIN "unknown"
#endif

namespace {

struct Canvas {
  int w = 0, h = 0;
  std::vector<unsigned char> rgb;   // 3 bytes per pixel, top-left origin
};

void clear(Canvas& c, float r, float g, float b) {
  for (int i = 0; i < c.w * c.h; i++) {
    c.rgb[(size_t)i * 3 + 0] = (unsigned char)(std::min(1.0f, std::max(0.0f, r)) * 255.0f);
    c.rgb[(size_t)i * 3 + 1] = (unsigned char)(std::min(1.0f, std::max(0.0f, g)) * 255.0f);
    c.rgb[(size_t)i * 3 + 2] = (unsigned char)(std::min(1.0f, std::max(0.0f, b)) * 255.0f);
  }
}

inline float edge(const ImVec2& a, const ImVec2& b, float px, float py) {
  return (px - a.x) * (b.y - a.y) - (py - a.y) * (b.x - a.x);
}

inline void unpack(ImU32 col, float* out) {
  out[0] = (float)((col >> IM_COL32_R_SHIFT) & 0xFF) / 255.0f;
  out[1] = (float)((col >> IM_COL32_G_SHIFT) & 0xFF) / 255.0f;
  out[2] = (float)((col >> IM_COL32_B_SHIFT) & 0xFF) / 255.0f;
  out[3] = (float)((col >> IM_COL32_A_SHIFT) & 0xFF) / 255.0f;
}

void blend(Canvas& c, int x, int y, const float* rgb, float alpha) {
  if (x < 0 || y < 0 || x >= c.w || y >= c.h || alpha <= 0.0f) return;
  unsigned char* p = &c.rgb[((size_t)y * c.w + x) * 3];
  for (int k = 0; k < 3; k++) p[k] = (unsigned char)(rgb[k] * alpha * 255.0f + p[k] * (1.0f - alpha));
}

void triangle(Canvas& c, const ImDrawVert& v0, const ImDrawVert& v1, const ImDrawVert& v2, const unsigned char* atlas,
              int aw, int ah, bool textured, const ImVec4& clip) {
  const float area = edge(v0.pos, v1.pos, v2.pos.x, v2.pos.y);
  if (std::fabs(area) < 1e-6f) return;

  const float minXf = std::max(std::min(v0.pos.x, std::min(v1.pos.x, v2.pos.x)), clip.x);
  const float maxXf = std::min(std::max(v0.pos.x, std::max(v1.pos.x, v2.pos.x)), clip.z);
  const float minYf = std::max(std::min(v0.pos.y, std::min(v1.pos.y, v2.pos.y)), clip.y);
  const float maxYf = std::min(std::max(v0.pos.y, std::max(v1.pos.y, v2.pos.y)), clip.w);
  const int minX = std::max(0, (int)std::floor(minXf)), maxX = std::min(c.w - 1, (int)std::ceil(maxXf));
  const int minY = std::max(0, (int)std::floor(minYf)), maxY = std::min(c.h - 1, (int)std::ceil(maxYf));

  float c0[4], c1[4], c2[4];
  unpack(v0.col, c0);
  unpack(v1.col, c1);
  unpack(v2.col, c2);

  for (int y = minY; y <= maxY; y++) {
    for (int x = minX; x <= maxX; x++) {
      const float px = (float)x + 0.5f, py = (float)y + 0.5f;
      const float w0 = edge(v1.pos, v2.pos, px, py) / area;
      const float w1 = edge(v2.pos, v0.pos, px, py) / area;
      const float w2 = edge(v0.pos, v1.pos, px, py) / area;
      // The weights are normalised by the signed area, so a pixel inside is positive whichever way the triangle winds.
      if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f) continue;

      float rgb[3] = {c0[0] * w0 + c1[0] * w1 + c2[0] * w2, c0[1] * w0 + c1[1] * w1 + c2[1] * w2,
                      c0[2] * w0 + c1[2] * w1 + c2[2] * w2};
      float a = c0[3] * w0 + c1[3] * w1 + c2[3] * w2;
      if (textured) {
        const float u = (v0.uv.x * w0 + v1.uv.x * w1 + v2.uv.x * w2) * (float)aw;
        const float v = (v0.uv.y * w0 + v1.uv.y * w1 + v2.uv.y * w2) * (float)ah;
        const int ix = std::min(aw - 1, std::max(0, (int)u));
        const int iy = std::min(ah - 1, std::max(0, (int)v));
        a *= (float)atlas[(size_t)iy * aw + ix] / 255.0f;
      }
      blend(c, x, y, rgb, a);
    }
  }
}

void rasterise(Canvas& c, ImDrawData* data) {
  clear(c, tp::ui::kBackground[0], tp::ui::kBackground[1], tp::ui::kBackground[2]);
  if (!data) return;
  ImGuiIO& io = ImGui::GetIO();
  unsigned char* atlas = nullptr;
  int aw = 0, ah = 0;
  io.Fonts->GetTexDataAsAlpha8(&atlas, &aw, &ah);

  for (int n = 0; n < data->CmdListsCount; n++) {
    const ImDrawList* list = data->CmdLists[n];
    for (const ImDrawCmd& cmd : list->CmdBuffer) {
      if (cmd.UserCallback) continue;
      const bool textured = cmd.TextureId != 0 && atlas != nullptr;
      const ImVec4& clip = cmd.ClipRect;
      for (unsigned i = 0; i + 2 < cmd.ElemCount; i += 3) {
        const ImDrawVert& v0 = list->VtxBuffer[list->IdxBuffer[cmd.IdxOffset + i + 0]];
        const ImDrawVert& v1 = list->VtxBuffer[list->IdxBuffer[cmd.IdxOffset + i + 1]];
        const ImDrawVert& v2 = list->VtxBuffer[list->IdxBuffer[cmd.IdxOffset + i + 2]];
        triangle(c, v0, v1, v2, atlas, aw, ah, textured, clip);
      }
    }
  }
}

bool writePpm(const std::string& path, const Canvas& c) {
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) return false;
  std::fprintf(f, "P6\n%d %d\n255\n", c.w, c.h);
  std::fwrite(c.rgb.data(), 1, c.rgb.size(), f);
  std::fclose(f);
  return true;
}

// The design mockups' set, cut to `tracks` x `scenes`: their names, their empty pads and a clip colour to a column, with the
// demo's loops as the sound so that the pads play. False without those loops (they need --home).
bool mockupGrid(tp::ui::Ui& ui, int tracks, int scenes) {
  static const char* const kTracks[8] = {"DRUMS", "PERC", "BASS", "KEYS", "LEAD", "PADS", "VOX", "FX"};
  static const char* const kScenes[8] = {"INTRO", "GROOVE", "BREAK", "DROP", "VERSE", "BRIDGE", "PEAK", "OUTRO"};
  static const char* const kColors[4] = {"#2F8FD0", "#1F9E5A", "#E0A31C", "#A8246E"};
  static const char* const kPads[8][8] = {
      {"", "Break 90", "Four Floor", "Live Drums", "Stabs", "Vox Out", "Bass Drop", ""},
      {"Chord Wash", "Intro Beat", "Rolling Bass", "Vox Chop", "Arp 174", "", "Hook", "Pad Swell"},
      {"Pad Swell", "Sub Intro", "Acid 140", "", "Four Floor", "Live Drums", "Stabs", "Vox Out"},
      {"Vox Out", "", "Chord Wash", "Intro Beat", "Rolling Bass", "Vox Chop", "Arp 174", "Break"},
      {"Break", "Hook", "Pad Swell", "Sub Intro", "Acid 140", "Break 90", "", "Live Drums"},
      {"Live Drums", "Stabs", "Vox Out", "Bass Drop", "", "Intro Beat", "Rolling Bass", "Vox Chop"},
      {"Vox Chop", "Arp 174", "", "Hook", "Pad Swell", "Sub Intro", "Acid 140", "Break 90"},
      {"", "Four Floor", "Live Drums", "Stabs", "Vox Out", "Bass Drop", "Chord Wash", ""}};
  std::vector<tp::session::Clip> loops;
  for (const tp::session::Clip& c : ui.perform().set().clips)
    if (!c.audio.empty()) loops.push_back(c);
  if (loops.empty()) return false;
  return ui.edit([&](tp::session::Set* s, std::string*) {
    s->resizeGrid(tracks, scenes);
    for (int t = 0; t < s->trackCount(); t++)
      for (int r = 0; r < s->sceneCount(); r++) s->setCell(t, r, tp::session::Cell());   // the old clips stay, on no pad
    for (int t = 0; t < s->trackCount(); t++) s->tracks[(size_t)t].name = t < 8 ? kTracks[t] : "TRACK " + std::to_string(t + 1);
    for (int r = 0; r < s->sceneCount(); r++) {
      s->scenes[(size_t)r].name = r < 8 ? kScenes[r] : "SCENE " + std::to_string(r + 1);
      for (int t = 0; t < s->trackCount(); t++) {
        const std::string name = kPads[r % 8][t % 8];
        if (name.empty()) continue;
        tp::session::Clip clip = loops[(size_t)(t * 3 + r) % loops.size()];
        for (const tp::session::Clip& loop : loops)
          if (loop.name == name) clip = loop;
        clip.name = name;
        clip.color = kColors[t % 4];
        s->addClip(t, r, clip);
      }
    }
    return true;
  }, "shot");
}

}  // namespace

int main(int argc, char** argv) {
  std::string out = "ui.ppm";
  std::string setPath;
  bool playing = false;
  bool cue = false;
  bool editOn = false;    // EDIT on, the second scene's first pad picked
  bool failed = false;    // an error that is up
  bool longNames = false; // long names on pads, tracks and scenes
  bool midi = false;
  bool setPanel = false;
  bool unsaved = false;   // the SET panel with a change that is not saved: the mark, and UNDO
  int ask = 0;            // ... and the question before OPEN (1) or before quitting (2)
  bool oneSet = false;    // as on the phone, where OPEN replaces the one set
  bool saved = false;     // ... and what is asked about is saved (in --home)
  bool whole = false;
  std::string home;   // the app's own folder
  double zoom = 0.0;
  bool asked = false;
  bool marks = false;
  int page = 0;   // the mixer band on its EQ page (1) or its FX page (2)
  std::string import;
  std::string stems;     // a song put on the first pad with eight groups, on the STEMS page; nothing is rendered
  bool groups = false;   // ... and its group editor
  bool groupList = false;   // ... with the list of groups open on its first track
  bool pickTracks = false;
  bool levels = false;   // with --grid and --playing: the tracks' levels: hot at +6 dB and at 0 dB, one muted, one faded down
  int speed = 0;         // with --playing, --set-panel and --android: 1 a speed test run to its result, 2 one under way
  bool queue = false;    // the pads' states: with --playing, a queued, two ending and a silent one; a band gone and a mute
  double seconds = 0.6;
  int edge = 0;   // with --import: 1 IN or 2 OUT picked on the wave
  int width = 1280, height = 800;
  float density = 1.0f;
  float inset[4] = {0.0f, 0.0f, 0.0f, 0.0f};
  bool android = false;
  int gridTracks = 0, gridScenes = 0;   // the mockups' set in place of the one that is open
  for (int i = 1; i < argc; i++) {
    const std::string a = argv[i];
    if (a == "--out" && i + 1 < argc) out = argv[++i];
    else if (a == "--set" && i + 1 < argc) setPath = argv[++i];
    else if (a == "--playing") playing = true;
    else if (a == "--eq") page = 1;
    else if (a == "--repeat") page = 2;   // the FX page's first; on a desk, REPEAT open
    else if (a == "--marks") marks = true;   // EQ, filter, pan and sends off rest on a few tracks, one soloed, one muted
    else if (a == "--edge" && i + 1 < argc) edge = std::atoi(argv[++i]);
    else if (a == "--fx") page = 2;
    else if (a == "--sends") page = 3;
    else if (a == "--cue") cue = true;
    else if (a == "--edit-on") editOn = true;
    else if (a == "--error") failed = true;
    else if (a == "--long") longNames = true;
    else if (a == "--set-panel") setPanel = true;
    else if (a == "--unsaved") unsaved = setPanel = true;
    else if (a == "--ask-open") ask = 1;
    else if (a == "--ask-quit") ask = 2;
    else if (a == "--one-set") oneSet = true;
    else if (a == "--saved") saved = true;
    else if (a == "--home" && i + 1 < argc) home = argv[++i];
    else if (a == "--whole") whole = true;   // with --import: waits until a song is rendered
    else if (a == "--midi") midi = true;   // MIDI on, with a few things mapped and one picked
    else if (a == "--warp" && i + 1 < argc) zoom = std::atof(argv[++i]);   // with --import: warped, and the wave this much closer
    else if (a == "--stems" && i + 1 < argc) stems = argv[++i];
    else if (a == "--groups") groups = true;
    else if (a == "--list") groups = groupList = true;
    else if (a == "--pick") groups = pickTracks = true;   // a song with STEM: PICK TRACKS
    else if (a == "--queue") queue = true;
    else if (a == "--levels") levels = true;
    else if (a == "--speed") speed = 1;
    else if (a == "--speed-run") speed = 2;
    else if (a == "--grid" && i + 2 < argc) { gridTracks = std::atoi(argv[++i]); gridScenes = std::atoi(argv[++i]); }
    else if (a == "--import" && i + 1 < argc) import = argv[++i];   // into the second scene's first pad, with EDIT on
    else if (a == "--seconds" && i + 1 < argc) seconds = std::atof(argv[++i]);
    else if (a == "--size" && i + 2 < argc) { width = std::atoi(argv[++i]); height = std::atoi(argv[++i]); }
    else if (a == "--density" && i + 1 < argc) density = (float)std::atof(argv[++i]);   // --size is then in pixels
    else if (a == "--insets" && i + 4 < argc) for (float& edge : inset) edge = (float)std::atof(argv[++i]);
    else if (a == "--android") android = true;   // the lines only the phone shows
    else if (a == "--help" || a == "-h") {
      std::printf("usage: %s --out shot.ppm [--playing] [--seconds N] [--size W H] [--set FILE.tpset] [--import AUDIO]\n", argv[0]);
      return 0;
    }
  }

  tp::HostOptions options;
  options.nullAudio = true;
  options.platform = TP_APP_PLATFORM;
  options.enginePin = TP_ENGINE_PIN;
  tp::HostCore host(options);

  tp::ui::Display display;
  display.d = density;
  display.unitsArePixels = true;
  display.platform = android ? "android" : TP_APP_PLATFORM;
  if (android) display.build = "123 0123abcd";
  display.touch = false;
  tp::ui::init(display);

  ImGuiIO& io = ImGui::GetIO();
  io.DisplaySize = ImVec2((float)width, (float)height);
  io.Fonts->Build();
  io.Fonts->SetTexID((ImTextureID)(intptr_t)1);

  tp::ui::Ui ui(host);
  ui.setInsets(inset[0], inset[1], inset[2], inset[3]);
  if (!setPath.empty()) {
    std::string why;
    if (!ui.loadSet(setPath, &why)) std::fprintf(stderr, "set did not load: %s\n", why.c_str());
  }
  if (!home.empty()) ui.setProfileFolder(home);
  if (gridTracks > 0 && gridScenes > 0 && !mockupGrid(ui, gridTracks, gridScenes)) std::fprintf(stderr, "no grid: it needs --home for its sounds\n");
  if (!import.empty()) {
    std::string why;
    ui.select(0, 1);
    if (!ui.importSelected(import, &why)) std::fprintf(stderr, "no import: %s\n", why.c_str());
    ui.setEditing(true);
    // A song (with --home, where its render is kept) is waited for, unless --seconds is what counts.
    while (whole && ui.songProgress(ui.perform().set().clipAt(0, 1)) >= 0.0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      ui.pump();
    }
  }
  if (longNames) {
    ui.edit([](tp::session::Set* s, std::string*) {
      static const char* const kLong[4] = {"Percussion Loop Long", "Supercalifragilistic", "Warm Analog Pad In D", "Kick"};
      for (size_t i = 0; i < s->clips.size(); i++) s->clips[i].name = kLong[i % 4];
      s->tracks[0].name = "DRUM MACHINE";
      s->scenes[0].name = "INTRODUCTION";
      return true;
    }, "shot");
  }
  ui.showSet(setPanel);
  // A window no wider than the desk's has its panel only with EDIT, CUE, MIDI or a question.
  if (editOn || (setPanel && width <= 1084)) {
    ui.select(0, 1);
    ui.setEditing(true);
  }
  ui.setMixPage(page);
  if (!stems.empty()) {
    ui.edit([&](tp::session::Set* s, std::string*) {
      tp::session::Clip clip;
      clip.name = "ELECTRO";
      clip.song = stems;
      static const char* const kNames[8] = {"Drums", "Bass", "Group 3", "Percussion and noises", "Keys", "Lead", "Pads", "Vocals"};
      std::vector<tp::session::StemGroup> list;
      for (int id = 1; id <= 8; id++) list.push_back({kNames[id - 1], id, tp::session::StemGroup::Kind::Tracks, 1u << (id - 1)});
      tp::SongStems own;   // a song with STEM groups shows its own
      std::string why;
      if (tp::listSongStems(stems, &own, &why) && !own.groups.empty()) list = own.groups;
      clip.setStemGroups(std::move(list));
      clip.faders[2] = {0.4, 0.0, 0.0};
      clip.faders[3] = {0.0, 0.0, 0.0};
      clip.faders[1] = {1.4, 180.0, 0.0};
      s->setCell(0, 0, tp::session::Cell());
      s->addClip(0, 0, clip);
      return true;
    }, "shot");
    ui.select(0, 0);
    ui.setMixPage(4);
    if (groups) {   // the fixture song is not there: its tracks are made up
      ui.setTrackReader([](const std::string&, std::vector<tp::SongTrack>* out, std::string*) {
        for (int t = 0; t < 8; t++) out->push_back({t, t % 3 ? "Percussion and noises" : "Kick drum", "Kick, Snare, Clap", t == 7});
        return true;
      });
      ui.openGroups(ui.perform().set().clipAt(0, 0));
      if (pickTracks) ui.pickTracks(true);
    }
  }
  if (queue) {
    ui.edit([](tp::session::Set* s, std::string*) {
      if (tp::session::Clip* clip = s->inGrid(2, 1) ? s->clip(s->clipAt(2, 1)) : nullptr) clip->audio.clear();
      return true;
    }, "shot");
    ui.perform().mixer().setEq(2, 0, 0);
    ui.perform().mixer().setMute(1, true);
  }
  if (marks) {
    auto& mix = ui.perform().mixer();
    const int tracks = ui.perform().set().trackCount();
    mix.setEq(2 % tracks, 0, 0);
    mix.setSend(4 % tracks, 0, 61);
    mix.setFilter(0, -400);
    mix.setSend(0, 1, 90);
    mix.setPan(1 % tracks, 40);
    mix.setMute(1 % tracks, true);
    mix.setSolo(5 % tracks, true);
    mix.setSend(5 % tracks, 0, 30);
    mix.setEq(5 % tracks, 2, 120);
  }
  if (levels) {
    ui.edit([](tp::session::Set* s, std::string*) {
      for (int r = 0; r < s->sceneCount(); r++)
        for (int t : {0, 3})
          if (tp::session::Clip* clip = s->inGrid(t, r) ? s->clip(s->clipAt(t, r)) : nullptr) clip->gainDb = 24.0;
      return true;
    }, "shot");
    ui.perform().mixer().setVolume(0, 255);   // +6 dB
    ui.perform().mixer().setMute(1, true);
    ui.perform().mixer().setVolume(2, 120);
  }
  ui.setCueing(cue);
  if (unsaved || ask) ui.edit([](tp::session::Set* s, std::string*) { s->name = "First Set"; return true; }, "shot");
  if (ask == 1) {   // a dialog, so that OPEN has something to ask for
    std::string kept = home + "/shot.tpset";
    ui.setFileChooser(
        [](void* file, const tp::ui::FileRequest& request, std::string* path, std::string*) {
          if (request.purpose != tp::ui::FilePurpose::SaveSet) return false;
          *path = *(const std::string*)file;
          return true;
        },
        &kept);
    ui.setOpenReplaces(oneSet);
    if (saved && !home.empty()) ui.save();
    ui.requestOpen();
  } else if (ask == 2) {
    ui.askQuit();
  }
  ui.start();
  if (midi) {
    using tp::session::MidiTarget;
    ImGui::NewFrame();
    ui.frame();
    ImGui::Render();
    ui.setMapping(true);
    const auto learn = [&ui](MidiTarget target, int track, int index, int status, int number) {
      const tp::ui::Ui::Box box = ui.targetBox(target, track, index);
      if (box.valid && ui.pickAt((box.min.x + box.max.x) * 0.5f, (box.min.y + box.max.y) * 0.5f))
        ui.midiMessage({(uint8_t)status, (uint8_t)number, 100});
    };
    for (int t = 0; t < 4; t++)
      for (int s = 0; s < 2; s++) learn(MidiTarget::Pad, t, s, 0x99, 36 + s * 4 + t);
    learn(MidiTarget::Scene, 0, 0, 0x90, 60);
    learn(MidiTarget::Play, 0, 0, 0x90, 61);
    learn(MidiTarget::Mute, 0, 0, 0x90, 62);
    learn(MidiTarget::Crossfader, 0, 0, 0xb0, 7);
    learn(MidiTarget::Volume, 1, 0, 0xb0, 21);
    learn(MidiTarget::Low, 1, 0, 0xb0, 22);
  }
  if (playing) {
    // The second scene's row, so the shot shows a launcher mid-set: every track queued or playing. The presses land on
    // the next bar line, which is why a shot of this wants --seconds longer than one bar.
    std::string why;
    for (int t = 0; t < ui.perform().set().trackCount(); t++) ui.perform().press(t, 1, &why);
  }

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
  bool queued = false;
  while (std::chrono::steady_clock::now() < deadline) {
    if (queue && !queued && std::chrono::steady_clock::now() > deadline - std::chrono::milliseconds(300)) {
      ui.perform().press(0, 2);    // the next scene's pad: queued, and the one that plays is ending
      ui.perform().stopTrack(3);   // ... and a stop that is due
      queued = true;
    }
    if (zoom > 0.0 && !asked && !ui.detecting()) ui.setWarp(asked = true);   // once the import has been listened to
    io.DeltaTime = 1.0f / 60.0f;
    ImGui::NewFrame();
    ui.frame();
    ImGui::Render();
    std::this_thread::sleep_for(std::chrono::milliseconds(8));
  }

  if (failed) ui.importSelected("/no/such/file.wav");   // after the start and the presses, which would clear it
  if (const tp::session::Clip* clip = ui.perform().set().clip(ui.perform().set().clipAt(0, 1)); zoom > 0.0 && clip)
    ui.zoomWave(zoom, (double)clip->start);
  if (edge) ui.pickEdge(edge);
  if (groupList) {   // a press on the first track's button
    const auto again = [&] {
      io.DeltaTime = 1.0f / 60.0f;
      ImGui::NewFrame();
      ui.frame();
      ImGui::Render();
    };
    again();
    const tp::ui::Ui::Box box = ui.stemBox(tp::ui::Ui::StemSpot::GroupButton, 0);
    io.AddMousePosEvent((box.min.x + box.max.x) * 0.5f, (box.min.y + box.max.y) * 0.5f);
    again();
    io.AddMouseButtonEvent(0, true);
    again();
    io.AddMouseButtonEvent(0, false);
    again();
  }
  if (speed) {   // the real windows: about 20 s to a result
    const auto turn = [&] {
      io.DeltaTime = 1.0f / 60.0f;
      ImGui::NewFrame();
      ui.frame();
      ImGui::Render();
      std::this_thread::sleep_for(std::chrono::milliseconds(16));
    };
    ui.toggleSpeedTest();
    for (const auto part = std::chrono::steady_clock::now() + std::chrono::seconds(speed == 2 ? 7 : 60);
         ui.speedTesting() && std::chrono::steady_clock::now() < part;)
      turn();
    if (speed == 1) std::printf("%s\n%s\n", ui.speedLine(0).c_str(), ui.speedLine(1).c_str());
  }
  io.DeltaTime = 1.0f / 60.0f;
  ImGui::NewFrame();
  ui.frame();
  ImGui::Render();

  Canvas canvas;
  canvas.w = width;
  canvas.h = height;
  canvas.rgb.assign((size_t)width * height * 3, 0);
  rasterise(canvas, ImGui::GetDrawData());

  const bool ok = writePpm(out, canvas);
  std::printf("%s %s (%dx%d, %d vertices)\n", ok ? "wrote" : "FAILED to write", out.c_str(), width, height,
              ImGui::GetDrawData() ? ImGui::GetDrawData()->TotalVtxCount : 0);
  host.stop();
  tp::ui::shutdown();
  return ok ? 0 : 1;
}
