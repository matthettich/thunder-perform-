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
#include <cctype>

#include "host.h"
#include "imgui.h"
#include "audiofile.h"   // importClipAudio, resolveSetPath: the footer's one call and its stored-file check
#include "mixer.h"      // session::MixerState: the band's values, and the rules they answer with
#include "transport.h"   // tp::session::kMinBpm/kMaxBpm: the whole app's one tempo range
#include "tp_font_regular.h"   // embedded at build time (see cmake/embed_fonts.cmake)
#include "tp_font_bold.h"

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

// The IDM Pink & Green skin is set in JetBrains Mono on every platform, so the font travels with the app: the two
// TTFs are embedded in the binary (cmake/embed_fonts.cmake) and nothing is read from the filesystem at runtime. The
// atlas keeps our copies' ownership (FontDataOwnedByAtlas stays false), since they are static storage.
ImFont* loadFont(const unsigned char* data, unsigned int size, float pixels) {
  ImFontConfig cfg;
  cfg.OversampleH = 2;
  cfg.OversampleV = 2;
  cfg.PixelSnapH = true;
  cfg.FontDataOwnedByAtlas = false;
  return ImGui::GetIO().Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(data), static_cast<int>(size), pixels,
                                                     &cfg);
}

// The IDM Pink & Green skin, ported from Thunder Plus (thunder-plus/index.html, [data-skin="idmpg"], built on the
// shared "term" base and the IDM paper): paper #e9e8e3, panels #f2f1ec / #dddcd5, ink #141414, muted #505050, dim
// #bdbcb6; pink #ff2d8a is the accent (play, hot, alert) and green #1f9e5a the second accent (edit, bus). Everything
// square, 1px ink lines, flat fills — the skin has no radii, shadows, gradients or glows.
void applyStyle() {
  ImGui::StyleColorsLight();
  ImGuiStyle& s = ImGui::GetStyle();
  s.WindowRounding = 0.0f;
  s.ChildRounding = 0.0f;
  s.PopupRounding = 0.0f;
  s.GrabRounding = 0.0f;
  s.ScrollbarRounding = 0.0f;
  s.FrameRounding = 0.0f;
  s.WindowBorderSize = 0.0f;
  s.ChildBorderSize = S(1);
  s.PopupBorderSize = S(1);
  s.FrameBorderSize = S(1);
  s.ScrollbarSize = S(12);
  s.ItemSpacing = ImVec2(S(10), S(10));
  s.FramePadding = ImVec2(S(12), S(9));
  s.WindowPadding = ImVec2(S(20), S(18));

  ImVec4* c = s.Colors;
  c[ImGuiCol_WindowBg] = ImVec4(0.9137f, 0.9098f, 0.8902f, 1.00f);   // paper #E9E8E3
  c[ImGuiCol_ChildBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);               // bands draw their own fills
  c[ImGuiCol_PopupBg] = ImVec4(0.9490f, 0.9451f, 0.9255f, 1.00f);    // panel #F2F1EC
  c[ImGuiCol_Text] = ImVec4(0.0784f, 0.0784f, 0.0784f, 1.00f);       // ink #141414
  c[ImGuiCol_TextDisabled] = ImVec4(0.3137f, 0.3137f, 0.3137f, 1.00f);  // muted #505050
  c[ImGuiCol_Separator] = ImVec4(0.0784f, 0.0784f, 0.0784f, 1.00f);   // ink: the 1 px band rule
  c[ImGuiCol_Border] = ImVec4(0.0784f, 0.0784f, 0.0784f, 1.00f);      // ink
  c[ImGuiCol_FrameBg] = ImVec4(0.9490f, 0.9451f, 0.9255f, 1.00f);    // panel #F2F1EC
  c[ImGuiCol_FrameBgHovered] = ImVec4(0.867f, 0.863f, 0.835f, 1.00f); // panel2 #DDDCD5
  c[ImGuiCol_FrameBgActive] = ImVec4(0.820f, 0.815f, 0.788f, 1.00f);  // a deeper panel2
  c[ImGuiCol_Button] = ImVec4(0.9490f, 0.9451f, 0.9255f, 1.00f);     // panel
  c[ImGuiCol_ButtonHovered] = ImVec4(0.867f, 0.863f, 0.835f, 1.00f); // panel2
  c[ImGuiCol_ButtonActive] = ImVec4(0.831f, 0.820f, 0.792f, 1.00f);   // deeper panel2
  c[ImGuiCol_SliderGrab] = ImVec4(0.0784f, 0.0784f, 0.0784f, 1.00f);  // ink rectangle, per the skin's rails
  c[ImGuiCol_SliderGrabActive] = ImVec4(1.000f, 0.176f, 0.541f, 1.00f);   // pink #FF2D8A
  c[ImGuiCol_CheckMark] = ImVec4(0.0784f, 0.0784f, 0.0784f, 1.00f);   // ink tick on the inv panel
  c[ImGuiCol_Header] = ImVec4(0.867f, 0.863f, 0.835f, 1.00f);         // panel2
  c[ImGuiCol_HeaderHovered] = ImVec4(0.820f, 0.815f, 0.788f, 1.00f);
  c[ImGuiCol_HeaderActive] = ImVec4(0.0784f, 0.0784f, 0.0784f, 1.00f);// ink fill, the skin's "on"
  c[ImGuiCol_ScrollbarBg] = ImVec4(0.9137f, 0.9098f, 0.8902f, 1.00f); // paper
  c[ImGuiCol_ScrollbarGrab] = ImVec4(0.7412f, 0.7373f, 0.7140f, 1.00f);  // dim #BDBCB6
  c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.3137f, 0.3137f, 0.3137f, 1.00f);  // muted
  c[ImGuiCol_ScrollbarGrabActive] = ImVec4(0.0784f, 0.0784f, 0.0784f, 1.00f);   // ink
  c[ImGuiCol_ResizeGrip] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
  c[ImGuiCol_ResizeGripHovered] = ImVec4(1.0f, 0.176f, 0.541f, 0.60f);
  c[ImGuiCol_ResizeGripActive] = ImVec4(1.0f, 0.176f, 0.541f, 0.90f);
  c[ImGuiCol_NavHighlight] = ImVec4(1.0f, 0.176f, 0.541f, 1.0f);      // pink
  c[ImGuiCol_ModalWindowDimBg] = ImVec4(0.078f, 0.078f, 0.078f, 0.45f);
}

