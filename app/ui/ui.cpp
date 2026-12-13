// The app's interface, drawn in C++ with Dear ImGui (MIT) on every platform. See ui.h for the contract with the
// shells. Everything here is UI-thread only, and the host calls are the same JSON commands the headless harness
// sends (docs/CORE-BRIDGE.md), so there is exactly one way into the engine.
//
// Phase 1's window is the clip grid (docs/ARCHITECTURE.md, "The session in the host"): a press is
// `perform::Perform::press()`, and everything that lights up is the state the audio thread published. Nothing is
// drawn from a guess — a pad that says "queued" is a launch waiting on its boundary, and one that says "playing" is a
// track the scheduler says is running.
#include "ui.h"

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "host.h"
#include "imgui.h"
#include "audiofile.h"   // importClipAudio, resolveSetPath: the footer's one call and its stored-file check
#include "transport.h"   // tp::session::kMinBpm/kMaxBpm: the whole app's one tempo range

namespace tp {
namespace ui {
namespace {

Display gDisplay;
float gUnits = 1.0f;   // display units per point: 1 on macOS (points), d on Windows/Android (pixels)
ImFont* gFont = nullptr;
ImFont* gBig = nullptr;

float S(float points) { return points * gUnits; }

double nowSeconds() {
  using clk = std::chrono::steady_clock;
  return std::chrono::duration<double>(clk::now().time_since_epoch()).count();
}

bool fileExists(const char* path) {
  FILE* f = std::fopen(path, "rb");
  if (!f) return false;
  std::fclose(f);
  return true;
}

// The system's own UI font, so the app looks like the platform without shipping a font file. The first one that
// opens wins; with none of them the built-in bitmap font is used (readable, not pretty).
const char* const kFonts[] = {
#if defined(_WIN32)
    "C:\\Windows\\Fonts\\segoeui.ttf",
    "C:\\Windows\\Fonts\\arial.ttf",
#elif defined(__APPLE__)
    "/System/Library/Fonts/SFNS.ttf",
    "/System/Library/Fonts/SFNSDisplay.ttf",
    "/System/Library/Fonts/Supplemental/Arial.ttf",
    "/System/Library/Fonts/Helvetica.ttc",
#elif defined(__ANDROID__)
    "/system/fonts/Roboto-Regular.ttf",
    "/system/fonts/Roboto-Medium.ttf",
    "/system/fonts/DroidSans.ttf",
#else
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
#endif
    nullptr,
};

ImFont* loadFont(float pixels) {
  for (int i = 0; kFonts[i]; i++) {
    if (!fileExists(kFonts[i])) continue;
    ImFontConfig cfg;
    cfg.OversampleH = 2;
    cfg.OversampleV = 2;
    cfg.PixelSnapH = true;
    if (ImFont* f = ImGui::GetIO().Fonts->AddFontFromFileTTF(kFonts[i], pixels, &cfg)) return f;
  }
  ImFontConfig cfg;
  cfg.SizePixels = pixels;
  return ImGui::GetIO().Fonts->AddFontDefault(&cfg);
}

void applyStyle() {
  ImGui::StyleColorsDark();
  ImGuiStyle& s = ImGui::GetStyle();
  s.WindowRounding = 0.0f;
  s.WindowBorderSize = 0.0f;
  s.ChildBorderSize = 0.0f;
  s.FrameRounding = S(6);
  s.GrabRounding = S(6);
  s.ScrollbarSize = S(12);
  s.ItemSpacing = ImVec2(S(10), S(10));
  s.FramePadding = ImVec2(S(12), S(10));
  s.WindowPadding = ImVec2(S(20), S(18));

  ImVec4* c = s.Colors;
  c[ImGuiCol_WindowBg] = ImVec4(kBackground[0], kBackground[1], kBackground[2], 1.00f);   // #14161A
  c[ImGuiCol_Text] = ImVec4(0.906f, 0.914f, 0.933f, 1.00f);       // #E7E9EE
  c[ImGuiCol_TextDisabled] = ImVec4(0.478f, 0.510f, 0.565f, 1.00f);  // #7A8290
  c[ImGuiCol_Separator] = ImVec4(0.149f, 0.165f, 0.196f, 1.00f);
  c[ImGuiCol_FrameBg] = ImVec4(0.133f, 0.149f, 0.180f, 1.00f);    // #22262E
  c[ImGuiCol_FrameBgHovered] = ImVec4(0.169f, 0.192f, 0.231f, 1.00f);
  c[ImGuiCol_FrameBgActive] = ImVec4(0.200f, 0.227f, 0.275f, 1.00f);
  c[ImGuiCol_Button] = ImVec4(0.149f, 0.165f, 0.200f, 1.00f);
  c[ImGuiCol_ButtonHovered] = ImVec4(0.184f, 0.208f, 0.255f, 1.00f);
  c[ImGuiCol_ButtonActive] = ImVec4(0.227f, 0.255f, 0.314f, 1.00f);
  c[ImGuiCol_SliderGrab] = ImVec4(1.000f, 0.690f, 0.125f, 1.00f);  // #FFB020
  c[ImGuiCol_SliderGrabActive] = ImVec4(1.000f, 0.760f, 0.300f, 1.00f);
  c[ImGuiCol_CheckMark] = ImVec4(1.000f, 0.690f, 0.125f, 1.00f);
}

const ImU32 kPadIdle = IM_COL32(38, 42, 51, 255);
const ImU32 kPadHover = IM_COL32(47, 53, 65, 255);
const ImU32 kPadPlaying = IM_COL32(255, 176, 32, 255);
const ImU32 kInk = IM_COL32(18, 20, 25, 255);
const ImU32 kEdge = IM_COL32(90, 96, 110, 255);
const ImU32 kMeterBg = IM_COL32(30, 33, 40, 255);
const ImU32 kMeterFill = IM_COL32(120, 220, 140, 255);
const ImU32 kMeterHold = IM_COL32(255, 176, 32, 255);
const ImU32 kText = IM_COL32(230, 233, 238, 255);
const ImU32 kTextDim = IM_COL32(122, 130, 144, 255);
const ImVec4 kErrorText(1.0f, 0.45f, 0.40f, 1.0f);   // the state line's and the error text's red

// A clip's own colour (`#rrggbb` in the set) at an alpha. Anything unreadable falls back to the accent, so a clip a
// person typed by hand can never make a pad invisible.
ImU32 hexColor(const std::string& text, int alpha) {
  unsigned r = 0x40, g = 0x46, b = 0x52;
  if (text.size() == 7 && text[0] == '#') {
    char* end = nullptr;
    const unsigned long v = std::strtoul(text.c_str() + 1, &end, 16);
    if (end && *end == '\0') {
      r = (v >> 16) & 0xFF;
      g = (v >> 8) & 0xFF;
      b = v & 0xFF;
    }
  }
  return IM_COL32(r, g, b, alpha);
}

// `text` cut to fit `maxWidth` in `font` at `size`, with an ellipsis when it did not fit.
std::string fit(const std::string& text, ImFont* font, float size, float maxWidth) {
  if (maxWidth <= 0.0f || font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str()).x <= maxWidth) return text;
  std::string cut = text;
  while (!cut.empty()) {
    cut.pop_back();
    const std::string tryIt = cut + "...";
    if (font->CalcTextSizeA(size, FLT_MAX, 0.0f, tryIt.c_str()).x <= maxWidth) return tryIt;
  }
  return std::string();
}

}  // namespace

void init(const Display& display) {
  if (ImGui::GetCurrentContext()) ImGui::DestroyContext();
  gDisplay = display;
  gUnits = display.unitsArePixels ? std::max(1.0f, display.d) : 1.0f;

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;   // no imgui.ini: the app has one fixed layout and leaves no files behind
  io.LogFilename = nullptr;
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
  if (display.touch) io.ConfigFlags |= ImGuiConfigFlags_IsTouchScreen;

  applyStyle();

  // Fonts at the display's pixel density, so text is crisp on a retina Mac and a 400+ dpi phone. The atlas is always
  // `points * d` device pixels, once: S() is already `points * d` where the window's coordinates are pixels, so the
  // two must not be multiplied together (review finding #1 — that asked for 15 d^2 px and drew text d times too big
  // on Windows and Android).
  const float density = std::max(1.0f, display.d);
  gFont = loadFont(15.0f * density);
  gBig = loadFont(27.0f * density);
  if (display.unitsArePixels) {
    io.FontGlobalScale = 1.0f;
  } else {
    // macOS: coordinates are points, the framebuffer is `d` times bigger, so the atlas is drawn at 1/d.
    io.FontGlobalScale = 1.0f / density;
  }
  io.FontDefault = gFont;
}

void shutdown() {
  if (ImGui::GetCurrentContext()) ImGui::DestroyContext();
  gFont = nullptr;
  gBig = nullptr;
}

// ---- Ui -------------------------------------------------------------------------------------------------------

Ui::Ui(HostCore& host, session::Set set, std::string setFolder)
    : host_(host), perform_(host, std::move(set)), setFolder_(std::move(setFolder)) {
  perform_.setFolder(setFolder_);   // the set's clips resolve their files against it, and load into the engine from it
  lastMeter_ = nowSeconds();
  bpm_ = perform_.bpm();
  note(perform_.playing() ? "grid: running" : "grid: press a pad or PLAY");
}

void Ui::note(const std::string& text) {
  log_.push_back(text.size() > 160 ? text.substr(0, 157) + "..." : text);
  if (log_.size() > 8) log_.erase(log_.begin(), log_.begin() + (long)(log_.size() - 8));
}

bool Ui::loadSet(const std::string& path, std::string* error) {
  std::string why;
  if (!perform_.loadSet(path, &why)) {
    error_ = why.empty() ? "the set did not load" : why;
    note("set: " + error_);
    if (error) *error = error_;
    return false;
  }
  // The set's own folder is what its stored audio paths are relative to; only a set that loaded may name it.
  setFolder_ = session::setFolderFor(path);
  fileCheckFor_.clear();   // the footer's file check ran against the old set's folder
  bpm_ = perform_.bpm();   // the tempo control shows the tempo the loaded set opened at
  error_.clear();
  const session::Set& loaded = perform_.set();
  char b[160];
  std::snprintf(b, sizeof b, "set: %s (%d tracks x %d scenes)", loaded.name.c_str(), loaded.trackCount(),
                loaded.sceneCount());
  note(b);
  if (error) error->clear();
  return true;
}

bool Ui::importSelected(const std::string& path, std::string* error) {
  auto fail = [&](const std::string& why) {
    error_ = why;
    note("import: " + why);
    if (error) *error = why;
    return false;
  };
  if (selectedTrack_ < 0 || selectedScene_ < 0) return fail("press a pad first; the import goes into the pad you pressed last");
  if (path.find_first_not_of(" \t") == std::string::npos) return fail("type a path to a file first");
  const session::Set& cur = perform_.set();
  const session::Cell cell = cur.cell(selectedTrack_, selectedScene_);
  if (cell.kind != session::CellKind::Clip) return fail("that pad holds no clip to import into");
  const session::Clip* clip = cur.clip(cell.clip);
  if (!clip) return fail("that clip is missing from the set");
  // The launcher reads the set on the audio thread, so the import happens on a copy and the performance adopts it:
  // the audio stops and starts again around the swap, exactly as loading a set does.
  session::Set copy = cur;
  copy.bpm = perform_.bpm();   // a tempo change since the load belongs to the performance, not to the import
  session::Clip* targetClip = copy.clip(cell.clip);
  if (!targetClip) return fail("that clip is missing from the set");
  std::string why;
  if (!session::importClipAudio(targetClip, setFolder_, path, &why)) {
    return fail(why.empty() ? "the file did not import" : why);
  }
  if (!perform_.setSet(copy, &why)) return fail(why.empty() ? "the imported set did not start" : why);
  bpm_ = perform_.bpm();
  error_.clear();
  fileCheckFor_.clear();   // the stored path may have changed; the footer re-checks it
  const session::Clip* now = perform_.set().clip(cell.clip);
  char b[192];
  std::snprintf(b, sizeof b, "imported '%s' - %lld frames at %d Hz", now ? now->name.c_str() : "?",
                now ? (long long)now->frames : 0, now ? now->rate : 0);
  note(b);
  if (error) error->clear();
  return true;
}

void Ui::handleLine(const std::string& line) {
  if (line.empty()) return;
  const std::string t = jsonString(line, "t");
  // The clock and the sequencer's position come ten times a second; the log is for the commands and the errors.
  if (t == "clock" || t == "pos" || t == "echo") return;
  note(line);
  if (t == "error") {
    const std::string message = jsonString(line, "message");
    error_ = message.empty() ? line : message;
  }
}

std::string Ui::send(const std::string& command) {
  const std::string reply = host_.handle(command);
  if (!reply.empty()) handleLine(reply);
  return reply;
}

void Ui::start() {
  std::string why;
  if (!perform_.play(&why)) {
    error_ = why.empty() ? "the audio did not start" : why;
    note("audio: " + error_);
    return;
  }
  error_.clear();
  if (tonePlaying_) toggleTone();   // a fresh engine has nothing playing: the tone button goes back to off
  char b[96];
  std::snprintf(b, sizeof b, "grid: running at %d Hz", host_.sampleRate());
  note(b);
}

void Ui::stopGrid() {
  perform_.stop();
  note("grid: stopped");
}

void Ui::toggleTone() {
  if (!host_.running()) start();
  if (!host_.running()) return;
  char b[96];
  if (tonePlaying_) {
    if (jsonString(send("{\"t\":\"test.stop\"}"), "t") != "error") tonePlaying_ = false;
  } else {
    std::snprintf(b, sizeof b, "{\"t\":\"test.play\",\"bpm\":%d}", (int)std::lround(bpm_));
    if (jsonString(send(b), "t") != "error") tonePlaying_ = true;
  }
}

void Ui::onHostStopped() {
  // The engine is gone (Android pauses the activity and stops the audio), so nothing is playing any more: a pad left
  // on STOP would send `test.stop` to a fresh engine and go on lying about it (review finding #6).
  tonePlaying_ = false;
  level_ = 0.0f;
  hold_ = 0.0f;
  perform_.hostStopped();
}

void Ui::setBpm(double bpm) {
  perform_.setBpm(bpm);
  bpm_ = perform_.bpm();
  if (!host_.running()) return;
  char b[96];
  std::snprintf(b, sizeof b, "{\"t\":\"bpm\",\"bpm\":%d}", (int)std::lround(bpm_));
  send(b);
}

void Ui::notePads() {
  // What the audio thread decided since the last frame: the launches, re-triggers and stops with the frame each one
  // lands on. This is the grid's honesty — a pad that lights up here is a frame the engine was told about (or will be,
  // once docs/DECISIONS.md item 19's pad start lands).
  perform::PadEvent events[16];
  const int n = perform_.drainPadEvents(events, 16);
  const session::Set& set = perform_.set();
  for (int i = 0; i < n; i++) {
    const perform::PadEvent& e = events[i];
    const std::string track =
        e.track >= 0 && e.track < set.trackCount() ? set.tracks[(size_t)e.track].name : std::string("track ?");
    char b[192];
    if (e.kind == session::Launcher::EventKind::Stop) {
      std::snprintf(b, sizeof b, "- %s @ %lld", track.c_str(), (long long)e.frame);
    } else {
      const session::Clip* clip = set.clip(e.clip);
      const char* mark = e.kind == session::Launcher::EventKind::Retrigger ? "~" : ">";
      std::snprintf(b, sizeof b, "%s %s / %s @ %lld", mark, track.c_str(), clip ? clip->name.c_str() : "?",
                    (long long)e.frame);
    }
    note(b);
  }
}

void Ui::pump() {
  const double now = nowSeconds();
  const double dt = std::min(0.25, std::max(0.0, now - lastMeter_));
  lastMeter_ = now;

  const float peak = host_.takePeak();
  const float decay = (float)std::exp(-dt * 5.0);
  level_ = std::max(peak, level_ * decay);
  hold_ = std::max(level_, hold_ - (float)dt * 0.35f);

  const std::string lines = host_.drain();
  size_t from = 0;
  while (from < lines.size()) {
    size_t end = lines.find('\n', from);
    if (end == std::string::npos) end = lines.size();
    handleLine(lines.substr(from, end - from));
    from = end + 1;
  }

  notePads();
}

void Ui::frame() {
  pump();

  // What the engine's pad pool refused (a clip with no file, a clip past its 256 pads): said once, in the log, where
  // the launch lines are. A launch on such a clip is refused at the press, so this is the same story, earlier.
  if (perform_.padError() != padErrorSaid_) {
    padErrorSaid_ = perform_.padError();
    if (!padErrorSaid_.empty()) note("pad: " + padErrorSaid_);
  }

  ImGuiIO& io = ImGui::GetIO();
  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(io.DisplaySize);
  ImGui::Begin("##thunder", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                   ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar |
                   ImGuiWindowFlags_NoScrollWithMouse);

  ImDrawList* dl = ImGui::GetWindowDrawList();
  const float width = ImGui::GetContentRegionAvail().x;
  const session::Set& set = perform_.set();
  const float bodySize = gFont->FontSize * io.FontGlobalScale;
  const float smallSize = bodySize * 0.82f;

  // ---- header
  {
    ImGui::PushFont(gBig);
    ImGui::TextUnformatted("THUNDER PERFORM");
    ImGui::PopFont();
    const std::string sub = std::string("a native clip launcher  ·  phase 1  ·  ") + gDisplay.platform +
                            "  ·  engine " + host_.options().enginePin;
    ImGui::TextDisabled("%s", sub.c_str());
    ImGui::Dummy(ImVec2(0, S(4)));
    ImGui::Separator();
    ImGui::Dummy(ImVec2(0, S(6)));
  }

  // ---- transport: PLAY/STOP, the position, the tone (a separate row: a phone is narrow)
  {
    const bool playing = perform_.playing();
    const float bh = S(46);
    ImGui::PushStyleColor(ImGuiCol_Button, playing ? ImVec4(1.0f, 0.69f, 0.125f, 1.0f) : ImVec4(0.149f, 0.165f, 0.200f, 1.0f));
    // The playing button is the accent, with dark ink on it; the stopped one is a plain button.
    ImGui::PushStyleColor(ImGuiCol_Text, playing ? ImVec4(0.07f, 0.08f, 0.10f, 1.0f)
                                                 : ImVec4(0.906f, 0.914f, 0.933f, 1.0f));
    if (ImGui::Button(playing ? "STOP" : "PLAY", ImVec2(S(104), bh))) {
      if (playing) stopGrid();
      else start();
    }
    ImGui::PopStyleColor(2);

    // The bar and the beat inside it, in 4/4: where a queued launch is counting down to.
    const double beat = perform_.beat();
    const int bar = (int)(beat / 4.0) + 1;
    const int inBar = (int)std::floor(beat - (double)(bar - 1) * 4.0) + 1;
    ImGui::SameLine();
    char pos[64];
    std::snprintf(pos, sizeof pos, "%d.%d", bar, inBar < 1 ? 1 : (inBar > 4 ? 4 : inBar));
    ImGui::AlignTextToFramePadding();
    ImGui::PushFont(gBig);
    ImGui::TextUnformatted(pos);
    ImGui::PopFont();

    // The engine's tone: the phase 0 proof that the audio path works, not a clip and not the grid.
    ImGui::SameLine(width - S(96));
    if (ImGui::Button(tonePlaying_ ? "TONE ON" : "TONE", ImVec2(S(96), bh))) toggleTone();
  }

  // ---- tempo
  {
    const float bh = S(44);
    const float bw = S(50);
    if (ImGui::Button("-", ImVec2(bw, bh))) setBpm(bpm_ - 1.0);
    ImGui::SameLine();
    int bpm = (int)std::lround(bpm_);
    // A slider the width of a desk is a slider nobody can aim at: it stops at 320 points and the rest of the row is
    // left empty until the mixer (phase 1's next slice) needs it.
    ImGui::SetNextItemWidth(std::max(S(120), std::min(S(320), width - 2.0f * (bw + ImGui::GetStyle().ItemSpacing.x))));
    if (ImGui::SliderInt("##bpm", &bpm, (int)session::kMinBpm, (int)session::kMaxBpm, "%d BPM")) setBpm((double)bpm);
    ImGui::SameLine();
    if (ImGui::Button("+", ImVec2(bw, bh))) setBpm(bpm_ + 1.0);
  }

  ImGui::Dummy(ImVec2(0, S(10)));

  // ---- the grid: a scene button per row, a pad per track, a stop button under each track
  {
    const int tracks = set.trackCount();
    const int scenes = set.sceneCount();
    const float gap = S(4);
    const float sceneW = std::min(S(112), std::max(S(38), width * 0.14f));
    const float cellW = std::max(S(44), (width - sceneW - gap * (float)(tracks - 1)) / (float)tracks);
    // The grid takes what is left after the meter, the state line and the log.
    const float reserve = S(238);   // the meter, the state lines, the import footer and the log
    const float room = std::max(S(120), ImGui::GetContentRegionAvail().y - reserve);
    const float cellH = std::min(S(78), std::max(S(38), room / (float)(scenes + 2) - gap));
    const float headerH = std::min(S(18), cellH * 0.42f);
    const float stopH = std::min(S(30), cellH * 0.5f);

    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float gridBottom = origin.y + headerH + gap + (float)scenes * (cellH + gap) + stopH;
    // The layout the pads are drawn at, kept for cellBox() (and so for a test or a controller's pointer). One set of
    // numbers: the loop below asks padOrigin() for every corner it draws.
    gridX_ = origin.x + sceneW + gap;
    gridY_ = origin.y + headerH + gap;
    padStepX_ = cellW + gap;
    padStepY_ = cellH + gap;
    padW_ = cellW;
    padH_ = cellH;
    gridTracks_ = tracks;
    gridScenes_ = scenes;

    // Track names, above the pads.
    for (int t = 0; t < tracks; t++) {
      const float x = origin.x + sceneW + gap + (float)t * (cellW + gap);
      const std::string name = fit(set.tracks[(size_t)t].name, gFont, smallSize, cellW);
      dl->AddText(gFont, smallSize, ImVec2(x, origin.y + (headerH - smallSize) * 0.5f), kTextDim, name.c_str());
    }

    // Scene buttons: the row's play button, with the scene's name when the column is wide enough.
    for (int s = 0; s < scenes; s++) {
      const ImVec2 p(origin.x, origin.y + headerH + gap + (float)s * (cellH + gap));
      const ImVec2 size(sceneW, cellH);
      ImGui::SetCursorScreenPos(p);
      ImGui::PushID(900 + s);
      ImGui::InvisibleButton("##scene", size);
      const bool launch = ImGui::IsItemActivated();
      const bool hovered = ImGui::IsItemHovered();
      ImGui::PopID();
      if (launch) perform_.launchScene(s);

      dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), hovered ? kPadHover : kPadIdle, S(7));
      // A play triangle, drawn rather than typed: the atlas is Latin text only.
      const float cy = p.y + size.y * 0.5f;
      const float tx = p.x + S(12), ty = size.y * 0.26f;
      dl->AddTriangleFilled(ImVec2(tx, cy - ty), ImVec2(tx, cy + ty), ImVec2(tx + ty * 1.7f, cy), kText);
      const float nameX = tx + ty * 1.7f + S(8);
      const std::string name = fit(set.scenes[(size_t)s].name, gFont, smallSize, p.x + size.x - nameX - S(6));
      if (!name.empty()) {
        dl->AddText(gFont, smallSize, ImVec2(nameX, cy - smallSize * 0.5f), kTextDim, name.c_str());
      }
    }

