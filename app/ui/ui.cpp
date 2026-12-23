// The app's interface, drawn in C++ with Dear ImGui (MIT) on every platform. See ui.h for the contract with the
// shells. Everything here is UI-thread only, and the host calls are the same JSON commands the headless harness
// sends (docs/CORE-BRIDGE.md), so there is exactly one way into the engine.
//
// Phase 1's window is the clip grid (docs/ARCHITECTURE.md, "The session in the host"): a press is
// `perform::Perform::press()`, and everything that lights up is the state the audio thread published. Nothing is
// drawn from a guess — a pad that says "queued" is a launch waiting on its boundary, and one that says "playing" is a
// track the scheduler says is running.
#include "ui.h"

#include "tempo.h"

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

// The FX page's four steps, in beats, left to right and top to bottom.
constexpr double kRepeatBeats[4] = {1.0, 0.5, 0.25, 0.125};
constexpr const char* kRepeatNames[4] = {"1/4", "1/8", "1/16", "1/32"};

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

// A new clip's colour, by track (the starter set's own four first).
const char* const kTrackColours[] = {"#ffb020", "#40d080", "#5aa8ff", "#ff70b0", "#b080ff", "#40d0d0", "#ff8050", "#a0c040"};

const char* modeShort(session::LaunchMode m) {
  switch (m) {
    case session::LaunchMode::Trigger: return "TRIGGER";
    case session::LaunchMode::Gate: return "GATE";
    case session::LaunchMode::Toggle: return "TOGGLE";
    case session::LaunchMode::Repeat: return "REPEAT";
  }
  return "TRIGGER";
}

const char* quantizeShort(session::Quantize q) {
  switch (q) {
    case session::Quantize::Inherit: return "SET";
    case session::Quantize::None: return "OFF";
    case session::Quantize::Sixteenth: return "1/16";
    case session::Quantize::Eighth: return "1/8";
    case session::Quantize::Quarter: return "1/4";
    case session::Quantize::Half: return "1/2";
    case session::Quantize::Bar1: return "1 BAR";
    case session::Quantize::Bar2: return "2 BARS";
    case session::Quantize::Bar4: return "4 BARS";
    case session::Quantize::Bar8: return "8 BARS";
  }
  return "OFF";
}