// The skin's palette as draw-list colours. Panel is the raised fill (paper is the window itself), ink the one line
// and text colour, dim the quiet hairline, pink the hot state (play, hot meter, selection, the caret).
const ImU32 kPanel = IM_COL32(0xF2, 0xF1, 0xEC, 255);
const ImU32 kPanel2 = IM_COL32(0xDD, 0xDC, 0xD5, 255);
const ImU32 kInk = IM_COL32(0x14, 0x14, 0x14, 255);
const ImU32 kMuted = IM_COL32(0x50, 0x50, 0x50, 255);
const ImU32 kDim = IM_COL32(0xBD, 0xBC, 0xB6, 255);
const ImU32 kPink = IM_COL32(0xFF, 0x2D, 0x8A, 255);
const ImU32 kGreen = IM_COL32(0x1F, 0x9E, 0x5A, 255);   // the skin's second accent: a bus/solo block (decision 27)
const ImU32 kInverse = IM_COL32(0xFF, 0xFF, 0xFF, 255);   // white type on a filled accent
const ImVec4 kInkV(0.0784f, 0.0784f, 0.0784f, 1.0f);   // ink as ImVec4, for text pushes

// An error line, the skin's way: a pink block and ink words (pink on paper is the skin's alert fill, but it is not
// readable as small type).
void errorLine(ImDrawList* dl, float width, const std::string& msg) {
  const float lh = ImGui::GetTextLineHeight();
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const float b = lh * 0.72f;
  dl->AddRectFilled(ImVec2(p.x, p.y + (lh - b) * 0.5f), ImVec2(p.x + b, p.y + (lh + b) * 0.5f), kPink);
  ImGui::Dummy(ImVec2(b + S(6), lh));
  ImGui::SameLine(0.0f, 0.0f);
  ImGui::PushStyleColor(ImGuiCol_Text, kInkV);
  ImGui::PushTextWrapPos(p.x + width);
  ImGui::TextUnformatted(msg.c_str());
  ImGui::PopTextWrapPos();
  ImGui::PopStyleColor();
}