    // The pads.
    for (int s = 0; s < scenes; s++) {
      for (int t = 0; t < tracks; t++) {
        const ImVec2 p = padOrigin(t, s);
        const ImVec2 size(cellW, cellH);
        const session::Cell cell = set.cell(t, s);   // a copy: the set is not written while the audio runs

        ImGui::SetCursorScreenPos(p);
        ImGui::PushID(10000 + s * 64 + t);
        ImGui::InvisibleButton("##pad", size);
        const bool activated = ImGui::IsItemActivated();
        const bool deactivated = ImGui::IsItemDeactivated();
        const bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();
        if (activated) {   // the pad the footer's import goes into
          selectedTrack_ = t;
          selectedScene_ = s;
        }
        if (t == selectedTrack_ && s == selectedScene_)   // a white hairline: this is the pad the footer edits
          dl->AddRect(p, ImVec2(p.x + cellW, p.y + cellH), IM_COL32(231, 233, 238, 220), S(7), 0, S(2));

        const ImVec2 q(p.x + size.x, p.y + size.y);
        const float round = S(7);
        if (cell.kind == session::CellKind::Empty) {
          dl->AddRectFilled(p, q, hovered ? kPadIdle : kMeterBg, round);
          dl->AddRect(p, q, IM_COL32(70, 76, 90, 255), round);
          if (activated) note("that cell is empty");
          continue;
        }
        if (cell.kind == session::CellKind::Stop) {
          // A stop slot is not an empty one: it is a cell with a job, drawn as a square in a hollow box.
          dl->AddRectFilled(p, q, hovered ? kPadHover : kPadIdle, round);
          dl->AddRect(p, q, kEdge, round);
          const float side = std::min(size.x, size.y) * 0.28f;
          dl->AddRectFilled(ImVec2(p.x + (size.x - side) * 0.5f, p.y + (size.y - side) * 0.5f),
                            ImVec2(p.x + (size.x + side) * 0.5f, p.y + (size.y + side) * 0.5f), kText, S(2));
          if (activated) {
            if (perform_.stopTrack(t) < 0) note("the stop was refused");
          }
          continue;
        }

        const session::Clip* clip = set.clip(cell.clip);
        const ImU32 tint = hexColor(clip ? clip->color : std::string(), 255);
        const bool playing = perform_.playingClip(t) == cell.clip;
        const bool queued = perform_.trackQueued(t) && perform_.queuedClip(t) == cell.clip;

        ImU32 fill = kPadIdle;
        ImU32 ink = kText;
        if (playing) {
          fill = tint;
          ink = kInk;
        } else if (queued) {
          fill = hexColor(clip ? clip->color : std::string(), 70);
          ink = kText;
        } else if (hovered) {
          fill = kPadHover;
        }
        dl->AddRectFilled(p, q, fill, round);
        if (queued || playing) dl->AddRect(p, q, tint, round, 0, S(2));
        // The clip's colour, as a bar along the top: the pad is legible in a dark room without being a wall of colour.
        if (!playing) dl->AddRectFilled(ImVec2(p.x + S(8), p.y + S(7)), ImVec2(p.x + S(8) + S(22), p.y + S(7) + S(3)), tint, S(2));

        if (clip) {
          const std::string name = fit(clip->name, gFont, bodySize, size.x - S(16));
          dl->AddText(gFont, bodySize, ImVec2(p.x + (size.x - gFont->CalcTextSizeA(bodySize, FLT_MAX, 0.0f, name.c_str()).x) * 0.5f,
                                             p.y + (size.y - bodySize) * 0.5f),
                      ink, name.c_str());
        }

        if (activated) {
          std::string why;
          if (perform_.press(t, s, &why) < 0 && !why.empty()) note(why);
        }
        if (deactivated) perform_.release(t);   // a gate or a repeat stops at its next line; others ignore it
      }
    }