// A drop-down of launch quantizes. True when a person picked another one. A clip's list starts at SET (the set's own).
bool quantizeCombo(const char* id, const char* label, float width, bool withInherit, session::Quantize* q) {
  bool changed = false;
  ImGui::SetNextItemWidth(width);
  const std::string shown = std::string(label) + quantizeShort(*q);
  if (ImGui::BeginCombo(id, shown.c_str(), ImGuiComboFlags_NoArrowButton | ImGuiComboFlags_HeightLargest)) {
    for (int i = withInherit ? -1 : 0; i <= (int)session::Quantize::Bar8; i++) {
      const session::Quantize one = (session::Quantize)i;
      if (ImGui::Selectable(quantizeShort(one), one == *q)) {
        changed = one != *q;
        *q = one;
      }
    }
    ImGui::EndCombo();
  }
  return changed;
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

bool Ui::edit(const std::function<bool(session::Set*, std::string*)>& change, const char* what, std::string* error) {
  auto fail = [&](const std::string& why) {
    error_ = why;
    note(std::string(what) + ": " + why);
    if (error) *error = why;
    return false;
  };
  session::Set copy = perform_.set();
  std::string why;
  if (!change(&copy, &why)) return fail(why.empty() ? "nothing changed" : why);
  if (!perform_.editSet(copy, &why)) return fail(why.empty() ? "the edit was refused" : why);
  error_.clear();
  if (error) error->clear();
  return true;
}

bool Ui::importSelected(const std::string& path, std::string* error) {
  const int track = selectedTrack_, scene = selectedScene_;
  const bool done = edit([&](session::Set* set, std::string* why) {
    if (track < 0 || scene < 0) { *why = "press a pad first; the import goes into the pad you pressed last"; return false; }
    if (path.find_first_not_of(" \t") == std::string::npos) { *why = "type a path to a file first"; return false; }
    if (!set->inGrid(track, scene)) { *why = "that pad is no longer in the grid"; return false; }
    session::Cell cell = set->cell(track, scene);
    if (cell.kind == session::CellKind::Stop) { *why = "that pad is a stop; clear it first"; return false; }
    session::Clip clip;
    if (cell.kind == session::CellKind::Clip && set->clip(cell.clip)) clip = *set->clip(cell.clip);
    clip.bpm = 0.0;   // the old file's; the new one is listened to below
    clip.sync = false;
    clip.start = clip.end = 0;
    clip.warp.clear();
    const bool fresh = cell.kind != session::CellKind::Clip;
    if (!session::importClipAudio(&clip, setFolder_, path, why)) {
      if (why->empty()) *why = "the file did not import";
      return false;
    }
    if (!fresh) {
      *set->clip(cell.clip) = clip;
      return true;
    }
    // An empty cell takes a new clip, named after its file, in its track's colour.
    const size_t slash = path.find_last_of("/\\");
    const std::string file = slash == std::string::npos ? path : path.substr(slash + 1);
    clip.name = file.substr(0, file.find_last_of('.'));
    clip.color = kTrackColours[(size_t)track % (sizeof kTrackColours / sizeof kTrackColours[0])];
    cell.kind = session::CellKind::Clip;
    cell.clip = perform_.freeClip(*set);
    if (cell.clip >= perform::kEnginePads) { *why = "the set is full: 256 clips"; return false; }
    if ((size_t)cell.clip < set->clips.size()) set->clips[(size_t)cell.clip] = clip;
    else set->clips.push_back(clip);
    set->setCell(track, scene, cell);
    return true;
  }, "import", error);
  if (!done) return false;
  fileCheckFor_.clear();   // the stored path may have changed; the footer re-checks it
  const session::Clip* now = perform_.set().clip(perform_.set().clipAt(track, scene));
  detectTempo(perform_.set().clipAt(track, scene), true);
  char b[192];
  std::snprintf(b, sizeof b, "imported '%s' - %lld frames at %d Hz", now ? now->name.c_str() : "?",
                now ? (long long)now->frames : 0, now ? now->rate : 0);
  note(b);
  return true;
}

void Ui::detectTempo(int index, bool follow, bool trim, bool warp) {
  const session::Clip* clip = perform_.set().clip(index);
  if (!clip || clip->audio.empty()) return;
  Found job;
  job.clip = index;
  job.audio = clip->audio;
  job.follow = follow;
  job.trim = trim;
  job.warp = warp;
  const std::string path = session::resolveSetPath(setFolder_, clip->audio);
  detecting_++;
  std::thread([job, path, inbox = inbox_]() mutable {
    std::vector<float> left, right;
    session::AudioFileInfo info;
    std::string why;
    if (session::readAudioSamples(path, &left, &right, &info, &why)) {
      for (size_t i = 0; i < right.size() && i < left.size(); i++) left[i] = 0.5f * (left[i] + right[i]);
      const session::TempoAnalysis t = session::analyzeTempo(left.data(), (int64_t)left.size(), info.rate);
      // White noise scores about 0.1. A tempo that wanders scores low as one number, so WARP asks for less.
      if (t.confidence > (job.warp ? 0.2f : 0.3f)) {
        if (job.warp) job.beats = t.beatFrames;
        job.bpm = t.bpm;
        job.exact = t.exactLoop;
        job.downbeat = t.firstDownbeatFrame;
        job.loopBeats = t.loopBeats;
        job.rate = info.rate;
      }
    }
    std::lock_guard<std::mutex> hold(inbox->lock);
    inbox->found.push_back(job);
  }).detach();
}

void Ui::takeTempos() {
  std::vector<Found> found;
  {
    std::lock_guard<std::mutex> hold(inbox_->lock);
    found.swap(inbox_->found);
  }
  for (const Found& f : found) {
    if (f.clip < 0) {   // a picture, not a tempo
      peaks_[f.audio] = f.peaks;
      continue;
    }
    detecting_--;
    const session::Clip* clip = perform_.set().clip(f.clip);
    if (!clip || clip->audio != f.audio) continue;   // it has another file by now
    if (f.bpm <= 0.0) {
      note("tempo: none found in '" + clip->name + "'");
      continue;
    }
    edit([&](session::Set* set, std::string*) {
      session::Clip* c = set->clip(f.clip);
      c->warp.clear();   // one steady tempo, or the new markers
      c->bpm = f.bpm;
      if (f.warp) {
        for (int64_t at : f.beats)
          if (at >= 0 && at <= c->frames && c->warp.size() < session::Clip::kMaxWarp && (c->warp.empty() || at > c->warp.back().frame + 64))
            c->warp.push_back({at, (double)c->warp.size()});
        if (c->warp.size() < 2) c->warp.clear();
        if (!c->warp.empty()) {
          // Whole beats: of the part that was chosen, or whole bars from the first downbeat when it is all of the file.
          const bool all = c->start == 0 && c->end == 0;
          double from = std::max(c->warp.front().beat, std::round(c->beatAt((double)(all ? f.downbeat : c->start))));
          double to = std::round(c->beatAt((double)c->regionEnd()));
          if (all || to > c->warp.back().beat) to = std::min(to, c->warp.back().beat);
          if (all && to - from >= 4.0) to = from + std::floor((to - from) / 4.0) * 4.0;
          if (to <= from) from = c->warp.front().beat, to = c->warp.back().beat;
          c->setRegion((int64_t)std::llround(c->frameAt(from)), (int64_t)std::llround(c->frameAt(to)));
        }
        c->sync = c->keepPitch = true;
        return true;
      }
      if (f.follow && f.exact) c->sync = true;
      if (f.trim && !f.exact && f.loopBeats > 0) {
        c->setRegion(f.downbeat, f.downbeat + (int64_t)std::llround((double)f.loopBeats * 60.0 / f.bpm * (double)f.rate));
        c->sync = true;
      } else if (f.trim) {
        c->setRegion(0, 0);
      }
      return true;
    }, "tempo");
    char b[160];
    const session::Clip* heard = perform_.set().clip(f.clip);
    if (heard->warped())
      std::snprintf(b, sizeof b, "warp: '%s', %d beats, about %.2f BPM", heard->name.c_str(), (int)heard->warp.size(), heard->bpm);
    else
      std::snprintf(b, sizeof b, "tempo: '%s' is %.2f BPM", heard->name.c_str(), heard->bpm);
    note(b);
  }
}

bool Ui::setRegion(int64_t start, int64_t end, std::string* error) {
  const int index = perform_.set().clipAt(selectedTrack_, selectedScene_);
  return edit([&](session::Set* set, std::string* why) {
    session::Clip* c = set->clip(index);
    if (!c || c->frames <= 0) { *why = "pick a clip that has a file first"; return false; }
    c->setRegion(start, end);
    return true;
  }, "start / end", error);
}

void Ui::askPeaks(const std::string& audio) {
  if (audio.empty() || peaks_.count(audio)) return;
  peaks_[audio];   // asked for
  const std::string path = session::resolveSetPath(setFolder_, audio);
  std::thread([audio, path, inbox = inbox_] {
    Found picture;
    picture.audio = audio;
    std::vector<float> left, right;
    session::AudioFileInfo info;
    std::string why;
    if (session::readAudioSamples(path, &left, &right, &info, &why) && !left.empty()) {
      picture.peaks.assign((size_t)kPeaks * 2, 0.0f);
      const size_t n = left.size();
      for (size_t i = 0; i < n; i++) {
        const size_t k = (size_t)((unsigned long long)i * kPeaks / n) * 2;
        const float v = right.size() == n ? 0.5f * (left[i] + right[i]) : left[i];
        if (!std::isfinite(v)) continue;
        picture.peaks[k] = std::min(picture.peaks[k], v);
        picture.peaks[k + 1] = std::max(picture.peaks[k + 1], v);
      }
    }
    std::lock_guard<std::mutex> hold(inbox->lock);
    inbox->found.push_back(std::move(picture));
  }).detach();
}

void Ui::setWarp(bool on) {
  const int index = perform_.set().clipAt(selectedTrack_, selectedScene_);
  if (on) {
    if (!detecting()) detectTempo(index, false, false, true);
    return;
  }
  edit([&](session::Set* set, std::string* why) {
    session::Clip* c = set->clip(index);
    if (!c) { *why = "pick a clip that has a file first"; return false; }
    c->warp.clear();   // its average tempo stays
    return true;
  }, "warp");
}

void Ui::zoomWave(double by, double around) {
  const session::Clip* clip = perform_.set().clip(perform_.set().clipAt(selectedTrack_, selectedScene_));
  if (!clip || clip->frames <= 0 || !(by > 0.0)) return;
  const double all = (double)clip->frames, had = viewTo_ - viewFrom_;
  const double span = std::min(all, std::max(std::min(all, 2048.0), had / by));
  const double place = std::min(1.0, std::max(0.0, (around - viewFrom_) / std::max(1.0, had)));   // stays where it is on the screen
  viewFrom_ = std::min(all - span, std::max(0.0, around - place * span));
  viewTo_ = viewFrom_ + span;
}

void Ui::waveBand(float left, float top, float width, float height) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  const float gap = S(4);
  const float btnH = S(28);
  const float smallSize = ImGui::GetFontSize() * 0.82f;
  const ImVec2 a(left, top), b(left + width, top + height - 2.0f * (btnH + gap));
  waveBox_ = Box();
  dl->AddRect(a, b, kInk);
  const session::Clip* clip = perform_.set().clip(perform_.set().clipAt(selectedTrack_, selectedScene_));
  if (clip && (clip->audio.empty() || clip->frames <= 0)) clip = nullptr;
  if (!clip) {
    dl->AddText(gFont, smallSize, ImVec2(a.x + S(10), a.y + S(10)), kMuted, "EDIT: press a pad that has a file to see its wave");
  }
  const double frames = clip ? (double)clip->frames : 1.0;
  // A grid of its beats, counted from its start; the edges snap to it when the tempo is known.
  const double beat = clip && clip->bpm > 0.0 ? 60.0 / clip->bpm * (double)clip->rate : 0.0;
  if (clip) {
    askPeaks(clip->audio);
    const float w = b.x - a.x, mid = (a.y + b.y) * 0.5f, half = (b.y - a.y) * 0.5f - S(3);
    if (viewFor_ != clip->audio || viewTo_ > frames || viewTo_ <= viewFrom_) {
      viewFor_ = clip->audio;
      viewFrom_ = 0.0;
      viewTo_ = frames;
      focus_ = (double)clip->start;
    }
    const double span = viewTo_ - viewFrom_;
    auto xOf = [&](double frame) { return a.x + (float)((frame - viewFrom_) / span) * w; };
    auto frameOf = [&](float x) { return (int64_t)(viewFrom_ + (double)std::min(1.0f, std::max(0.0f, (x - a.x) / w)) * span); };
    const auto onBeat = [&](int64_t at) { return (int64_t)std::llround(clip->frameAt(std::round(clip->beatAt((double)at)))); };
    const float beatW = clip->warped() ? (float)(w * (double)clip->regionFrames() / span / std::max(1.0, clip->beats())) : 0.0f;

    ImGui::SetCursorScreenPos(a);
    ImGui::InvisibleButton("##wave", ImVec2(w, b.y - a.y));
    waveBox_ = rectOf(a, b);
    if (ImGui::IsItemActivated()) {   // the nearer edge comes to the finger
      const int64_t at = frameOf(ImGui::GetIO().MousePos.x);
      dragStart_ = clip->start;
      dragEnd_ = clip->regionEnd();
      focus_ = (double)at;
      dragFrom_ = (double)at;
      dragEdge_ = std::llabs(at - dragStart_) <= std::llabs(at - dragEnd_) ? 1 : 2;
      // Close in, or among markers, only what is under the finger is taken; anywhere else it moves the view.
      const float mx = ImGui::GetIO().MousePos.x;
      const float edge = std::fabs(mx - xOf((double)(dragEdge_ == 1 ? dragStart_ : dragEnd_)));
      float reach = edge;
      if (clip->warped() && beatW > S(10)) {
        for (size_t i = 0; i < clip->warp.size(); i++) {
          const float d = std::fabs(mx - xOf((double)clip->warp[i].frame));
          if (d < std::min(reach, S(14)) && d + S(1) < edge) {
            reach = d;
            dragEdge_ = 3;
            dragMark_ = (int)i;
            dragFrame_ = clip->warp[i].frame;
          }
        }
      }
      if (dragEdge_ != 3 && edge > S(18) && (clip->warped() || span < frames)) dragEdge_ = 4;
    }
    if (ImGui::IsItemHovered() && ImGui::GetIO().MouseWheel != 0.0f)
      zoomWave(std::pow(1.3, (double)ImGui::GetIO().MouseWheel), (double)frameOf(ImGui::GetIO().MousePos.x));
    if (dragEdge_ && ImGui::IsItemActive()) {
      int64_t at = frameOf(ImGui::GetIO().MousePos.x);
      if (dragEdge_ == 4) {
        const double by = dragFrom_ - (double)at, from = std::min(frames - span, std::max(0.0, viewFrom_ + by));
        viewFrom_ = from;
        viewTo_ = from + span;
      } else if (dragEdge_ == 3) {
        const std::vector<session::WarpMarker>& marks = clip->warp;
        if (dragMark_ < (int)marks.size()) {   // between its neighbours
          const int64_t low = dragMark_ > 0 ? marks[(size_t)dragMark_ - 1].frame + 256 : 0;
          const int64_t high = dragMark_ + 1 < (int)marks.size() ? marks[(size_t)dragMark_ + 1].frame - 256 : clip->frames;
          if (low <= high) dragFrame_ = std::min(high, std::max(low, at));
        }
      } else if (dragEdge_ == 1) {
        if (clip->warped() && !ImGui::GetIO().KeyShift) at = std::max<int64_t>(0, onBeat(at));
        dragStart_ = std::min(at, dragEnd_ - session::Clip::kMinRegion);
      } else {
        // The end lands on whole beats from the start; Shift, or an unknown tempo, leaves it free.
        if (clip->warped() && !ImGui::GetIO().KeyShift) {
          at = (int64_t)std::llround(clip->frameAt(clip->beatAt((double)dragStart_) + std::max(1.0, std::round(clip->beatAt((double)at) - clip->beatAt((double)dragStart_)))));
        } else if (beat > 0.0 && !ImGui::GetIO().KeyShift)
          at = dragStart_ + (int64_t)std::llround(std::max(1.0, std::round((double)(at - dragStart_) / beat)) * beat);
        dragEnd_ = std::max(std::min(at, clip->frames), dragStart_ + session::Clip::kMinRegion);
      }
    } else if (dragEdge_) {   // let go: applied once, because it rebuilds the clip's samples
      const int let = std::exchange(dragEdge_, 0);
      if (let == 3) {
        const int index = perform_.set().clipAt(selectedTrack_, selectedScene_), mark = dragMark_;
        if (mark < (int)clip->warp.size() && dragFrame_ != clip->warp[(size_t)mark].frame) {
          edit([&](session::Set* set, std::string*) {
            session::Clip* c = set->clip(index);
            // An edge on that beat goes with it.
            const int64_t was = c->warp[(size_t)mark].frame;
            const int64_t start = std::llabs(c->start - was) <= 1 ? dragFrame_ : c->start, end = std::llabs(c->regionEnd() - was) <= 1 ? dragFrame_ : c->regionEnd();
            c->warp[(size_t)mark].frame = dragFrame_;
            c->setRegion(start, end);
            return true;
          }, "warp");
          clip = perform_.set().clip(index);
          if (!clip) return;
        }
      } else if (let != 4 && (dragStart_ != clip->start || dragEnd_ != clip->regionEnd())) {
        setRegion(dragStart_, dragEnd_);
        clip = perform_.set().clip(perform_.set().clipAt(selectedTrack_, selectedScene_));
        if (!clip) return;
      }
    }
    const int64_t from = dragEdge_ ? dragStart_ : clip->start, to = dragEdge_ ? dragEnd_ : clip->regionEnd();

    const std::vector<float>& peaks = peaks_[clip->audio];
    dl->PushClipRect(a, b, true);
    const float x0 = xOf((double)from), x1 = xOf((double)to);
    dl->AddRectFilled(ImVec2(x0, a.y + 1.0f), ImVec2(x1, b.y - 1.0f), IM_COL32(255, 45, 135, 36));
    if (clip->warped() && beatW > S(3)) {   // its markers: the beats as they were played
      for (size_t i = 0; i < clip->warp.size(); i++) {
        const bool held = dragEdge_ == 3 && dragMark_ == (int)i;
        const float x = xOf((double)(held ? dragFrame_ : clip->warp[i].frame));
        if (x < a.x - S(4) || x > b.x + S(4)) continue;
        const bool bar = std::fmod(std::fabs(std::round(clip->warp[i].beat - clip->beatAt((double)clip->start))), 4.0) == 0.0;
        dl->AddLine(ImVec2(x, a.y), ImVec2(x, held || beatW > S(10) ? b.y : a.y + (bar ? S(12) : S(6))), held ? kPink : kGreen, held ? S(2) : S(1));
        if (beatW > S(10)) dl->AddTriangleFilled(ImVec2(x - S(4), a.y), ImVec2(x + S(4), a.y), ImVec2(x, a.y + S(7)), held ? kPink : kGreen);
      }
    } else if (beat > 0.0 && (double)(x1 - x0) / ((double)(to - from) / beat) > (double)S(3)) {
      int n = 0;
      for (double f = (double)from; f < (double)to; f += beat, n++)
        dl->AddLine(ImVec2(xOf(f), a.y), ImVec2(xOf(f), a.y + (n % 4 ? S(5) : S(12))), kMuted);
    }
    if (!peaks.empty()) {
      const int columns = std::max(1, (int)w);
      for (int x = 0; x < columns; x++) {
        const double each = span / frames * (double)kPeaks / (double)columns, first = viewFrom_ / frames * (double)kPeaks;
        const int k0 = std::min(kPeaks - 1, (int)(first + x * each)), k1 = std::min(kPeaks, std::max(k0 + 1, (int)(first + (x + 1) * each)));
        float lo = 0.0f, hi = 0.0f;
        for (int k = k0; k < k1; k++) {
          lo = std::min(lo, peaks[(size_t)k * 2]);
          hi = std::max(hi, peaks[(size_t)k * 2 + 1]);
        }
        const float px = a.x + (float)x + 0.5f;
        dl->AddLine(ImVec2(px, mid - std::min(1.0f, hi) * half - 0.5f), ImVec2(px, mid - std::max(-1.0f, lo) * half + 0.5f),
                    px >= x0 && px <= x1 ? kInk : kMuted);
      }
    } else {
      dl->AddText(gFont, smallSize, ImVec2(a.x + S(10), mid), kMuted, "reading the file...");
    }
    dl->AddRectFilled(ImVec2(x0 - S(1), a.y), ImVec2(x0 + S(2), b.y), kPink);
    dl->AddRectFilled(ImVec2(x1 - S(2), a.y), ImVec2(x1 + S(1), b.y), kPink);
    if (perform_.playingClip(selectedTrack_) == perform_.set().clipAt(selectedTrack_, selectedScene_)) {
      const double at = perform_.clipProgress(selectedTrack_);
      // In a warped clip it moves over the file as unevenly as that was played.
      const double place = clip->warped() ? clip->frameAt(clip->beatAt((double)from) + at * clip->beats()) : (double)from + at * (double)(to - from);
      if (at >= 0.0) dl->AddLine(ImVec2(xOf(place), a.y), ImVec2(xOf(place), b.y), kPink, S(2));
    }
    dl->PopClipRect();
  }

  // Finer than a finger: the start in hundredths of a second (the whole part moves with it), the end in beats.
  const float each = (width - 5.0f * gap) / 6.0f;
  const int64_t fine = clip ? std::max<int64_t>(1, clip->rate / 100) : 1;
  const int64_t step = beat > 0.0 ? (int64_t)std::llround(beat) : fine;
  ImGui::BeginDisabled(!clip);
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(2), S(2)));
  float x = left;
  auto button = [&](const char* label, const char* tip) {
    ImGui::SetCursorScreenPos(ImVec2(x, b.y + gap));
    x += each + gap;
    const bool hit = ImGui::Button(label, ImVec2(each, btnH));
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tip);
    return hit && clip;
  };
  const int64_t from = clip ? clip->start : 0, to = clip ? clip->regionEnd() : 0;
  const bool warped = clip && clip->warped();
  const auto beatsOn = [&](int64_t frame, double n) { return (int64_t)std::llround(clip->frameAt(clip->beatAt((double)frame) + n)); };
  if (warped) {   // by whole beats: that is what its edges are on
    if (button("< IN", "start a beat earlier") && beatsOn(from, -1.0) >= 0) setRegion(beatsOn(from, -1.0), beatsOn(to, -1.0));
    if (button("IN >", "start a beat later") && beatsOn(to, 1.0) <= clip->frames) setRegion(beatsOn(from, 1.0), beatsOn(to, 1.0));
    if (button("< OUT", "one beat shorter") && beatsOn(to, -1.0) > from) setRegion(from, beatsOn(to, -1.0));
    if (button("OUT >", "one beat longer") && beatsOn(to, 1.0) <= clip->frames) setRegion(from, beatsOn(to, 1.0));
  } else {
  if (button("< IN", "start a hundredth of a second earlier") && from > 0) setRegion(std::max<int64_t>(0, from - fine), to - std::min(from, fine));
  if (button("IN >", "start a hundredth of a second later")) setRegion(from + fine, to + fine);
  if (button("< OUT", "one beat shorter")) setRegion(from, std::max(from + session::Clip::kMinRegion, to - step));
  if (button("OUT >", "one beat longer")) setRegion(from, to + step);
  }
  if (button(detecting() ? "..." : "TRIM", "find the whole beats in the file and use those") && !detecting())
    detectTempo(perform_.set().clipAt(selectedTrack_, selectedScene_), false, true);
  if (button("ALL", "the whole file")) setRegion(0, 0);
  // The second row: warp, and how much of the file is shown.
  const float fifth = (width - 4.0f * gap) / 5.0f, row = b.y + gap + btnH + gap;
  ImGui::SetCursorScreenPos(ImVec2(left, row));
  if (stateButton(detecting() ? "..." : "WARP", warped, kGreen, kInverse, ImVec2(fifth, btnH)) && clip && !detecting()) setWarp(!warped);
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", warped ? "back to one steady tempo" : "find every beat and even them out, for a tempo that wanders");
  warpBox_ = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  static const char* const kView[4] = {"ZOOM -", "ZOOM +", "<", ">"};
  for (int i = 0; i < 4; i++) {
    ImGui::SetCursorScreenPos(ImVec2(left + (float)(i + 1) * (fifth + gap), row));
    if (!ImGui::Button(kView[i], ImVec2(fifth, btnH)) || !clip) continue;
    const double span = viewTo_ - viewFrom_;
    if (i < 2) {
      // About the place touched last, or the middle when that is out of sight.
      const double around = focus_ >= viewFrom_ && focus_ <= viewTo_ ? focus_ : 0.5 * (viewFrom_ + viewTo_);
      zoomWave(i == 0 ? 0.5 : 2.0, around);
    } else {
      viewFrom_ = std::min((double)clip->frames - span, std::max(0.0, viewFrom_ + (i == 2 ? -0.5 : 0.5) * span));
      viewTo_ = viewFrom_ + span;
    }
  }
  ImGui::PopStyleVar();
  ImGui::EndDisabled();
}