// A clip's own colour (`#rrggbb` in the set) at an alpha. Anything unreadable falls back to the skin's dim tone, so
// a clip a person typed by hand can never make a pad invisible.
ImU32 hexColor(const std::string& text, int alpha) {
  unsigned r = 0xBD, g = 0xBC, b = 0xB6;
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

// The rectangle a widget was just drawn at, as a Box (Ui::Box): the frame's answer to "where is that control", with
// no arithmetic repeated anywhere.
Ui::Box rectOf(const ImVec2& min, const ImVec2& max) {
  Ui::Box box;
  box.valid = max.x > min.x && max.y > min.y;
  box.min = min;
  box.max = max;
  return box;
}

// A mixer button that shows an on state: the skin's pink for a kill (mute), its green for a bus (solo), a panel
// button when off, and ink type on the accent.
bool stateButton(const char* label, bool on, ImU32 onFill, ImU32 onText, const ImVec2& size) {
  const ImVec4 onColor = ImGui::ColorConvertU32ToFloat4(onFill);
  // A strip is one third of a column, which on the Fold's cover is about twenty points: the skin's wide button padding
  // would leave no room for the letter.
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(3), S(6)));
  ImGui::PushStyleColor(ImGuiCol_Button, on ? onColor : ImVec4(0.9490f, 0.9451f, 0.9255f, 1.0f));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, on ? onColor : ImVec4(0.867f, 0.863f, 0.835f, 1.0f));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, on ? onColor : ImVec4(0.820f, 0.815f, 0.788f, 1.0f));
  ImGui::PushStyleColor(ImGuiCol_Text, on ? ImGui::ColorConvertU32ToFloat4(onText) : kInkV);
  const bool pressed = ImGui::Button(label, size);
  ImGui::PopStyleColor(4);
  ImGui::PopStyleVar();
  return pressed;
}