    // The stop row: one per track, under its column.
    for (int t = 0; t < tracks; t++) {
      const ImVec2 p(origin.x + sceneW + gap + (float)t * (cellW + gap),
                     origin.y + headerH + gap + (float)scenes * (cellH + gap));
      const ImVec2 size(cellW, stopH);
      const std::string label = "STOP##" + std::to_string(t);
      ImGui::SetCursorScreenPos(p);
      ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, S(6));
      if (ImGui::Button(label.c_str(), size)) {
        if (perform_.stopTrack(t) < 0) note("the stop was refused");
      }
      ImGui::PopStyleVar();
    }

    ImGui::SetCursorScreenPos(ImVec2(origin.x, gridBottom + S(10)));
  }

  // ---- the import footer: a path in, onto the pad picked last (decision 26: the stored file is re-checked here,
  // where a person can act on the answer, and nowhere on the audio path)
  {
    const session::Cell sel = (selectedTrack_ >= 0 && selectedScene_ >= 0) ? set.cell(selectedTrack_, selectedScene_)
                                                                         : session::Cell{};
    const session::Clip* target = sel.kind == session::CellKind::Clip ? set.clip(sel.clip) : nullptr;
    if (target) {
      ImGui::TextDisabled("import into");
      ImGui::SameLine();
      ImGui::TextUnformatted((set.tracks[(size_t)selectedTrack_].name + " / " + target->name).c_str());
    } else {
      ImGui::TextDisabled(selectedTrack_ < 0 ? "import: press a pad to choose the clip"
                                             : "import: that pad holds no clip");
    }
    if (target && !target->audio.empty()) {
      // The stored file's state, re-checked only when the selected clip (or its stored path) changes — never per
      // frame, and never on the audio thread. A missing file is said here, where the fix (pick it again) is one
      // button away; the set still opens and the pad still does what the set says.
      const std::string resolved = session::resolveSetPath(setFolder_, target->audio);
      if (fileCheckFor_ != resolved) {
        fileCheckFor_ = resolved;
        fileCheckState_ = fileExists(resolved.c_str()) ? 1 : 2;
      }
      if (fileCheckState_ == 1) {
        ImGui::TextDisabled("file: %s", target->audio.c_str());
      } else {
        ImGui::PushStyleColor(ImGuiCol_Text, kErrorText);
        ImGui::Text("file missing: %s", target->audio.c_str());
        ImGui::PopStyleColor();
      }
    } else if (target) {
      ImGui::TextDisabled("no file stored yet");
    }
    const float button = S(96);
    ImGui::SetNextItemWidth(std::max(S(120), width - button - ImGui::GetStyle().ItemSpacing.x));
    const bool entered = ImGui::InputTextWithHint("##importpath", "path to a .wav file", importPath_,
                                                  sizeof importPath_, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    ImGui::BeginDisabled(target == nullptr);
    const bool clicked = ImGui::Button("IMPORT", ImVec2(button, 0));
    ImGui::EndDisabled();
    if (entered || clicked) {
      std::string why;
      importSelected(importPath_, &why);   // the reason lands in error_, which the state block shows in red
    }
  }

  ImGui::Dummy(ImVec2(0, S(2)));

  // ---- output meter
  {
    const float h = S(12);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    dl->AddRectFilled(p, ImVec2(p.x + width, p.y + h), kMeterBg, S(4));
    const float frac = std::min(1.0f, std::max(0.0f, level_));
    if (frac > 0.001f) dl->AddRectFilled(p, ImVec2(p.x + width * frac, p.y + h), kMeterFill, S(4));
    const float holdX = p.x + width * std::min(1.0f, std::max(0.0f, hold_));
    dl->AddLine(ImVec2(holdX, p.y), ImVec2(holdX, p.y + h), kMeterHold, S(2));
    ImGui::Dummy(ImVec2(width, h));
  }

  // ---- state
  {
    if (!host_.running()) {
      ImGui::PushStyleColor(ImGuiCol_Text, kErrorText);
      ImGui::TextUnformatted("audio: not running");
      ImGui::PopStyleColor();
    } else {
      ImGui::TextDisabled("audio %d Hz  ·  block %d  ·  %llu frames", host_.sampleRate(), host_.blockFrames(),
                          (unsigned long long)host_.frames());
    }
    ImGui::TextDisabled("set %s  ·  %d tracks x %d scenes  ·  %d launches", set.name.c_str(), set.trackCount(),
                        set.sceneCount(), (int)perform_.padEventsApplied());
    if (!error_.empty()) {
      ImGui::PushStyleColor(ImGuiCol_Text, kErrorText);
      ImGui::TextWrapped("%s", error_.c_str());
      ImGui::PopStyleColor();
    }
  }

  ImGui::Dummy(ImVec2(0, S(4)));
  ImGui::Separator();
  ImGui::Dummy(ImVec2(0, S(4)));

  // ---- the log: the last commands, the last launches and the errors, newest last
  {
    ImGui::TextDisabled("events");
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.62f, 0.66f, 0.72f, 1.0f));
    if (log_.empty()) ImGui::TextUnformatted("(nothing yet)");
    for (const std::string& line : log_) {
      ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
      ImGui::TextUnformatted(line.c_str());
      ImGui::PopTextWrapPos();
    }
    ImGui::PopStyleColor();
  }

  ImGui::End();
}

ImVec2 Ui::padOrigin(int track, int scene) const {
  return ImVec2(gridX_ + (float)track * padStepX_, gridY_ + (float)scene * padStepY_);
}

Ui::CellBox Ui::cellBox(int track, int scene) const {
  CellBox box;
  if (track < 0 || scene < 0 || track >= gridTracks_ || scene >= gridScenes_ || padW_ <= 0.0f || padH_ <= 0.0f) {
    return box;
  }
  const ImVec2 p = padOrigin(track, scene);
  box.valid = true;
  box.min = p;
  box.max = ImVec2(p.x + padW_, p.y + padH_);
  return box;
}

}  // namespace ui
}  // namespace tp