bool Ui::clearSelected(std::string* error) {
  const int track = selectedTrack_, scene = selectedScene_;
  const int clip = perform_.set().clipAt(track, scene);
  const bool playing = clip >= 0 && perform_.playingClip(track) == clip;
  const bool done = edit([&](session::Set* set, std::string* why) {
    if (!set->inGrid(track, scene)) { *why = "press a pad first"; return false; }
    set->setCell(track, scene, session::Cell());
    return true;
  }, "clear", error);
  if (done && playing) perform_.stopTrack(track);   // a cleared clip does not play on with no pad to show it
  return done;
}

bool Ui::resizeGrid(int tracks, int scenes, std::string* error) {
  return edit([&](session::Set* set, std::string* why) {
    if (tracks < 1 || tracks > session::kMaxTracks) { *why = "a set has 1 to 32 tracks"; return false; }
    if (scenes < 1 || scenes > session::kMaxScenes) { *why = "a set has 1 to 256 scenes"; return false; }
    // Taking one away must not take clips with it unseen.
    for (int t = 0; t < set->trackCount(); t++)
      for (int s = 0; s < set->sceneCount(); s++)
        if ((t >= tracks || s >= scenes) && set->cell(t, s).kind == session::CellKind::Clip) {
          *why = t >= tracks ? "the last track still has clips; clear them first" : "the last scene still has clips; clear them first";
          return false;
        }
    set->resizeGrid(tracks, scenes);
    return true;
  }, "grid", error);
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

bool Ui::filePicked(FilePurpose purpose, const std::string& path, const std::string& why) {
  if (!why.empty() || path.empty()) {
    if (why.empty()) return false;   // the person backed out
    error_ = why;
    note((purpose == FilePurpose::OpenAudio ? "import: " : "set: ") + why);
    return false;
  }
  return purpose == FilePurpose::OpenAudio ? importSelected(path) : loadSet(path);
}

bool Ui::restore(const std::string& autosaved, const std::string& path, std::string* error) {
  if (!loadSet(autosaved, error)) return false;
  setPath_ = path;
  return true;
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
    if (!setFolder_.empty()) {
      for (session::Clip& clip : copy.clips) {
        if (clip.audio.empty()) continue;
        const std::string file = session::resolveSetPath(setFolder_, clip.audio);
        if (file == clip.audio) continue;
        clip.audio = session::setRelativePath(folder, file);
      }
    }
    // An edit like any other: the same files under other names, so what plays goes on.
    std::string why;
    if (!perform_.moveTo(copy, folder, &why)) return fail(why.empty() ? "the set did not reopen next to its new file" : why);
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
    if (e.kind == session::Launcher::EventKind::Resync) continue;   // the same clip, still playing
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
  perform_.collect();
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
  takeTempos();
}

void Ui::frame() {
  pump();

  // What the engine's pad pool refused (a clip with no file, a clip past its 256 pads): said once, in the log, where
  // the launch lines are. A launch on such a clip is refused at the press, so this is the same story, earlier.
  if (perform_.padError() != padErrorSaid_) {
    padErrorSaid_ = perform_.padError();
    if (!padErrorSaid_.empty()) note("pad: " + padErrorSaid_);
  }
  if (const std::string why = perform_.takeCueError(); !why.empty()) note("cue: " + why);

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

    // The engine's test tone: it proves the audio path with no clip and no grid. A narrow window has no room for it.
    if (width > S(500)) {
      ImGui::SameLine(width - S(96));
      if (ImGui::Button(tonePlaying_ ? "TONE ON" : "TONE", ImVec2(S(96), bh))) toggleTone();
    }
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

    // TAP, the two nudges (held: a little slower, a little faster, to slide against another player) and the set's launch
    // quantize. Beside the tempo where there is room, under it on a phone's cover.
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    const bool wide = width > S(980);
    if (wide) ImGui::SameLine(0.0f, S(24));
    const float each = wide ? S(76) : (width - 3.0f * gap) / 4.0f;
    if (ImGui::Button("TAP", ImVec2(each, bh))) {
      if (perform_.tapTempo(nowSeconds()) > 0.0) bpm_ = perform_.bpm();
    }
    ImGui::SameLine();
    ImGui::Button("<<", ImVec2(each, bh));
    const bool slower = ImGui::IsItemActive();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("hold: a little slower");
    ImGui::SameLine();
    ImGui::Button(">>", ImVec2(each, bh));
    const bool faster = ImGui::IsItemActive();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("hold: a little faster");
    perform_.setNudge(slower ? 0.96 : faster ? 1.04 : 1.0);
    ImGui::SameLine();
    session::Quantize q = set.quantize;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(8), (bh - ImGui::GetFontSize()) * 0.5f));
    if (quantizeCombo("##setq", wide ? "LAUNCH " : "", wide ? S(150) : each, false, &q))
      edit([&](session::Set* s, std::string*) { s->quantize = q; return true; }, "quantize");
    ImGui::PopStyleVar();
  }

  ImGui::Dummy(ImVec2(0, S(10)));

  // ---- the grid: a scene button per row, a pad per track, a stop button under each track
  {
    const int tracks = set.trackCount();
    const int scenes = set.sceneCount();
    const float gap = S(4);
    const float sceneW = std::min(S(112), std::max(S(38), width * 0.14f));
    const float cellW = std::max(S(44), (width - sceneW - gap * (float)tracks) / (float)tracks);
    // The mixer band's rows are fixed heights, and the grid is sized before the band is drawn: measure the band here,
    // take it out of the grid's room, and the two cannot disagree about what fits.
    const float mixRowH = ImGui::GetFrameHeight();   // one slider
    const float mixBtnH = S(28);
    const float mixBandH = S(12) + 2.0f * (mixRowH + S(4)) + mixBtnH + S(10) + mixRowH;
    // The grid takes what is left after the mixer band, the meter, the state lines, the import footer and the log.
    const float reserve = (width > S(760) ? S(300) : S(gDisplay.touch ? 286 : 325)) + mixBandH + S(16);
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
    stopY_ = origin.y + headerH + gap + (float)scenes * (cellH + gap);
    stopH_ = stopH;
    sceneX_ = origin.x;
    sceneW_ = sceneW;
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
        bool activated = ImGui::IsItemActivated() && !editing_;
        const bool hovered = ImGui::IsItemHovered();
        // EDIT, or the right mouse button: choose the pad for the panel below without launching it.
        const bool chosen = (editing_ && ImGui::IsItemActivated()) || (hovered && ImGui::IsMouseClicked(1));
        ImGui::PopID();
        if (activated || chosen) {   // the pad the footer's import goes into
          selectedTrack_ = t;
          selectedScene_ = s;
        }
        const ImVec2 q(p.x + size.x, p.y + size.y);
        if (cueing_ && activated) {
          cuePad(t, s);
          activated = false;   // the room hears nothing of it
        }
        if (cell.kind == session::CellKind::Empty) {
          if (hovered) dl->AddRectFilled(p, q, kPanel);
          dl->AddRect(p, q, kDim);
          if (t == selectedTrack_ && s == selectedScene_) dl->AddRect(p, q, kPink, 0.0f, 0, S(2));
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
        if (playing) {   // how far through the clip it is
          const double at = perform_.clipProgress(t);
          if (at >= 0.0) dl->AddRectFilled(ImVec2(p.x, q.y - S(5)), ImVec2(p.x + size.x * (float)at, q.y), kInk);
        }
        if (t == selectedTrack_ && s == selectedScene_)
          dl->AddRect(ImVec2(p.x + S(2), p.y + S(2)), ImVec2(q.x - S(2), q.y - S(2)), playing ? kInk : kPink, 0.0f, 0, S(2));
        if (!playing) dl->AddRectFilled(ImVec2(p.x + S(8), p.y + S(6)), ImVec2(p.x + S(8) + S(22), p.y + S(6) + S(4)), tint);

        if (clip) {
          const std::string name = fit(clip->name, gFont, bodySize, size.x - S(16));
          dl->AddText(gFont, bodySize, ImVec2(p.x + (size.x - gFont->CalcTextSizeA(bodySize, FLT_MAX, 0.0f, name.c_str()).x) * 0.5f,
                                             p.y + (size.y - bodySize) * 0.5f),
                      ink, name.c_str());
        }

        if (cell.clip == perform_.cuedClip()) {   // in the headphones
          dl->AddRect(ImVec2(p.x + S(2), p.y + S(2)), ImVec2(q.x - S(2), q.y - S(2)), kGreen, 0.0f, 0, S(3));
          dl->AddText(gFont, smallSize, ImVec2(p.x + S(8), q.y - S(8) - smallSize), kInk, "CUE");
        }

        if (activated) {
          std::string why;
          if (perform_.press(t, s, &why) < 0 && !why.empty()) note(why);
          mousePad_ = t;
          mouseClip_ = cell.clip;
        }
      }
    }

    // The corner under the scenes: EDIT turns the pads into a way to choose one, without launching it.
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(2), S(2)));
    ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y + headerH + gap + (float)scenes * (cellH + gap)));
    if (stateButton("EDIT", editing_, kInk, kInverse, ImVec2(sceneW, stopH))) {
      editing_ = !editing_;
      if (editing_) setCueing(false);
    }
    editBox_ = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());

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
    ImGui::PopStyleVar();

    // ---- the mixer band: a strip per track on the grid's columns, then the crossfader ---------------------------
    //
    // The values are Perform::mixer()'s (decision 32), not the set's: a fader is moved while the audio runs, and the
    // launcher reads the set on the audio thread. The set is written back on a save and on an import's swap.
    // With EDIT on, the picked clip's wave takes its place: a phone has room for one of the two.
    for (double& held : mouseRepeat_) held = 0.0;
    for (auto& row : mixBox_) {
      for (Ui::Box& box : row) box = Ui::Box();
    }
    if (editing_) {
      waveBand(origin.x, gridBottom + S(12), width, mixBandH - S(12));
      ImGui::SetCursorScreenPos(ImVec2(origin.x, gridBottom + mixBandH + S(10)));
    } else {
      dragEdge_ = 0;

      waveBox_ = Box();
      session::MixerState& mix = perform_.mixer();
      const float labelW = sceneW;
      const float volY = gridBottom + S(12);   // the labels sit beside their controls, so no row is spent on them
      const float panY = volY + mixRowH + S(4);
      const float btnY = panY + mixRowH + S(4);
      const float xfadeY = btnY + mixBtnH + S(10);
      const float spanW = (float)tracks * cellW + (float)(tracks - 1) * gap;
      const float left = origin.x + labelW + gap;

      // The band's three pages, one tab a row.
      const char* const kTabs[3] = {"MIX", "EQ", mixPage_ == 2 ? "FX 1" : mixPage_ == 3 ? "FX 2" : "FX"};
      static const char* const kTabHelp[3] = {"volume, pan, mute, solo and crossfader side", "low, mid, high and a filter",
                                              "beat repeat; press again for delay and reverb"};
      const float tabY[3] = {volY, panY, btnY};
      ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(2), S(2)));
      for (int i = 0; i < 3; i++) {
        ImGui::SetCursorScreenPos(ImVec2(origin.x, tabY[i]));
        if (stateButton((std::string(kTabs[i]) + "##tab" + std::to_string(i)).c_str(), std::min(mixPage_, 2) == i, kInk, kInverse, ImVec2(labelW, i == 2 ? mixBtnH : mixRowH))) pressTab(i);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", kTabHelp[i]);
        mixBox_[(int)MixControl::Page][i] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
      }
      ImGui::PopStyleVar();
      ImGui::SetCursorScreenPos(ImVec2(origin.x, xfadeY));
      if (stateButton("CUE", cueing_, kGreen, kInverse, ImVec2(labelW, mixRowH))) setCueing(!cueing_);
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("press pads to hear them in the headphones only");
      cueBox_ = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());

      // Each fader keeps a number beside it: a slider alone on a strip that narrow says nothing about where it sits,
      // and the skin has no numeric field. The number is drawn, not part of the slider, so the grab can never hide it.
      const float readoutW = S(30);
      const float sliderW = std::max(S(40), cellW - readoutW);
      char number[16];
      const float buttonW = (cellW - 2.0f * gap) / 3.0f;
      for (int t = 0; t < tracks; t++) {
        const float x = left + (float)t * (cellW + gap);
        ImGui::PushID(20000 + t);

        if (mixPage_ == 2) {
          // Beat repeat: four steps to a track. A finger holds one, and may slide to another without letting go.
          ImGui::SetCursorScreenPos(ImVec2(x, volY));
          ImGui::InvisibleButton("##repeat", ImVec2(cellW, btnY + mixBtnH - volY));
          mixBox_[(int)MixControl::Repeat][(size_t)t] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
          if (ImGui::IsItemActive()) mouseRepeat_[t] = repeatAt(t, ImGui::GetIO().MousePos.x, ImGui::GetIO().MousePos.y);
          const double held = mouseRepeat_[t] > 0.0 ? mouseRepeat_[t] : perform_.repeat(t);
          const float w = (cellW - gap) * 0.5f, h = (btnY + mixBtnH - volY - gap) * 0.5f;
          for (int k = 0; k < 4; k++) {
            const ImVec2 a(x + (float)(k % 2) * (w + gap), volY + (float)(k / 2) * (h + gap)), b(a.x + w, a.y + h);
            const bool on = held == kRepeatBeats[k];
            dl->AddRectFilled(a, b, on ? kPink : kPanel);
            dl->AddRect(a, b, kInk, 0.0f, 0, S(1));
            const char* label = w < S(48) ? kRepeatNames[k] + 2 : kRepeatNames[k];   // "16" where "1/16" does not fit
            const ImVec2 size = gFont->CalcTextSizeA(bodySize, FLT_MAX, 0.0f, label);
            dl->AddText(gFont, bodySize, ImVec2((a.x + b.x - size.x) * 0.5f, (a.y + b.y - size.y) * 0.5f), kInk, label);
          }
          ImGui::PopID();
          continue;
        }

        if (mixPage_ == 3) {
          // Delay and reverb: how much of each is added. Under them the delay's time, in the set's own beats.
          for (int k = 0; k < 2; k++) {
            ImGui::PushID(k);
            int v = mix.send(t, k);
            ImGui::SetCursorScreenPos(ImVec2(x, k == 0 ? volY : panY));
            ImGui::SetNextItemWidth(cellW);
            if (ImGui::SliderInt("##send", &v, 0, 255, "")) mix.setSend(t, k, v);
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) mix.setSend(t, k, 0);
            const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
            mixBox_[(int)MixControl::Delay + k][(size_t)t] = rectOf(a, b);
            const char* const label = k == 0 ? "DLY" : "REV";
            const float w = gFont->CalcTextSizeA(smallSize, FLT_MAX, 0.0f, label).x;
            // At the end the knob is not at, so it never covers it.
            dl->AddText(gFont, smallSize, ImVec2(v < 128 ? b.x - S(5) - w : a.x + S(5), (a.y + b.y - smallSize) * 0.5f), kMuted, label);
            ImGui::PopID();
          }
          static const char* const kEchoNames[4] = {"1/4", "1/8.", "1/8", "1/16"};
          ImGui::SetCursorScreenPos(ImVec2(x, btnY));
          if (stateButton(kEchoNames[mix.echo(t)], false, kInk, kInk, ImVec2(cellW, mixBtnH))) mix.setEcho(t, (mix.echo(t) + 1) % 4);
          if (ImGui::IsItemHovered()) ImGui::SetTooltip("the delay's time");
          mixBox_[(int)MixControl::Echo][(size_t)t] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
          ImGui::PopID();
          continue;
        }

        if (mixPage_ == 1) {
          // Low, mid, high: up is flat, down is gone. A double click puts one back. Then the filter: the middle is off,
          // left closes a low-pass, right opens a high-pass.
          const float bandW = (cellW - 2.0f * gap) / 3.0f;
          for (int b = 0; b < 3; b++) {
            ImGui::PushID(b);
            int v = mix.eq(t, b);
            ImGui::SetCursorScreenPos(ImVec2(x + (float)b * (bandW + gap), volY));
            if (ImGui::VSliderInt("##eq", ImVec2(bandW, panY + mixRowH - volY), &v, 0, 255, "")) mix.setEq(t, b, v);
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) mix.setEq(t, b, 255);
            mixBox_[(int)MixControl::Low + b][(size_t)t] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
            ImGui::PopID();
          }
          int f = mix.filter(t);
          ImGui::SetCursorScreenPos(ImVec2(x, btnY));
          ImGui::SetNextItemWidth(cellW);
          ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(4), (mixBtnH - ImGui::GetFontSize()) * 0.5f));
          if (ImGui::SliderInt("##filter", &f, -1000, 1000, "")) mix.setFilter(t, std::abs(f) < 60 ? 0 : f);   // a notch at off
          if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) mix.setFilter(t, 0);
          ImGui::PopStyleVar();
          mixBox_[(int)MixControl::Filter][(size_t)t] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
          ImGui::PopID();
          continue;
        }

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
        const int side100 = std::min(100, std::max(-100, (int)std::lround((double)(mix.pan(t) - 128) * 100.0 / 128.0)));
        if (side100 == 0) std::snprintf(number, sizeof number, "C");
        else std::snprintf(number, sizeof number, "%c%d", side100 < 0 ? 'L' : 'R', side100 < 0 ? -side100 : side100);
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
      dl->AddText(gFont, smallSize, ImVec2(left + S(6), xfadeY + (mixRowH - smallSize) * 0.5f), kMuted, "A");
      dl->AddText(gFont, smallSize, ImVec2(left + xfadeW - S(6) - gFont->CalcTextSizeA(smallSize, FLT_MAX, 0.0f, "B").x, xfadeY + (mixRowH - smallSize) * 0.5f), kMuted, "B");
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

  // The pad the first finger pressed is let go when that finger lifts, whatever the grid is for by then (EDIT and CUE can
  // be switched on by another finger): a gate or a repeat stops at its next line, others ignore it.
  if (mousePad_ >= 0 && !ImGui::IsMouseDown(0)) {
    perform_.release(mousePad_, mouseClip_);
    mousePad_ = mouseClip_ = -1;
  }
  applyRepeats();   // once, with every track's finger known: a repeat must not be let go of for a moment

  // ---- the clip panel: the pad picked last, its file and how it launches (decision 26: the stored file is re-checked
  // here, where a person can act on the answer, and nowhere on the audio path)
  const float panelTop = ImGui::GetCursorScreenPos().y;
  if (cueing_) {
    cuePanel(width);
    ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, std::max(panelTop + panelH_, ImGui::GetCursorScreenPos().y)));
  } else {
    const bool picked = set.inGrid(selectedTrack_, selectedScene_);
    const session::Cell sel = picked ? set.cell(selectedTrack_, selectedScene_) : session::Cell{};
    const session::Clip* target = sel.kind == session::CellKind::Clip ? set.clip(sel.clip) : nullptr;
    const float gap = ImGui::GetStyle().ItemSpacing.x * 0.5f;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, S(6)));

    std::string title = !picked ? std::string("PICK A PAD TO EDIT ITS CLIP")
                                : set.tracks[(size_t)selectedTrack_].name + " / " + set.scenes[(size_t)selectedScene_].name + "  ·  ";
    if (picked) title += target ? target->name : sel.kind == session::CellKind::Stop ? "stop" : "empty";
    if (target) {
      // The stored file's state, re-checked only when the selected clip (or its stored path) changes, never per frame.
      const std::string resolved = target->audio.empty() ? std::string() : session::resolveSetPath(setFolder_, target->audio);
      if (fileCheckFor_ != resolved) {
        fileCheckFor_ = resolved;
        fileCheckState_ = resolved.empty() ? 0 : fileExists(resolved.c_str()) ? 1 : 2;
      }
      if (target->audio.empty()) title += "  ·  no file yet";
      else if (fileCheckState_ == 2) title += "  ·  FILE MISSING: " + target->audio;
      else if (target->rate > 0) {
        char secs[32];
        std::snprintf(secs, sizeof secs, "  ·  %.2f s", (double)target->regionFrames() / (double)target->rate);
        title += secs;
        if (target->bpm > 0.0) {
          std::snprintf(secs, sizeof secs, target->beats() == std::floor(target->beats()) ? "  ·  %.0f beats" : "  ·  %.2f beats", target->beats());
          title += secs;
        }
      }
    }
    if (fileCheckState_ == 2 && target && !target->audio.empty()) errorLine(dl, width, title);
    else ImGui::TextUnformatted(fit(title, gFont, bodySize, width).c_str());

    // How it launches: mode, quantize, legato, loop, gain. Greyed out with nothing to act on, so the panel never jumps.
    {
      const session::Clip shown = target ? *target : session::Clip();
      auto change = [&](const std::function<void(session::Clip*)>& f) {
        const int index = sel.clip;
        edit([&](session::Set* s, std::string*) {
          session::Clip* c = s->clip(index);
          if (c) f(c);
          return c != nullptr;
        }, "clip");
      };
      const float each = std::min(S(110), (width - 3.0f * gap) / 4.0f);
      ImGui::BeginDisabled(target == nullptr);
      ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(6), S(8)));
      ImGui::SetNextItemWidth(each);
      if (ImGui::BeginCombo("##mode", modeShort(shown.mode), ImGuiComboFlags_NoArrowButton)) {
        for (int i = 0; i <= (int)session::LaunchMode::Repeat; i++) {
          const session::LaunchMode m = (session::LaunchMode)i;
          if (ImGui::Selectable(modeShort(m), m == shown.mode) && m != shown.mode) change([m](session::Clip* c) { c->mode = m; });
        }
        ImGui::EndCombo();
      }
      ImGui::SameLine();
      session::Quantize q = shown.quantize;
      if (quantizeCombo("##clipq", "Q ", each, true, &q)) change([q](session::Clip* c) { c->quantize = q; });
      ImGui::SameLine();
      const float h = ImGui::GetFrameHeight();
      if (stateButton("LEGATO", shown.legato, kInk, kInverse, ImVec2(each, h))) change([](session::Clip* c) { c->legato = !c->legato; });
      ImGui::SameLine();
      if (stateButton("LOOP", shown.loop, kInk, kInverse, ImVec2(each, h))) change([](session::Clip* c) { c->loop = !c->loop; });
      loopBox_ = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
      // The gain is applied when the finger lets go: it is baked into the samples, so a drag would rebuild them each frame.
      if (width > S(760)) ImGui::SameLine();
      if (!gainHeld_) gainDb_ = (float)shown.gainDb;
      ImGui::SetNextItemWidth(each * 2.0f + gap);
      ImGui::SliderFloat("##gain", &gainDb_, -24.0f, 12.0f, "GAIN %.1f dB");
      gainHeld_ = ImGui::IsItemActive();
      if (ImGui::IsItemDeactivatedAfterEdit()) {
        const double g = std::round((double)gainDb_ * 10.0) / 10.0;
        change([g](session::Clip* c) { c->gainDb = g; });
      }
      ImGui::EndDisabled();
      ImGui::SameLine();
      ImGui::BeginDisabled(!picked);
      if (sel.kind == session::CellKind::Empty) {
        if (ImGui::Button("MAKE STOP", ImVec2(each, h)))
          edit([&](session::Set* s, std::string*) { s->setStopCell(selectedTrack_, selectedScene_); return true; }, "stop pad");
      } else if (ImGui::Button("CLEAR", ImVec2(each, h))) {
        clearSelected();
      }
      ImGui::EndDisabled();

      // Its tempo: SYNC, the file's own BPM (drag to correct it), and half or double, which is the usual mistake when a
      // tempo is worked out by ear or by machine. FIND listens again.
      const bool known = target && target->bpm > 0.0;
      ImGui::BeginDisabled(!known);
      // Off, by speed (the pitch moves with it), stretched (it does not).
      if (stateButton(!shown.sync ? "SYNC" : shown.keepPitch ? "STRETCH" : "SPEED", shown.sync, kGreen, kInverse, ImVec2(each, h)))
        change([](session::Clip* c) {
          if (!c->sync) c->sync = true, c->keepPitch = false;
          else if (!c->keepPitch) c->keepPitch = true;
          else c->sync = c->keepPitch = false;
        });
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("follow the set's tempo: off, by speed, stretched (keeps the pitch)");
      syncBox_ = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
      ImGui::SameLine();
      if (!clipBpmHeld_) clipBpm_ = (float)shown.bpm;
      ImGui::BeginDisabled(shown.warped());   // it comes from the markers
      ImGui::SetNextItemWidth(each);
      ImGui::DragFloat("##clipbpm", &clipBpm_, 0.05f, 30.0f, 400.0f, known ? "%.2f" : detecting() ? "..." : "BPM ?");
      clipBpmHeld_ = ImGui::IsItemActive();
      if (ImGui::IsItemDeactivatedAfterEdit()) {
        const double bpm = std::min(400.0, std::max(30.0, (double)clipBpm_));
        change([bpm](session::Clip* c) { c->bpm = bpm; });
      }
      ImGui::EndDisabled();
      const float small = (each - gap) * 0.5f;
      ImGui::SameLine();
      if (ImGui::Button("/2", ImVec2(small, h))) change([](session::Clip* c) { for (session::WarpMarker& m : c->warp) m.beat *= 0.5; c->bpm *= 0.5; });
      ImGui::SameLine();
      if (ImGui::Button("x2", ImVec2(small, h))) change([](session::Clip* c) { for (session::WarpMarker& m : c->warp) m.beat *= 2.0; c->bpm *= 2.0; });
      ImGui::EndDisabled();
      ImGui::SameLine();
      ImGui::BeginDisabled(!target || target->audio.empty() || detecting());
      if (ImGui::Button(detecting() ? "..." : "FIND", ImVec2(each, h))) detectTempo(sel.clip, false);
      ImGui::EndDisabled();
      ImGui::PopStyleVar();
    }
    const float button = S(96);
    // A phone has a picker and no keyboard here: IMPORT goes on the row of OPEN and SAVE, and the path field is left out.
    const bool pickerOnly = gDisplay.touch && chooser_;
    if (!pickerOnly) {
    // "..." and not "BROWSE": a shell that has a dialog spends 52 points here, which still leaves the field its 120 at
    // the Fold's 344-wide cover (content width 304: 136 + 52 + 96 + two gaps).
    const float browse = chooser_ ? S(52) : 0.0f;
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
    ImGui::BeginDisabled(!picked || sel.kind == session::CellKind::Stop);
    const bool clicked = ImGui::Button("IMPORT", ImVec2(button, 0));
    ImGui::EndDisabled();
    if (entered || clicked) {
      std::string why;
      importSelected(importPath_, &why);   // the reason lands in error_, which the state block shows in red
    }
    }

    // ---- the set's own file: an import changes the open set only, so SAVE is what carries it across a restart, and
    // OPEN takes a .tpset from somewhere else (on the phone the picker copies it into the app's own storage, decision
    // 31). Both are the shell's dialog, so a build with none shows neither.
    {
      ImGui::Dummy(ImVec2(0, S(2)));
      const float open = S(72);
      if (pickerOnly) {
        ImGui::BeginDisabled(!picked || sel.kind == session::CellKind::Stop);
        if (ImGui::Button("IMPORT", ImVec2(button, 0))) {
          std::string why;
          browseImport(&why);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
      }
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
      const std::string clipped = fit(shown, gFont, smallSize, width - open - button * (pickerOnly ? 2.0f : 1.0f) - gap * 3.0f);
      ImGui::TextDisabled("%s", clipped.c_str());
    }

    // The grid's size: a track or a scene more, or the last one less.
    {
      const float each = std::min(S(110), (width - 3.0f * gap) / 4.0f);
      ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(4), S(8)));
      if (ImGui::Button("+ TRACK", ImVec2(each, 0))) resizeGrid(set.trackCount() + 1, set.sceneCount());
      ImGui::SameLine();
      if (ImGui::Button("- TRACK", ImVec2(each, 0))) resizeGrid(set.trackCount() - 1, set.sceneCount());
      ImGui::SameLine();
      if (ImGui::Button("+ SCENE", ImVec2(each, 0))) resizeGrid(set.trackCount(), set.sceneCount() + 1);
      ImGui::SameLine();
      if (ImGui::Button("- SCENE", ImVec2(each, 0))) resizeGrid(set.trackCount(), set.sceneCount() - 1);
      ImGui::PopStyleVar();
    }
    ImGui::PopStyleVar();
  }

  ImGui::Dummy(ImVec2(0, S(2)));

  if (!cueing_) panelH_ = ImGui::GetCursorScreenPos().y - panelTop;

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
    std::snprintf(setLine, sizeof setLine, "set %s  ·  %d tracks x %d scenes  ·  %d launches  ·  engine %s", set.name.c_str(),
                  set.trackCount(), set.sceneCount(), (int)perform_.padEventsApplied(), host_.options().enginePin.c_str());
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