// The crossfader's curve, as the skin's two letters (the skin is mono, so two letters fit a small button).
const char* curveShort(session::CrossfaderCurve curve) {
  switch (curve) {
    case session::CrossfaderCurve::Smooth: return "SM";
    case session::CrossfaderCurve::ConstantPower: return "CP";
    case session::CrossfaderCurve::Sharp: return "SH";
  }
  return "CP";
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
  gFont = loadFont(tp_font_jetbrains_mono_regular, tp_font_jetbrains_mono_regularSize, 15.0f * density);
  gBig = loadFont(tp_font_jetbrains_mono_bold, tp_font_jetbrains_mono_boldSize, 27.0f * density);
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
  setPath_ = path;   // SAVE writes back here without asking again (decision 28)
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
  // The faders live in Perform::mixer(), not in the launcher's copy of the set (decision 32), so the copy carries them
  // across the swap: an import must not put a fader back where it was when the set was opened.
  perform_.mixer().store(&copy);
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

void Ui::setFileChooser(FileChooser chooser, void* user) {
  chooser_ = chooser;
  chooserUser_ = user;
}

bool Ui::browseImport(std::string* error) {
  auto fail = [&](const std::string& why) {
    error_ = why;
    note("import: " + why);
    if (error) *error = why;
    return false;
  };
  if (!chooser_) return fail("this build has no file dialog; type a path instead");
  FileRequest request;
  request.purpose = FilePurpose::OpenAudio;
  request.title = "Import a clip's audio";
  request.folder = setFolder_;
  std::string path, why;
  if (!chooser_(chooserUser_, request, &path, &why)) {
    if (why.empty()) {   // the person closed the dialog: nothing happened, and nothing is wrong
      if (error) error->clear();
      return false;
    }
    return fail(why);
  }
  if (path.size() >= sizeof importPath_) return fail("that path is too long for the field");
  std::snprintf(importPath_, sizeof importPath_, "%s", path.c_str());
  return importSelected(path, error);
}

bool Ui::openSet(std::string* error) {
  auto fail = [&](const std::string& why) {
    error_ = why;
    note("set: " + why);
    if (error) *error = why;
    return false;
  };
  // Without a dialog there is no way to name a set the app was not started with, and saying so is better than an OPEN
  // button that does nothing.
  if (!chooser_) return fail("this build has no file dialog; open a set with --set first");
  FileRequest request;
  request.purpose = FilePurpose::OpenSet;
  request.title = "Open a set";
  request.folder = setFolder_;
  std::string path, why;
  if (!chooser_(chooserUser_, request, &path, &why)) {
    if (why.empty()) {   // cancelled: nothing was opened, and nothing is wrong
      if (error) error->clear();
      return false;
    }
    return fail(why);
  }
  if (path.empty()) return fail("the dialog named no file");
  // The same call a shell's --set makes: one way in, so a picked set and a named one behave the same (its refusals say
  // why, and the set that was open stays open).
  return loadSet(path, error);
}

bool Ui::save(std::string* error) {
  auto fail = [&](const std::string& why) {
    error_ = why;
    note("set: " + why);
    if (error) *error = why;
    return false;
  };
  std::string path = setPath_;
  if (path.empty()) {
    // A set that has no file yet: the shell's save dialog names one. Without a dialog there is nowhere to put it, and
    // saying so is better than writing into whatever folder the app happens to be started in.
    if (!chooser_) return fail("this build has no file dialog: open a set with --set first");
    FileRequest request;
    request.purpose = FilePurpose::SaveSet;
    request.title = "Save the set";
    request.suggested = "performance.tpset";
    request.folder = setFolder_;
    std::string why;
    if (!chooser_(chooserUser_, request, &path, &why)) {
      if (why.empty()) {   // cancelled: no file, no error
        if (error) error->clear();
        return false;
      }
      return fail(why);
    }
    if (path.empty()) return fail("the dialog named no file");
  }

  // A stored audio path is relative to the set's folder (decision 25), so a set saved into another folder takes its
  // files with it: each path that lived inside the old folder is written relative to the new one, and one that was
  // already absolute stays as it is (it names the same file wherever the set goes). Only a set with no file yet can
  // change folders — a save to a known file always writes next to its own media.
  const std::string folder = session::setFolderFor(path);
  if (folder != setFolder_) {
    session::Set copy = perform_.set();
    copy.bpm = perform_.bpm();
    perform_.mixer().store(&copy);   // the faders are the mixer's (decision 32): a swap without them would reset them
    if (!setFolder_.empty()) {
      for (session::Clip& clip : copy.clips) {
        if (clip.audio.empty()) continue;
        const std::string file = session::resolveSetPath(setFolder_, clip.audio);
        if (file == clip.audio) continue;
        clip.audio = session::setRelativePath(folder, file);
      }
    }
    // The launcher reads the set on the audio thread, so the re-based copy is adopted the same way an import is.
    std::string why;
    if (!perform_.setSet(copy, &why)) return fail(why.empty() ? "the set did not reopen next to its new file" : why);
    setFolder_ = folder;
    fileCheckFor_.clear();
  }

  std::string why;
  if (!perform_.saveSet(path, &why)) return fail(why.empty() ? "the set did not save" : why);
  setPath_ = path;
  bpm_ = perform_.bpm();
  error_.clear();
  note("set: saved " + path);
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

  // ---- header: the wordmark in the skin's mono, with its terminal caret in pink
  {
    ImGui::PushFont(gBig);
    ImGui::TextUnformatted("THUNDER PERFORM");
    const ImVec2 markEnd = ImGui::GetItemRectMax();
    const float caretH = (markEnd.y - ImGui::GetItemRectMin().y) * 0.78f;
    dl->AddRectFilled(ImVec2(markEnd.x + S(8), markEnd.y - caretH),
                      ImVec2(markEnd.x + S(8) + caretH * 0.62f, markEnd.y), kPink);
    ImGui::PopFont();
    std::string sub = std::string("A NATIVE CLIP LAUNCHER  ·  PHASE 1  ·  ") + gDisplay.platform +
                      "  ·  ENGINE " + host_.options().enginePin;
    for (char& ch : sub) ch = (char)std::toupper((unsigned char)ch);
    ImGui::TextDisabled("%s", sub.c_str());
    ImGui::Dummy(ImVec2(0, S(4)));
    ImGui::Separator();
    ImGui::Dummy(ImVec2(0, S(6)));
  }

  // ---- transport: PLAY/STOP, the position, the tone (a separate row: a phone is narrow)
  {
    const bool playing = perform_.playing();
    const float bh = S(46);
    ImGui::PushStyleColor(ImGuiCol_Button,
                          playing ? ImVec4(1.0f, 0.176f, 0.541f, 1.0f) : ImVec4(0.949f, 0.945f, 0.925f, 1.0f));
    // Playing is the skin's hot pink with ink on it; stopped is a panel button with an ink border.
    ImGui::PushStyleColor(ImGuiCol_Text, kInkV);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                          playing ? ImVec4(1.0f, 0.30f, 0.60f, 1.0f) : ImVec4(0.867f, 0.863f, 0.835f, 1.0f));
    if (ImGui::Button(playing ? "STOP" : "PLAY", ImVec2(S(104), bh))) {
      if (playing) stopGrid();
      else start();
    }
    ImGui::PopStyleColor(3);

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
    // The mixer band's rows are fixed heights, and the grid is sized before the band is drawn: measure the band here,
    // take it out of the grid's room, and the two cannot disagree about what fits.
    const float mixRowH = ImGui::GetFrameHeight();   // one slider
    const float mixBtnH = S(28);
    const float mixBandH = S(12) + 2.0f * (mixRowH + S(4)) + mixBtnH + S(10) + mixRowH;
    // The grid takes what is left after the mixer band, the meter, the state lines, the import footer and the log.
    const float reserve = S(268) + mixBandH + S(16);
    const float room = std::max(S(120), ImGui::GetContentRegionAvail().y - reserve);
    const float cellH = std::min(S(78), std::max(S(38), room / (float)(scenes + 2) - gap));
    const float headerH = std::min(S(18), cellH * 0.42f);
    // 22 points is the floor: a STOP button shorter than that clips its own label on a short window, and the stop row
    // is how a track is silenced with one finger.
    const float stopH = std::min(S(30), std::max(S(22), cellH * 0.5f));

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
      dl->AddText(gFont, smallSize, ImVec2(x, origin.y + (headerH - smallSize) * 0.5f), kMuted, name.c_str());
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

      dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), hovered ? kPanel2 : kPanel);
      dl->AddRect(p, ImVec2(p.x + size.x, p.y + size.y), kInk, 0.0f, 0, S(1));
      // A play triangle, drawn rather than typed: the atlas is Latin text only.
      const float cy = p.y + size.y * 0.5f;
      const float tx = p.x + S(12), ty = size.y * 0.26f;
      dl->AddTriangleFilled(ImVec2(tx, cy - ty), ImVec2(tx, cy + ty), ImVec2(tx + ty * 1.7f, cy), kInk);
      const float nameX = tx + ty * 1.7f + S(8);
      const std::string name = fit(set.scenes[(size_t)s].name, gFont, smallSize, p.x + size.x - nameX - S(6));
      if (!name.empty()) {
        dl->AddText(gFont, smallSize, ImVec2(nameX, cy - smallSize * 0.5f), kMuted, name.c_str());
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
        if (t == selectedTrack_ && s == selectedScene_)   // a pink hairline: this is the pad the footer edits
          dl->AddRect(p, ImVec2(p.x + cellW, p.y + cellH), kPink, 0.0f, 0, S(2));

        const ImVec2 q(p.x + size.x, p.y + size.y);
        if (cell.kind == session::CellKind::Empty) {
          if (hovered) dl->AddRectFilled(p, q, kPanel);
          dl->AddRect(p, q, kDim);
          if (activated) note("that cell is empty");
          continue;
        }
        if (cell.kind == session::CellKind::Stop) {
          // A stop slot is not an empty one: it is a cell with a job, drawn as a square in a hollow box.
          dl->AddRectFilled(p, q, hovered ? kPanel2 : kPanel);
          dl->AddRect(p, q, kInk);
          const float side = std::min(size.x, size.y) * 0.28f;
          dl->AddRectFilled(ImVec2(p.x + (size.x - side) * 0.5f, p.y + (size.y - side) * 0.5f),
                            ImVec2(p.x + (size.x + side) * 0.5f, p.y + (size.y + side) * 0.5f), kInk);
          if (activated) {
            if (perform_.stopTrack(t) < 0) note("the stop was refused");
          }
          continue;
        }

        const session::Clip* clip = set.clip(cell.clip);
        const ImU32 tint = hexColor(clip ? clip->color : std::string(), 255);
        const bool playing = perform_.playingClip(t) == cell.clip;
        const bool queued = perform_.trackQueued(t) && perform_.queuedClip(t) == cell.clip;

        // Playing is pink with ink type, queued is pink at a whisper, everything else is panel on paper; the clip's
        // colour is a top bar so the grid stays legible without a wall of colour.
        ImU32 fill = kPanel;
        ImU32 ink = kInk;
        if (playing) {
          fill = kPink;
          ink = kInk;
        } else if (queued) {
          fill = IM_COL32(0xFF, 0x2D, 0x8A, 64);
          ink = kInk;
        } else if (hovered) {
          fill = kPanel2;
        }
        dl->AddRectFilled(p, q, fill);
        dl->AddRect(p, q, kInk);
        if (!playing) dl->AddRectFilled(ImVec2(p.x + S(8), p.y + S(6)), ImVec2(p.x + S(8) + S(22), p.y + S(6) + S(4)), tint);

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
      if (ImGui::Button(label.c_str(), size)) {
        if (perform_.stopTrack(t) < 0) note("the stop was refused");
      }
    }

    // ---- the mixer band: a strip per track on the grid's columns, then the crossfader ---------------------------
    //
    // The values are Perform::mixer()'s (decision 32), not the set's: a fader is moved while the audio runs, and the
    // launcher reads the set on the audio thread. The set is written back on a save and on an import's swap.
    {
      for (auto& row : mixBox_) {
        for (Ui::Box& box : row) box = Ui::Box();
      }

      session::MixerState& mix = perform_.mixer();
      const float labelW = sceneW;
      const float volY = gridBottom + S(12);   // the labels sit beside their controls, so no row is spent on them
      const float panY = volY + mixRowH + S(4);
      const float btnY = panY + mixRowH + S(4);
      const float xfadeY = btnY + mixBtnH + S(10);
      const float spanW = (float)tracks * cellW + (float)(tracks - 1) * gap;
      const float left = origin.x + labelW + gap;

      dl->AddText(gFont, smallSize, ImVec2(origin.x, volY + (mixRowH - smallSize) * 0.5f), kMuted, "VOL");
      dl->AddText(gFont, smallSize, ImVec2(origin.x, panY + (mixRowH - smallSize) * 0.5f), kMuted, "PAN");
      dl->AddText(gFont, smallSize, ImVec2(origin.x, btnY + (mixBtnH - smallSize) * 0.5f), kMuted,
                  fit("MIX", gFont, smallSize, labelW).c_str());
      dl->AddText(gFont, smallSize, ImVec2(origin.x, xfadeY + (mixRowH - smallSize) * 0.5f), kMuted, "XFADE");

      // Each fader keeps a number beside it: a slider alone on a strip that narrow says nothing about where it sits,
      // and the skin has no numeric field. The number is drawn, not part of the slider, so the grab can never hide it.
      const float readoutW = S(30);
      const float sliderW = std::max(S(40), cellW - readoutW);
      char number[8];
      const float buttonW = (cellW - 2.0f * gap) / 3.0f;
      for (int t = 0; t < tracks; t++) {
        const float x = left + (float)t * (cellW + gap);
        ImGui::PushID(20000 + t);

        int volume = mix.volume(t);
        ImGui::SetCursorScreenPos(ImVec2(x, volY));
        ImGui::SetNextItemWidth(sliderW);
        if (ImGui::SliderInt("##volume", &volume, 0, 255, "")) mix.setVolume(t, volume);
        mixBox_[(int)MixControl::Volume][(size_t)t] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
        std::snprintf(number, sizeof number, "%d", mix.volume(t));
        dl->AddText(gFont, smallSize, ImVec2(x + sliderW + S(5), volY + (mixRowH - smallSize) * 0.5f), kInk, number);

        int pan = mix.pan(t);
        ImGui::SetCursorScreenPos(ImVec2(x, panY));
        ImGui::SetNextItemWidth(sliderW);
        if (ImGui::SliderInt("##pan", &pan, 0, 255, "")) mix.setPan(t, pan);
        mixBox_[(int)MixControl::Pan][(size_t)t] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
        std::snprintf(number, sizeof number, "%d", mix.pan(t));
        dl->AddText(gFont, smallSize, ImVec2(x + sliderW + S(5), panY + (mixRowH - smallSize) * 0.5f), kInk, number);

        // Mute is the skin's kill, so it is pink when it is on; solo is the green bus block decision 27 kept for the
        // mixer. Both are latching: a press is the whole gesture, unlike the grid's gate pads.
        ImGui::SetCursorScreenPos(ImVec2(x, btnY));
        if (stateButton("M", mix.mute(t), kPink, kInk, ImVec2(buttonW, mixBtnH))) {
          mix.setMute(t, !mix.mute(t));
          note(std::string("mix: ") + set.tracks[(size_t)t].name + (mix.mute(t) ? " muted" : " unmuted"));
        }
        mixBox_[(int)MixControl::Mute][(size_t)t] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());

        ImGui::SetCursorScreenPos(ImVec2(x + buttonW + gap, btnY));
        if (stateButton("S", mix.solo(t), kGreen, kInverse, ImVec2(buttonW, mixBtnH))) {
          mix.setSolo(t, !mix.solo(t));
          note(std::string("mix: ") + set.tracks[(size_t)t].name + (mix.solo(t) ? " solo" : " solo off"));
        }
        mixBox_[(int)MixControl::Solo][(size_t)t] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());

        // The crossfader side: off, A, B, and round again. One button, because three states is one press each way.
        const session::CrossfaderAssign side = mix.crossfaderAssign(t);
        const char* sideLabel = side == session::CrossfaderAssign::A ? "A"
                             : side == session::CrossfaderAssign::B ? "B"
                                                                   : "-";
        ImGui::SetCursorScreenPos(ImVec2(x + 2.0f * (buttonW + gap), btnY));
        if (stateButton(sideLabel, side != session::CrossfaderAssign::Off, kPanel2, kInk,
                        ImVec2(buttonW, mixBtnH))) {
          const session::CrossfaderAssign next = side == session::CrossfaderAssign::Off
                                                   ? session::CrossfaderAssign::A
                                               : side == session::CrossfaderAssign::A
                                                   ? session::CrossfaderAssign::B
                                                   : session::CrossfaderAssign::Off;
          mix.setCrossfaderAssign(t, next);
          note(std::string("mix: ") + set.tracks[(size_t)t].name + " crossfader " +
               session::crossfaderAssignName(next));
        }
        mixBox_[(int)MixControl::Assign][(size_t)t] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());

        ImGui::PopID();
      }

      // The crossfader, the whole band's: A on the left, B on the right, and its curve beside it. A track assigned
      // Off ignores it (MixerState::trackGain says so, in one place the engine can share).
      const float curveW = S(56);
      const float xfadeW = std::max(S(80), spanW - curveW - gap - readoutW);
      int milli = (int)std::lround(mix.crossfader() * (double)session::MixerState::kFaderSteps);
      ImGui::SetCursorScreenPos(ImVec2(left, xfadeY));
      ImGui::SetNextItemWidth(xfadeW);
      if (ImGui::SliderInt("##xfade", &milli, 0, session::MixerState::kFaderSteps, "")) {
        mix.setCrossfader((double)milli / (double)session::MixerState::kFaderSteps);
      }
      mixBox_[(int)MixControl::Crossfader][0] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
      std::snprintf(number, sizeof number, "%d%%", (int)std::lround(mix.crossfader() * 100.0));
      dl->AddText(gFont, smallSize, ImVec2(left + xfadeW + S(5), xfadeY + (mixRowH - smallSize) * 0.5f), kInk,
                  number);

      ImGui::SetCursorScreenPos(ImVec2(left + xfadeW + readoutW + gap, xfadeY));
      if (stateButton(curveShort(mix.crossfaderCurve()), false, kInk, kInk, ImVec2(curveW, mixRowH))) {
        const session::CrossfaderCurve next = mix.crossfaderCurve() == session::CrossfaderCurve::Smooth
                                                ? session::CrossfaderCurve::ConstantPower
                                            : mix.crossfaderCurve() == session::CrossfaderCurve::ConstantPower
                                                ? session::CrossfaderCurve::Sharp
                                                : session::CrossfaderCurve::Smooth;
        mix.setCrossfaderCurve(next);
        note(std::string("mix: crossfader curve ") + session::crossfaderCurveName(next));
      }
      mixBox_[(int)MixControl::Curve][0] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());

      ImGui::SetCursorScreenPos(ImVec2(origin.x, xfadeY + mixRowH + S(10)));
    }
  }

  // ---- the import footer: a path in, onto the pad picked last (decision 26: the stored file is re-checked here,
  // where a person can act on the answer, and nowhere on the audio path)
  {
    const session::Cell sel = (selectedTrack_ >= 0 && selectedScene_ >= 0) ? set.cell(selectedTrack_, selectedScene_)
                                                                         : session::Cell{};
    const session::Clip* target = sel.kind == session::CellKind::Clip ? set.clip(sel.clip) : nullptr;
    if (target) {
      ImGui::TextDisabled("IMPORT INTO");
      ImGui::SameLine();
      ImGui::TextUnformatted((set.tracks[(size_t)selectedTrack_].name + " / " + target->name).c_str());
    } else {
      ImGui::TextDisabled(selectedTrack_ < 0 ? "IMPORT: PRESS A PAD TO CHOOSE THE CLIP"
                                             : "IMPORT: THAT PAD HOLDS NO CLIP");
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
        errorLine(dl, width, "file missing: " + target->audio);
      }
    } else if (target) {
      ImGui::TextDisabled("no file stored yet");
    }
    const float button = S(96);
    // "..." and not "BROWSE": a shell that has a dialog spends 52 points here, which still leaves the field its 120 at
    // the Fold's 344-wide cover (content width 304: 136 + 52 + 96 + two gaps).
    const float browse = chooser_ ? S(52) : 0.0f;
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    ImGui::SetNextItemWidth(std::max(S(120), width - button - browse - gap * (chooser_ ? 2.0f : 1.0f)));
    const bool entered = ImGui::InputTextWithHint("##importpath", "path to an audio file", importPath_,
                                                  sizeof importPath_, ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (chooser_) {
      // The shell's native dialog (decision 28): choosing the file is the import, so the field is filled and the same
      // call the typed path makes runs immediately.
      if (ImGui::Button("...", ImVec2(browse, 0))) {
        std::string why;
        browseImport(&why);   // a refusal lands in error_, which the state block shows; a cancel says nothing
      }
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("browse for audio");
      ImGui::SameLine();
    }
    ImGui::BeginDisabled(target == nullptr);
    const bool clicked = ImGui::Button("IMPORT", ImVec2(button, 0));
    ImGui::EndDisabled();
    if (entered || clicked) {
      std::string why;
      importSelected(importPath_, &why);   // the reason lands in error_, which the state block shows in red
    }

    // ---- the set's own file: an import changes the open set only, so SAVE is what carries it across a restart, and
    // OPEN takes a .tpset from somewhere else (on the phone the picker copies it into the app's own storage, decision
    // 31). Both are the shell's dialog, so a build with none shows neither.
    {
      ImGui::Dummy(ImVec2(0, S(2)));
      const float open = S(72);
      ImGui::BeginDisabled(!chooser_);
      if (ImGui::Button("OPEN", ImVec2(open, 0))) {
        std::string why;
        openSet(&why);   // a refusal lands in error_; a cancelled dialog says nothing
      }
      ImGui::EndDisabled();
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("open a .tpset");
      ImGui::SameLine();
      ImGui::BeginDisabled(setPath_.empty() && !chooser_);
      if (ImGui::Button("SAVE", ImVec2(button, 0))) {
        std::string why;
        save(&why);   // a refusal lands in error_; a cancelled save dialog says nothing
      }
      saveBox_ = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
      ImGui::EndDisabled();
      ImGui::SameLine();
      const std::string shown = setPath_.empty() ? std::string("set: not saved yet") : "set: " + setPath_;
      const std::string clipped = fit(shown, gFont, smallSize, width - open - button - gap * 2.0f);
      ImGui::TextDisabled("%s", clipped.c_str());
    }
  }

  ImGui::Dummy(ImVec2(0, S(2)));

  // ---- output meter
  {
    const float h = S(12);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    dl->AddRectFilled(p, ImVec2(p.x + width, p.y + h), kPanel2);   // the rail
    const float frac = std::min(1.0f, std::max(0.0f, level_));
    if (frac > 0.001f)
      dl->AddRectFilled(p, ImVec2(p.x + width * frac, p.y + h), frac > 0.75f ? kPink : kInk);   // ink, pink when hot
    const float holdX = p.x + width * std::min(1.0f, std::max(0.0f, hold_));
    dl->AddLine(ImVec2(holdX, p.y), ImVec2(holdX, p.y + h), kPink, S(2));
    ImGui::Dummy(ImVec2(width, h));
  }

  // ---- state
  {
    if (!host_.running()) {
      errorLine(dl, width, "audio: not running");
    } else {
      ImGui::TextDisabled("audio %d Hz  ·  block %d  ·  %llu frames", host_.sampleRate(), host_.blockFrames(),
                          (unsigned long long)host_.frames());
    }
    char setLine[192];
    std::snprintf(setLine, sizeof setLine, "set %s  ·  %d tracks x %d scenes  ·  %d launches", set.name.c_str(),
                  set.trackCount(), set.sceneCount(), (int)perform_.padEventsApplied());
    ImGui::TextDisabled("%s", fit(setLine, gFont, bodySize, width).c_str());
    if (!error_.empty()) errorLine(dl, width, error_);
  }

  ImGui::Dummy(ImVec2(0, S(4)));
  ImGui::Separator();
  ImGui::Dummy(ImVec2(0, S(4)));

  // ---- the log: the last commands, the last launches and the errors, newest last
  {
    ImGui::TextDisabled("EVENTS");
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.3137f, 0.3137f, 0.3137f, 1.0f));   // muted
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

Ui::Box Ui::mixBox(int track, MixControl which) const {
  // The crossfader and its curve are the band's own: one box each, kept in the first column.
  const int column = which == MixControl::Crossfader || which == MixControl::Curve ? 0 : track;
  if (column < 0 || column >= gridTracks_ || column >= session::kMaxTracks) return Box();
  return mixBox_[(int)which][(size_t)column];
}

}  // namespace ui
}  // namespace tp