void Ui::pressTab(int tab) {
  // The FX tab has two pages: a press opens the one it had last, another press the other.
  if (tab == 2 && mixPage_ >= 2) fxPage_ = mixPage_ == 2 ? 3 : 2;
  mixPage_ = tab == 2 ? fxPage_ : tab;
}

void Ui::setCueing(bool on) {
  if (cueing_ == on) return;
  cueing_ = on;
  if (!on) {
    perform_.stopCue();
    return;
  }
  editing_ = false;
  // An interface with a second pair has an obvious place for it. Split changes what the room hears, so that is asked for.
  if (host_.cueOut() == CueOut::None && host_.outputChannels() >= 4) host_.setCueOut(CueOut::Outs34);
}

void Ui::cuePad(int track, int scene) {
  std::string why;
  if (!perform_.cue(track, scene, &why)) note(why);
}

void Ui::cuePanel(float width) {
  const float gap = ImGui::GetStyle().ItemSpacing.x * 0.5f;
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, S(6)));
  const session::Clip* clip = perform_.set().clip(perform_.cuedClip());
  ImGui::TextUnformatted(fit(clip ? "IN THE HEADPHONES  ·  " + clip->name : std::string("PRESS A PAD TO HEAR IT IN THE HEADPHONES"), gFont, ImGui::GetFontSize(), width).c_str());

  static const char* const kNames[3] = {"NO CUE", "SPLIT", "OUT 3/4"};
  static const CueOut kOuts[3] = {CueOut::None, CueOut::Split, CueOut::Outs34};
  const bool pair = host_.outputChannels() >= 4;
  const float each = std::min(S(130), (width - 2.0f * gap) / 3.0f), h = S(34);
  for (int i = 0; i < 3; i++) {
    if (i) ImGui::SameLine();
    ImGui::BeginDisabled(i == 2 && !pair);
    if (stateButton(kNames[i], host_.cueOut() == kOuts[i], i ? kGreen : kInk, kInverse, ImVec2(each, h))) {
      host_.setCueOut(kOuts[i]);
      if (i == 0) perform_.stopCue();
    }
    ImGui::EndDisabled();
    cueOutBox_[i] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  }
  int level = perform_.cuePlayer().level();
  ImGui::SetNextItemWidth(3.0f * each + 2.0f * gap);
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(6), S(8)));
  if (ImGui::SliderInt("##cuelevel", &level, 0, 255, "CUE LEVEL %d")) perform_.cuePlayer().setLevel(level);
  ImGui::PopStyleVar();
  const char* const help = host_.cueOut() == CueOut::Split    ? "Left is the cue, right is the mix, both in mono: use a splitter cable."
                           : host_.cueOut() == CueOut::Outs34 ? "The mix stays on outputs 1 and 2."
                           : pair                             ? "Pick where the headphones are."
                                                              : "This output is stereo only. SPLIT makes the mix mono, on the right side.";
  ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(kMuted));
  ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
  ImGui::TextUnformatted(help);
  ImGui::PopTextWrapPos();
  ImGui::PopStyleColor();
  ImGui::PopStyleVar();
}

Ui::Box Ui::stopBox(int track) const {
  if (track < 0 || track >= gridTracks_ || stopH_ <= 0.0f) return Box();
  const float x = gridX_ + (float)track * padStepX_;
  return rectOf(ImVec2(x, stopY_), ImVec2(x + padW_, stopY_ + stopH_));
}

double Ui::repeatAt(int track, float x, float y) const {
  const Box box = mixBox(track, MixControl::Repeat);
  if (!box.valid) return 0.0;
  return kRepeatBeats[(x >= (box.min.x + box.max.x) * 0.5f ? 1 : 0) + (y >= (box.min.y + box.max.y) * 0.5f ? 2 : 0)];
}

void Ui::applyRepeats() {
  for (int t = 0; t < session::kMaxTracks; t++) {
    double beats = mouseRepeat_[t];
    for (const Finger& f : fingers_)
      if (f.id >= 0 && f.track == t && f.repeat > 0.0) beats = f.repeat;
    if (beats != perform_.repeat(t)) perform_.setRepeat(t, beats);
  }
}

// A slider under a finger that ImGui does not know about: the value is the place on it, as ImGui's own would be.
void Ui::slide(const Finger& f, float x, float y) {
  const Box box = mixBox(f.track, f.control);
  if (!box.valid) return;
  const float edge = ImGui::GetStyle().GrabMinSize * 0.5f + 2.0f;
  const double across = std::min(1.0, std::max(0.0, (double)((x - box.min.x - edge) / std::max(1.0f, box.max.x - box.min.x - 2.0f * edge))));
  const double up = std::min(1.0, std::max(0.0, (double)((box.max.y - edge - y) / std::max(1.0f, box.max.y - box.min.y - 2.0f * edge))));
  session::MixerState& mix = perform_.mixer();
  switch (f.control) {
    case MixControl::Volume: mix.setVolume(f.track, (int)std::lround(across * 255.0)); break;
    case MixControl::Pan: mix.setPan(f.track, (int)std::lround(across * 255.0)); break;
    case MixControl::Delay:
    case MixControl::Reverb: mix.setSend(f.track, (int)f.control - (int)MixControl::Delay, (int)std::lround(across * 255.0)); break;
    case MixControl::Crossfader: mix.setCrossfader(across); break;
    case MixControl::Low:
    case MixControl::Mid:
    case MixControl::High: mix.setEq(f.track, (int)f.control - (int)MixControl::Low, (int)std::lround(up * 255.0)); break;
    case MixControl::Filter: {
      const int v = (int)std::lround(across * 2000.0) - 1000;
      mix.setFilter(f.track, std::abs(v) < 60 ? 0 : v);
      break;
    }
    default: break;
  }
}

void Ui::finger(int id, Touch what, float x, float y) {
  const auto letGo = [this](Finger& f) {
    if (f.pad) perform_.release(f.track, f.clip);
    f = Finger();
  };
  if (what == Touch::Cancel) {
    for (Finger& f : fingers_)
      if (f.id >= 0) letGo(f);
    applyRepeats();
    return;
  }
  Finger* f = nullptr;
  for (Finger& each : fingers_)
    if (each.id == (what == Touch::Down ? -1 : id)) { f = &each; break; }
  if (!f || id < 0) return;
  if (what == Touch::Up) {
    letGo(*f);
    applyRepeats();
    return;
  }
  if (what == Touch::Move) {
    if (f->slider) slide(*f, x, y);
    if (f->repeat > 0.0) {
      if (const double beats = repeatAt(f->track, x, y); beats > 0.0) f->repeat = beats;
      applyRepeats();
    }
    return;
  }

  // Down. Something open over the grid (a menu) keeps the grid from every finger, as it does from the first.
  if (editing_ || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) return;
  const ImVec2 at(x, y);
  const session::Set& set = perform_.set();
  f->id = id;   // held even over nothing, so its Up finds it
  std::string why;
  for (int t = 0; t < gridTracks_; t++) {
    if (stopBox(t).contains(at)) {
      if (perform_.stopTrack(t) < 0) note("the stop was refused");
      return;
    }
    for (int s = 0; s < gridScenes_; s++) {
      if (!cellBox(t, s).contains(at) || !set.inGrid(t, s)) continue;
      if (cueing_) return cuePad(t, s);
      const session::CellKind kind = set.cell(t, s).kind;
      if (kind == session::CellKind::Stop) perform_.stopTrack(t);
      if (kind != session::CellKind::Clip) return;
      f->track = t;
      f->clip = set.cell(t, s).clip;
      f->pad = true;
      if (perform_.press(t, s, &why) < 0 && !why.empty()) note(why);
      return;
    }
    if (mixBox(t, MixControl::Repeat).contains(at)) {
      f->track = t;
      f->repeat = repeatAt(t, x, y);
      applyRepeats();
      return;
    }
    if (mixBox(t, MixControl::Mute).contains(at)) return perform_.mixer().setMute(t, !perform_.mixer().mute(t));
    if (mixBox(t, MixControl::Echo).contains(at)) return perform_.mixer().setEcho(t, (perform_.mixer().echo(t) + 1) % 4);
    if (mixBox(t, MixControl::Solo).contains(at)) return perform_.mixer().setSolo(t, !perform_.mixer().solo(t));
    for (MixControl c : {MixControl::Volume, MixControl::Pan, MixControl::Low, MixControl::Mid, MixControl::High, MixControl::Filter, MixControl::Delay, MixControl::Reverb, MixControl::Crossfader}) {
      if (!mixBox(t, c).contains(at)) continue;
      f->track = t;
      f->slider = true;
      f->control = c;
      slide(*f, x, y);
      return;
    }
  }
  for (int s = 0; s < gridScenes_; s++) {
    const float top = gridY_ + (float)s * padStepY_;
    if (rectOf(ImVec2(sceneX_, top), ImVec2(sceneX_ + sceneW_, top + padH_)).contains(at)) return (void)perform_.launchScene(s);
  }
  for (int i = 0; i < 3; i++)
    if (mixBox(i, MixControl::Page).contains(at)) return pressTab(i);
  if (cueBox_.contains(at)) setCueing(!cueing_);
}

Ui::Box Ui::mixBox(int track, MixControl which) const {
  // The crossfader and its curve are the band's own: one box each, kept in the first column.
  const int column = which == MixControl::Crossfader || which == MixControl::Curve ? 0 : track;
  if (column < 0 || column >= (which == MixControl::Page ? 3 : gridTracks_) || column >= session::kMaxTracks) return Box();
  return mixBox_[(int)which][(size_t)column];
}

}  // namespace ui
}  // namespace tp
