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
#include <filesystem>
#include <cstring>
#include <iterator>
#include <cstdlib>
#include <cctype>

#include "host.h"
#include "imgui.h"
#include "imgui_internal.h"   // ClearActiveID: a double tap lets go of the fader it reset
#include "demo.h"
#include "clip.h"        // tp::looksLikeSong, keepSong, applySong: a Thunder Plus song as a clip
#include "audiofile.h"   // importClipAudio, resolveSetPath: the footer's one call and its stored-file check
#include "midi_in.h"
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

constexpr const char* kMidiHelp = "MIX, EQ and FX still turn the page. SAVE keeps the map in the set.";

Display gDisplay;
float gUnits = 1.0f;   // display units per point: 1 on macOS (points), d on Windows/Android (pixels)
ImFont* gFont = nullptr;
ImFont* gBold = nullptr;
ImFont* gBig = nullptr;

float S(float points) { return points * gUnits; }

double nowSeconds() {
  using clk = std::chrono::steady_clock;
  return std::chrono::duration<double>(clk::now().time_since_epoch()).count();
}

const char* const kGone = "the sound output is gone: trying again";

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
  s.WindowPadding = ImVec2(S(12), S(10));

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
const ImU32 kPaper = IM_COL32(0xE9, 0xE8, 0xE3, 255);
const ImU32 kPanel = IM_COL32(0xF2, 0xF1, 0xEC, 255);
const ImU32 kPanel2 = IM_COL32(0xDD, 0xDC, 0xD5, 255);
const ImU32 kInk = IM_COL32(0x14, 0x14, 0x14, 255);
const ImU32 kMuted = IM_COL32(0x50, 0x50, 0x50, 255);
const ImU32 kDim = IM_COL32(0xBD, 0xBC, 0xB6, 255);
const ImU32 kPink = IM_COL32(0xFF, 0x2D, 0x8A, 255);
const ImU32 kGreen = IM_COL32(0x1F, 0x9E, 0x5A, 255);   // the skin's second accent: a bus/solo block (decision 27)
const ImU32 kInverse = IM_COL32(0xFF, 0xFF, 0xFF, 255);   // white type on a filled accent
// The marks of what is not at rest: light on ink, dark on paper.
const ImU32 kGreenLight = IM_COL32(0x5F, 0xD3, 0x94, 255);
const ImU32 kGreenDark = IM_COL32(0x1A, 0x80, 0x4A, 255);
const ImVec4 kInkV(0.0784f, 0.0784f, 0.0784f, 1.0f);   // ink as ImVec4, for text pushes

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

// A button that shows an on state: the accent it is given when on, a panel button when off.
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

// The crossfader's curve.
const char* curveShort(session::CrossfaderCurve curve) {
  switch (curve) {
    case session::CrossfaderCurve::Smooth: return "SMOOTH";
    case session::CrossfaderCurve::ConstantPower: return "POWER";
    case session::CrossfaderCurve::Sharp: return "CUT";
  }
  return "POWER";
}

// A new clip's colour, by track (the starter set's own four first).
const char* const kTrackColours[] = {"#2f8fd0", "#1f9e5a", "#d9a514", "#a8246c", "#6a5acd", "#1f9e9e", "#d0602f", "#7a9a2a"};

float gSmallest = FLT_MAX;   // points at scale 1
void write(ImDrawList* dl, ImFont* font, float size, const ImVec2& at, ImU32 color, const char* text, const char* end = nullptr, float wrap = 0.0f) {
  if (*text && text != end) gSmallest = std::min(gSmallest, size / S(1));
  dl->AddText(font, size, at, color, text, end, wrap);
}
// A name at 12 points where it fits, else at the labels' size.
float nameType(const std::string& text, float room) { return gBold->CalcTextSizeA(S(12), FLT_MAX, 0.0f, text.c_str()).x <= room ? S(12) : gFont->FontSize * ImGui::GetIO().FontGlobalScale * 0.74f; }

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
    case session::Quantize::Inherit: return "AS SET";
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

// How many bytes of `text`, whole letters, are no wider than `maxWidth`. ImGui stops measuring where the room ends, so a
// very long name costs no more than what is shown of it.
size_t fitting(const std::string& text, ImFont* font, float size, float maxWidth) {
  const char* rest = text.c_str();
  font->CalcTextSizeA(size, maxWidth + 0.01f, 0.0f, text.c_str(), text.c_str() + text.size(), &rest);
  return (size_t)(rest - text.c_str());
}

// `text` cut to fit `maxWidth` in `font` at `size`, with an ellipsis when it did not fit.
std::string fit(const std::string& text, ImFont* font, float size, float maxWidth) {
  if (maxWidth <= 0.0f || fitting(text, font, size, maxWidth) == text.size()) return text;
  const float dots = font->CalcTextSizeA(size, FLT_MAX, 0.0f, "...").x;
  if (dots > maxWidth) return std::string();
  return text.substr(0, fitting(text, font, size, maxWidth - dots)) + "...";
}

// `text` as two lines of `maxW` at most, broken at a space when there is one: a strip is a few letters wide.
void twoLines(const std::string& text, float size, float maxW, std::string out[2]) {
  out[0] = text;
  out[1].clear();
  size_t n = fitting(text, gBold, size, maxW);
  if (n == text.size()) return;
  if (n < 1) n = 1;
  const size_t space = text.rfind(' ', n);
  if (space != std::string::npos && space > 0) n = space;
  while (n > 1 && (text[n] & 0xc0) == 0x80) n--;   // not inside a letter
  out[0] = text.substr(0, n);
  out[1] = fit(text.substr(text[n] == ' ' ? n + 1 : n), gBold, size, maxW);
}

// ---- the skin's own controls (decision 48) ------------------------------------------------------------------------
//
// Thunder Plus sets its bar and its panels in cells: a hairline box, a small label over a bold value, on ink when it is on.
// ImGui does the pressing and these do the drawing, over it, so the values, the keyboard and the tests see ordinary widgets.

// A value within `by` of a mark is the mark: the little width of 0 dB and the middle.
int notched(int v, int mark, int by) { return std::abs(v - mark) <= by ? mark : v; }

float tiny() { return gFont->FontSize * ImGui::GetIO().FontGlobalScale * 0.74f; }
// Nothing is read at arm's length under 10 points (decision 72): what is made smaller to fit stops here, and is then cut.
float readable(float size) { return std::max(S(10), size); }
float gap4() { return S(4); }
ImU32 fade(ImU32 color) { return ImGui::GetColorU32(color); }   // a disabled control's alpha

void tip(const char* text) {
  if (!gDisplay.touch && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", text);
}

void drawCell(ImDrawList* dl, const ImVec2& a, const ImVec2& b, const char* label, const char* value, ImU32 fill, ImU32 ink) {
  dl->AddRectFilled(a, b, fade(fill));
  dl->AddRect(a, b, fade(kInk), 0.0f, 0, S(1));
  const float w = b.x - a.x, h = b.y - a.y;
  const float body = gBold->FontSize * ImGui::GetIO().FontGlobalScale * 0.93f;
  const bool two = label && *label && h >= S(30);
  float size = body;
  float textW = gBold->CalcTextSizeA(size, FLT_MAX, 0.0f, value).x;
  if (textW > w - S(6)) {   // smaller before it is cut
    size = readable(size * (w - S(6)) / textW);
    textW = gBold->CalcTextSizeA(size, FLT_MAX, 0.0f, value).x;
  }
  std::string cut;
  if (textW > w - S(2)) {   // still too wide at the floor: cut at a letter
    cut = fit(value, gBold, size, w - S(2));
    value = cut.c_str();
    textW = gBold->CalcTextSizeA(size, FLT_MAX, 0.0f, value).x;
  }
  float small = readable(tiny() * 0.88f);
  if (two) {
    // A narrow cell's label gets smaller before it loses letters, as its value does.
    const float wanted = gFont->CalcTextSizeA(small, FLT_MAX, 0.0f, label).x;
    if (wanted > w - S(4)) small = readable(small * (w - S(4)) / wanted);
    const std::string text = fit(label, gFont, small, w - S(4));
    const float labelW = gFont->CalcTextSizeA(small, FLT_MAX, 0.0f, text.c_str()).x;
    write(dl, gFont, small, ImVec2(a.x + (w - labelW) * 0.5f, a.y + S(4)), fade(ink == kInk ? kMuted : ink), text.c_str());
  }
  const float y = two ? a.y + S(4) + small + (h - S(8) - small - size) * 0.5f + S(1) : a.y + (h - size) * 0.5f;
  dl->PushClipRect(a, b, true);
  write(dl, gBold, size, ImVec2(a.x + (w - textW) * 0.5f, y), fade(ink), value);
  dl->PopClipRect();
}

bool cellButton(const char* id, const char* label, const char* value, const ImVec2& at, const ImVec2& size, bool on = false, ImU32 onFill = kInk, ImU32 onInk = kInverse) {
  ImGui::SetCursorScreenPos(at);
  const bool pressed = ImGui::InvisibleButton(id, size);
  const ImU32 fill = on ? onFill : ImGui::IsItemActive() ? kDim : ImGui::IsItemHovered() && !gDisplay.touch ? kPanel2 : kPanel;
  drawCell(ImGui::GetWindowDrawList(), at, ImVec2(at.x + size.x, at.y + size.y), label, value, fill, on ? onInk : kInk);
  return pressed;
}

// A page button: what is shown, and a drawn mark for the way to the next (the atlas is Latin text only). `brief` when
// `text` does not fit; where even that does not, the mark goes under it.
bool pageCell(const char* id, const char* text, const char* brief, bool down, const ImVec2& at, const ImVec2& size) {
  const bool pressed = cellButton(id, nullptr, "", at, size);
  ImDrawList* dl = ImGui::GetWindowDrawList();
  float fs = tiny();
  const float mark = S(8), gap = S(3), room = size.x - S(4);
  const auto wide = [&](const char* s) { return gBold->CalcTextSizeA(fs, FLT_MAX, 0.0f, s).x; };
  if (wide(text) + gap + mark > room) text = brief;
  const bool under = wide(text) + gap + mark > room;
  if (wide(text) > size.x - S(2)) fs = readable(fs * (size.x - S(2)) / wide(text));
  std::string first;
  if (const char* dash = std::strchr(text, '-'); dash && wide(text) > size.x) {   // no room for "33-40": the first one
    first.assign(text, dash);
    text = first.c_str();
  }
  const float w = wide(text), x = at.x + (size.x - (under ? w : w + gap + mark)) * 0.5f;
  write(dl, gBold, fs, ImVec2(x, at.y + (under ? S(2) : (size.y - fs) * 0.5f)), fade(kInk), text);
  const ImVec2 c(under ? at.x + size.x * 0.5f : x + w + gap + mark * 0.5f, under ? at.y + size.y - S(5) : at.y + size.y * 0.5f);
  const float r = under ? S(3) : S(4);
  if (down) dl->AddTriangleFilled(ImVec2(c.x - r, c.y - r * 0.6f), ImVec2(c.x + r, c.y - r * 0.6f), ImVec2(c.x, c.y + r * 0.8f), fade(kInk));
  else dl->AddTriangleFilled(ImVec2(c.x - r * 0.6f, c.y - r), ImVec2(c.x - r * 0.6f, c.y + r), ImVec2(c.x + r * 0.8f, c.y), fade(kInk));
  return pressed;
}

// A widget at a place and of a height: ImGui takes a height from the padding.
void slot(const ImVec2& at, const ImVec2& size) {
  ImGui::SetCursorScreenPos(at);
  ImGui::SetNextItemWidth(size.x);
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(4), std::max(0.0f, (size.y - ImGui::GetFontSize()) * 0.5f)));
}
void endSlot() { ImGui::PopStyleVar(); }

// A number that is dragged, or typed after a double click. True while it changes.
bool dragCell(const char* id, const char* label, const char* text, const ImVec2& at, const ImVec2& size, float* v, float speed, float lo, float hi, const char* format, ImGuiSliderFlags flags = 0) {
  slot(at, size);
  const bool changed = ImGui::DragFloat(id, v, speed, lo, hi, format, ImGuiSliderFlags_AlwaysClamp | flags);
  endSlot();
  if (!(ImGui::IsItemActive() && ImGui::GetIO().WantTextInput)) {
    ImGui::GetWindowDrawList()->AddRectFilled(at, ImVec2(at.x + size.x, at.y + size.y), kPaper);   // a disabled cell lets what is under it through
    drawCell(ImGui::GetWindowDrawList(), at, ImVec2(at.x + size.x, at.y + size.y), label, text,
             ImGui::IsItemActive() ? kDim : ImGui::IsItemHovered() && !gDisplay.touch ? kPanel2 : kPanel, kInk);
  }
  return changed;
}

// A launch quantize to pick from a list. True when a person picked another one. A clip's list starts at SET (the set's own).
bool quantizeCell(const char* id, const char* label, const ImVec2& at, const ImVec2& size, bool withInherit, session::Quantize* q, bool open = false) {
  bool changed = false;
  ImGui::PushID(id);
  if (cellButton("##open", label, quantizeShort(*q), at, size) || open) ImGui::OpenPopup("##list");
  if (ImGui::BeginPopup("##list")) {
    for (int i = withInherit ? -1 : 0; i <= (int)session::Quantize::Bar8; i++) {
      const session::Quantize one = (session::Quantize)i;
      if (ImGui::Selectable(quantizeShort(one), one == *q)) {
        changed = one != *q;
        *q = one;
      }
    }
    ImGui::EndPopup();
  }
  ImGui::PopID();
  return changed;
}

// Where a peak sits on a meter: -48 dB at the near end, 0 dB at the far one. kHot is where it turns pink.
float meterPlace(float v) { return v <= 0.001f ? 0.0f : std::max(0.0f, 1.0f + 20.0f * std::log10(v) / 48.0f); }
constexpr float kHot = 0.7f;

// A track's level along the bottom of its fader (decision 73), and what was drawn of it.
struct Level {
  float level, hold;
  Ui::LevelBar* drawn;
};

void drawLevel(ImDrawList* dl, const Level& v, const ImVec2& a, const ImVec2& b) {
  const float level = meterPlace(std::min(1.0f, v.level)), hold = meterPlace(std::min(1.0f, v.hold));
  if (hold <= 0.0f) return;   // nothing when nothing sounds
  const float left = a.x + S(1), w = b.x - S(1) - left, bottom = b.y - S(1), top = bottom - S(3), hot = meterPlace(kHot);
  const ImU32 ink = fade(kInk), pink = fade(kPink);
  // Over the hot point the whole bar turns: its far end is where the cap of a fader near the top stands.
  if (level > 0.0f) dl->AddRectFilled(ImVec2(left, top), ImVec2(left + w * level, bottom), level > hot ? pink : ink);
  const float tick = left + std::min(w - S(1), w * hold);
  dl->AddLine(ImVec2(tick, top), ImVec2(tick, bottom), pink, S(2));
  v.drawn->bar.valid = true;
  v.drawn->bar.min = ImVec2(left, top);
  v.drawn->bar.max = ImVec2(std::max(left + w * level, tick + S(1)), bottom);
  v.drawn->pink = level > hot;
}

// The last widget as a fader: a trough, filled from `from` to where it is, and a cap of ink. Its name and value are in it.
void drawFader(ImDrawList* dl, float at, float from, const char* label, const char* value, bool named, float capW = 0.0f,
               const Level* level = nullptr) {
  const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
  const float cap = capW > 0.0f ? capW : S(6), h = b.y - a.y, inset = cap * 0.5f + S(2);
  const float x = a.x + inset + (b.x - a.x - 2.0f * inset) * std::min(1.0f, std::max(0.0f, at));
  const float x0 = from > 0.0f ? a.x + (b.x - a.x) * from : a.x;
  dl->AddRectFilled(a, b, fade(kPanel));
  dl->AddRectFilled(ImVec2(std::min(x0, x), a.y), ImVec2(std::max(x0, x), b.y), fade(kPanel2));
  if (from > 0.0f) dl->AddLine(ImVec2(x0, a.y), ImVec2(x0, b.y), fade(kDim), S(1));
  // Before the value and the cap, so it is never over them.
  if (level) drawLevel(dl, *level, a, b);
  dl->AddRect(a, b, fade(kInk), 0.0f, 0, S(1));
  const float size = tiny();
  const float y = a.y + (h - size) * 0.5f;
  if (label && named) write(dl, gFont, size, ImVec2(a.x + S(8), y), fade(kMuted), label);
  if (value) {
    const float w = gBold->CalcTextSizeA(size, FLT_MAX, 0.0f, value).x;
    // At the far end; before the cap when the cap is there, or at the near end when no name is.
    const bool covered = x + cap * 0.5f > b.x - w - S(12);
    float tx = !covered ? b.x - w - S(8) : named ? x - cap * 0.5f - w - S(8) : a.x + S(8);
    const std::string shown = placeValue(value, a.x, b.x, x - cap * 0.5f, x + cap * 0.5f, S(1),
                                         [size](const std::string& text) { return gBold->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str()).x; }, &tx);
    if (!shown.empty()) write(dl, gBold, size, ImVec2(tx, y), fade(kInk), shown.c_str());
  }
  dl->AddRectFilled(ImVec2(x - cap * 0.5f, a.y + S(1)), ImVec2(x + cap * 0.5f, b.y - S(1)), ImGui::IsItemActive() ? kPink : fade(kInk));
}

// The stripes of a place that is waiting for something, or has nothing in it.
void hatch(ImDrawList* dl, const ImVec2& a, const ImVec2& b) {
  dl->PushClipRect(a, b, true);
  const float h = b.y - a.y, step = S(12);
  for (float x = a.x - h; x < b.x; x += step) dl->AddLine(ImVec2(x, b.y), ImVec2(x + h, a.y), kPanel2, S(4));
  dl->PopClipRect();
}

// The last widget as an EQ band: how much of it is left, with its name at the foot. One that is gone is hatched.
void drawColumn(ImDrawList* dl, float at, const char* label) {
  const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
  const float cap = S(6), y = b.y - cap * 0.5f - S(2) - (b.y - a.y - cap - S(4)) * at;
  const bool gone = at <= 0.0f;
  dl->AddRectFilled(a, b, fade(kPanel));
  if (gone) hatch(dl, a, b);
  else dl->AddRectFilled(ImVec2(a.x, y), b, fade(kPanel2));
  dl->AddRect(a, b, fade(kInk), 0.0f, 0, S(1));
  const float size = tiny(), w = gBold->CalcTextSizeA(size, FLT_MAX, 0.0f, label).x;
  // The name is at the foot; where the cap would strike it there, at the top, and where that is struck too (a low column),
  // in the middle of the wider side of the cap.
  float ty = b.y - size - S(6);
  if (y + cap * 0.5f > ty) {
    ty = a.y + S(6);
    if (y - cap * 0.5f < ty + size) {
      const float above = y - cap * 0.5f - a.y, below = b.y - y - cap * 0.5f;
      ty = above >= below ? a.y + std::max(S(1), (above - size) * 0.5f) : y + cap * 0.5f + std::max(0.0f, (below - size) * 0.5f);
    }
  }
  write(dl, gBold, size, ImVec2((a.x + b.x - w) * 0.5f, ty), fade(kInk), label);
  dl->AddRectFilled(ImVec2(a.x + S(1), y - cap * 0.5f), ImVec2(b.x - S(1), y + cap * 0.5f), ImGui::IsItemActive() ? kPink : fade(kInk));
}

bool same(const Ui::Box& a, const Ui::Box& b) { return a.min.x == b.min.x && a.min.y == b.min.y && a.max.x == b.max.x && a.max.y == b.max.y; }

std::string filterText(int f) {
  if (f == 0) return "OFF";
  return (f < 0 ? "LP " : "HP ") + std::to_string(std::abs(f) / 10);
}

std::string panText(int pan) {
  const int side = std::min(100, std::max(-100, (int)std::lround((double)(pan - 128) * 100.0 / 128.0)));
  if (side == 0) return "C";
  return (side < 0 ? "L" : "R") + std::to_string(std::abs(side));
}

// The points a finger or the mouse crosses to take a phone's FILT or PAN from one end to the other.
constexpr float kDragAcross = 160.0f;

// The last widget as a short fader, its name over its value: a phone's sends.
void drawStacked(ImDrawList* dl, float at, const char* label, const char* value) {
  const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
  const float cap = S(6), x = a.x + cap * 0.5f + S(2) + (b.x - a.x - cap - S(4)) * std::min(1.0f, std::max(0.0f, at));
  dl->AddRectFilled(a, b, fade(kPanel));
  dl->AddRectFilled(a, ImVec2(x, b.y), fade(kPanel2));
  dl->AddRect(a, b, fade(kInk), 0.0f, 0, S(1));
  dl->AddRectFilled(ImVec2(x - cap * 0.5f, a.y + S(1)), ImVec2(x + cap * 0.5f, b.y - S(1)), ImGui::IsItemActive() ? kPink : fade(kInk));
  const float size = readable(tiny() * 0.9f), top = a.y + (b.y - a.y - 2.0f * size - S(2)) * 0.5f;
  const std::string name = fit(label, gFont, size, b.x - a.x - S(4));
  for (int i = 0; i < 2; i++) {
    ImFont* font = i ? gBold : gFont;
    const char* text = i ? value : name.c_str();
    const float w = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text).x, y = top + (float)i * (size + S(2));
    const float tx = (a.x + b.x - w) * 0.5f;
    dl->AddRectFilled(ImVec2(tx - S(1), y), ImVec2(tx + w + S(1), y + size), fade(tx + w * 0.5f < x ? kPanel2 : kPanel));   // the cap goes under
    write(dl, font, size, ImVec2(tx, y), fade(i ? kInk : kMuted), text);
  }
}

}  // namespace

std::string placeValue(const std::string& value, float a, float b, float capLo, float capHi, float pad,
                       const std::function<float(const std::string&)>& width, float* x) {
  const float w = width(value);
  if (*x >= a + pad && *x + w <= b - pad && (*x + w <= capLo || *x >= capHi)) return value;
  const bool before = capLo - a >= b - capHi;
  const float room = (before ? capLo - a : b - capHi) - 2.0f * pad;
  std::string text = value;
  if (w > room)
    for (const char* unit : {"%", " dB", " Hz"}) {
      const size_t n = std::strlen(unit);
      if (text.size() > n && text.compare(text.size() - n, n, unit) == 0) {
        text.resize(text.size() - n);
        break;
      }
    }
  const float narrow = width(text);
  if (narrow > room) return std::string();
  *x = before ? capLo - pad - narrow : capHi + pad;
  return text;
}

void init(const Display& display) {
  if (ImGui::GetCurrentContext()) ImGui::DestroyContext();
  gDisplay = display;
  gUnits = display.unitsArePixels ? std::max(1.0f, display.d) : 1.0f;

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.MouseDoubleClickMaxDist = S(16);   // two taps of a finger are not on one point: every fader's reset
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
  gBold = loadFont(tp_font_jetbrains_mono_bold, tp_font_jetbrains_mono_boldSize, 15.0f * density);
  gBig = loadFont(tp_font_jetbrains_mono_bold, tp_font_jetbrains_mono_boldSize, 25.0f * density);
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
  gBold = nullptr;
  gBig = nullptr;
}

// ---- Ui -------------------------------------------------------------------------------------------------------

Ui::Ui(HostCore& host, session::Set set, std::string setFolder)
    : host_(host), perform_(host, std::move(set)), setFolder_(std::move(setFolder)) {
  forgetStems();
  resetHistory();
  markSaved();   // the set the app starts with, untouched, is nothing to save
  perform_.setFolder(setFolder_);   // the set's clips resolve their files against it, and load into the engine from it
  lastMeter_ = nowSeconds();
  bpm_ = perform_.bpm();
  if (perform_.playing()) note("grid: running");
  else tell("press a pad or PLAY");
}

void Ui::say(const std::string& text) {
  news_ = text;
  note(text);
}

void Ui::tell(const std::string& text) {
  say(text);
  if (text != error_) errorPassed_ = errorSerial_;
}

void Ui::refuse(const std::string& why) {
  tell(why);
  refusal_ = why;
  refusalAt_ = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0;
}

bool Ui::errorShown() const {
  // A lost output is a state: its error stays until the output is back or it is dismissed.
  return !error_.empty() && stripGone_ != errorSerial_ && (error_ == kGone || errorPassed_ != errorSerial_);
}

std::string Ui::deadPads() const {
  const session::Set& set = perform_.set();
  std::string first, why;
  int count = 0;
  for (int t = 0; t < set.trackCount(); t++)
    for (int s = 0; s < set.sceneCount(); s++) {
      const int clip = set.clipAt(t, s);
      if (clip < 0 || songProgress(clip) >= 0.0) continue;
      const std::string dead = perform_.deadClip(clip);
      if (dead.empty()) continue;
      if (count++ == 0) first = set.clip(clip)->name, why = dead;
    }
  if (count == 0) return std::string();
  if (count == 1) return first + " cannot play: " + why;
  return std::to_string(count) + " pads cannot play their files: " + first + " and " + std::to_string(count - 1) + " more";
}

void Ui::setMute(int track, bool on) {
  if (track < 0 || track >= perform_.set().trackCount() || perform_.mixer().mute(track) == on) return;
  perform_.mixer().setMute(track, on);
  tell(perform_.set().tracks[(size_t)track].name + (on ? " muted" : " unmuted"));
}

void Ui::setSolo(int track, bool on) {
  if (track < 0 || track >= perform_.set().trackCount() || perform_.mixer().solo(track) == on) return;
  perform_.mixer().setSolo(track, on);
  tell(perform_.set().tracks[(size_t)track].name + (on ? " soloed" : " solo off"));
}

void Ui::note(const std::string& text) {
  log_.push_back(text.size() > 160 ? text.substr(0, 157) + "..." : text);
  if (log_.size() > 8) log_.erase(log_.begin(), log_.begin() + (long)(log_.size() - 8));
}

bool Ui::loadSet(const std::string& path, std::string* error) {
  std::string why;
  letGoMidi();
  if (!perform_.loadSet(path, &why)) {
    errorSerial_++, error_ = why.empty() ? "the set did not load" : why;
    note("set: " + error_);
    news_ = error_;
    if (error) *error = error_;
    return false;
  }
  resetHistory();
  endSpeed("speed test stopped: another set opened");
  ask_ = Ask::None;
  mapper_ = session::MidiMapper();   // what the old set's faders were is nothing to this one
  forgetStems();
  askedScene_ = runScene_ = markedScene_ = -1;
  for (Count& c : count_) c = Count();
  std::fill(std::begin(trackLevel_), std::end(trackLevel_), 0.0f);
  std::fill(std::begin(trackHold_), std::end(trackHold_), 0.0f);
  closeGroups();
  dropSongs();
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
  news_ = "opened " + loaded.name;
  note(news_);
  addDemo();
  if (perform_.set().midi.empty() && !profileFolder_.empty() && fileExists(midiMapPath().c_str())) recallMidi();
  askSongs();
  markSaved();
  if (deadSaid_ = deadPads(); !deadSaid_.empty()) refuse(deadSaid_);
  if (error) error->clear();
  return true;
}

bool Ui::apply(const std::function<bool(session::Set*, std::string*)>& change, const char* what, Change kind, std::string* error) {
  auto fail = [&](const std::string& why) {
    errorSerial_++, error_ = why;
    note(std::string(what) + ": " + why);
    news_ = why;
    if (error) *error = why;
    return false;
  };
  session::Set before = perform_.liveSet();
  // The mixer's values go with it, read before the grid can shrink: a track that comes back takes them.
  if (kind == Change::Step) perform_.mixer().store(&before);
  const bool clean = kind == Change::Render && !checkUnsaved(false);
  session::Set copy = before;
  std::string why;
  if (!change(&copy, &why)) return fail(why.empty() ? "nothing changed" : why);
  if (!perform_.editSet(copy, &why)) return fail(why.empty() ? "the edit was refused" : why);
  syncIds(nullptr, copy);   // (an edit made past this function)
  std::vector<uint32_t> ids = ids_;
  syncIds(&before, copy);
  revision_++;
  if (clean) markSaved();
  if (kind == Change::Step) {
    session::Set after = copy;
    perform_.mixer().store(&after);
    std::string was = textOf(before);
    const std::string is = textOf(after);
    if (was != is) {
      const int at = after.inGrid(selectedTrack_, selectedScene_) ? selectedTrack_ * after.sceneCount() + selectedScene_ : -1;
      const std::string key = std::string(what) + "#" + std::to_string(at);
      const double now = nowSeconds();
      const bool held = ImGui::GetCurrentContext() && ImGui::IsMouseDown(0) && stepPress_ == presses_;
      // A drag, or the same control again at once: one step, back to where it started.
      if (!undo_.empty() && redo_.empty() && key == stepKey_ && (held || now - stepAt_ < 1.0)) {
        Step& last = undo_.back();
        if (last.text.empty()) last.text = textOf(last.set);
        if (last.text == is) {   // and back again: there is nothing to take back
          undo_.pop_back();
          steps_--;
          stepKey_.clear();
        }
      } else {
        const session::Clip* clip = after.inGrid(selectedTrack_, selectedScene_) ? after.clip(after.clipAt(selectedTrack_, selectedScene_)) : nullptr;
        if (!clip && before.inGrid(selectedTrack_, selectedScene_)) clip = before.clip(before.clipAt(selectedTrack_, selectedScene_));
        // (the group editor's edits are on its own clip, whatever pad is picked)
        const std::string name = !stepName_.empty() ? stepName_ : clip ? clip->name : std::string();
        const std::string kindOf = what;
        // What UNDO and REDO say: the edit in a person's words, and the clip it was on.
        static const char* const kWords[][2] = {{"clip", "a change to"}, {"start / end", "the start and end of"}, {"warp", "the warp of"}, {"tempo", "the tempo of"}, {"trim", "the trim of"},
                                                {"whole file", "the whole file of"}, {"make stems", "the stem groups of"}, {"clear stems", "clearing the stems of"}, {"import", "the import of"}};
        std::string words = kindOf;
        for (const auto& w : kWords)
          if (kindOf == w[0]) words = w[1] + (name.empty() ? std::string(" a pad") : std::string());
        std::string label = kindOf == "clear"      ? "cleared " + (name.empty() ? std::string("a pad") : name)
                            : kindOf == "grid"     ? "the grid size"
                            : kindOf == "quantize" ? "the launch quantize"
                            : kindOf == "stop pad" ? "a stop pad"
                            : name.empty()         ? words
                                                   : words + " " + name;
        undo_.push_back({std::move(before), std::move(ids), std::move(label), std::move(was)});
        if (undo_.size() > kMaxUndo) undo_.pop_front();
        if (steps_ < savedSteps_) savedSteps_ = -1;   // the saved one is on a branch that is gone
        steps_++;
        stepKey_ = key;
      }
      redo_.clear();
      stepAt_ = now;
      stepPress_ = presses_;
    }
  }
  if (kind == Change::Step || kind == Change::Aside) error_.clear();   // what arrives by itself leaves a message standing
  if (error) error->clear();
  return true;
}

bool Ui::importSelected(const std::string& path, std::string* error, const std::string& source) {
  if (looksLikeSong(path)) return importSong(path, error, source);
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
    clip.song.clear();
    clip.songFrom.clear();
    clip.songKey.clear();
    clip.songNotes.clear();
    clip.clearStems();
    clip.stemsOff = false;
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
  std::snprintf(b, sizeof b, "import: '%s', %lld frames at %d Hz", now ? now->name.c_str() : "?",
                now ? (long long)now->frames : 0, now ? now->rate : 0);
  note(b);
  tell("imported " + (now ? now->name : std::string("a file")));
  return true;
}

// ---- a Thunder Plus song on a pad (docs/DECISIONS.md 54) ---------------------------------------------------------------

namespace {
#if defined(__ANDROID__)
constexpr uint64_t kSongCacheBytes = 2ull << 30;
#else
constexpr uint64_t kSongCacheBytes = 8ull << 30;
#endif
}  // namespace

SongRenderer* Ui::songs() {
  if (!songs_ && !profileFolder_.empty()) songs_ = std::make_unique<SongRenderer>(profileFolder_ + "/songs");
  return songs_.get();
}

void Ui::setSongRenderer(std::unique_ptr<SongRenderer> renderer) {
  songJobs_.clear();
  songs_ = std::move(renderer);
  askSongs();
}

namespace {

// FNV-1a 64 in hex, the same everywhere and every time: a set may be shared, and a path or a content URI says too much.
std::string hashed(const std::string& text) {
  uint64_t h = 0xcbf29ce484222325ull;
  for (const unsigned char c : text) h = (h ^ c) * 0x100000001b3ull;
  char b[17];
  std::snprintf(b, sizeof b, "%016llx", (unsigned long long)h);
  return b;
}

}  // namespace

bool Ui::importSong(const std::string& path, std::string* error, const std::string& source) {
  // Which song this is, whatever its copy in the set is called: what the shell knows it by, else the picked file in full.
  std::string from = source;
  if (from.empty()) {
    std::error_code failed;
    const std::filesystem::path all = std::filesystem::absolute(std::filesystem::path(path), failed);
    from = failed ? path : all.lexically_normal().generic_string();
  }
  from = hashed(from);
  const int track = selectedTrack_, scene = selectedScene_;
  SongJob job;
  job.import = true;
  int index = -1;
  const bool done = edit([&](session::Set* set, std::string* why) {
    if (track < 0 || scene < 0) { *why = "press a pad first; the import goes into the pad you pressed last"; return false; }
    if (!set->inGrid(track, scene)) { *why = "that pad is no longer in the grid"; return false; }
    session::Cell cell = set->cell(track, scene);
    if (cell.kind == session::CellKind::Stop) { *why = "that pad is a stop; clear it first"; return false; }
    if (!songs()) { *why = "this build has no folder to keep rendered songs in"; return false; }
    std::string stored;
    if (!keepSong(setFolder_, path, &stored, why)) return false;
    job.song = stored;
    job.fresh = cell.kind != session::CellKind::Clip || !set->clip(cell.clip);
    if (!job.fresh) {
      session::Clip* clip = set->clip(cell.clip);
      index = cell.clip;
      // A song put there a moment ago and not ready yet is not something to go back to.
      const bool again = clip->songFrom == from;   // as what is on the pad now
      job.before = *clip;
      for (const SongJob& j : songJobs_)
        if (j.clip == index && j.import) job.before = j.before, job.fresh = j.fresh;
      clip->song = stored;
      clip->songFrom = from;
      clip->songKey.clear();
      clip->songNotes.clear();
      // The same song again: the faders of the STEM groups that stay are kept (followStems), from the last one that was
      // ready, and CLEAR stays. Another song has neither: its group 2 is not this one's.
      const session::Clip& was = job.before;
      const bool own = was.songFrom == from && !was.stemGroups.empty() &&
                       was.stemGroups.front().kind == session::StemGroup::Kind::Effect;
      clip->clearStems();
      if (own) std::copy(was.faders, was.faders + session::kStemIds, clip->faders);
      if (!again) clip->stemsOff = false;
      return true;
    }
    session::Clip clip;
    const size_t slash = path.find_last_of("/\\");
    const std::string file = slash == std::string::npos ? path : path.substr(slash + 1);
    clip.name = file.substr(0, file.find_last_of('.'));
    clip.color = kTrackColours[(size_t)track % (sizeof kTrackColours / sizeof kTrackColours[0])];
    clip.song = stored;
    clip.songFrom = from;
    cell.kind = session::CellKind::Clip;
    cell.clip = index = perform_.freeClip(*set);
    if (index >= perform::kEnginePads) { *why = "the set is full: 256 clips"; return false; }
    if ((size_t)index < set->clips.size()) set->clips[(size_t)index] = clip;
    else set->clips.push_back(clip);
    set->setCell(track, scene, cell);
    return true;
  }, "import", error);
  if (!done) return false;
  fileCheckFor_.clear();
  askSong(index, std::move(job));
  tell("rendering " + perform_.set().clip(index)->name);
  return true;
}

bool Ui::askSong(int index, SongJob job) {
  SongRenderer* const r = songs();
  const session::Clip* clip = perform_.set().clip(index);
  if (!r || !clip || !clip->fromSong()) return false;
  for (size_t i = songJobs_.size(); i-- > 0;)
    if (songJobs_[i].clip == index) {
      r->forget(songJobs_[i].id);
      songJobs_.erase(songJobs_.begin() + (std::ptrdiff_t)i);
    }
  job.clip = index;
  job.of = idOf(index);
  job.song = clip->song;
  // Always at one rate, whatever the device runs at: the engine converts a pad's rate, and a render stays good everywhere.
  job.id = r->requestFile(session::resolveSetPath(setFolder_, clip->song), songOptions_);
  songJobs_.push_back(std::move(job));
  return true;
}

void Ui::askSongs() {
  const session::Set& set = perform_.set();
  for (int i = 0; i < (int)set.clips.size(); i++)
    if (set.clips[(size_t)i].fromSong() && set.clipInUse(i)) askSong(i, SongJob());
}

void Ui::dropSongs() {
  for (const SongJob& job : songJobs_)
    if (songs_) songs_->forget(job.id);
  songJobs_.clear();
}

double Ui::songProgress(int index) const {
  for (const SongJob& job : songJobs_)
    if (job.clip == index && !job.stems) return job.progress;   // stems leave the pad as it is
  return -1.0;
}

double Ui::stemProgress(int index) const {
  for (const SongJob& job : songJobs_)
    if (job.clip == index && job.stems) return job.progress;
  return -1.0;
}

bool Ui::setClipStems(int index, std::vector<session::StemGroup> groups, std::string* error) {
  const bool clear = groups.empty();
  unsigned kept = 1u;   // REST
  for (const session::StemGroup& g : groups)
    if (g.id >= 1 && g.id <= session::kMaxStemGroups) kept |= 1u << g.id;
  if (const session::Clip* had = perform_.set().clip(index)) stepName_ = had->name;
  const bool done = edit([&](session::Set* set, std::string* why) {
    session::Clip* clip = set->clip(index);
    if (!clip || !clip->setStemGroups(std::move(groups))) { *why = "stems need a song clip and 1 to 8 groups"; return false; }
    clip->stemsOff = clear;
    // A group that is gone leaves no fader behind for the next one of its number.
    for (int id = 0; id < session::kStemIds; id++)
      if (clear || !(kept >> id & 1u)) clip->faders[id] = session::StemFader();
    return true;
  }, clear ? "clear stems" : "make stems", error);
  stepName_.clear();
  if (!done) return false;
  for (int id = 0; id < session::kStemIds; id++)
    if (clear || !(kept >> id & 1u)) perform_.setStemFader(index, id, session::StemFader());
  stemFail_.erase(index);
  askStems(index);
  return true;
}

bool Ui::followStems(int index, const std::vector<session::StemGroup>& song) {
  const session::Clip* clip = perform_.set().clip(index);
  if (!clip) return false;
  session::Clip after = *clip;
  if (!followSongStems(&after, song)) return false;
  const bool fresh = after.layers.empty() && !after.stemGroups.empty();
  // The app's own doing (decision 67): no UNDO step, REDO stays, a message stays, and a saved set stays saved.
  const bool clean = !checkUnsaved(false);
  if (!apply([&](session::Set* set, std::string*) {
        followSongStems(set->clip(index), song);
        return true;
      }, "stems", Change::Render, nullptr))
    return false;
  unsigned kept = song.empty() ? 0u : 1u;
  for (const session::StemGroup& g : song) kept |= 1u << g.id;
  for (int id = 0; id < session::kStemIds; id++)
    if (!(kept >> id & 1u)) perform_.setStemFader(index, id, session::StemFader());
  stemFail_.erase(index);
  if (clean) markSaved();   // (again: a fader of a group that is gone was reset just now)
  return fresh;
}

// ---- the stem clips (decision 62) --------------------------------------------------------------------------------------

void Ui::forgetStems() {
  for (int& last : lastStem_) last = -1;
  pickedSeen_ = -1;
  stemFail_.clear();
}

bool Ui::stemClipOn(int index, int track) const {
  const session::Set& set = perform_.set();
  const session::Clip* clip = set.clip(index);
  if (!clip || clip->stemGroups.empty()) return false;
  for (int s = 0; s < set.sceneCount() && set.inGrid(track, s); s++) {
    const session::Cell& cell = set.cell(track, s);
    if (cell.kind == session::CellKind::Clip && cell.clip == index) return true;
  }
  return false;
}

void Ui::noteStems() {
  const session::Set& set = perform_.set();
  const int picked = set.inGrid(selectedTrack_, selectedScene_) ? selectedTrack_ * session::kMaxScenes + selectedScene_ : -1;
  const int chosen = picked < 0 ? -1 : set.clipAt(selectedTrack_, selectedScene_);
  if (picked != pickedSeen_ && chosen >= 0 && stemClipOn(chosen, selectedTrack_)) lastStem_[selectedTrack_] = chosen;
  pickedSeen_ = picked;
  for (int t = 0; t < set.trackCount(); t++) {
    const int playing = perform_.playingClip(t);
    if (playing >= 0 && stemClipOn(playing, t)) lastStem_[t] = playing;
  }
}

int Ui::stemTarget(int track) const {
  if (track < 0 || track >= perform_.set().trackCount()) return -1;
  const int playing = perform_.playingClip(track);
  if (playing >= 0 && stemClipOn(playing, track)) return playing;
  // Stopped: the picked one, as the page shows it; else the one that was last.
  const int chosen = perform_.set().inGrid(selectedTrack_, selectedScene_) ? perform_.set().clipAt(selectedTrack_, selectedScene_) : -1;
  if (selectedTrack_ == track && chosen >= 0 && stemClipOn(chosen, track)) return chosen;
  return lastStem_[track] >= 0 && stemClipOn(lastStem_[track], track) ? lastStem_[track] : -1;
}

int Ui::stemClip() const {
  const session::Set& set = perform_.set();
  const int track = selectedTrack_ >= 0 && selectedTrack_ < set.trackCount() ? selectedTrack_ : 0;
  const int playing = perform_.playingClip(track);
  const session::Clip* on = playing >= 0 ? set.clip(playing) : nullptr;
  if (on && !on->stemGroups.empty()) return playing;
  const int chosen = set.inGrid(selectedTrack_, selectedScene_) ? set.clipAt(selectedTrack_, selectedScene_) : -1;
  if (const session::Clip* c = chosen >= 0 ? set.clip(chosen) : nullptr; c && c->fromSong()) return chosen;
  return on && on->fromSong() ? playing : -1;
}

bool Ui::hasGroup(int index, int id) const {
  const session::Clip* clip = perform_.set().clip(index);
  if (!clip || clip->stemGroups.empty()) return false;
  if (id == 0) return true;
  for (const session::StemGroup& g : clip->stemGroups)
    if (g.id == id) return true;
  return false;
}

namespace {
// A cut's way: off at one end (the bottom for a low cut, the top for a high cut), 20 Hz .. 20 kHz by the octave.
constexpr double kCutLow = 20.0, kCutHigh = 20000.0;
double cutHz(bool high, double place) {
  const int p = (int)std::lround(std::min(1.0, std::max(0.0, place)) * 1000.0);
  if (p == (high ? 1000 : 0)) return 0.0;
  return kCutLow * std::pow(kCutHigh / kCutLow, high ? p / 999.0 : (p - 1) / 999.0);
}
double cutPlace(bool high, double hz) {
  if (!(hz > 0.0)) return high ? 1.0 : 0.0;
  const double x = std::min(1.0, std::max(0.0, std::log(hz / kCutLow) / std::log(kCutHigh / kCutLow)));
  return (high ? std::round(x * 999.0) : 1.0 + std::round(x * 999.0)) / 1000.0;
}
std::string cutText(double hz) {
  char b[16];
  if (!(hz > 0.0)) return "OFF";
  if (hz < 999.5) std::snprintf(b, sizeof b, "%.0f Hz", hz);
  else std::snprintf(b, sizeof b, "%.1f kHz", hz / 1000.0);
  return b;
}
}  // namespace

double Ui::stemPlace(int clip, session::MidiTarget target, int id) const {
  const session::StemFader f = perform_.stemFader(clip, id);
  if (target == session::MidiTarget::StemLevel) return session::MixerState::faderFor(f.level) / 255.0;   // the track fader's law
  const bool high = target == session::MidiTarget::StemHighCut;
  return cutPlace(high, high ? f.highCutHz : f.lowCutHz);
}

void Ui::stemPut(int clip, session::MidiTarget target, int id, double place) {
  session::StemFader f = perform_.stemFader(clip, id);
  if (target == session::MidiTarget::StemLevel) f.level = session::MixerState::faderGain(std::min(1.0, std::max(0.0, place)) * 255.0);
  else if (target == session::MidiTarget::StemHighCut) f.highCutHz = cutHz(true, place);
  else f.lowCutHz = cutHz(false, place);
  perform_.setStemFader(clip, id, f);
}

// After the plain render: a clip whose stems are made costs a file read. A plain render still on its way asks for them
// when it lands (takeSongs).
void Ui::askStems(int index) {
  SongRenderer* const r = songs();
  const session::Clip* clip = perform_.set().clip(index);
  for (size_t i = songJobs_.size(); i-- > 0;) {
    if (songJobs_[i].clip != index) continue;
    if (!songJobs_[i].stems) return;
    if (r) r->forget(songJobs_[i].id);
    songJobs_.erase(songJobs_.begin() + (std::ptrdiff_t)i);
  }
  if (!r || !clip || !clip->fromSong() || clip->stemGroups.empty()) return;
  stemFail_.erase(index);
  SongJob job;
  job.stems = true;
  job.clip = index;
  job.of = idOf(index);
  job.song = clip->song;
  job.id = r->requestStemsFile(session::resolveSetPath(setFolder_, clip->song), songOptions_, clip->stemGroups);
  songJobs_.push_back(std::move(job));
}

void Ui::takeSongs() {
  // Layers read on the side for a job that is gone (CLEAR, another import) are not held on to.
  bool stemsDue = false;
  for (const SongJob& job : songJobs_) stemsDue = stemsDue || job.stems;
  if (!stemsDue) perform_.dropPreparedStems();
  if (songJobs_.empty() || !songs_) return;
  for (size_t i = 0; i < songJobs_.size();) {
    SongJob& waiting = songJobs_[i];
    waiting.clip = clipOf(waiting.of);   // an undo may have moved it
    const session::Clip* clip = perform_.set().clip(waiting.clip);
    const bool wanted = clip && clip->song == waiting.song && perform_.set().clipInUse(waiting.clip);
    const SongState state = wanted ? songs_->state(waiting.id) : SongState();
    if (state.status == SongStatus::Waiting || state.status == SongStatus::Rendering) {
      waiting.progress = state.progress;
      i++;
      continue;
    }
    // Stems that are made are read into layers on the side first: the job waits, and the window goes on.
    if (wanted && waiting.stems && state.status == SongStatus::Ready && !clip->stemGroups.empty() && clip->songKey == state.key &&
        state.stemKey == stemsKey(state.key, clip->stemGroups)) {
      session::Clip next = *clip;
      applyStems(&next, state.stemKey, state.layers);
      if (!perform_.prepareStems(waiting.clip, next)) {
        waiting.progress = 1.0;
        i++;
        continue;
      }
    }
    // From here on it is off the list: the edits below may start others.
    const SongJob job = std::move(waiting);
    songJobs_.erase(songJobs_.begin() + (std::ptrdiff_t)i);
    if (!wanted) {
      songs_->forget(job.id);
      continue;
    }
    const std::string name = clip->name;
    if (job.stems) {
      // The plain render stays as it is whatever happens here.
      if (state.status == SongStatus::Ready && !clip->stemGroups.empty() && clip->songKey == state.key &&
          state.stemKey == stemsKey(state.key, clip->stemGroups)) {
        bool same = clip->stemKey == state.stemKey && clip->layers.size() == state.layers.size();
        for (size_t k = 0; same && k < state.layers.size(); k++) same = clip->layers[k].file == state.layers[k].file;
        // Even the same layers are applied: their files may have just been made again, and the pad reads them then.
        const bool put = apply([&](session::Set* set, std::string*) {
          applyStems(set->clip(job.clip), state.stemKey, state.layers);
          return true;
        }, "stems", Change::Render, nullptr);
        fold(job.of, [&](session::Set* set, int index) {
          session::Clip* c = set->clip(index);
          if (c->song == job.song && c->songKey == state.key && !c->stemGroups.empty() && state.stemKey == stemsKey(state.key, c->stemGroups))
            applyStems(c, state.stemKey, state.layers);
        });
        if (put && !same) {
          // A voice that is sounding plays the old pad until it starts again: the faders act from there.
          std::string when;
          for (int t = 0; t < perform_.set().trackCount() && when.empty(); t++)
            if (perform_.playingClip(t) == job.clip)
              when = perform_.set().clip(job.clip)->loop ? ". Their faders act from the next loop" : ". Their faders act from the next launch";
          say(name + ": its stems are ready" + when);
        }
      } else if (state.status == SongStatus::Failed) {
        stemFail_[job.clip] = state.message.empty() ? "the stems could not be rendered" : state.message;
        say(name + ": " + stemFail_[job.clip]);
      }
      songs_->forget(job.id);
      continue;
    }
    if (state.status == SongStatus::Ready) {
      fold(job.of, [&](session::Set* set, int index) {
        session::Clip* c = set->clip(index);
        if (c->song == job.song && (c->songKey != state.key || c->audio != state.song.wavPath)) applySong(c, state.key, state.song);
      });
      std::string news;
      if (clip->songKey != state.key || clip->audio != state.song.wavPath) {
        const bool put = apply([&](session::Set* set, std::string*) {
          applySong(set->clip(job.clip), state.key, state.song);
          return true;
        }, "song", Change::Render, nullptr);
        if (put) {
          fileCheckFor_.clear();
          const session::Clip* now = perform_.set().clip(job.clip);
          char b[192];
          const int beats = (int)std::lround(now->beats());
          if (now->bpm > 0.0) std::snprintf(b, sizeof b, "%s is ready: %d beats at %.0f BPM", name.c_str(), beats, now->bpm);
          else std::snprintf(b, sizeof b, "%s is ready", name.c_str());
          news = std::string(b) + (now->songNotes.empty() ? "" : ". SONG lists what is missing");
        }
      }
      // STEM in the song is a wish for stems: they are made without asking, now that the clip plays.
      // (As the song itself: not a step of UNDO, and the history's copies of the clip follow too.)
      if (state.song.info.stemsRead) {
        fold(job.of, [&](session::Set* set, int index) {
          session::Clip* c = set->clip(index);
          if (c->song == job.song && c->songKey == state.key) followSongStems(c, state.song.info.stemGroups);
        });
        if (followStems(job.clip, state.song.info.stemGroups)) news = news.empty() ? name + ": making its stems" : news + ". Making its stems";
      }
      if (!news.empty()) say(news);
    } else {
      const std::string why = state.message.empty() ? "the song could not be rendered" : state.message;
      if (job.import) {
        // The pad goes back to what it was, here and in the history.
        const auto revert = [&](session::Set* set, int index) {
          if (!job.fresh) {
            *set->clip(index) = job.before;
            return;
          }
          for (session::Cell& cell : set->cells)
            if (cell.kind == session::CellKind::Clip && cell.clip == index) cell = session::Cell();
        };
        apply([&](session::Set* set, std::string*) {
          revert(set, job.clip);
          return true;
        }, "song", Change::App, nullptr);
        fold(job.of, [&](session::Set* set, int index) {
          if (set->clip(index)->song == job.song) revert(set, index);
        });
        // A step whose edit is now nothing is no step.
        const std::string now = textOf(writable());
        while (!undo_.empty()) {
          session::Set was = undo_.back().set;
          was.bpm = perform_.bpm();
          perform_.mixer().store(&was);
          if (textOf(was) != now) break;
          undo_.pop_back();
          steps_--;
        }
        errorSerial_++, error_ = name + " did not render: " + why;
        // What it goes back to may be a song that was not ready either.
        if (!job.fresh && job.before.fromSong()) askSong(job.clip, SongJob());
      }
      say(name + " did not render: " + why);
    }
    songs_->forget(job.id);
    if (state.status == SongStatus::Ready) askStems(job.clip);
  }
  if (!songJobs_.empty()) return;
  // All there: what this set plays stays, and of the rest only the newest few gigabytes.
  std::set<std::string> keep;
  const auto kept = [&keep](const session::Set& set) {
    for (const session::Clip& clip : set.clips) {
      if (!clip.songKey.empty()) keep.insert(clip.songKey);
      if (!clip.stemKey.empty()) keep.insert(clip.stemKey);
    }
  };
  kept(perform_.set());
  for (const std::deque<Step>* list : {&undo_, &redo_})   // UNDO and REDO bring these back without rendering
    for (const Step& step : *list) kept(step.set);
  songs_->prune(kSongCacheBytes, std::move(keep));
}

void Ui::detectTempo(int index, bool follow, bool trim, bool warp) {
  const session::Clip* clip = perform_.set().clip(index);
  if (!clip || clip->audio.empty()) return;
  Found job;
  job.clip = index;
  job.id = idOf(index);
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
    const int index = clipOf(f.id);
    const session::Clip* clip = perform_.set().clip(index);
    // An import's listening is the app's own doing: it goes wherever that clip is, in the history too. FIND, TRIM and WARP
    // are a person's, and a step; theirs is dropped when the clip has gone.
    const bool byItself = f.follow;
    const auto put = [&f](session::Clip* c) {
      c->warp.clear();   // one steady tempo, or the new markers
      c->bpm = f.bpm;
      if (f.warp) {
        for (int64_t at : f.beats)
          if (at >= 0 && at <= c->frames && c->warp.size() < session::Clip::kMaxWarp && (c->warp.empty() || at > c->warp.back().frame + 64))
            c->warp.push_back({at, (double)c->warp.size()});
        if (c->warp.size() < 2) c->warp.clear();
        // The beat a loop ends on is not in it: nothing sounds there. A file that stops about a beat after its last one was
        // cut on that beat, and when that makes whole bars from its start, all of it is the loop.
        bool cut = false;
        if (c->warp.size() >= 3) {
          const session::WarpMarker last = c->warp.back();
          const double beat = (double)(last.frame - c->warp[c->warp.size() - 2].frame), rest = (double)(c->frames - last.frame);
          if (std::fabs(rest / beat - 1.0) < 0.2) {
            c->warp.push_back({c->frames, last.beat + 1.0});
            cut = (double)c->warp.front().frame < 0.15 * beat && (c->warp.size() - 1) % 4 == 0;
          }
        }
        if (!c->warp.empty()) {
          // Whole beats: of the part that was chosen, or whole bars from the first downbeat when it is all of the file.
          const bool all = c->start == 0 && c->end == 0;
          double from = std::max(c->warp.front().beat, std::round(c->beatAt((double)(!all ? c->start : cut ? c->warp.front().frame : f.downbeat))));
          double to = std::round(c->beatAt((double)c->regionEnd()));
          if (all || to > c->warp.back().beat) to = std::min(to, c->warp.back().beat);
          if (all && to - from >= 4.0) to = from + std::floor((to - from) / 4.0) * 4.0;
          if (to <= from) from = c->warp.front().beat, to = c->warp.back().beat;
          c->setRegion((int64_t)std::llround(c->frameAt(from)), (int64_t)std::llround(c->frameAt(to)));
        }
        c->sync = c->keepPitch = true;
        return;
      }
      if (f.follow && f.exact) c->sync = true;
      if (f.trim && !f.exact && f.loopBeats > 0) {
        c->setRegion(f.downbeat, f.downbeat + (int64_t)std::llround((double)f.loopBeats * 60.0 / f.bpm * (double)f.rate));
        c->sync = true;
      } else if (f.trim) {
        c->setRegion(0, 0);
      }
    };
    if (byItself && f.bpm > 0.0) {
      fold(f.id, [&](session::Set* set, int at) {
        session::Clip* c = set->clip(at);
        if (c->audio == f.audio && c->bpm <= 0.0) put(c);   // one with a tempo has it from someone
      });
    }
    if (!clip || clip->audio != f.audio) continue;   // it has another file by now
    if (!byItself && !perform_.set().clipInUse(index)) continue;
    if (f.bpm <= 0.0) {
      // A person asked: on a phone, which has no line of news, that is said over the track heads.
      if (byItself) say("imported " + clip->name + ": no tempo found");
      else refuse("no tempo found in " + clip->name);
      continue;
    }
    apply([&](session::Set* set, std::string*) {
      put(set->clip(index));
      return true;
    }, f.warp ? "warp" : f.trim ? "trim" : "tempo", byItself ? Change::App : Change::Step, nullptr);
    char b[160];
    const session::Clip* heard = perform_.set().clip(index);
    const char* const name = heard->name.c_str();
    const double beats = std::round(heard->beats() * 100.0) / 100.0;
    if (heard->warped())
      std::snprintf(b, sizeof b, "warped %s: %d beats, about %.2f BPM", name, (int)heard->warp.size(), heard->bpm);
    else if (f.trim)
      std::snprintf(b, sizeof b, "trimmed %s to %g beat%s", name, beats, beats == 1.0 ? "" : "s");
    else if (byItself)
      std::snprintf(b, sizeof b, "imported %s: %g beat%s at %g BPM", name, beats, beats == 1.0 ? "" : "s", std::round(heard->bpm * 100.0) / 100.0);
    else
      std::snprintf(b, sizeof b, "%s is %g BPM", name, std::round(heard->bpm * 100.0) / 100.0);
    if (byItself) say(b);
    else tell(b);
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

// The wave's edges a step earlier or later. The start takes the whole part with it, in hundredths of a second; the end goes
// by beats. A warped clip goes by its beats at both.
void Ui::stepEdge(int edge, int way) {
  const session::Clip* clip = perform_.set().clip(perform_.set().clipAt(selectedTrack_, selectedScene_));
  if (!clip || clip->audio.empty() || clip->frames <= 0 || (edge != 1 && edge != 2) || (way != -1 && way != 1)) return;
  steppedAt_ = ImGui::GetTime();   // a finger is among the step buttons: see the wave's tap
  tapAt_ = -1.0;
  const int64_t from = clip->start, to = clip->regionEnd();
  if (clip->warped()) {
    const auto beatsOn = [&](int64_t frame, double n) { return (int64_t)std::llround(clip->frameAt(clip->beatAt((double)frame) + n)); };
    if (edge == 1) {
      if (way < 0 ? beatsOn(from, -1.0) >= 0 : beatsOn(to, 1.0) <= clip->frames) setRegion(beatsOn(from, way), beatsOn(to, way));
    } else if (way < 0 ? beatsOn(to, -1.0) > from : beatsOn(to, 1.0) <= clip->frames) {
      setRegion(from, beatsOn(to, way));
    }
    return;
  }
  const int64_t fine = std::max<int64_t>(1, clip->rate / 100);
  const int64_t step = clip->bpm > 0.0 ? (int64_t)std::llround(60.0 / clip->bpm * (double)clip->rate) : fine;
  if (edge == 1 && way < 0) {
    if (from > 0) setRegion(std::max<int64_t>(0, from - fine), to - std::min(from, fine));
  } else if (edge == 1) {
    setRegion(from + fine, to + fine);
  } else {
    setRegion(from, way < 0 ? std::max(from + session::Clip::kMinRegion, to - step) : to + step);
  }
}

void Ui::pickEdge(int edge) {
  pickedEdge_ = edge == 1 || edge == 2 ? edge : 0;
  pickedEdgeClip_ = perform_.set().clipAt(selectedTrack_, selectedScene_);
  stepFor_ = 0;   // a new pick places the step buttons anew
}

// ZOOM - and +: about the place touched last, or the middle when that is out of sight.
void Ui::zoomStep(double by) {
  zoomWave(by, focus_ >= viewFrom_ && focus_ <= viewTo_ ? focus_ : 0.5 * (viewFrom_ + viewTo_));
}

void Ui::waveBand(float left, float top, float width, float height) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  ImGuiIO& io = ImGui::GetIO();
  const float smallSize = ImGui::GetFontSize() * 0.82f;
  const ImVec2 a(left, top), b(left + width, top + height);
  dl->AddRectFilled(a, b, kPanel);
  dl->AddRect(a, b, kInk);
  const int index = perform_.set().clipAt(selectedTrack_, selectedScene_);
  const session::Clip* clip = perform_.set().clip(index);
  if (clip && (clip->audio.empty() || clip->frames <= 0)) clip = nullptr;
  if (!clip) {
    pickedEdge_ = dragEdge_ = 0;
    const char* const say = phone_ ? "EDIT: press a pad that has a file to see its wave" : "pick a pad that has a file to see its wave";
    write(dl, gFont, smallSize, ImVec2(a.x + S(10), a.y + S(10)), kMuted, fit(say, gFont, smallSize, width - S(20)).c_str());
    return;
  }
  const double frames = (double)clip->frames;
  // A grid of its beats, counted from its start; the edges snap to it when the tempo is known.
  const double beat = clip->bpm > 0.0 ? 60.0 / clip->bpm * (double)clip->rate : 0.0;
  askPeaks(clip->audio);
  const float w = b.x - a.x, mid = (a.y + b.y) * 0.5f, half = (b.y - a.y) * 0.5f - S(3);
  if (viewFor_ != clip->audio || viewTo_ > frames || viewTo_ <= viewFrom_) {
    viewFor_ = clip->audio;
    viewFrom_ = 0.0;
    viewTo_ = frames;
    focus_ = (double)clip->start;
    pickedEdge_ = 0;
  }
  if (pickedEdgeClip_ != index) pickedEdge_ = 0;
  double span = viewTo_ - viewFrom_;
  auto xOf = [&](double frame) { return a.x + (float)((frame - viewFrom_) / span) * w; };
  const auto inView = [&](int64_t frame) { return (double)frame >= viewFrom_ - 0.5 && (double)frame <= viewTo_ + 0.5; };
  auto frameOf = [&](float x) { return (int64_t)(viewFrom_ + (double)std::min(1.0f, std::max(0.0f, (x - a.x) / w)) * span); };
  const auto onBeat = [&](int64_t at) { return (int64_t)std::llround(clip->frameAt(std::round(clip->beatAt((double)at)))); };
  const float beatW = clip->warped() ? (float)(w * (double)clip->regionFrames() / span / std::max(1.0, clip->beats())) : 0.0f;
  waveBox_ = rectOf(a, b);
  // A marker is taken only where beats are far enough apart to tell. A finger needs more room than a mouse, and must be
  // able to scroll between two of them.
  const bool markersTaken = gDisplay.touch ? beatW >= S(44) : beatW > S(10);
  const float markReach = gDisplay.touch ? std::min(S(14), beatW * 0.25f) : S(14);

  // The two step buttons beside the picked edge. They are made before the wave, so a press on them is not one on it.
  bool stepHit[2] = {false, false};
  const float stepW = std::min(S(40), w * 0.2f), stepH = std::min(S(36), height - S(20));
  if (pickedEdge_ && stepH >= S(28)) {
    const float both = 2.0f * stepW + S(4), away = S(24);
    // They are placed by a pick, a scroll or a zoom and then stay, under the finger, however far the edge is stepped.
    if (stepFor_ != pickedEdge_ || stepViewFrom_ != viewFrom_ || stepViewTo_ != viewTo_ || stepWave_ != w) {
      const float edge = xOf((double)(pickedEdge_ == 1 ? clip->start : clip->regionEnd()));
      // Inside the part that plays; on the other side where the window's edge is in the way.
      float x = pickedEdge_ == 1 ? edge + away : edge - away - both;
      if (x + both > b.x - S(2)) x = edge - away - both;
      if (x < a.x + S(2)) x = edge + away;
      stepLeft_ = std::max(a.x + S(2), std::min(x, b.x - S(2) - both)) - a.x;
      stepFor_ = pickedEdge_;
      stepViewFrom_ = viewFrom_;
      stepViewTo_ = viewTo_;
      stepWave_ = w;
    }
    const float x = a.x + stepLeft_;
    for (int i = 0; i < 2; i++) {
      const ImVec2 at(x + (float)i * (stepW + S(4)), a.y + S(2));
      ImGui::SetCursorScreenPos(at);
      stepHit[i] = ImGui::InvisibleButton(i ? "##later" : "##earlier", ImVec2(stepW, stepH));
      stepBox_[i] = rectOf(at, ImVec2(at.x + stepW, at.y + stepH));
      const int edgeNow = pickedEdge_, way = i ? 1 : -1;
      spot(stepBox_[i], [this, edgeNow, way] { stepEdge(edgeNow, way); });
    }
  }

  // IN and OUT, at the foot of their edges; each takes a press on a place a finger can hit.
  // (under the step buttons; a tap anywhere near an edge picks it too)
  const float tagW = S(28), tagH = S(18), hitH = std::max(tagH, std::min(S(34), height - S(38)));
  // One that is out of sight has no tag, and leaves the other its whole place.
  const auto tagsAt = [&](int64_t from, int64_t to, float out[2]) {
    out[0] = !inView(from) ? a.x - tagW - S(2) : session::within(xOf((double)from), a.x, b.x - (inView(to) ? 2.0f * tagW + S(2) : tagW));
    out[1] = std::min(b.x - tagW, std::max(xOf((double)to) - tagW, out[0] + tagW + S(2)));
  };
  const bool seen[2] = {inView(clip->start), inView(clip->regionEnd())};
  float tagX[2];
  tagsAt(clip->start, clip->regionEnd(), tagX);
  for (int i = 0; i < 2; i++) {
    edgeBox_[i] = Box();
    if (!seen[i]) continue;
    const float grow = S(6);
    float x0 = tagX[i] - grow, x1 = tagX[i] + tagW + grow;
    if (seen[0] && seen[1] && tagX[1] - (tagX[0] + tagW) < 2.0f * grow) {
      const float between = (tagX[0] + tagW + tagX[1]) * 0.5f;
      if (i == 0) x1 = between;
      else x0 = between;
    }
    edgeBox_[i] = rectOf(ImVec2(std::max(a.x, x0), b.y - hitH), ImVec2(std::min(b.x, x1), b.y));
    spot(edgeBox_[i], [this, i] { pickEdge(i + 1); });
  }

  ImGui::SetCursorScreenPos(a);
  ImGui::InvisibleButton("##wave", ImVec2(w, b.y - a.y));
  if (ImGui::IsItemActivated()) {
    const ImVec2 m = io.MousePos;
    const int64_t at = frameOf(m.x);
    press_ = Press();
    press_.at = m;
    press_.box = waveBox_;
    press_.clip = index;
    press_.start = dragStart_ = clip->start;
    press_.end = dragEnd_ = clip->regionEnd();
    focus_ = (double)at;
    dragFrom_ = (double)at;
    const float reachEdge = S(gDisplay.touch ? 22 : 18);
    const float toStart = inView(dragStart_) ? std::fabs(m.x - xOf((double)dragStart_)) : FLT_MAX;
    const float toEnd = inView(dragEnd_) ? std::fabs(m.x - xOf((double)dragEnd_)) : FLT_MAX;
    dragEdge_ = toStart <= toEnd ? 1 : 2;
    const float edge = std::min(toStart, toEnd);
    const int tag = edgeBox_[0].contains(m) ? 1 : edgeBox_[1].contains(m) ? 2 : 0;
    press_.edge = tag ? tag : edge <= reachEdge ? dragEdge_ : 0;
    // Close in, or among markers, only what is under the finger is taken; anywhere else it moves the view.
    float reach = edge;
    if (!tag && clip->warped() && markersTaken) {
      for (size_t i = 0; i < clip->warp.size(); i++) {
        const float d = std::fabs(m.x - xOf((double)clip->warp[i].frame));
        if (d < std::min(reach, markReach) && d + S(1) < edge) {
          reach = d;
          dragEdge_ = 3;
          press_.edge = 0;
          dragMark_ = (int)i;
          dragFrame_ = clip->warp[i].frame;
        }
      }
    }
    // An edge is taken only near it; a drag anywhere else moves the view, which all of the file has nowhere to go.
    if (dragEdge_ != 3) {
      press_.grabbed = press_.edge != 0;
      dragEdge_ = press_.edge ? press_.edge : 4;
    }
  }
  if (ImGui::IsItemHovered() && io.MouseWheel != 0.0f) {
    zoomWave(std::pow(1.3, (double)io.MouseWheel), (double)frameOf(io.MousePos.x));
    span = viewTo_ - viewFrom_;
  }
  // The clip, its part or the wave's place changed under the hand: what it held is let go of, and nothing is edited.
  if (dragEdge_ && (press_.clip != index || press_.start != clip->start || press_.end != clip->regionEnd() || !same(press_.box, waveBox_) ||
                    (dragEdge_ == 3 && dragMark_ >= (int)clip->warp.size())))
    dragEdge_ = 0;
  if (dragEdge_ && ImGui::IsItemActive()) {
    const ImVec2 m = io.MousePos;
    // A finger wanders a few points in a tap; a mouse does not, and it can want a marker moved by two pixels.
    if (!press_.moved && std::hypot(m.x - press_.at.x, m.y - press_.at.y) > S(gDisplay.touch ? 8 : 1.5f)) press_.moved = true;
    if (press_.moved) {
      int64_t at = frameOf(m.x);
      if (press_.grabbed) {   // from where it was, by how far the finger went
        const int64_t had = dragEdge_ == 1 ? press_.start : press_.end;
        at = std::max<int64_t>(0, std::min<int64_t>(clip->frames, had + at - (int64_t)dragFrom_));
      }
      if (dragEdge_ == 4) {
        const double by = dragFrom_ - (double)at, from = std::min(frames - span, std::max(0.0, viewFrom_ + by));
        viewFrom_ = from;
        viewTo_ = from + span;
      } else if (dragEdge_ == 3) {
        const std::vector<session::WarpMarker>& marks = clip->warp;
        const int64_t low = dragMark_ > 0 ? marks[(size_t)dragMark_ - 1].frame + 256 : 0;
        const int64_t high = dragMark_ + 1 < (int)marks.size() ? marks[(size_t)dragMark_ + 1].frame - 256 : clip->frames;
        if (low <= high) dragFrame_ = std::min(high, std::max(low, at));
      } else if (dragEdge_ == 1) {
        if (clip->warped() && !io.KeyShift) at = std::max<int64_t>(0, onBeat(at));
        dragStart_ = std::min(at, dragEnd_ - session::Clip::kMinRegion);
      } else {
        // The end lands on whole beats from the start; Shift, or an unknown tempo, leaves it free.
        if (clip->warped() && !io.KeyShift) {
          at = (int64_t)std::llround(clip->frameAt(clip->beatAt((double)dragStart_) + std::max(1.0, std::round(clip->beatAt((double)at) - clip->beatAt((double)dragStart_)))));
        } else if (beat > 0.0 && !io.KeyShift)
          at = dragStart_ + (int64_t)std::llround(std::max(1.0, std::round((double)(at - dragStart_) / beat)) * beat);
        dragEnd_ = std::max(std::min(at, clip->frames), dragStart_ + session::Clip::kMinRegion);
      }
    }
  } else if (dragEdge_) {   // let go: applied once, because it rebuilds the clip's samples
    const int let = std::exchange(dragEdge_, 0);
    if (!press_.moved) {   // a tap: an edge is picked; two of them elsewhere show all of the file
      if (press_.edge) {
        pickEdge(press_.edge);
        tapAt_ = -1.0;
      } else if (ImGui::GetTime() - steppedAt_ < 0.6) {
        // A tap that just missed a step button, or came with the next step: it neither unpicks nor counts.
        tapAt_ = -1.0;
      } else if (tapAt_ >= 0.0 && tapClip_ == index && ImGui::GetTime() - tapAt_ <= (double)io.MouseDoubleClickTime && std::hypot(press_.at.x - tapPos_.x, press_.at.y - tapPos_.y) <= S(16)) {
        tapAt_ = -1.0;
        pickedEdge_ = 0;
        viewFrom_ = 0.0;
        viewTo_ = frames;
        if (clip->start != 0 || clip->end != 0) {
          // Its own step of UNDO, not one with the drag or the steps before it.
          edit([&](session::Set* set, std::string*) {
            session::Clip* c = set->clip(index);
            if (c) c->setRegion(0, 0);
            return c != nullptr;
          }, "whole file");
        }
      } else {
        pickedEdge_ = 0;
        tapAt_ = ImGui::GetTime();
        tapPos_ = press_.at;
        tapClip_ = index;
      }
    } else if (tapAt_ = -1.0; let == 3) {
      const int mark = dragMark_;
      if (dragFrame_ != clip->warp[(size_t)mark].frame) {
        edit([&](session::Set* set, std::string*) {
          session::Clip* c = set->clip(index);
          // An edge on that beat goes with it.
          const int64_t was = c->warp[(size_t)mark].frame;
          const int64_t start = std::llabs(c->start - was) <= 1 ? dragFrame_ : c->start, end = std::llabs(c->regionEnd() - was) <= 1 ? dragFrame_ : c->regionEnd();
          c->warp[(size_t)mark].frame = dragFrame_;
          c->setRegion(start, end);
          return true;
        }, "warp");
      }
    } else if (let != 4) {
      pickEdge(let);
      if (dragStart_ != clip->start || dragEnd_ != clip->regionEnd()) setRegion(dragStart_, dragEnd_);
    }
    clip = perform_.set().clip(index);
    if (!clip) return;
  }
  // The arrow keys step the picked edge.
  if (pickedEdge_ && !io.WantTextInput && !mapping_ && !ImGui::IsAnyItemActive() &&
      !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) stepEdge(pickedEdge_, -1);
    else if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) stepEdge(pickedEdge_, 1);
  }
  for (int i = 0; i < 2; i++)
    if (stepHit[i] && pickedEdge_) stepEdge(pickedEdge_, i ? 1 : -1);
  clip = perform_.set().clip(index);
  if (!clip) return;

  const bool moving = dragEdge_ && press_.moved;
  const int64_t from = moving ? dragStart_ : clip->start, to = moving ? dragEnd_ : clip->regionEnd();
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
      if (markersTaken) dl->AddTriangleFilled(ImVec2(x - S(4), a.y), ImVec2(x + S(4), a.y), ImVec2(x, a.y + S(7)), held ? kPink : kGreen);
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
    write(dl, gFont, smallSize, ImVec2(a.x + S(10), mid), kMuted, "reading the file...");
  }
  if (clip->warped() && beatW > S(3) && !markersTaken && gDisplay.touch && !pickedEdge_) {
    const char* const say = "ZOOM IN TO MOVE A MARKER";
    const float sayW = gFont->CalcTextSizeA(smallSize, FLT_MAX, 0.0f, say).x;
    if (sayW + S(16) <= w && b.y - a.y >= S(48)) {
      const ImVec2 at(a.x + (w - sayW) * 0.5f, a.y + S(10));
      dl->AddRectFilled(ImVec2(at.x - S(4), at.y - S(1)), ImVec2(at.x + sayW + S(4), at.y + smallSize + S(1)), kPanel);
      write(dl, gFont, smallSize, at, kInk, say);
    }
  }
  dl->AddRectFilled(ImVec2(x0 - S(1), a.y), ImVec2(x0 + S(2), b.y), kPink);
  dl->AddRectFilled(ImVec2(x1 - S(2), a.y), ImVec2(x1 + S(1), b.y), kPink);
  if (perform_.playingClip(selectedTrack_) == index) {
    const double at = perform_.clipProgress(selectedTrack_);
    // In a warped clip it moves over the file as unevenly as that was played.
    const double place = clip->warped() ? clip->frameAt(clip->beatAt((double)from) + at * clip->beats()) : (double)from + at * (double)(to - from);
    if (at >= 0.0) dl->AddLine(ImVec2(xOf(place), a.y), ImVec2(xOf(place), b.y), kPink, S(2));
  }
  tagsAt(from, to, tagX);
  for (int i = 0; i < 2; i++) {
    if (!inView(i ? to : from)) continue;
    const bool picked = pickedEdge_ == i + 1;
    const ImVec2 p(tagX[i], b.y - tagH), q(p.x + tagW, b.y);
    dl->AddRectFilled(p, q, picked ? kInk : kPink);
    const char* const word = i ? "OUT" : "IN";
    const float size = tiny(), wide = gBold->CalcTextSizeA(size, FLT_MAX, 0.0f, word).x;
    write(dl, gBold, size, ImVec2(p.x + (tagW - wide) * 0.5f, p.y + (tagH - size) * 0.5f), picked ? kInverse : kInk, word);
  }
  dl->PopClipRect();
  if (pickedEdge_ && stepBox_[0].valid)
    for (int i = 0; i < 2; i++) {
      const Box& box = stepBox_[i];
      drawCell(dl, box.min, box.max, nullptr, i ? ">" : "<", kPanel, kInk);
    }
}

bool Ui::clearSelected(std::string* error) {
  const int track = selectedTrack_, scene = selectedScene_;
  const int clip = perform_.set().clipAt(track, scene);
  const bool playing = clip >= 0 && perform_.playingClip(track) == clip;
  const session::Clip* had = perform_.set().clip(clip);
  const std::string name = had ? had->name : std::string();
  const bool done = edit([&](session::Set* set, std::string* why) {
    if (!set->inGrid(track, scene)) { *why = "press a pad first"; return false; }
    set->setCell(track, scene, session::Cell());
    return true;
  }, "clear", error);
  if (done && playing) perform_.stopTrack(track, true);   // a cleared clip does not play on with no pad to show it
  if (done && had) tell("cleared " + name + ": UNDO brings it back");
  return done;
}

bool Ui::resizeGrid(int tracks, int scenes, std::string* error) {
  const bool done = edit([&](session::Set* set, std::string* why) {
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
  if (done) tell(std::to_string(tracks) + (tracks == 1 ? " track, " : " tracks, ") + std::to_string(scenes) + (scenes == 1 ? " scene" : " scenes"));
  return done;
}

void Ui::setFileChooser(FileChooser chooser, void* user) {
  chooser_ = chooser;
  chooserUser_ = user;
}

bool Ui::browseImport(std::string* error) {
  auto fail = [&](const std::string& why) {
    errorSerial_++, error_ = why;
    note("import: " + why);
    news_ = why;
    if (error) *error = why;
    return false;
  };
  if (!chooser_) return fail("this build has no file dialog; type a path instead");
  FileRequest request;
  request.purpose = FilePurpose::OpenAudio;
  request.title = "Import a sound or a Thunder Plus song";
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
    errorSerial_++, error_ = why;
    note("set: " + why);
    news_ = why;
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
  if (!loadSet(path, error)) return false;
  forgetAutosave();   // what was left unsaved has been given up
  return true;
}

bool Ui::filePicked(FilePurpose purpose, const std::string& path, const std::string& why, const std::string& source) {
  if (!why.empty() || path.empty()) {
    if (why.empty()) return false;   // the person backed out
    errorSerial_++, error_ = why;
    note((purpose == FilePurpose::OpenAudio ? "import: " : "set: ") + why);
    news_ = why;
    return false;
  }
  if (purpose == FilePurpose::OpenAudio) return importSelected(path, nullptr, source);
  if (purpose == FilePurpose::SaveSet) {   // a save dialog that could not answer at once
    if (!saveTo(path, nullptr)) return false;
    if (ask_ != Ask::None) answer(Answer::Save);
    return true;
  }
  if (purpose == FilePurpose::KeepSet) {   // the copy is made
    tell("a copy is kept");
    if (ask_ == Ask::Open) openAsked();
    return true;
  }
  if (!loadSet(path)) return false;
  forgetAutosave();
  return true;
}

bool Ui::restore(const std::string& autosaved, const std::string& path, std::string* error) {
  if (!loadSet(autosaved, error)) return false;
  setPath_ = path;
  // Its files are named from where the set is, not from where the autosave was.
  const std::string folder = path.empty() ? std::string() : session::setFolderFor(path);
  if (folder != setFolder_) {
    dropSongs();
    session::Set copy = perform_.liveSet();
    for (session::Clip& clip : copy.clips) {
      if (!clip.audio.empty()) clip.audio = session::setRelativePath(folder, session::resolveSetPath(setFolder_, clip.audio));
      if (!clip.song.empty()) clip.song = session::setRelativePath(folder, session::resolveSetPath(setFolder_, clip.song));
    }
    std::string why;
    if (!perform_.moveTo(copy, folder, &why)) return failSet(why, error);
    setFolder_ = folder;
    fileCheckFor_.clear();
    askSongs();
  }
  // Unsaved where it differs from the file; with no file to differ from, unsaved.
  session::Set file;
  savedText_.clear();
  if (!path.empty() && session::loadSet(path, &file, nullptr)) {
    session::MixerState mix;
    mix.load(file);
    mix.store(&file);
    savedText_ = textOf(file);
  }
  savedSteps_ = -1;
  revision_++;
  return true;
}

bool Ui::failSet(const std::string& why, std::string* error) {
  errorSerial_++, error_ = why;
  note("set: " + why);
  news_ = why;
  if (error) *error = why;
  return false;
}

bool Ui::save(std::string* error) {
  std::string path = setPath_;
  if (path.empty()) {
    // A set that has no file yet: the shell's save dialog names one. Without a dialog there is nowhere to put it, and
    // saying so is better than writing into whatever folder the app happens to be started in.
    if (!chooser_) return failSet("this build has no file dialog: open a set with --set first", error);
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
      return failSet(why, error);
    }
    if (path.empty()) return failSet("the dialog named no file", error);
  }
  return saveTo(path, error);
}

bool Ui::saveTo(const std::string& path, std::string* error) {
  // A stored audio path is relative to the set's folder (decision 25), so a set saved into another folder takes its
  // files with it: each path that lived inside the old folder is written relative to the new one, and one that was
  // already absolute stays as it is (it names the same file wherever the set goes). Only a set with no file yet can
  // change folders — a save to a known file always writes next to its own media.
  const std::string folder = session::setFolderFor(path);
  std::vector<std::string> left;   // the songs that stayed where they were
  if (folder != setFolder_) {
    session::Set copy = perform_.liveSet();
    if (!setFolder_.empty()) {
      for (session::Clip& clip : copy.clips) {
        if (clip.audio.empty()) continue;
        const std::string file = session::resolveSetPath(setFolder_, clip.audio);
        if (file == clip.audio) continue;
        clip.audio = session::setRelativePath(folder, file);
      }
    }
    std::vector<std::pair<size_t, std::string>> songsAt;   // jobs that follow their song, once the move has worked
    // A song goes into the set's own media folder, so the set can be rendered again wherever it is opened.
    for (size_t i = 0; i < copy.clips.size(); i++) {
      session::Clip& clip = copy.clips[i];
      if (!clip.fromSong()) continue;
      const std::string file = session::resolveSetPath(setFolder_, clip.song);
      std::string stored, whyNot;
      if (!keepSong(folder, file, &stored, &whyNot)) {
        note(clip.name + " was not copied into the set: " + whyNot);
        left.push_back(clip.name);
        stored = file;
      }
      for (size_t j = 0; j < songJobs_.size(); j++)
        if (songJobs_[j].clip == (int)i && songJobs_[j].song == clip.song) songsAt.push_back({j, stored});
      clip.song = stored;
    }
    // An edit like any other: the same files under other names, so what plays goes on.
    std::string why;
    if (!perform_.moveTo(copy, folder, &why)) return failSet(why.empty() ? "the set did not reopen next to its new file" : why, error);
    for (const auto& moved : songsAt) songJobs_[moved.first].song = moved.second;
    // The history names its files from the same folder.
    for (std::deque<Step>* list : {&undo_, &redo_})
      for (Step& step : *list) {
        step.text.clear();
        for (session::Clip& clip : step.set.clips) {
          if (!clip.audio.empty() && !setFolder_.empty())
            clip.audio = session::setRelativePath(folder, session::resolveSetPath(setFolder_, clip.audio));
          if (clip.song.empty()) continue;
          const std::string file = session::resolveSetPath(setFolder_, clip.song);
          std::string stored, whyNot;
          clip.song = keepSong(folder, file, &stored, &whyNot) ? stored : file;
        }
      }
    setFolder_ = folder;
    fileCheckFor_.clear();
  }

  std::string why;
  if (!perform_.saveSet(path, &why)) return failSet(why.empty() ? "the set did not save" : why, error);
  setPath_ = path;
  bpm_ = perform_.bpm();
  error_.clear();
  note("set: saved " + path);
  const std::string saved = "saved " + path.substr(path.find_last_of("/\\") + 1);
  if (left.empty()) tell(saved);
  else if (left.size() == 1) refuse(saved + ", but " + left[0] + " was not copied");
  else refuse(saved + ", but " + std::to_string(left.size()) + " songs were not copied: " + left[0] + " and " + std::to_string(left.size() - 1) + " more");
  markSaved();
  forgetAutosave();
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
    // The host's words are a developer's; they are in the log.
    note("host: " + (message.empty() ? line : message));
    errorSerial_++, error_ = message.find("not running") != std::string::npos ? "the audio is not running: press PLAY" : "the audio engine refused that: press STOP, then PLAY";
    news_ = error_;
  }
}

std::string Ui::send(const std::string& command) {
  const std::string reply = host_.handle(command);
  if (!reply.empty()) handleLine(reply);
  return reply;
}

void Ui::start() {
  started_ = true;
  std::string why;
  if (!perform_.play(&why)) {
    note("audio: " + why);
    errorSerial_++, error_ = "the audio did not start: check the sound output, then press PLAY";
    news_ = error_;
    return;
  }
  error_.clear();
  if (tonePlaying_) toggleTone();   // a fresh engine has nothing playing: the tone button goes back to off
  char b[96];
  std::snprintf(b, sizeof b, "grid: running at %d Hz", host_.sampleRate());
  note(b);
  if (news_ == "stopped") news_ = "playing";
  if (news_ == "press a pad or PLAY") news_ = "press a pad to play it";   // it is playing now
}

void Ui::stopGrid() {
  perform_.stop();
  tell("stopped");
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
  std::fill(std::begin(trackLevel_), std::end(trackLevel_), 0.0f);
  std::fill(std::begin(trackHold_), std::end(trackHold_), 0.0f);
  endSpeed("speed test stopped: the audio stopped");
  letGoMidi();
  perform_.hostStopped();
}

// ---- out of sight (decision 70) ----------------------------------------------------------------------------------------

bool Ui::audible() const {
  if (!host_.running()) return false;
  if (tonePlaying_) return true;
  if (!perform_.playing()) return false;
  for (int t = 0; t < perform_.set().trackCount(); t++)
    if (perform_.queuedClip(t) >= 0 || perform_.playingClip(t) >= 0) return true;
  return false;
}

// (the file is written on this thread and reads only what this thread owns: the audio plays on)
void Ui::saveAway() {
  if (!unsaved()) forgetAutosave();   // the set file (or the starter set) says it all
  else autosaveNow();
}

bool Ui::leave() {
  endSpeed("speed test stopped: the app was left");
  saveAway();
  if (away_) return true;
  if (audible()) {
    silentSince_ = -1.0;
    return away_ = true;
  }
  if (host_.running()) restart_ = perform_.playing();   // (a second leave finds the audio stopped by the first)
  setMidiInput(nullptr);   // a pad pressed on a controller must not start the audio of an app that is away
  host_.stop();
  onHostStopped();
  return false;
}

void Ui::pumpAway() {
  pump();
  applyRepeats();
  if (!away_) return;
  const double now = nowSeconds();
  if (audible()) silentSince_ = -1.0;
  else if (silentSince_ < 0.0) silentSince_ = now;
  const bool stopped = !perform_.playing() && !tonePlaying_;
  // A gate let go of on the way out, a one-shot that ended: a grid that runs on in silence is not kept up for ever.
  if (!stopped && (silentSince_ < 0.0 || now - silentSince_ < (midi_ && !midi_->devices().empty() ? 300.0 : 5.0))) return;
  saveAway();   // a controller may have changed something since the app was left
  away_ = false;
  restart_ = !stopped;   // what was only silent runs again when the app is back
  setMidiInput(nullptr);
  host_.stop();
  onHostStopped();
}

void Ui::comeBack(midi::Input* input) {
  const bool kept = std::exchange(away_, false);
  if (kept) return;
  if (input) {
    session::MidiMessage missed;   // what was played on the controller meanwhile is over
    while (input->read(&missed)) {}
    setMidiInput(input);
  }
  if (std::exchange(restart_, false)) start();   // one that stood still stays so: the next pad or PLAY opens the audio
}

void Ui::stopFromOutside() {
  if (tonePlaying_) toggleTone();
  if (perform_.playing()) stopGrid();
}

bool Ui::playingOn() {
  if (away_) return true;
  const double now = nowSeconds();
  if (audible()) {
    heardAt_ = now;
    return true;
  }
  // Between the audio thread taking a press and saying so nothing shows, and a STOP ALL is often followed by a launch.
  return host_.running() && perform_.playing() && now - heardAt_ < 2.0;
}

void Ui::letGoTouches() {
  finger(0, Touch::Cancel, 0.0f, 0.0f);
  if (mousePad_ >= 0) perform_.release(mousePad_, mouseClip_);
  mousePad_ = mouseClip_ = -1;
  for (double& held : mouseRepeat_) held = 0.0;
  turn_.key = 0;
  slower_ = faster_ = false;
  applyRepeats();
  applyNudge();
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
  // What the audio thread decided since the last frame: the launches and the stops. This is the grid's honesty — a pad that lights up here is a frame the engine was told about (or will be,
  // once docs/DECISIONS.md item 19's pad start lands).
  perform::PadEvent events[16];
  const int n = perform_.drainPadEvents(events, 16);
  const session::Set& set = perform_.set();
  for (int i = 0; i < n; i++) {
    const perform::PadEvent& e = events[i];
    const std::string track =
        e.track >= 0 && e.track < set.trackCount() ? set.tracks[(size_t)e.track].name : std::string("track ?");
    char b[192];
    if (e.kind == session::Launcher::EventKind::Resync || e.kind == session::Launcher::EventKind::Retrigger) continue;   // the same clip, still playing
    if (e.kind == session::Launcher::EventKind::Stop) {
      std::snprintf(b, sizeof b, "%s stopped", track.c_str());
    } else {
      const session::Clip* clip = set.clip(e.clip);
      std::snprintf(b, sizeof b, "%s / %s", track.c_str(), clip ? clip->name.c_str() : "?");
      if (news_ == "press a pad or PLAY" || news_ == "press a pad to play it") news_.clear();   // it has been
    }
    note(b);
  }
}

// Whole beats, rounded up, until each track's queued change. After a tempo change the old frame is kept off the new tempo:
// the last number stays until the audio thread has retimed the frame.
void Ui::noteCounts() {
  const session::Set& set = perform_.set();
  for (int t = 0; t < session::kMaxTracks; t++) {
    Count& c = count_[t];
    const int64_t at = t < set.trackCount() && perform_.playing() ? perform_.queuedFrame(t) : -1;
    if (at < 0) {
      c = Count();
      continue;
    }
    const double perBeat = perform_.transport().framesPerBeat();
    if (at == c.at && perBeat != c.perBeat) continue;
    c.at = at;
    c.perBeat = perBeat;
    // (a hair off, so that a line that rounds to a frame past a whole beat is not one beat more)
    c.beats = std::max(1, (int)std::ceil((double)(at - perform_.frame()) / perBeat - 1e-3));
  }
}

// STOP ALL: each track with a clip playing or coming gets the press its own STOP would. The clock runs on.
void Ui::stopAll() {
  for (int t = 0; t < perform_.set().trackCount(); t++) {
    // (coming first: a launch that lands between the two looks is published as playing before it leaves the queue)
    if (perform_.queuedClip(t) < 0 && perform_.playingClip(t) < 0) continue;
    if (perform_.stopTrack(t) < 0) return refuse("STOP ALL did not reach every track: press it again");   // a full queue refuses the rest too
  }
}

void Ui::launchScene(int scene) {
  if (scene < 0 || scene >= perform_.set().sceneCount()) return;
  perform_.launchScene(scene);
  // The row goes as a whole; a pad of it that will be silent says why.
  for (int t = 0; t < perform_.set().trackCount(); t++) {
    const int clip = perform_.set().clipAt(t, scene);
    if (clip < 0 || songProgress(clip) >= 0.0) continue;
    if (const std::string why = perform_.deadClip(clip); !why.empty()) {
      refuse(perform_.set().clip(clip)->name + " cannot play: " + why);
      break;
    }
  }
  askedScene_ = scene;
  askedDead_ = -1;
}

// Which row is running: the scene button used last, from when the first of its clips starts until none of them plays.
// Without one, a row whose clips all play.
void Ui::noteScene() {
  const session::Set& set = perform_.set();
  const auto clipAt = [&set](int t, int s) {
    const session::Cell cell = set.cell(t, s);
    return cell.kind == session::CellKind::Clip ? cell.clip : -1;
  };
  const int tracks = set.trackCount(), scenes = set.sceneCount();
  if (askedScene_ >= scenes) askedScene_ = -1;
  if (runScene_ >= scenes) runScene_ = -1;
  if (askedScene_ >= 0) {
    bool started = false, waiting = false;
    for (int t = 0; t < tracks; t++) {
      const int clip = clipAt(t, askedScene_);
      if (clip < 0) continue;
      if (perform_.trackQueued(t) && perform_.queuedClip(t) == clip) waiting = true;
      else if (perform_.playingClip(t) == clip) started = true;
    }
    if (started) {
      runScene_ = askedScene_;
      askedScene_ = -1;
    } else if (waiting) {
      askedDead_ = -1;
    } else if (askedDead_ < 0) {
      askedDead_ = perform_.frame();
    } else if (perform_.frame() < askedDead_ || perform_.frame() - askedDead_ > 8192) {   // the clock restarted, or it is long
      // (not at once: between the audio thread taking a press and saying so, nothing shows)
      askedScene_ = -1;
    }
  }
  bool plays = false;
  for (int t = 0; t < tracks && runScene_ >= 0; t++) plays = plays || (clipAt(t, runScene_) >= 0 && perform_.playingClip(t) == clipAt(t, runScene_));
  if (!plays) runScene_ = -1;
  markedScene_ = runScene_;
  for (int s = 0; s < scenes && markedScene_ < 0; s++) {
    int clips = 0, playing = 0;
    for (int t = 0; t < tracks; t++) {
      if (clipAt(t, s) < 0) continue;
      clips++;
      playing += perform_.playingClip(t) == clipAt(t, s);
    }
    if (clips > 0 && playing == clips) markedScene_ = s;
  }
}

Ui::PadMarks* Ui::marksOf(int track, int scene) {
  if (!cellBox(track, scene).valid) return nullptr;
  const size_t at = (size_t)((scene - firstScene_) * shownTracks_ + track - firstTrack_);
  return at < padMarks_.size() ? &padMarks_[at] : nullptr;
}

Ui::PadMarks Ui::padMarks(int track, int scene) const {
  const PadMarks* m = const_cast<Ui*>(this)->marksOf(track, scene);
  return m ? *m : PadMarks();
}

// An output that a change of route took away and that could not be opened again at once, or one that says it runs and asks
// for nothing (decision 70). A new one has longer for its first block.
void Ui::watchOutput(double now) {
  const bool looked = now - watchedAt_ < 0.5;   // else there was no watching: the host was off, or this thread was busy
  watchedAt_ = now;
  const int64_t frames = host_.frames();
  if (!host_.running() || !looked || frames != seenFrames_) {
    seenFrames_ = frames;
    movedAt_ = now;
    if (!host_.running()) watchedAt_ = -10.0;
  }
  // Said once when it goes, and once when blocks are asked for again: an output that opens may still ask for none.
  if (soundLost_ && frames < lostFrames_) lostFrames_ = frames;   // a set opened meanwhile counts from nothing again
  if (soundLost_ && (!host_.running() || frames > lostFrames_)) {
    soundLost_ = false;
    if (error_ == kGone) error_.clear();
    if (host_.running()) say("the sound is back");
  }
  // Something else cleared or replaced it and is gone itself: the output still is.
  if (soundLost_ && !goneDismissed_ && !errorShown()) errorSerial_++, error_ = kGone;
  if (!host_.running()) return;
  const auto lost = [&] {
    if (soundLost_) return;
    soundLost_ = true;
    goneDismissed_ = false;
    lostFrames_ = frames;
    errorSerial_++, error_ = kGone;
    tell(error_);
  };
  if (now - revivedAt_ >= 1.0) {   // once a second at the most, also when it fails: an open takes its time
    revivedAt_ = now;
    if (host_.revive()) {
      reopenedAt_ = movedAt_ = now;
      lost();
      note("audio: the output was opened again");
      return;
    }
  }
  if (now - movedAt_ >= (frames > 0 && reopenedAt_ < movedAt_ ? 2.0 : 5.0)) {
    reopenedAt_ = movedAt_ = now;
    lost();
    if (host_.reopenOutput()) note("audio: the output was opened again");
  }
}

float Ui::smallestType() { return gSmallest; }

size_t Ui::sizeInLibrary() { return sizeof(Ui); }

void Ui::pump() {
  readMidi();
  perform_.collect();
  const double now = nowSeconds();
  watchOutput(now);
  tickSpeed(now);
  const double gap = now - lastMeter_;
  const double dt = std::min(0.25, std::max(0.0, gap));
  lastMeter_ = now;

  const float peak = host_.takePeak();
  const float decay = (float)std::exp(-dt * 5.0);
  level_ = std::max(peak, level_ * decay);
  hold_ = std::max(level_, hold_ - (float)dt * 0.35f);
  meterTracks(gap, (float)dt);

  const std::string lines = host_.drain();
  size_t from = 0;
  while (from < lines.size()) {
    size_t end = lines.find('\n', from);
    if (end == std::string::npos) end = lines.size();
    handleLine(lines.substr(from, end - from));
    from = end + 1;
  }

  notePads();
  noteCounts();
  noteScene();
  takeTempos();
  takeSongs();
  noteStems();
  if (const std::string why = perform_.takeStretchNote(); !why.empty()) say(why);
  tickTrying();
  if (!startNote_.empty()) {   // said here: what was opened after the start must not have covered it
    errorSerial_++, error_ = std::exchange(startNote_, std::string());
    tell(error_);
  }
  if (autosaveEvery_ > 0.0 && !quitting_ && now - autosavedAt_ >= autosaveEvery_) {
    autosavedAt_ = now;
    if (checkUnsaved(false)) autosaveNow();
    else if (autosaved_) forgetAutosave();   // undone back to the file
  }
}

// ---- the speed test: the levels on against off, on the phone itself ---------------------------------------------------

namespace {
// On and off in turn, mirrored, so that a phone that warms up or clocks down counts against both alike.
constexpr bool kSpeedOn[8] = {true, false, false, true, true, false, false, true};
}  // namespace

bool Ui::clipsOn(bool queuedToo) const {
  if (!host_.running() || !perform_.playing()) return false;
  for (int t = 0; t < perform_.set().trackCount(); t++)
    if (perform_.playingClip(t) >= 0 || (queuedToo && perform_.queuedClip(t) >= 0)) return true;
  return false;
}

void Ui::toggleSpeedTest() {
  if (speedTesting()) return endSpeed("speed test stopped");
  if (!clipsOn(false)) return refuse("speed test: start some clips first");
  if (!perform_.enginePads() || !perform_.enginePads()->trackLevels()) return refuse("speed test: there are no levels to switch");
  speed_.window = 0;
  speed_.measuring = false;
  speed_.from = speed_.heardAt = nowSeconds();
  speed_.sum[0] = speed_.sum[1] = HostCore::Load();
  perform_.watchLevels(kSpeedOn[0]);
}

void Ui::endSpeed(const char* why) {
  if (!speedTesting()) return;
  speed_.window = -1;
  perform_.watchLevels(true);
  if (why) say(why);
}

void Ui::tickSpeed(double now) {
  if (!speedTesting()) return;
  if (!host_.running() || away_ || soundLost_) return endSpeed("speed test stopped: the audio stopped");
  if (clipsOn(true)) speed_.heardAt = now;
  else if (now - speed_.heardAt > 1.0) return endSpeed("speed test stopped: the music stopped");
  const double t = now - speed_.from;
  if (!speed_.measuring) {   // the switch is not in yet, and what it left behind
    if (t >= speed_.skip) host_.takeLoad(), speed_.measuring = true;
    return;
  }
  if (t < speed_.seconds) return;
  const HostCore::Load w = host_.takeLoad();
  if (w.frames <= 0) return endSpeed("speed test stopped: the audio stopped");
  HostCore::Load& sum = speed_.sum[kSpeedOn[speed_.window] ? 1 : 0];
  sum.ns += w.ns;
  sum.frames += w.frames;
  sum.late += w.late;
  sum.worst = std::max(sum.worst, w.worst);
  if (++speed_.window < 8) {
    perform_.watchLevels(kSpeedOn[speed_.window]);
    speed_.from = now;
    speed_.measuring = false;
    return;
  }
  const double rate = (double)std::max(1, host_.sampleRate());
  const auto share = [rate](const HostCore::Load& l) { return 100.0 * (double)l.ns * rate / ((double)l.frames * 1e9); };
  const HostCore::Load &off = speed_.sum[0], &on = speed_.sum[1];
  char b[96];
  std::snprintf(b, sizeof b, "speed: levels on %.1f%%, off %.1f%% of a block", share(on), share(off));
  speed_.line[0] = b;
  std::snprintf(b, sizeof b, "worst block on %.0f%%, off %.0f%%, late %lld / %lld", 100.0 * on.worst, 100.0 * off.worst, (long long)on.late, (long long)off.late);
  speed_.line[1] = b;
  endSpeed(nullptr);
  note(speed_.line[0]);
  say("speed test done: see SET");
}

// Each track's level (decision 73), kept as it left the effects (the gain is applied where it is drawn): as OUT's, fast up, a slow decay and a slower tick. A track that posts nothing (its
// effects asleep, the audio stopped) falls to nothing by itself.
void Ui::followPeak(float peak, float dt, float* level, float* hold, float* still) {
  // The engine posts about every 32 ms and this runs every frame: a level that fell between two records of a steady sound
  // would flicker. So it falls only when none has reached it for kHang.
  constexpr float kHang = 0.045f;
  if (peak > 0.0f && peak >= *level * 0.97f) {
    *level = peak;
    *still = 0.0f;
  } else {
    *still += dt;
    if (*still > kHang) *level *= std::exp(-std::min(dt, *still - kHang) * 5.0f);
    *level = std::max(*level, peak);
  }
  if (*level < 0.001f) *level = 0.0f;
  *hold = std::max(*level, *hold - dt * 0.35f);
}

void Ui::meterTracks(double gap, float dt) {
  // After a pause the engine's ring held only the oldest records; out of sight nothing is drawn. Both are taken and
  // thrown away.
  const bool drop = away_ || gap > 0.25;
  const int tracks = perform_.set().trackCount();
  for (int t = 0; t < session::kMaxTracks; t++) {
    float peak = perform_.takeTrackPeak(t);
    if (drop) peak = 0.0f;
    float& level = trackLevel_[t];
    float& hold = trackHold_[t];
    followPeak(peak, dt, &level, &hold, &trackStill_[t]);
    if (t >= tracks) level = hold = 0.0f;   // a track that was taken away
  }
}

void Ui::frame() {
  pump();
  if (ImGui::IsMouseClicked(0)) presses_++;
  opening_ = std::exchange(openCell_, -1);   // for this frame only: with no panel there is no list to open
  // A new window (a fold, a return) starts ImGui's clock again: taps and steps from before it are over.
  if (ImGui::GetTime() < frameAt_) tapAt_ = -1.0, steppedAt_ = -10.0;
  frameAt_ = ImGui::GetTime();

  // What the engine's pad pool refused (a clip with no file, a clip past its 256 pads): said once, in the log, where
  // the launch lines are. A launch on such a clip is refused at the press, so this is the same story, earlier.
  if (perform_.padError() != padErrorSaid_) {
    padErrorSaid_ = perform_.padError();
    if (!padErrorSaid_.empty()) {
      if (const std::string dead = deadPads(); dead.empty()) {
        say(padErrorSaid_);
      } else {
        note(padErrorSaid_);
        // A press that made the pads load has said why already: that stays.
        if (dead != deadSaid_ && (refusal_.empty() || ImGui::GetTime() - refusalAt_ > 0.5)) {
          say(deadSaid_ = dead);   // found by the app, not asked for
          refusal_ = dead;
          refusalAt_ = ImGui::GetTime();
        }
      }
    }
  }
  if (std::string why = perform_.takeCueError(); !why.empty()) {
    // The set's own folder says nothing, and would push the reason off a phone's strip.
    if (!setFolder_.empty() && why.rfind(setFolder_, 0) == 0) why.erase(0, why.find_first_not_of("/\\", setFolder_.size()));
    refuse("cue: " + why);
  }

  ImGuiIO& io = ImGui::GetIO();
  // The window is what the system leaves free (setInsets); the shell's clear colour is the same paper around it.
  const float left = std::min(inset_[0], io.DisplaySize.x * 0.25f), top = std::min(inset_[1], io.DisplaySize.y * 0.25f);
  const ImVec2 safe(io.DisplaySize.x - left - std::min(inset_[2], io.DisplaySize.x * 0.25f), io.DisplaySize.y - top - std::min(inset_[3], io.DisplaySize.y * 0.25f));
  safeMax_ = ImVec2(left + safe.x, top + safe.y);
  ImGui::SetNextWindowPos(ImVec2(left, top));
  ImGui::SetNextWindowSize(safe);
  ImGui::Begin("##thunder", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                   ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar |
                   ImGuiWindowFlags_NoScrollWithMouse);

  // What is not drawn this frame cannot be pressed.
  gSmallest = FLT_MAX;
  errorBox_ = Box();
  stripShown_ = false;
  barCells_.clear();
  padMarks_.clear();
  editBox_ = outBox_ = masterBox_ = setBox_ = speedBox_ = Box();
  for (LevelBar& b : levelBars_) b = LevelBar();
  stopAllBox_ = trackPageBox_ = scenePageBox_ = headsBox_ = Box();
  viewBox_[0] = viewBox_[1] = Box();
  headMarks_.clear();
  tabMarks_ = 0;
  waveBox_ = waveButtonBox_ = trimBox_ = warpBox_ = Box();
  edgeBox_[0] = edgeBox_[1] = stepBox_[0] = stepBox_[1] = zoomBox_[0] = zoomBox_[1] = Box();
  for (Box& b : clipCell_) b = Box();
  spots_.clear();

  // The group editor takes the whole window.
  groupsBox_ = Box();
  if (groupsOpen()) {
    dragEdge_ = 0;
    const session::Clip* edited = perform_.set().clip(groups_.clip);
    const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (escape && groups_.list >= 0) groups_.want = -1;   // the list first
    // (WantTextInput is still the last frame's here: the Escape that leaves a field leaves only the field.)
    if (!edited || edited->song != groups_.song || (escape && groups_.list < 0 && !io.WantTextInput)) closeGroups();
  }
  if (groupsOpen()) {
    if (mousePad_ >= 0 && !ImGui::IsMouseDown(0)) {
      perform_.release(mousePad_, mouseClip_);
      mousePad_ = mouseClip_ = -1;
    }
    for (double& held : mouseRepeat_) held = 0.0;
    if (oneDesk_)
      for (Finger& f : fingers_) f.repeat = 0.0;   // the pads went with the mixer
    applyRepeats();
    groupsEditor(ImGui::GetCursorScreenPos(), ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y);
    ImGui::End();
    return;
  }

  // Ctrl or Cmd with Z, with Shift or with Y: not while a field is typed in or something is held.
  if ((io.KeyCtrl || io.KeySuper) && !io.WantTextInput && !mapping_ && !ImGui::IsAnyItemActive()) {
    const bool z = ImGui::IsKeyPressed(ImGuiKey_Z, false);
    if (z && !io.KeyShift) undo();
    else if (z || ImGui::IsKeyPressed(ImGuiKey_Y, false)) redo();
  }
  if (ask_ != Ask::None && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) answer(Answer::Cancel);

  // While controls are mapped they are only pictures of themselves: a press picks one (pickAt), and none of them acts.
  const bool mapping = mapping_;
  ImGui::PushStyleVar(ImGuiStyleVar_DisabledAlpha, mapping ? 1.0f : ImGui::GetStyle().DisabledAlpha);

  // The window from the outside in: the bar on top, the panel and the line of news at the bottom, the mixer band above
  // them, and the grid takes everything that is left. Nothing is ever below the window's edge (decision 48).
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  const ImVec2 room = ImGui::GetContentRegionAvail();
  const float width = room.x, bottom = origin.y + room.y;
  const bool wide = width > S(700), desk = width > S(1060);
  // Less height, or more scenes, than there is comfortable room for: everything but the grid gives some up.
  const bool low = room.y < S(640) || (room.y < S(820) && perform_.set().sceneCount() > 6);
  // A window no wider than the desk's bar has the phone's layout (decision 68): the panel is there only when it is asked for,
  // and the room is the grid's and the mixer's. Under 700 it is the Fold's cover.
  phone_ = !desk;
  folded_ = !wide;
  compact_ = false;
  const float barH = desk ? S(46) : wide ? S(44) : 2.0f * S(44) + S(4);
  const float gridTop = origin.y + barH + S(phone_ ? 8 : 10);
  // A phone on its side has room for the grid and one thing more: the mixer, or the panel while it is being used.
  const bool asking = ask_ != Ask::None;
  // A phone's CUE and MIDI open between the grid and the mixer, which stays as it is while playing (decision 70): `over`.
  // EDIT and STEMS have layouts of their own, and the phone's question comes from the SET panel inside EDIT's. Where two
  // scenes would not be left, the panel takes the mixer's place.
  const bool mayOver = phone_ && !editing_ && !asking && mixPage_ != 4 && (cueing_ || mapping);
  float overH = 0.0f;
  int midiLines = 3;
  bool cueHelp = true;
  Bands b{};
  float panelY = 0.0f, panelH = 0.0f, waveH = 0.0f, titleH = 0.0f, cellH = 0.0f;
  bool showPanel = false, clipLike = false;
  const bool tight = room.y < S(480);
  tightDesk_ = tight && desk;
  const float gap = S(4);
  const float newsH = S(20);
  const float cellRowH = low ? S(38) : S(44);
  const float newsY = bottom - newsH;
  // A desk has the whole mixer on one page (decision 71) where four scenes, or all, stay above it with pads of 34. The
  // window and the set alone say so, so nothing moves with what is shown.
  oneDesk_ = false;
  if (desk && !tight) {
    const int scenes = std::min(4, perform_.set().sceneCount());
    deskNarrow_ = deskStrip(width, perform_.set().trackCount()) < S(96);
    const float above = barH + S(10) + gridHead() + gap + (float)scenes * (S(34) + gap) + gridStop() + S(8);
    const float below = S(8 + 34 + 8 + 24 + 6) + S(kDeskCell) + gap + newsH;
    oneDesk_ = above + deskRows() + below <= room.y + 0.5f;
  }
  const bool anchored = phone_ || tight;
  const auto lay = [&](bool over) {
    compact_ = false;
    b = Bands{};
    waveH = panelY = 0.0f;
    const bool asked = !over && (editing_ || cueing_ || mapping || asking || (desk && setPanel_));   // the desk has SET in its bar
    showPanel = over || (phone_ ? asked : !tight || asked);

    // The crossfader's row is in one place whatever is shown (decision 69): its place and height come from the window and the
    // set alone. On a phone, and on a desk too low for both, it is at the window's foot and the panel is above it; else the
    // panel is under it.
    b.faders = phone_ || !tight || !asked;
    b.mixRow = S(low ? 26 : 32), b.mixBtn = S(low ? 24 : 28);
    if (oneDesk_) b.mixRow = S(30), b.mixBtn = S(28);
    if (phone_) {
      // Faders and crossfader 44, the rest 36 to 40; a window too low for one pad of 40 above them gives some up.
      compact_ = gridTop + gridRoom(1) + mixerHeight(S(44), S(folded_ ? 40 : 36)) > bottom - S(1);
      b.mixRow = S(compact_ ? 36 : 44);
    }
    b.xfadeH = oneDesk_ ? S(34) : b.mixRow;
    const float under = S(phone_ && (folded_ || compact_) ? 4 : 8);   // between the crossfader's row and what is over it
    // A phone's clip panel, and the SET panel and the question in the same place: the title, the wave, the groups. CUE and
    // MIDI are only as high as what is in them. None of them has the line of news under it.
    const bool bare = phone_ && !asking && (mapping || cueing_);
    clipLike = phone_ && asked && !bare;
    titleH = S(phone_ && !bare ? 32 : 24);   // with buttons in it, a finger's height
    if (anchored) b.xfadeY = (phone_ ? bottom - S(1) : newsY - S(4)) - b.xfadeH;
    panelH = titleH + S(6) + (wide ? (low ? S(100) : S(118)) : 3.0f * (cellRowH + gap));
    cellH = phone_ ? S(folded_ ? 36 : 40) : cellRowH;
    // One page: the panel is one row, whatever it is about, and the rest of the height is the grid's and the mixer's.
    if (oneDesk_) cellH = S(kDeskCell), panelH = titleH + S(6) + cellH;
    if (bare && cueing_ && !mapping) panelH = titleH + S(6) + (wide ? S(34) : 2.0f * S(34) + gap) + gap + S(15);
    if (bare && mapping && !wide) panelH = titleH + S(6) + 2.0f * (tiny() / 0.74f + S(6)) + 2.0f * S(40) + midiHelpHeight(width) + S(2);
    if (clipLike) {
      const float rows = folded_ ? 4.0f : 2.0f, base = titleH + gap + rows * (cellH + gap) - gap;
      // A window too low for the panel under a row of pads has the grid's low head and stops.
      if (gridTop + gridRoom(1) > b.xfadeY - under - base) compact_ = true;
      // The wave's place is kept for SET and the question too, so the title line and its tabs do not move.
      const float most = b.xfadeY - under - gridTop;
      waveH = S(folded_ ? 72 : 68);
      if (base + gap + waveH > most - gridRoom(1)) waveH = std::max(0.0f, most - gridRoom(1) - base - gap);
      // The wave gives up a little where that keeps three scenes above it.
      if (const float missing = base + gap + waveH + gridRoom(3) - most; missing > 0.0f && missing <= S(20)) waveH -= missing;
      if (waveH < S(48)) waveH = 0.0f;
      panelH = base + (waveH > 0.0f ? waveH + gap : 0.0f);
    }
    if (anchored) {
      panelY = b.xfadeY - under - panelH;
      b.fadersEnd = showPanel && !over ? panelY - S(6) : b.xfadeY - under;
      if (clipLike) b.faders = false;
    } else {
      panelY = newsY - S(4) - panelH;
      b.xfadeY = panelY - S(oneDesk_ ? 8 : 10) - b.xfadeH;
      b.fadersEnd = b.xfadeY - S(8);
    }
    const auto fadersHigh = [&] {   // the rows above the crossfader's
      if (oneDesk_) return deskRows();
      if (!phone_) return 2.0f * (b.mixRow + gap) + b.mixBtn;
      return mixerHeight(b.mixRow, b.mixBtn) - b.mixRow - S(folded_ ? 4 : 8);
    };
    if (phone_) {
      const auto size = [&] {
        b.mixRow = S(compact_ ? 36 : 44);
        b.mixBtn = S(compact_ ? 32 : folded_ ? 40 : 36);
      };
      const auto fits = [&] { return gridTop + gridRoom(1) + fadersHigh() <= b.fadersEnd; };
      size();
      if (b.faders && !fits()) {
        compact_ = true;
        size();
        if (asked && !fits()) b.faders = false;
      }
    }
    b.mixY = b.fadersEnd - fadersHigh();
    b.end = b.faders ? b.mixY : showPanel && anchored ? panelY : b.xfadeY;
    b.stemsTop = b.mixY;
    if (mixPage_ == 4 && !waveShown() && b.faders) {
      // The STEMS page's faders stand up: it takes scenes from the grid, for strips of about 200 and no more, and what is
      // over goes back to the grid. A phone's keeps three scenes while the window has them to spare.
      const int scenes = perform_.set().sceneCount();
      const float one = gridTop + gridRoom(1), two = gridTop + gridRoom(std::min(2, scenes)), three = gridTop + gridRoom(std::min(3, scenes));
      // The cuts stand beside the strips on a desk and in a low window on its side; in a low folded one they are one row
      // over the tabs and the strips are under them.
      b.cutsAside = !folded_ && (!phone_ || compact_ || tight);
      b.cutsOver = folded_ && (compact_ || room.y < S(520));
      const float foot = folded_ ? b.mixY : b.cutsAside ? b.fadersEnd : b.fadersEnd - b.mixBtn - gap;
      const float number = tiny() + S(2), name = S(34) + S(2);
      // Where the strips begin for faders that high.
      const auto topFor = [&](float fader) { return foot - fader - name - number - (folded_ ? S(compact_ ? 30 : 36) + S(4) : 0.0f); };
      float top;
      if (b.cutsOver) {
        top = std::max(one, b.mixY - gap - b.mixBtn - gap);
      } else if (!phone_) {
        // A desk: faders of 168 where two scenes are left, and never under 146 (a low one has the one-line names then).
        top = std::max(two, topFor(S(168)));
        top = std::max(one, std::min(top, foot - S(24 + 2) - number - S(146)));
      } else {
        const bool big = !cueing_ && !mapping && !asking;
        top = std::max(three, topFor(S(200)));
        top = std::min(top, (folded_ ? b.mixY : b.fadersEnd - b.mixBtn) - S(130));
        // With CUE on the pads are what is pressed: two scenes at least, three while the faders have some height.
        if (!big && cueing_) top = std::max(two, std::min(std::max(three, topFor(S(200))), foot - S(96)));
        top = std::max(one, top);
      }
      b.stemsTop = b.end = std::min(b.mixY, top);
    }
    if (over) {
      panelH = overH;
      panelY = b.mixY - S(4) - panelH;
      b.cut = panelY - S(4);
    }
  };
  lay(false);
  bool over = false;
  if (mayOver) {
    // The panel that says most and leaves three scenes; else the most that leaves two.
    lay(true);   // the playing layout, which sets compact_
    int full = 1;
    const int scenes = perform_.set().sceneCount();
    const float rows = gridTop + gridHead() + S(4), pad = padHeight(gridTop, b.end, S(48), scenes, &full);
    const float head = S(24) + S(6);
    for (int want = std::min(3, full); want >= std::min(2, full) && !over; want--) {
      for (int lines = 3; lines >= 0 && !over; lines--) {
        overH = head + (mapping ? midiPanelHigh(width, lines) : (width > S(700) ? S(34) : 2.0f * S(34) + gap) + (lines > 1 ? gap + S(15) : 0.0f));
        const float cut = b.mixY - S(8) - overH;
        if (rows + (float)want * (pad + gap) + gridStop() <= cut + S(1)) over = true, midiLines = lines, cueHelp = lines > 1;
      }
    }
    lay(over);
  }

  topBar(origin, width, barH, mapping);
  ImGui::BeginDisabled(mapping);
  gridAndMixer(ImVec2(origin.x, gridTop), width, b);
  ImGui::EndDisabled();
  ImGui::PopStyleVar();   // DisabledAlpha
  ImDrawList* dl = ImGui::GetWindowDrawList();
  if (mapping) {
    if (ImGui::IsMouseClicked(0) && ImGui::IsWindowHovered() &&
        !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
      pickAt(io.MousePos.x, io.MousePos.y);
    drawMidiMarks(dl);
  }

  // The pad the first finger pressed is let go when that finger lifts, whatever the grid is for by then (EDIT and CUE can
  // be switched on by another finger): a gate or a repeat stops at its next line, others ignore it.
  if (mousePad_ >= 0 && !ImGui::IsMouseDown(0)) {
    perform_.release(mousePad_, mouseClip_);
    mousePad_ = mouseClip_ = -1;
  }
  // On one page a repeat whose pads have closed is let go of. Elsewhere a finger holds it through a change of page: one
  // holds a repeat while another brings up its send.
  for (Finger& f : fingers_)
    if (oneDesk_ && f.repeat > 0.0 && !mixBox(f.track, MixControl::Repeat).valid) f.repeat = 0.0;
  applyRepeats();   // once, with every track's finger known: a repeat must not be let go of for a moment

  // ---- the panel: a rule, its title on ink, its tabs at the far end, and what it is about
  saveBox_ = loopBox_ = songBox_ = panelTab_[0] = panelTab_[1] = Box();
  openBox_ = unsavedBox_ = undoBox_[0] = undoBox_[1] = askBox_[0] = askBox_[1] = askBox_[2] = Box();
  if (showPanel) {
    const session::Set& set = perform_.set();
    const bool picked = set.inGrid(selectedTrack_, selectedScene_);
    const session::Cell sel = picked ? set.cell(selectedTrack_, selectedScene_) : session::Cell{};
    const session::Clip* clip = sel.kind == session::CellKind::Clip ? set.clip(sel.clip) : nullptr;
    dl->AddRectFilled(ImVec2(0.0f, panelY - S(2)), ImVec2(io.DisplaySize.x, panelY), kInk);
    dl->AddRectFilled(ImVec2(0.0f, panelY), ImVec2(io.DisplaySize.x, panelY + titleH), kPanel2);
    dl->AddLine(ImVec2(0.0f, panelY + titleH), ImVec2(io.DisplaySize.x, panelY + titleH), kInk, S(1));
    const float tabW = S(58);
    std::string title, shortTitle;   // shortTitle: the track alone, for where the line is short
    size_t sceneAt = 0;
    bool missing = false;
    const bool aboutSet = asking || (!mapping && !cueing_ && setPanel_);
    const bool mark = aboutSet && checkUnsaved(true), tabs = asking || (!mapping && !cueing_);
    // Folded, the line has room for UNDO and the other tab; REDO joins them, left of UNDO, only when there is something for it.
    const int shownTabs = !folded_ ? 4 : redo_.empty() ? 2 : 3;
    if (aboutSet) title = "SET  ·  " + set.name;
    else if (mapping) {
      title = "MIDI";
      // What midiPanel() has no line for.
      if (midiLines == 1 && !heard_.empty() && !oneDesk_) title += "  ·  " + heard_;
      else if (midiLines == 0 || oneDesk_) {
        const session::MidiBinding* found = hasPicked_ ? bindingFor(picked_) : nullptr;
        title += !hasPicked_ ? std::string("  ·  PRESS A CONTROL") : "  ·  " + targetText(found ? *found : picked_) + "  <  " + (found ? session::midiSourceText(*found) : std::string("move one"));
        if (oneDesk_) {   // what the controller last sent, or what is plugged in
          std::string devices;
          if (midi_)
            for (const std::string& n : midi_->devices()) devices += (devices.empty() ? "" : ", ") + n;
          title += "  ·  " + (!heard_.empty() ? heard_ : !midi_ ? std::string("THIS BUILD HAS NO MIDI") : devices.empty() ? std::string("NO CONTROLLER IS PLUGGED IN") : devices);
        }
      }
    }
    else if (cueing_) {
      title = "CUE";
      if (phone_ || oneDesk_) {   // the panel has no line for it
        const session::Clip* heard = set.clip(perform_.cuedClip());
        title += heard ? "  ·  IN THE HEADPHONES  ·  " + heard->name : std::string("  ·  PRESS A PAD TO HEAR IT");
      }
    }
    else if (!picked) title = "CLIP";
    else {
      shortTitle = set.tracks[(size_t)selectedTrack_].name;
      title = shortTitle + " / " + set.scenes[(size_t)selectedScene_].name;
      sceneAt = title.size();
      title += "  ·  " + std::string(clip ? clip->name : sel.kind == session::CellKind::Stop ? "stop" : "empty");
      if (clip) {
        // The stored file's state, re-checked only when the selected clip (or its stored path) changes, never per frame.
        const std::string resolved = clip->audio.empty() ? std::string() : session::resolveSetPath(setFolder_, clip->audio);
        if (fileCheckFor_ != resolved) {
          fileCheckFor_ = resolved;
          fileCheckState_ = resolved.empty() ? 0 : fileExists(resolved.c_str()) ? 1 : 2;
        }
        missing = !clip->audio.empty() && fileCheckState_ == 2;
        char more[64] = "";
        if (const double done = songProgress(sel.clip); done >= 0.0 && (missing || clip->audio.empty())) {
          missing = false;
          std::snprintf(more, sizeof more, "  ·  RENDERING %d%%", (int)(done * 100.0));
          title += more;
        } else if (missing) title += "  ·  FILE MISSING";
        else if (!clip->audio.empty() && clip->rate > 0) {
          if (clip->bpm > 0.0) std::snprintf(more, sizeof more, clip->beats() == 1.0 ? "  ·  %.2f s  ·  %.0f beat" : clip->beats() == std::floor(clip->beats()) ? "  ·  %.2f s  ·  %.0f beats" : "  ·  %.2f s  ·  %.2f beats", (double)clip->regionFrames() / clip->rate, clip->beats());
          else std::snprintf(more, sizeof more, "  ·  %.2f s", (double)clip->regionFrames() / clip->rate);
          title += more;
        }
      }
    }
    const float titleSize = tiny() * 1.12f;
    const float markW = mark ? gBold->CalcTextSizeA(tiny(), FLT_MAX, 0.0f, "UNSAVED").x + S(10) : 0.0f;
    const float titleRoom = width - (tabs ? (float)shownTabs * tabW : 0.0f) - S(28) - (mark ? markW + S(6) : 0.0f);
    // The scene's name goes before the length and the beats do.
    if (sceneAt && gBold->CalcTextSizeA(titleSize, FLT_MAX, 0.0f, title.c_str()).x > titleRoom) {
      title = shortTitle + title.substr(sceneAt);
      // Then the room around the dots.
      for (size_t dot; gBold->CalcTextSizeA(titleSize, FLT_MAX, 0.0f, title.c_str()).x > titleRoom && (dot = title.find("  ·  ")) != std::string::npos;)
        title.replace(dot, sizeof("  ·  ") - 1, " · ");
    }
    title = fit(title, gBold, titleSize, titleRoom);
    const float titleW = gBold->CalcTextSizeA(titleSize, FLT_MAX, 0.0f, title.c_str()).x + S(16);
    const ImU32 chip = missing ? kPink : !aboutSet && (mapping || cueing_) ? kGreen : kInk;
    dl->AddRectFilled(ImVec2(origin.x, panelY + S(3)), ImVec2(origin.x + titleW, panelY + titleH - S(3)), chip);
    write(dl, gBold, titleSize, ImVec2(origin.x + S(8), panelY + (titleH - titleSize) * 0.5f), missing ? kInk : kInverse, title.c_str());
    if (mark) {
      unsavedBox_ = rectOf(ImVec2(origin.x + titleW + S(6), panelY + S(4)), ImVec2(origin.x + titleW + S(6) + markW, panelY + titleH - S(4)));
      dl->AddRectFilled(unsavedBox_.min, unsavedBox_.max, kPink);
      write(dl, gBold, tiny(), ImVec2(unsavedBox_.min.x + S(5), panelY + (titleH - tiny()) * 0.5f), kInk, "UNSAVED");
    }
    if (tabs) {
      // UNDO and REDO, then the tabs; folded, only the tab that is not shown, and UNDO stays put when REDO comes.
      const int other = aboutSet ? 0 : 1;
      for (int i = 0; i < 2; i++) {
        if (folded_ && i && redo_.empty()) continue;
        const float slotAt = folded_ ? (i ? 3.0f : 2.0f) : (float)(4 - i);
        const ImVec2 at(origin.x + width - slotAt * tabW, panelY);
        ImGui::BeginDisabled(i ? redo_.empty() : undo_.empty());
        const bool hit = cellButton(i ? "##redo" : "##undo", nullptr, i ? "REDO" : "UNDO", at, ImVec2(tabW, titleH));
        undoBox_[i] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
        tip(i ? "Ctrl+Shift+Z" : "Ctrl+Z");
        ImGui::EndDisabled();
        if (hit) i ? redo() : undo();
      }
      for (int i = 0; i < 2; i++) {
        if (folded_ && i != other) continue;
        const ImVec2 at(origin.x + width - (folded_ ? 1.0f : (float)(2 - i)) * tabW, panelY);
        if (cellButton(i ? "##tabset" : "##tabclip", nullptr, i ? "SET" : "CLIP", at, ImVec2(tabW, titleH), !folded_ && setPanel_ == (i == 1))) {
          setPanel_ = i == 1;
          ask_ = Ask::None;   // a tab leaves the question
        }
        panelTab_[i] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
      }
    }
    const ImVec2 at(origin.x, panelY + titleH + (clipLike ? gap : S(6)));
    const float panelEnd = anchored ? panelY + panelH : newsY - S(4);
    ImGui::SetCursorScreenPos(at);
    if (ask_ != Ask::None) askPanel(at, width, panelEnd - at.y);
    else if (mapping) midiPanel(width, oneDesk_ ? 0 : midiLines);
    else if (cueing_) cuePanel(width, cueHelp);
    else if (setPanel_) setPanel(at, width, oneDesk_ ? cellH : cellRowH, panelEnd);
    else if (phone_) {
      const float above = waveH > 0.0f ? waveH + gap : 0.0f;
      if (waveH > 0.0f) waveBand(at.x, at.y, width, waveH);
      clipPanel(ImVec2(at.x, at.y + above), width, cellH, waveH > 0.0f);
    } else clipPanel(at, width, cellH, waveShown() && b.faders);
  }
  // A wave that is not drawn holds nothing.
  if (!waveBox_.valid) {
    dragEdge_ = pickedEdge_ = 0;
    tapAt_ = -1.0;
  }

  controlMenu();   // after the panel: MASTER is in it on a phone, and has a box only once it is drawn

  // ---- the news: what went wrong, or what happened last, and what the audio runs at. A phone that is playing, cueing or
  // mapping has no such line: an error, or why a press did nothing, then lies over the track heads for a while.
  const float size = tiny();
  if (errorSerial_ != stripSerial_) {
    stripSerial_ = errorSerial_;
    stripAt_ = ImGui::GetTime();
  }
  if (!phone_) {
    char audio[48] = "AUDIO OFF";
    if (host_.running()) std::snprintf(audio, sizeof audio, "%g kHz / %d", host_.sampleRate() / 1000.0, host_.blockFrames());
    const float audioW = gFont->CalcTextSizeA(size, FLT_MAX, 0.0f, audio).x;
    const float y = newsY + (newsH - size) * 0.5f;
    write(dl, gFont, size, ImVec2(origin.x + width - audioW, y), kMuted, audio);
    float x = origin.x;
    const bool wrong = errorShown();
    if (wrong) {
      errorBox_ = rectOf(ImVec2(x, y), ImVec2(origin.x + width - audioW - S(16), y + size));
      stripShown_ = true;
      dl->AddRectFilled(ImVec2(x, y), ImVec2(x + size, y + size), kPink);
      x += size + S(6);
    }
    const std::string line = wrong ? error_ : news_;
    write(dl, gFont, size, ImVec2(x, y), wrong ? kInk : kMuted, fit(line, gFont, size, width - audioW - S(16) - (x - origin.x)).c_str());
    if (wrong && ImGui::IsMouseClicked(0) && errorBox_.contains(io.MousePos)) dismissStrip();
  } else {
    const double now = ImGui::GetTime();
    const bool wrong = !error_.empty() && stripGone_ != stripSerial_ && now - stripAt_ < 8.0;
    const bool refused = !refusal_.empty() && now - refusalAt_ < 3.0;
    // Over the heads, which take no press: never over a pad, a fader or the page buttons. Pink for an error, ink for why a
    // press did nothing.
    if ((wrong || refused) && headsBox_.valid) {
      errorBox_ = headsBox_;
      stripShown_ = true;
      const bool why = refused && (!wrong || refusalAt_ >= stripAt_);
      ImDrawList* over = ImGui::GetForegroundDrawList();
      over->AddRectFilled(errorBox_.min, errorBox_.max, why ? kInk : kPink);
      const float body = gFont->FontSize * io.FontGlobalScale, high = errorBox_.max.y - errorBox_.min.y, inW = errorBox_.max.x - errorBox_.min.x - S(12);
      const std::string& say = why ? refusal_ : error_;
      std::string lines[2];
      if (high >= 2.0f * body)
        twoLines(say, body, inW, lines);
      else
        lines[0] = fit(say, gBold, body, inW);
      float y = errorBox_.min.y + (high - (lines[1].empty() ? body : 2.0f * body)) * 0.5f;
      for (const std::string& line : lines) {
        if (!line.empty()) write(over, gBold, body, ImVec2(errorBox_.min.x + S(6), y), why ? kInverse : kInk, line.c_str());
        y += body;
      }
      if (ImGui::IsMouseClicked(0) && errorBox_.contains(io.MousePos)) dismissStrip();
    }
  }

  ImGui::End();
}

// ---- the bar on top: what the set is doing, in one row of cells on a desk and two on a phone
void Ui::topBar(const ImVec2& origin, float width, float height, bool mapping) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  const session::Set& set = perform_.set();
  const bool wide = width > S(700), desk = width > S(1060);
  const float h = wide ? height : S(44);
  float x = origin.x, y = origin.y;
  if (desk) {
    const float size = gBig->FontSize * ImGui::GetIO().FontGlobalScale;
    const float w = gBig->CalcTextSizeA(size, FLT_MAX, 0.0f, "THUNDER").x;
    write(dl, gBig, size, ImVec2(x, y + (h - size) * 0.5f), kInk, "THUNDER");
    x += w + S(8);
    const float small = tiny() * 1.12f, chip = gBold->CalcTextSizeA(small, FLT_MAX, 0.0f, "PERFORM").x + S(12);
    dl->AddRectFilled(ImVec2(x, y + h * 0.5f - S(10)), ImVec2(x + chip, y + h * 0.5f + S(10)), kPink);
    write(dl, gBold, small, ImVec2(x + S(6), y + (h - small) * 0.5f), kInk, "PERFORM");
    x += chip + S(16);
  }
  const float right = origin.x + width;

  // A row's cells share its whole width in the mockups' proportions, and share their borders. A number below zero is a
  // gap of that many points.
  const auto row = [&](std::initializer_list<float> shares, float from, float top) {
    float total = 0.0f, gaps = 0.0f;
    for (float v : shares) v > 0.0f ? total += v : gaps += S(1) - S(v);
    const float unit = (right - from - S(1) - gaps) / total;
    float at = from;
    for (float v : shares) {
      if (v < 0.0f) {
        at += S(1) - S(v);
        continue;
      }
      const float next = at + v * unit;
      barCells_.push_back(rectOf(ImVec2(std::floor(at + 0.01f), top), ImVec2(std::floor(next + 0.01f) + S(1), top + h)));
      at = next;
    }
  };
  if (desk) row({58, 76, 38, 76, 38, 54, 50, 50, 80, -9, 146, 86, -15, 80, 80, 80, 79}, x, y);
  else if (wide) row({48, 62, 40, 62, 40, 48, 48, 48, 70, 143, 68, 68, 74}, x, y);
  else {
    row({62, 74, 48, 76, 48, 55, 44, 44}, x, y);
    row({86, 148, 70, 70, 76}, x, y + h + gap4());
  }
  int n = 0;
  ImVec2 at, size;
  const auto next = [&] {
    const Box& b = barCells_[(size_t)n++];
    at = b.min;
    size = ImVec2(b.max.x - b.min.x, b.max.y - b.min.y);
  };

  ImGui::BeginDisabled(mapping);
  const bool playing = perform_.playing();
  next();
  if (cellButton("##play", nullptr, "", at, size, playing, kPink, kInk)) {
    if (playing) stopGrid();
    else start();
  }
  playBox_ = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  tip(playing ? "stop" : "play");
  {
    const ImVec2 c((playBox_.min.x + playBox_.max.x) * 0.5f, at.y + h * 0.5f);
    const float r = S(8);
    if (playing) dl->AddRectFilled(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), kInk);
    else dl->AddTriangleFilled(ImVec2(c.x - r * 0.8f, c.y - r), ImVec2(c.x - r * 0.8f, c.y + r), ImVec2(c.x + r, c.y), kInk);
  }

  // The bar and the beat inside it, in 4/4: where a queued launch is counting down to. A dot to a beat under it.
  {
    const double beat = perform_.beat();
    const int bar = (int)(beat / 4.0) + 1;
    const int inBar = std::min(4, std::max(1, (int)std::floor(beat - (double)(bar - 1) * 4.0) + 1));
    char pos[32];
    std::snprintf(pos, sizeof pos, "%d.%d", bar, inBar);
    next();
    const ImVec2 b(at.x + size.x, at.y + size.y);
    drawCell(dl, at, b, "BAR", pos, kPanel, kInk);
    for (int i = 0; i < 4; i++) {
      const float dx = (at.x + b.x) * 0.5f + ((float)i - 1.5f) * S(8);
      dl->AddRectFilled(ImVec2(dx - S(2), b.y - S(6)), ImVec2(dx + S(2), b.y - S(3)), playing && i + 1 == inBar ? kPink : kDim);
    }
  }

  next();
  if (cellButton("##bpmdown", nullptr, "-", at, size)) setBpm(bpm_ - 1.0);
  {
    float bpm = (float)bpm_;
    char text[24];
    std::snprintf(text, sizeof text, bpm_ == std::floor(bpm_) ? "%.0f" : "%.1f", bpm_);
    next();
    if (dragCell("##bpm", "BPM", text, at, size, &bpm, 0.25f, (float)session::kMinBpm, (float)session::kMaxBpm, "%.1f"))
      setBpm(std::round((double)bpm * 10.0) / 10.0);
    tip("drag, or double-click to type");
  }
  next();
  if (cellButton("##bpmup", nullptr, "+", at, size)) setBpm(bpm_ + 1.0);

  // TAP, the two nudges (held: a little slower, a little faster, to slide against another player) and the launch quantize.
  next();
  if (cellButton("##tap", nullptr, "TAP", at, size)) {
    if (perform_.tapTempo(nowSeconds()) > 0.0) bpm_ = perform_.bpm();
  }
  tapBox_ = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  next();
  cellButton("##slower", "NUDGE", "-", at, size);
  slower_ = ImGui::IsItemActive();
  nudgeBox_[0] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  tip("hold: a little slower");
  next();
  cellButton("##faster", "NUDGE", "+", at, size);
  faster_ = ImGui::IsItemActive();
  nudgeBox_[1] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  tip("hold: a little faster");
  applyNudge();
  session::Quantize q = set.quantize;
  next();
  if (quantizeCell("##setq", "LAUNCH", at, size, false, &q))
    if (edit([&](session::Set* s, std::string*) { s->quantize = q; return true; }, "quantize"))
      tell(std::string("launch quantize: ") + quantizeShort(q));

  // The output: how loud, with its peak, and 0 dB at the far end. A cell of its own, so nothing is drawn under it.
  {
    next();
    outBox_ = barCells_[(size_t)n - 1];
    const ImVec2 end(at.x + size.x, at.y + size.y);
    drawCell(dl, at, end, nullptr, "", kPanel, kInk);
    const float level = std::min(1.0f, std::max(0.0f, level_)), hold = std::min(1.0f, std::max(0.0f, hold_));
    const ImVec2 a(at.x + S(7), end.y - S(18)), b(end.x - S(7), end.y - S(8));
    dl->AddRectFilled(a, b, fade(kPanel2));
    const float w = b.x - a.x, hot = meterPlace(kHot);
    dl->AddRectFilled(a, ImVec2(a.x + w * std::min(hot, meterPlace(level)), b.y), fade(kInk));
    if (meterPlace(level) > hot) dl->AddRectFilled(ImVec2(a.x + w * hot, a.y), ImVec2(a.x + w * meterPlace(level), b.y), fade(kPink));
    const float peak = a.x + std::min(w - S(1), w * meterPlace(hold));   // a full one stays inside the meter
    if (hold > 0.001f) dl->AddLine(ImVec2(peak, a.y), ImVec2(peak, b.y), fade(kPink), S(2));
    char db[24] = "-inf dB";
    if (hold > 0.001f) std::snprintf(db, sizeof db, "%.1f dB", 20.0 * std::log10((double)hold));
    const float small = readable(tiny() * 0.88f);
    write(dl, gFont, small, ImVec2(a.x, at.y + S(5)), fade(kMuted), "OUT");
    const float dw = gBold->CalcTextSizeA(small, FLT_MAX, 0.0f, db).x;
    write(dl, gBold, small, ImVec2(b.x - dw, at.y + S(5)), fade(kInk), db);
  }

  if (desk) {
    next();
    masterCell(at, size);
    next();
    // SET is the panel's tab from up here: under CUE or MIDI the panel shows theirs, so it is not lit.
    if (cellButton("##barset", nullptr, "SET", at, size, setPanel_ && !cueing_ && !mapping)) {
      setPanel_ = cueing_ || !setPanel_;
      setCueing(false);
    }
    setBox_ = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    tip("the set: its file and its size");
  }
  ImGui::EndDisabled();

  const auto editCell = [&] {
    next();
    ImGui::BeginDisabled(mapping);
    if (cellButton("##edit", nullptr, "EDIT", at, size, editing_)) toggleEdit();
    editBox_ = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    tip("press a pad to change it, without playing it");
    ImGui::EndDisabled();
  };
  if (desk) editCell();

  // CUE and MIDI: what a press on the grid is for. On ink when they are on, since everything then behaves otherwise.
  next();
  ImGui::BeginDisabled(mapping);
  if (cellButton("##cue", nullptr, "CUE", at, size, cueing_, kGreen, kInverse)) setCueing(!cueing_);
  tip("press pads to hear them in the headphones only");
  cueBox_ = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  ImGui::EndDisabled();
  next();
  if (cellButton("##midi", nullptr, "MIDI", at, size, mapping_, kGreen, kInverse)) setMapping(!mapping_);
  tip("give the controls to a MIDI controller");
  midiBox_ = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  if (!desk) editCell();
}

void Ui::dismissStrip() {
  if (error_ == kGone) goneDismissed_ = true;
  if (news_ == error_) news_.clear();   // else the line would go on saying it
  stripGone_ = stripSerial_;
  refusal_.clear();
}

void Ui::toggleEdit() {
  editing_ = !editing_;
  if (editing_) setCueing(false);
  waveOpen_ = editing_;   // a desk's wave comes and goes with it, and WAVE opens it without
}

// The set's output, dragged sideways. Not placed where it is touched: the room would jump. A double click is 0 dB, which is
// where it ends: the engine's master has nothing above it, so a set that stores more shows and plays as 0 dB.
void Ui::masterCell(const ImVec2& at, const ImVec2& size) {
  session::MixerState& mix = perform_.mixer();
  constexpr int unity = session::MixerState::kUnityVolume;
  const int now = std::min(mix.masterVolume(), unity);
  if (!masterHeld_) masterDrag_ = (float)now;
  char text[24] = "-inf dB";
  if (now > 0) std::snprintf(text, sizeof text, now == unity ? "0 dB" : "%.1f dB", 20.0 * std::log10(session::MixerState::faderGain(now)));
  if (dragCell("##master", "MASTER", text, at, size, &masterDrag_, 0.5f / S(1), 0.0f, (float)unity, "%.0f", ImGuiSliderFlags_NoInput))
    mix.setMasterVolume(notched((int)std::lround(masterDrag_), unity, 3));
  masterHeld_ = ImGui::IsItemActive();
  masterBox_ = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) {
    mix.setMasterVolume(unity);
    masterDrag_ = (float)unity;
  }
  tip("the master volume: drag; double-click for 0 dB");
}

// ---- the grid: a scene button per row, a pad per track, a stop button under each track; then the mixer on its columns
// A fader that moves or changes size under the hand that holds it (EDIT, CUE, MIDI or a question opening, a fold) must not
// jump to where the hand now is on it: from then on it goes by how far the hand moves, from where its value was.
// Called right after the slider; true when `*v` is to be taken. `before` is the value before the slider saw the hand.
bool Ui::heldSlider(bool vertical, float lo, float hi, float before, float* v, bool changed) {
  const ImGuiID id = ImGui::GetItemID();
  if (!ImGui::IsItemActive()) {
    if (held_.id == id) held_.id = 0;
    return changed;
  }
  const Box box = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  if (held_.id != id || ImGui::IsItemActivated()) {
    held_ = {id, box, false, before};
    return changed;
  }
  if (!held_.relative) {
    if (same(box, held_.box)) return changed;
    held_.relative = true;
    held_.value = before;
  } else if (before != held_.wrote) {   // something else moved it (a controller): on from there
    held_.value = before;
  }
  const ImVec2 by = ImGui::GetIO().MouseDelta;
  const float along = vertical ? -by.y : by.x;
  const float extent = std::max(1.0f, (vertical ? box.max.y - box.min.y : box.max.x - box.min.x) - ImGui::GetStyle().GrabMinSize - 4.0f);
  *v = before;
  if (along == 0.0f) return false;
  held_.value = std::min(hi, std::max(lo, held_.value + along * (hi - lo) / extent));
  *v = held_.value;
  return true;
}

// The held fader's value as the hand's last frame left it (with the caller's notches).
void Ui::heldWrote(float value) {
  if (held_.id == ImGui::GetItemID()) held_.wrote = value;
}

bool Ui::heldInt(bool vertical, int lo, int hi, int before, int* v, bool changed) {
  float to = (float)*v;
  if (!heldSlider(vertical, (float)lo, (float)hi, (float)before, &to, changed)) return false;
  *v = (int)std::lround(to);
  return true;
}

// A phone's FILT and PAN, by the mouse or a finger: nothing until the hand has gone S(6), then from where the value was.
void Ui::turnStart(Turn& t, int track, bool pan, float x, float y) {
  t.key = 1 + 2 * track + (pan ? 1 : 0);
  t.x0 = x;
  t.y0 = y;
  t.from = (float)(pan ? perform_.mixer().pan(track) : perform_.mixer().filter(track));
  t.moved = t.stale = false;
}

// Whether the FILT or PAN in the hand is on the screen.
bool Ui::turnShown(const Turn& t) const { return mixBox((t.key - 1) / 2, (t.key - 1) % 2 ? MixControl::Pan : MixControl::Filter).valid; }

void Ui::turnMove(Turn& t, float x) {
  if (!turnShown(t)) {   // its page is away: nothing, and from here when it is back
    t.stale = true;
    return;
  }
  if (t.stale) {
    const int at = (t.key - 1) / 2;
    t.from = (float)((t.key - 1) % 2 ? perform_.mixer().pan(at) : perform_.mixer().filter(at));
    t.x0 = x;
    t.stale = t.moved = false;
  }
  const float dead = S(6), gone = x - t.x0;
  if (!t.moved && std::fabs(gone) <= dead) return;
  t.moved = true;
  const int track = (t.key - 1) / 2;
  const bool pan = (t.key - 1) % 2 != 0;
  const float past = std::fabs(gone) <= dead ? 0.0f : gone - (gone > 0.0f ? dead : -dead);
  const int v = (int)std::lround(session::within(t.from + past * (pan ? 255.0f : 2000.0f) / S(kDragAcross), pan ? 0.0f : -1000.0f, pan ? 255.0f : 1000.0f));
  // A notch at the middle.
  if (pan) perform_.mixer().setPan(track, std::abs(v - session::MixerState::kCentrePan) <= 6 ? session::MixerState::kCentrePan : v);
  else perform_.mixer().setFilter(track, std::abs(v) < 60 ? 0 : v);
}

// Let go. Two taps (never two flicks) put it in the middle.
void Ui::turnEnd(Turn& t) {
  const int key = t.key;
  if (!key) return;
  const bool unseen = t.stale || !turnShown(t);
  t.key = 0;
  if (unseen || t.moved) {
    tap_.key = 0;
    return;
  }
  const double now = ImGui::GetTime();
  const float far = std::max(std::fabs(t.x0 - tap_.x), std::fabs(t.y0 - tap_.y));
  if (tap_.key == key && now - tap_.at < 0.35 && far <= S(16)) {
    const int track = (key - 1) / 2;
    if ((key - 1) % 2) perform_.mixer().setPan(track, session::MixerState::kCentrePan);
    else perform_.mixer().setFilter(track, 0);
    tap_.key = 0;
  } else {
    tap_ = {key, now, t.x0, t.y0};
  }
}

void Ui::pageTab(int i, const ImVec2& at, const ImVec2& size) {
  const char* const kTabs[4] = {"MIX", "EQ", mixPage_ == 2 ? "FX 1/2" : mixPage_ == 3 ? "FX 2/2" : "FX", "STEMS"};
  static const char* const kTabHelp[4] = {"volume, pan, mute, solo and crossfader side", "low, mid, high and a filter",
                                          "beat repeat; press again for delay and reverb", "a song's stems on the picked track"};
  const int on = mixPage_ == 4 ? 3 : std::min(mixPage_, 2);
  ImGui::PushID(i);
  if (cellButton("##tab", nullptr, kTabs[i], at, size, on == i)) pressTab(i);
  ImGui::PopID();
  tip(kTabHelp[i]);
  mixBox_[(int)MixControl::Page][i] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  // A green square: some track, on the page or not, has its EQ, filter or pan (the EQ tab), or a send or a repeat (FX).
  bool marked = false;
  for (int t = 0; t < perform_.set().trackCount() && !marked && (i == 1 || i == 2); t++) marked = i == 1 ? shaped(t, phone_) : sent(t);   // PAN is on a phone's EQ page only
  if (marked) {
    const ImVec2 q(ImGui::GetItemRectMax().x - S(4), ImGui::GetItemRectMin().y + S(4));
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(q.x - S(6), q.y), ImVec2(q.x, q.y + S(6)), fade(on == i ? kGreenLight : kGreenDark));
    tabMarks_ |= 1 << i;
  }
}

bool Ui::shaped(int track, bool pan) const {
  const session::MixerState& mix = perform_.mixer();
  return mix.eq(track, 0) < 255 || mix.eq(track, 1) < 255 || mix.eq(track, 2) < 255 || mix.filter(track) != 0 || (pan && mix.pan(track) != session::MixerState::kCentrePan);
}

bool Ui::sent(int track) const {
  const session::MixerState& mix = perform_.mixer();
  return mix.send(track, 0) > 0 || mix.send(track, 1) > 0 || perform_.repeat(track) > 0.0;
}

// The strip of a desk whose mixer shows as many tracks as the grid does.
float Ui::deskStrip(float width, int tracks) const {
  const float gap = S(4), sceneW = std::min(S(116), std::max(S(44), width * 0.13f));
  const int shown = std::min(tracks, std::max(1, (int)((width - sceneW) / (S(58) + gap))));
  return (width - sceneW - gap * (float)shown) / (float)std::max(1, shown);
}

// One page's rows: volume, EQ, filter and pan, delay and reverb (narrow strips: the delay's time on a row of its own), M S side.
float Ui::deskRows() const { return S(30 + 4 + 42 + 4 + 26 + 4 + 4 + 28) + (deskNarrow_ ? S(26 + 4 + 22) : S(28)); }

void Ui::toggleView(int page) {
  if (mixPage_ == page) {
    mixPage_ = pageBack_;
    return;
  }
  if (mixPage_ != 2 && mixPage_ != 4) pageBack_ = mixPage_;
  mixPage_ = page;
}

void Ui::turnSide(int track) {
  session::MixerState& mix = perform_.mixer();
  const session::CrossfaderAssign side = mix.crossfaderAssign(track);
  const session::CrossfaderAssign to = side == session::CrossfaderAssign::Off ? session::CrossfaderAssign::A
                                       : side == session::CrossfaderAssign::A ? session::CrossfaderAssign::B
                                                                             : session::CrossfaderAssign::Off;
  mix.setCrossfaderAssign(track, to);
  const std::string& name = perform_.set().tracks[(size_t)track].name;
  tell(to == session::CrossfaderAssign::Off ? name + " is off the crossfader" : name + " is on crossfader side " + (to == session::CrossfaderAssign::A ? "A" : "B"));
}

// A phone's four tabs, in one place on every page: two by two in the scene column beside the mixer's two rows, or, folded,
// a row across the window above the faders. `top` is where the mixer starts, on every page.
void Ui::phoneTabs(float left, float top, float width, float row, float buttons) {
  const float gap = S(4);
  for (int i = 0; i < 4; i++) {
    if (folded_) {
      const float w = (width - 3.0f * gap) / 4.0f;
      pageTab(i, ImVec2(left + (float)i * (w + gap), top), ImVec2(w, S(compact_ ? 30 : 36)));
    } else {
      const float w = (sceneW_ - gap) * 0.5f;
      pageTab(i, ImVec2(left + (float)(i % 2) * (w + gap), top + (i < 2 ? 0.0f : row + gap)), ImVec2(w, i < 2 ? row : buttons));
    }
  }
}

float Ui::gridHead() const { return S(!phone_ ? 22 : compact_ ? 26 : folded_ ? 36 : 30); }
float Ui::gridStop() const { return S(!phone_ ? 26 : compact_ ? 30 : folded_ ? 36 : 32); }
// From the grid's top to the band under it, with pads of 40.
float Ui::gridRoom(int scenes) const { return gridHead() + S(4) + (float)scenes * S(44) + gridStop() + S(8); }
// The phone's band: folded, the tabs have a row of their own on top.
float Ui::mixerHeight(float row, float buttons) const {
  return folded_ ? S(compact_ ? 30 : 36) + S(4) + row + S(4) + buttons + S(4) + row : row + S(4) + buttons + S(8) + row;
}

// The pads of a grid from `top` to the band that starts at `end`: how high, and in *shown how many rows of them.
float Ui::padHeight(float top, float end, float least, int scenes, int* shown) const {
  const float gap = S(4), roomH = end - S(8) - top - gridHead() - gap - gridStop();
  *shown = session::within((int)((roomH + (phone_ ? S(1.5f) : oneDesk_ ? S(0.5f) : 0.0f)) / (least + gap)), 1, scenes);
  return std::min(S(112), roomH / (float)*shown - gap);
}

void Ui::turnScenes() {
  const int scenes = gridScenes_;
  cueFirst_ = -1;
  firstScene_ = firstScene_ + shownScenes_ >= scenes ? 0 : std::min(firstScene_ + shownScenes_, scenes - shownScenes_);
}

void Ui::turnTracks() {
  const int tracks = gridTracks_;
  firstTrack_ = firstTrack_ + shownTracks_ >= tracks ? 0 : std::min(firstTrack_ + shownTracks_, tracks - shownTracks_);
}

void Ui::turnCurve() {
  session::MixerState& mix = perform_.mixer();
  const session::CrossfaderCurve to = mix.crossfaderCurve() == session::CrossfaderCurve::Smooth        ? session::CrossfaderCurve::ConstantPower
                                      : mix.crossfaderCurve() == session::CrossfaderCurve::ConstantPower ? session::CrossfaderCurve::Sharp
                                                                                                        : session::CrossfaderCurve::Smooth;
  mix.setCrossfaderCurve(to);
  tell(std::string("crossfader curve: ") + session::crossfaderCurveName(to));
}

// The crossfader, the whole band's: A on the left, B on the right, and its curve in the scene column. A track assigned
// Off ignores it (MixerState::trackGain says so, in one place the engine can share).
void Ui::crossRow(float left0, float width, float sceneW, float y, float height) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  session::MixerState& mix = perform_.mixer();
  const float gap = S(4), left = gridX_;
  // A double tap resets. The fader is let go of then: a finger still down would put it back where it is on the next frame.
  const auto twice = [] {
    const bool is = ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0);
    if (is) ImGui::ClearActiveID();
    return is;
  };
  const bool first = phone_ || oneDesk_;   // CURVE in the scene column; a low desk has it at the far end
  const float curveX = first ? left0 : left0 + width - sceneW;
  if (cellButton("##curve", sceneW > S(80) ? "CURVE" : nullptr, curveShort(mix.crossfaderCurve()), ImVec2(curveX, y), ImVec2(sceneW, height))) turnCurve();
  tip("the crossfader's curve");
  mixBox_[(int)MixControl::Curve][0] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  const float endW = S(phone_ ? 34 : 24), xfadeW = (first ? left0 + width : curveX - gap) - left - 2.0f * endW;
  int milli = (int)std::lround(mix.crossfader() * (double)session::MixerState::kFaderSteps);
  slot(ImVec2(left + endW, y), ImVec2(xfadeW, height));
  const int was = milli;
  const bool crossed = ImGui::SliderInt("##xfade", &milli, 0, session::MixerState::kFaderSteps, "");
  if (heldInt(false, 0, session::MixerState::kFaderSteps, was, &milli, crossed)) mix.setCrossfader((double)milli / (double)session::MixerState::kFaderSteps);
  heldWrote((float)(int)std::lround(mix.crossfader() * (double)session::MixerState::kFaderSteps));
  endSlot();
  if (twice()) mix.setCrossfader(0.5);
  mixBox_[(int)MixControl::Crossfader][0] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  drawFader(dl, (float)mix.crossfader(), 0.5f, nullptr, nullptr, false, S(phone_ ? 18 : 16));
  double ga = 1.0, gb = 1.0;
  mix.gains(&ga, &gb);   // each end is on ink for as long as its side is heard
  for (int i = 0; i < 2; i++) {
    const ImVec2 a(i ? left + endW + xfadeW : left, y), b(a.x + endW, a.y + height);
    const bool heard = (i ? gb : ga) > 0.01;
    drawCell(dl, a, b, nullptr, i ? "B" : "A", heard ? kInk : kPanel2, heard ? kInverse : kMuted);
  }
}

void Ui::gridAndMixer(const ImVec2& origin, float width, const Bands& bands) {
  const float mixY = bands.mixY, mixRowH = bands.mixRow, mixBtnH = bands.mixBtn;
  ImDrawList* dl = ImGui::GetWindowDrawList();
  ImGuiIO& io = ImGui::GetIO();
  const session::Set& set = perform_.set();
  const float bodySize = gFont->FontSize * io.FontGlobalScale;
  const float smallSize = tiny();
  const float gap = S(4);
  const int tracks = set.trackCount(), scenes = set.sceneCount();
  const float sceneW = phone_ ? std::floor(std::min(S(100), std::max(S(44), width * 0.128f + 0.5f))) : std::min(S(116), std::max(S(44), width * 0.13f));
  const float headerH = gridHead(), stopH = gridStop();

  // As many as fit at a size a finger can hit; the rest are a page away. The page keeps up when the set shrinks.
  // A phone shows eight tracks at most, four when folded, and pads of 48 while there is nothing else to make room for.
  // Folded, four whatever the screen's density, unless they would be slivers.
  shownTracks_ = std::min(tracks, std::max(1, (int)((width - sceneW) / (S(phone_ && folded_ ? 44 : 58) + gap))));
  if (phone_) shownTracks_ = std::min(shownTracks_, folded_ ? 4 : 8);
  // A panel that lies over the grid's foot (bands.cut) leaves the pads as they are while playing: only rows give way.
  const bool squeezed = (bands.cut <= 0.0f && (editing_ || cueing_ || mapping_ || ask_ != Ask::None)) || mixPage_ == 4 || compact_ || safeMax_.y - ImGui::GetWindowPos().y < S(500);
  const float padH = S(!phone_ ? 34 : squeezed ? 40 : 48);
  const float cellH = padHeight(origin.y, bands.end, padH, scenes, &shownScenes_);
  if (bands.cut > 0.0f)
    shownScenes_ = std::min(shownScenes_, std::max(1, (int)((bands.cut - stopH - origin.y - headerH - gap + S(1)) / (cellH + gap))));
  // EDIT takes rows from a phone's grid: it turns to the pad that is picked, which is what EDIT is about.
  if (phone_ && editing_ && !wasEditing_ && set.inGrid(selectedTrack_, selectedScene_)) {
    firstTrack_ = std::min(std::max(firstTrack_, selectedTrack_ - shownTracks_ + 1), selectedTrack_);
    firstScene_ = std::min(std::max(firstScene_, selectedScene_ - shownScenes_ + 1), selectedScene_);
  }
  wasEditing_ = editing_;
  firstTrack_ = std::min(std::max(0, firstTrack_), tracks - shownTracks_);
  firstScene_ = std::min(std::max(0, firstScene_), scenes - shownScenes_);
  const float cellW = (width - sceneW - gap * (float)shownTracks_) / (float)shownTracks_;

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
  stopY_ = gridY_ + (float)shownScenes_ * (cellH + gap);
  stopH_ = stopH;
  sceneX_ = origin.x;
  sceneW_ = sceneW;

  // The corner: the page of scenes and the page of tracks, when there is more than one. With both they have half each.
  // They turn with MIDI on as well, to reach what is to be picked on the next page.
  if (mapping_) ImGui::EndDisabled();
  const bool scenePages = shownScenes_ < scenes, trackPages = shownTracks_ < tracks;
  const float half = std::floor(sceneW * 0.5f);
  if (scenePages) {
    char page[32], brief[24];
    std::snprintf(brief, sizeof brief, "%d-%d", firstScene_ + 1, firstScene_ + shownScenes_);
    std::snprintf(page, sizeof page, "SCENE %s", brief);
    if (pageCell("##scenes", page, brief, true, origin, ImVec2(trackPages ? half : sceneW, headerH)))
      turnScenes();
    scenePageBox_ = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    tip("the next scenes");
    if (io.MouseWheel != 0.0f && rectOf(ImVec2(origin.x, gridY_), ImVec2(origin.x + width, stopY_)).contains(io.MousePos))
      firstScene_ -= io.MouseWheel > 0.0f ? 1 : -1, cueFirst_ = -1;   // the wheel's way: down shows what is further down
    firstScene_ = std::min(std::max(0, firstScene_), scenes - shownScenes_);
  }
  if (trackPages) {
    char page[24];
    std::snprintf(page, sizeof page, "%d-%d", firstTrack_ + 1, firstTrack_ + shownTracks_);
    const float x = scenePages ? half - S(1) : 0.0f;
    if (pageCell("##tracks", page, page, false, ImVec2(origin.x + x, origin.y), ImVec2(sceneW - x, headerH)))
      turnTracks();
    trackPageBox_ = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    tip("the next tracks");
  }
  if (mapping_) ImGui::BeginDisabled(true);
  // Track heads: the name on ink. A muted one is struck off it, a soloed one is green: what is heard shows from afar.
  headsBox_ = rectOf(ImVec2(padOrigin(firstTrack_, firstScene_).x, origin.y), ImVec2(origin.x + width, origin.y + headerH));
  const session::MixerState& live = perform_.mixer();
  const int lastTrack = firstTrack_ + shownTracks_, lastScene = firstScene_ + shownScenes_;
  for (int t = firstTrack_; t < lastTrack; t++) {
    const float x = padOrigin(t, firstScene_).x;
    const bool heard = live.audible(t);
    const ImU32 fill = live.solo(t) ? kGreen : heard ? kInk : kPanel2, ink = heard ? kInverse : kMuted;
    dl->AddRectFilled(ImVec2(x, origin.y), ImVec2(x + cellW, origin.y + headerH), fill);
    const std::string number = std::to_string(t + 1);
    const float numberW = gBold->CalcTextSizeA(smallSize, FLT_MAX, 0.0f, number.c_str()).x;
    write(dl, gBold, smallSize, ImVec2(x + S(6), origin.y + (headerH - smallSize) * 0.5f), heard ? kDim : kMuted, number.c_str());
    // What is not at rest on this track, in green at the far end; the name gives way to it. White on a soloed head; a head
    // too narrow for the words has a square for each in its corner.
    HeadMarks marks;
    marks.eq = shaped(t, true);
    marks.fx = sent(t);
    const char* const words = marks.eq && marks.fx ? "EQ FX" : marks.eq ? "EQ" : marks.fx ? "FX" : "";
    const float wordsW = *words ? gBold->CalcTextSizeA(smallSize, FLT_MAX, 0.0f, words).x : 0.0f;
    float room = cellW - numberW - S(18);
    if (*words) {
      const ImU32 green = live.solo(t) ? kInverse : heard ? kGreenLight : kGreenDark;
      if (room - wordsW - S(4) >= S(20)) {
        marks.mark = rectOf(ImVec2(x + cellW - S(5) - wordsW, origin.y + (headerH - smallSize) * 0.5f), ImVec2(x + cellW - S(5), origin.y + (headerH + smallSize) * 0.5f));
        write(dl, gBold, smallSize, marks.mark.min, green, words);
        room -= wordsW + S(4);
      } else {
        const int n = (marks.eq ? 1 : 0) + (marks.fx ? 1 : 0);
        marks.mark = rectOf(ImVec2(x + cellW - S(6), origin.y + S(2)), ImVec2(x + cellW - S(2), origin.y + S(2) + (float)n * S(6) - S(2)));
        for (int k = 0; k < n; k++)
          dl->AddRectFilled(ImVec2(marks.mark.min.x, marks.mark.min.y + (float)k * S(6)), ImVec2(marks.mark.max.x, marks.mark.min.y + (float)k * S(6) + S(4)), green);
        room -= S(2);
      }
    }
    const float headSize = nameType(set.tracks[(size_t)t].name, room);
    const std::string name = fit(set.tracks[(size_t)t].name, gBold, headSize, room);
    const ImVec2 at(x + S(12) + numberW, origin.y + (headerH - headSize) * 0.5f);
    write(dl, gBold, headSize, at, ink, name.c_str());
    const float nameW = gBold->CalcTextSizeA(headSize, FLT_MAX, 0.0f, name.c_str()).x;
    if (!heard) dl->AddLine(ImVec2(at.x, at.y + headSize * 0.55f), ImVec2(at.x + nameW, at.y + headSize * 0.55f), kMuted, S(1));
    if (!name.empty()) marks.name = rectOf(at, ImVec2(at.x + nameW, at.y + headSize));
    headMarks_.resize((size_t)set.trackCount());
    headMarks_[(size_t)t] = marks;
  }

  // Scene buttons: the row's play button, with the scene's name when the column is wide enough.
  for (int s = firstScene_; s < lastScene; s++) {
    const ImVec2 p(origin.x, padOrigin(firstTrack_, s).y), q(p.x + sceneW, p.y + cellH);
    ImGui::SetCursorScreenPos(p);
    ImGui::PushID(900 + s);
    ImGui::InvisibleButton("##scene", ImVec2(sceneW, cellH));
    const bool launch = ImGui::IsItemActivated();
    const bool hovered = ImGui::IsItemHovered();
    ImGui::PopID();
    if (launch) launchScene(s);
    const bool running = s == markedScene_;   // on ink, with a pink triangle
    const ImU32 ink = running ? kInverse : kInk;
    dl->AddRectFilled(p, q, running ? kInk : hovered ? kDim : kPanel2);
    dl->AddRect(p, q, kInk, 0.0f, 0, S(1));
    // A play triangle, drawn rather than typed: the atlas is Latin text only.
    const float cy = p.y + cellH * 0.5f, ty = S(6);
    const bool named = sceneW > S(80);
    const float tx = named ? p.x + S(9) : p.x + (sceneW - ty * 1.6f) * 0.5f;
    const float triY = named ? cy : cy - S(phone_ ? 8 : 5);
    dl->AddTriangleFilled(ImVec2(tx, triY - ty), ImVec2(tx, triY + ty), ImVec2(tx + ty * 1.6f, triY), running ? kPink : kInk);
    if (named) {
      const float nameX = tx + ty * 1.6f + S(8);
      const float room = q.x - nameX - S(4), type = nameType(set.scenes[(size_t)s].name, room);
      write(dl, gBold, type, ImVec2(nameX, cy - type * 0.5f), ink, fit(set.scenes[(size_t)s].name, gBold, type, room).c_str());
    } else {   // a narrow column: the name (on a desk the number) under the triangle
      const float type = phone_ ? nameType(set.scenes[(size_t)s].name, sceneW - S(4)) : smallSize;
      const std::string number = phone_ ? fit(set.scenes[(size_t)s].name, gBold, type, sceneW - S(4)) : std::to_string(s + 1);
      const float w = gBold->CalcTextSizeA(type, FLT_MAX, 0.0f, number.c_str()).x;
      write(dl, gBold, type, ImVec2(p.x + (sceneW - w) * 0.5f, cy + S(3)), ink, number.c_str());
    }
  }

  // The pads.
  const bool blink = std::fmod(nowSeconds(), 0.5) < 0.25;   // for the block of a queued pad in its last beat
  padMarks_.assign((size_t)(shownTracks_ * shownScenes_), PadMarks());
  for (int s = firstScene_; s < lastScene; s++) {
    for (int t = firstTrack_; t < lastTrack; t++) {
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
      if (activated || chosen) {   // the pad the panel is about
        selectedTrack_ = t;
        selectedScene_ = s;
        setPanel_ = false;
      }
      const ImVec2 q(p.x + size.x, p.y + size.y);
      const bool selected = t == selectedTrack_ && s == selectedScene_;
      float inset = 0.0f;   // the frames of selected and cued go inside a queued pad's own
      const auto frameSelected = [&] {
        if (selected) dl->AddRect(ImVec2(p.x + S(1) + inset, p.y + S(1) + inset), ImVec2(q.x - S(1) - inset, q.y - S(1) - inset), kInk, 0.0f, 0, S(3));
      };
      if (cueing_ && activated) {
        cuePad(t, s);
        activated = false;   // the room hears nothing of it
      }
      if (cell.kind == session::CellKind::Empty) {
        if (hovered) dl->AddRectFilled(p, q, kPanel);
        dl->AddRect(p, q, kDim, 0.0f, 0, S(1));
        frameSelected();
        continue;
      }
      if (cell.kind == session::CellKind::Stop) {
        // A stop slot is not an empty one: it is a cell with a job, drawn as a square in a hollow box.
        if (hovered) dl->AddRectFilled(p, q, kPanel);
        dl->AddRect(p, q, kDim, 0.0f, 0, S(1));
        const float side = S(9);
        const ImVec2 c((p.x + q.x) * 0.5f, (p.y + q.y) * 0.5f);
        dl->AddRectFilled(ImVec2(c.x - side * 0.5f, c.y - side * 0.5f), ImVec2(c.x + side * 0.5f, c.y + side * 0.5f), kInk);
        frameSelected();
        if (activated && perform_.stopTrack(t) < 0) refuse("that did not stop: press it again");
        continue;
      }

      const session::Clip* clip = set.clip(cell.clip);
      const bool silent = !clip || clip->audio.empty();
      const bool has = perform_.playingClip(t) == cell.clip;   // the track has this clip, whether or not it is heard
      const bool due = perform_.trackQueued(t);
      const int next = due ? perform_.queuedClip(t) : -1;
      // A held repeat's next turn, or the same clip pressed again, is not queued or ending to a person: it just plays.
      PadMarks& m = padMarks_[(size_t)((s - firstScene_) * shownTracks_ + t - firstTrack_)];
      m.playing = has && !silent;
      m.queued = !has && due && next == cell.clip;
      m.ending = has && !silent && due && next != cell.clip;
      const bool blocked = m.queued || m.ending;
      if (blocked) m.beats = count_[t].beats;

      // Playing is pink with ink type; queued is a thick pink frame; a block on the right says how many beats until it
      // starts or stops. The clip's own colour is a band down its side. A clip with no sound is hatched, as an empty effect
      // slot is in the tracker, and never pink.
      dl->AddRectFilled(p, q, m.playing ? kPink : hovered ? kPanel2 : kPanel);
      if (silent) hatch(dl, p, q);
      const float edge = m.queued ? S(3) : S(1);
      dl->AddRectFilled(ImVec2(p.x + edge, p.y + edge), ImVec2(p.x + edge + S(7), q.y - edge), hexColor(clip ? clip->color : std::string(), 255));
      dl->AddRectFilled(ImVec2(p.x + edge + S(7), p.y + edge), ImVec2(p.x + edge + S(8), q.y - edge), kInk);
      const float blockW = blocked ? std::floor(std::min(S(26), std::max(S(17), cellW * 0.3f))) : 0.0f;
      if (blocked) {
        m.block = rectOf(ImVec2(q.x - edge - blockW, p.y + edge), ImVec2(q.x - edge, q.y - edge));
        // In the last beat before it starts the block blinks.
        dl->AddRectFilled(m.block.min, m.queued ? q : m.block.max, m.ending ? kInk : m.beats == 1 && blink ? kPanel2 : kPink);
        if (m.beats > 0) {
          const std::string beats = std::to_string(std::min(99, m.beats));
          const float wide = gBold->CalcTextSizeA(bodySize, FLT_MAX, 0.0f, "99").x;
          const float size = std::min(bodySize, bodySize * (blockW - S(2)) / wide);
          const float w = gBold->CalcTextSizeA(size, FLT_MAX, 0.0f, beats.c_str()).x;
          write(dl, gBold, size, ImVec2(m.block.min.x + (blockW - w) * 0.5f, (p.y + q.y - size) * 0.5f), m.ending ? kInverse : kInk, beats.c_str());
        }
      }
      if (m.playing) {   // how far through the clip it is
        const double at = perform_.clipProgress(t);
        if (at >= 0.0) dl->AddRectFilled(ImVec2(p.x, q.y - S(5)), ImVec2(p.x + size.x * (float)at, q.y), kInk);
      }
      if (m.queued) {
        const float half = S(1.5f) - 0.5f;   // the line is centred (ImGui adds the half pixel): all of it inside the pad
        dl->AddRect(ImVec2(p.x + half, p.y + half), ImVec2(q.x - half, q.y - half), kPink, 0.0f, 0, S(3));
        inset = S(3);
      } else {
        dl->AddRect(p, q, kInk, 0.0f, 0, S(1));
      }
      frameSelected();
      if (cell.clip == perform_.cuedClip()) {   // in the headphones
        dl->AddRect(ImVec2(p.x + S(2) + inset, p.y + S(2) + inset), ImVec2(q.x - S(2) - inset, q.y - S(2) - inset), kGreen, 0.0f, 0, S(3));
        write(dl, gBold, smallSize, ImVec2(p.x + S(14), q.y - S(8) - smallSize), kInk, "CUE");
      }

      if (clip) {
        const float inX = p.x + S(14), inW = (blocked ? m.block.min.x - S(2) : q.x - S(3)) - inX;
        std::string about;   // under the name, when there is room: how long, and whether it follows the tempo
        const bool cued = cell.clip == perform_.cuedClip();
        const bool low = phone_ ? cellH < S(56) && songProgress(cell.clip) < 0.0 : cellH <= S(44);
        if ((!low || silent) && !cued) {   // (no sound is said on a low pad too)
          char text[48] = "";
          if (const double done = songProgress(cell.clip); done >= 0.0)
            std::snprintf(text, sizeof text, inW > S(90) ? "RENDERING %d%%" : "%d%%", (int)(done * 100.0));
          else if (silent) {
            const auto fits = [&](const char* say) { return gFont->CalcTextSizeA(smallSize, FLT_MAX, 0.0f, say).x <= inW; };
            std::snprintf(text, sizeof text, "%s", fits("NO SOUND: IMPORT") ? "NO SOUND: IMPORT" : fits("NO SOUND") ? "NO SOUND" : "EMPTY");
          }
          else if (clip->bpm > 0.0 && inW > S(48)) std::snprintf(text, sizeof text, "%g beats%s", std::round(clip->beats() * 100.0) / 100.0, inW < S(120) || !clip->sync ? "" : clip->keepPitch ? " · STRETCH" : " · SPEED");
          else if (clip->bpm > 0.0) std::snprintf(text, sizeof text, "%g", std::round(clip->beats() * 100.0) / 100.0);
          else if (clip->rate > 0) std::snprintf(text, sizeof text, "%.1f s", (double)clip->regionFrames() / clip->rate);
          about = fit(text, gFont, smallSize, inW);
        }
        // A narrow pad gets smaller type before it loses letters, and one with a block a second line.
        // A phone keeps its size and takes a second line instead.
        const float nameSize = phone_ ? bodySize : gBold->CalcTextSizeA(bodySize, FLT_MAX, 0.0f, clip->name.c_str()).x > inW ? smallSize * 1.05f : bodySize;
        // The controller's tag is in the top corner while controls are mapped: the name stays below it.
        float top = p.y + S(1);
        if (mapping_) {
          session::MidiBinding pad;
          pad.target = session::MidiTarget::Pad;
          pad.track = t;
          pad.index = s;
          const float below = p.y + ImGui::GetFontSize() * 0.82f + S(2);
          if (bindingFor(pad) && q.y - (m.playing ? S(6) : S(1)) - below >= nameSize) top = below;
        }
        // The name stays above CUE on a phone, and above a playing pad's progress bar.
        const float foot = q.y - (phone_ && cued ? S(8) + smallSize : m.playing ? S(6) : S(1));
        std::string lines[2] = {fit(clip->name, gBold, nameSize, inW), std::string()};
        if ((blocked || phone_) && lines[0] != clip->name && foot - top >= 2.0f * nameSize + S(1)) twoLines(clip->name, nameSize, inW, lines);
        const float nameH = lines[1].empty() ? (phone_ ? nameSize : std::max(bodySize, nameSize)) : 2.0f * nameSize + S(1);
        if (nameH + S(4) + smallSize > foot - top || (phone_ && !lines[1].empty())) about.clear();
        const float block = nameH + (about.empty() ? 0.0f : S(4) + smallSize);
        const float y = std::max(top, std::min(p.y + (size.y - block) * 0.5f, foot - block));
        const float first = y + (lines[1].empty() ? (nameH - nameSize) * 0.5f : 0.0f);
        float widest = 0.0f;
        for (int k = 0; k < 2; k++) {
          write(dl, gBold, nameSize, ImVec2(inX, first + (float)k * (nameSize + S(1))), kInk, lines[k].c_str());
          widest = std::max(widest, gBold->CalcTextSizeA(nameSize, FLT_MAX, 0.0f, lines[k].c_str()).x);
        }
        m.name = rectOf(ImVec2(inX, first), ImVec2(inX + widest, first + (lines[1].empty() ? nameSize : nameH)));
        if (!about.empty()) {
          write(dl, gFont, smallSize, ImVec2(inX, y + nameH + S(4)), m.playing ? kInk : kMuted, about.c_str());
          m.about = rectOf(ImVec2(inX, y + nameH + S(4)), ImVec2(inX + gFont->CalcTextSizeA(smallSize, FLT_MAX, 0.0f, about.c_str()).x, y + nameH + S(4) + smallSize));
        }
      }

      if (activated) {
        std::string why;
        if (silent) refuse((clip ? clip->name : std::string("this pad")) + (songProgress(cell.clip) >= 0.0 ? " is still being rendered" : " has no sound yet: EDIT, then IMPORT"));
        if (perform_.press(t, s, &why, songProgress(cell.clip) >= 0.0) < 0 && !why.empty()) refuse(why);
        mousePad_ = t;
        mouseClip_ = cell.clip;
      }
    }
  }

  // STOP ALL, under the scenes in the stop row: "ALL" where the column has no room for both words.
  {
    const ImVec2 p(origin.x, stopY_), q(p.x + sceneW, p.y + stopH);
    ImGui::SetCursorScreenPos(p);
    if (ImGui::InvisibleButton("##stopall", ImVec2(sceneW, stopH))) stopAll();
    stopAllBox_ = rectOf(p, q);
    dl->AddRectFilled(p, q, ImGui::IsItemActive() ? kDim : ImGui::IsItemHovered() && !gDisplay.touch ? kPanel : kPanel2);
    dl->AddRect(p, q, kInk, 0.0f, 0, S(1));
    tip("stop every track at its line; the clock runs on");
    const float side = S(8), space = S(6);
    const char* words = "STOP ALL";
    float w = gBold->CalcTextSizeA(smallSize, FLT_MAX, 0.0f, words).x;
    if (side + space + w > sceneW - S(4)) w = gBold->CalcTextSizeA(smallSize, FLT_MAX, 0.0f, words = "ALL").x;
    const float x = p.x + (sceneW - side - space - w) * 0.5f, cy = p.y + (stopH - side) * 0.5f;
    dl->AddRectFilled(ImVec2(x, cy), ImVec2(x + side, cy + side), kInk);
    write(dl, gBold, smallSize, ImVec2(x + side + space, p.y + (stopH - smallSize) * 0.5f), kInk, words);
  }

  // The stop row: one per track, under its column.
  for (int t = firstTrack_; t < lastTrack; t++) {
    const ImVec2 p(padOrigin(t, firstScene_).x, stopY_);
    ImGui::PushID(t);
    const bool worded = cellW > S(phone_ ? 60 : 90);
    if (cellButton("##stop", nullptr, !phone_ && worded ? "   STOP" : "", p, ImVec2(cellW, stopH)) && perform_.stopTrack(t) < 0) refuse("that did not stop: press it again");
    ImGui::PopID();
    const float side = S(8), space = S(6), wordW = phone_ && worded ? gBold->CalcTextSizeA(smallSize, FLT_MAX, 0.0f, "STOP").x : 0.0f;
    const float cx = !phone_ && worded ? p.x + cellW * 0.5f - S(20) : p.x + (cellW - side - (wordW > 0.0f ? space + wordW : 0.0f)) * 0.5f, cy = p.y + (stopH - side) * 0.5f;
    dl->AddRectFilled(ImVec2(cx, cy), ImVec2(cx + side, cy + side), kInk);
    if (wordW > 0.0f) write(dl, gBold, smallSize, ImVec2(cx + side + space, p.y + (stopH - smallSize) * 0.5f), kInk, "STOP");
  }

  // ---- the mixer band: a strip per track on the grid's columns, then the crossfader ---------------------------
  //
  // The values are Perform::mixer()'s (decision 32), not the set's: a fader is moved while the audio runs, and the
  // launcher reads the set on the audio thread. The set is written back on a save and on an import's swap.
  // The crossfader's row is always there; above it are the faders, or what has taken their place.
  for (double& held : mouseRepeat_) held = 0.0;
  if (!ImGui::GetIO().MouseDown[0] && !ImGui::GetIO().MouseReleased[0]) turn_.key = 0;
  for (auto& row : mixBox_) {
    for (Ui::Box& box : row) box = Ui::Box();
  }
  groupsBox_ = Box();
  session::MixerState& mix = perform_.mixer();
  crossRow(origin.x, width, sceneW, bands.xfadeY, bands.xfadeH);
  if (!bands.faders) return;
  // One page (a desk, decision 71): volume, EQ, filter and pan, delay and reverb, M / S / side. A desk too low for that has
  // pages of three rows: volume, pan and M / S / side. A phone's are two: the faders, then the buttons; pan is on its EQ page.
  const float tabH = S(compact_ ? 30 : 36);
  const float volY = mixY + (phone_ && folded_ ? tabH + gap : 0.0f), panY = volY + mixRowH + gap;
  const float eqY = panY, eqH = S(42), filterY = eqY + eqH + gap, filterH = S(26), sendY = filterY + filterH + gap;
  const float sendH = S(deskNarrow_ ? 26 : 28), timeY = sendY + sendH + gap, timeH = S(22);
  const float btnY = oneDesk_ ? mixY + deskRows() - mixBtnH : phone_ ? panY : panY + mixRowH + gap, xfadeY = bands.xfadeY;
  if (!phone_ && waveOpen_) {   // the wave, in the faders' place; on one page its own row of cells is under it
    waveRowY_ = btnY + mixBtnH - S(kDeskCell);
    waveBand(origin.x, mixY, width, (oneDesk_ ? waveRowY_ - gap : btnY + mixBtnH) - mixY);
    return;
  }
  // What the rows show: 2 the beat repeat, 4 the stems, and on one page -1 for everything else.
  const int page = !oneDesk_ ? mixPage_ : mixPage_ == 2 || mixPage_ == 4 ? mixPage_ : -1;

  if (phone_) {
    phoneTabs(origin.x, mixY, width, mixRowH, mixBtnH);
    if (folded_ && mixPage_ != 4) {   // what the faders' row is, at its left
      static const char* const kRows[4] = {"VOL", "EQ", "REPEAT", "SENDS"};
      write(dl, gFont, smallSize, ImVec2(origin.x, volY + (mixRowH - smallSize) * 0.5f), kMuted, kRows[std::min(3, std::max(0, mixPage_))]);
    }
  } else if (oneDesk_) {
    const auto row = [&](const char* text, float y, float h) {
      write(dl, gFont, smallSize, ImVec2(origin.x, y + (h - smallSize) * 0.5f), kMuted, fit(text, gFont, smallSize, sceneW).c_str());
    };
    if (page == -1) {
      row("VOLUME", volY, mixRowH);
      row("EQ", eqY, eqH);
      row("FILTER / PAN", filterY, filterH);
      row("DELAY / REVERB", sendY, sendH);
      if (deskNarrow_) row("DELAY TIME", timeY, timeH);
    } else if (page == 2) {
      row("BEAT REPEAT", volY, mixRowH);
    }
    // REPEAT and STEMS open where the rows are, and close them again: a press at the controller opens them too.
    const float w = (sceneW - gap) * 0.5f;
    for (int i = 0; i < 2; i++) {
      const int opens = i ? 4 : 2;
      const bool hit = cellButton(i ? "##viewstems" : "##viewrepeat", nullptr, i ? "STEMS" : "REPEAT", ImVec2(origin.x + (float)i * (w + gap), btnY), ImVec2(w, mixBtnH), page == opens);
      viewBox_[i] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
      tip(i ? "a song's stems on the picked track" : "beat repeat");
      if (hit) toggleView(opens);
    }
  } else {
    // The band's four pages, one tab a row; the fourth's (STEMS) is beside the crossfader.
    const float tabY[4] = {volY, panY, btnY, xfadeY};
    for (int i = 0; i < 4; i++) pageTab(i, ImVec2(origin.x, tabY[i]), ImVec2(sceneW, i == 2 ? mixBtnH : mixRowH));
  }
  if (page == 4) {
    if (oneDesk_) stemsBand(origin.x, bands.stemsTop, width, btnY, bands.fadersEnd, mixRowH, mixBtnH, true, false);
    else stemsBand(origin.x, bands.stemsTop, width, mixY, bands.fadersEnd, mixRowH, mixBtnH, bands.cutsAside, bands.cutsOver);
    return;
  }

  char number[24];
  const float third = (cellW - 2.0f * gap) / 3.0f;
  const bool roomy = cellW > S(96);   // room for a fader's name beside its value
  const bool named = roomy && !oneDesk_;   // on one page the row's name is in the column
  const auto keep = [this](MixControl which, int t) { mixBox_[(int)which][(size_t)t] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax()); };
  // A double tap resets. The fader is let go of then: a finger still down would put it back where it is on the next frame.
  const auto twice = [] {
    const bool is = ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0);
    if (is) ImGui::ClearActiveID();
    return is;
  };
  // Beat repeat: four steps to a track. A finger holds one, and may slide to another without letting go.
  const auto repeats = [&](int t, float x, float high) {
    ImGui::SetCursorScreenPos(ImVec2(x, volY));
    ImGui::InvisibleButton("##repeat", ImVec2(cellW, high));
    keep(MixControl::Repeat, t);
    if (ImGui::IsItemActive()) mouseRepeat_[t] = repeatAt(t, io.MousePos.x, io.MousePos.y);
    const double held = mouseRepeat_[t] > 0.0 ? mouseRepeat_[t] : perform_.repeat(t);
    const float w = (cellW - gap) * 0.5f, h = (high - gap) * 0.5f;
    for (int k = 0; k < 4; k++) {
      const ImVec2 a(x + (float)(k % 2) * (w + gap), volY + (float)(k / 2) * (h + gap)), b(a.x + w, a.y + h);
      drawCell(dl, a, b, w > S(60) ? "REPEAT" : nullptr, w < S(48) ? kRepeatNames[k] + 2 : kRepeatNames[k], held == kRepeatBeats[k] ? kPink : kPanel, kInk);   // "16" where "1/16" does not fit
    }
  };
  // How much of the delay (k 0) or the reverb (1) is added.
  const auto send = [&](int t, int k, const ImVec2& at, const ImVec2& size) {
    ImGui::PushID(k);
    int v = mix.send(t, k);
    const int was = v;
    slot(at, size);
    const bool moved = ImGui::SliderInt("##send", &v, 0, 255, "");
    if (heldInt(false, 0, 255, was, &v, moved)) mix.setSend(t, k, v);
    heldWrote((float)mix.send(t, k));
    endSlot();
    if (twice()) mix.setSend(t, k, 0);
    keep((MixControl)((int)MixControl::Delay + k), t);
    std::snprintf(number, sizeof number, "%d%%", (int)std::lround(mix.send(t, k) / 2.55));
    if (phone_) drawStacked(dl, (float)mix.send(t, k) / 255.0f, k == 0 ? "DELAY" : "REVERB", number);
    else drawFader(dl, (float)mix.send(t, k) / 255.0f, 0.0f, k == 0 ? "DELAY" : "REVERB", number, named);
    ImGui::PopID();
  };
  // The delay's time, in the set's own beats; a press is the next.
  static const char* const kEchoNames[4] = {"1/4", "1/8.", "1/8", "1/16"};
  const auto echo = [&](int t, const char* label, const std::string& text, const ImVec2& at, const ImVec2& size) {
    if (cellButton("##echo", label, text.c_str(), at, size)) mix.setEcho(t, (mix.echo(t) + 1) % 4);
    tip("the delay's time");
    keep(MixControl::Echo, t);
  };
  // Low, mid, high: up is flat, down is gone. A double click puts one back.
  const auto equalizer = [&](int t, float x, float y, float high) {
    static const char* const kBands[2][3] = {{"L", "M", "H"}, {"LOW", "MID", "HIGH"}};
    for (int b = 0; b < 3; b++) {
      ImGui::PushID(b);
      int v = mix.eq(t, b);
      ImGui::SetCursorScreenPos(ImVec2(x + (float)b * (third + gap), y));
      const bool moved = ImGui::VSliderInt("##eq", ImVec2(third, high), &v, 0, 255, "");
      if (heldInt(true, 0, 255, mix.eq(t, b), &v, moved)) mix.setEq(t, b, v);
      heldWrote((float)mix.eq(t, b));
      if (twice()) mix.setEq(t, b, 255);
      keep((MixControl)((int)MixControl::Low + b), t);
      drawColumn(dl, (float)mix.eq(t, b) / 255.0f, kBands[third > S(34) ? 1 : 0][b]);
      ImGui::PopID();
    }
  };
  // The filter: the middle is off, left closes a low-pass, right opens a high-pass.
  const auto filter = [&](int t, const ImVec2& at, const ImVec2& size) {
    int f = mix.filter(t);
    slot(at, size);
    const bool moved = ImGui::SliderInt("##filter", &f, -1000, 1000, "");
    if (heldInt(false, -1000, 1000, mix.filter(t), &f, moved)) mix.setFilter(t, std::abs(f) < 60 ? 0 : f);   // a notch at off
    heldWrote((float)mix.filter(t));
    endSlot();
    if (twice()) mix.setFilter(t, 0);
    keep(MixControl::Filter, t);
    f = mix.filter(t);
    // In a sliver the cap in the middle says OFF, and the word would be under it.
    std::string value = f == 0 && size.x < S(48) ? std::string() : filterText(f);
    if (size.x < S(48) && value.size() > 3) value.erase(1, 2);   // "L40" for "LP 40"
    drawFader(dl, (float)(f + 1000) / 2000.0f, 0.5f, "FILTER", value.c_str(), named);
  };
  const auto panner = [&](int t, const ImVec2& at, const ImVec2& size) {
    int pan = mix.pan(t);
    slot(at, size);
    const bool turned = ImGui::SliderInt("##pan", &pan, 0, 255, "");
    if (heldInt(false, 0, 255, mix.pan(t), &pan, turned)) mix.setPan(t, pan);
    heldWrote((float)mix.pan(t));
    endSlot();
    if (twice()) mix.setPan(t, session::MixerState::kCentrePan);
    keep(MixControl::Pan, t);
    const std::string value = mix.pan(t) == session::MixerState::kCentrePan && size.x < S(48) ? std::string() : panText(mix.pan(t));
    drawFader(dl, (float)mix.pan(t) / 255.0f, 0.5f, "PAN", value.c_str(), named);
  };
  const auto volume = [&](int t, float x) {
    int v = mix.volume(t);
    slot(ImVec2(x, volY), ImVec2(cellW, mixRowH));
    const bool moved = ImGui::SliderInt("##volume", &v, 0, 255, "");
    if (heldInt(false, 0, 255, mix.volume(t), &v, moved)) mix.setVolume(t, v);
    heldWrote((float)mix.volume(t));
    endSlot();
    if (twice()) mix.setVolume(t, session::MixerState::kUnityVolume);
    keep(MixControl::Volume, t);
    const double gain = session::MixerState::faderGain(mix.volume(t));
    if (gain > 0.0005) std::snprintf(number, sizeof number, mix.volume(t) == session::MixerState::kUnityVolume ? "0 dB" : roomy ? "%+.1f dB" : "%+.1f", 20.0 * std::log10(gain));
    else std::snprintf(number, sizeof number, "OFF");
    // After the fader, by the gain as it is now and not as it was when the peak came: a fader pulled down, a mute or the
    // crossfader takes the level and its tick along at once. A track that is not heard has a gain of 0 and shows nothing.
    const float after = (float)mix.trackGain(t);
    const Level level{trackLevel_[t] * after, trackHold_[t] * after, &levelBars_[t]};
    drawFader(dl, (float)mix.volume(t) / 255.0f, 0.0f, "VOL", number, named && !phone_, phone_ ? S(8) : 0.0f, &level);
  };
  // Mute is on ink when it is on (pink is for playing and queued); solo is the green bus block decision 27 kept for the
  // mixer. Both are latching: a press is the whole gesture, unlike the grid's gate pads.
  const auto buttons = [&](int t, float x) {
    if (cellButton("##mute", nullptr, "M", ImVec2(x, btnY), ImVec2(third, mixBtnH), mix.mute(t))) {
      setMute(t, !mix.mute(t));
    }
    keep(MixControl::Mute, t);
    if (cellButton("##solo", nullptr, "S", ImVec2(x + third + gap, btnY), ImVec2(third, mixBtnH), mix.solo(t), kGreen, kInverse)) {
      setSolo(t, !mix.solo(t));
    }
    keep(MixControl::Solo, t);

    // The crossfader side: off, A, B, and round again. One button, because three states is one press each way.
    const session::CrossfaderAssign side = mix.crossfaderAssign(t);
    const char* sideLabel = side == session::CrossfaderAssign::A ? "A" : side == session::CrossfaderAssign::B ? "B" : "-";
    if (cellButton("##side", nullptr, sideLabel, ImVec2(x + 2.0f * (third + gap), btnY), ImVec2(third, mixBtnH), side != session::CrossfaderAssign::Off)) turnSide(t);
    tip("the crossfader's side");
    keep(MixControl::Assign, t);
  };

  for (int t = firstTrack_; t < lastTrack; t++) {
    const float x = padOrigin(t, firstScene_).x;
    ImGui::PushID(20000 + t);
    const float half = std::floor((cellW - gap) * 0.5f);
    if (page == -1) {
      // The one page. PAN's and FILTER's sliders are the same as a low desk's pages have, so a hand on one stays on it.
      volume(t, x);
      equalizer(t, x, eqY, eqH);
      filter(t, ImVec2(x, filterY), ImVec2(half, filterH));
      panner(t, ImVec2(x + half + gap, filterY), ImVec2(cellW - half - gap, filterH));
      if (deskNarrow_) {
        send(t, 0, ImVec2(x, sendY), ImVec2(half, sendH));
        send(t, 1, ImVec2(x + half + gap, sendY), ImVec2(cellW - half - gap, sendH));
        echo(t, nullptr, std::string("TIME ") + kEchoNames[mix.echo(t)], ImVec2(x, timeY), ImVec2(cellW, timeH));
      } else {
        // The delay, its time beside it, the reverb.
        const float timeW = std::max(S(34), std::floor(cellW * 0.24f)), each = std::floor((cellW - timeW - 2.0f * gap) * 0.5f);
        send(t, 0, ImVec2(x, sendY), ImVec2(each, sendH));
        echo(t, nullptr, "", ImVec2(x + each + gap, sendY), ImVec2(timeW, sendH));
        const ImVec2 a = mixBox_[(int)MixControl::Echo][t].min;
        const float size = readable(tiny() * 0.9f), top = a.y + (sendH - 2.0f * size - S(1)) * 0.5f;
        for (int k = 0; k < 2; k++) {
          ImFont* font = k ? gBold : gFont;
          const char* text = k ? kEchoNames[mix.echo(t)] : "TIME";
          write(dl, font, size, ImVec2(a.x + (timeW - font->CalcTextSizeA(size, FLT_MAX, 0.0f, text).x) * 0.5f, top + (float)k * (size + S(1))), k ? kInk : kMuted, text);
        }
        send(t, 1, ImVec2(x + each + timeW + 2.0f * gap, sendY), ImVec2(cellW - each - timeW - 2.0f * gap, sendH));
      }
      buttons(t, x);
    } else if (page == 2) {
      repeats(t, x, (oneDesk_ ? btnY - gap : btnY + mixBtnH) - volY);
      if (oneDesk_) buttons(t, x);
    } else if (page == 3) {
      // Delay and reverb, and the delay's time: under them on a desk, beside the delay on a phone.
      const float timeW = phone_ ? std::max(S(30), std::floor(cellW * 0.38f)) : 0.0f;
      for (int k = 0; k < 2; k++)
        send(t, k, ImVec2(x, k == 0 ? volY : panY), ImVec2(cellW - (phone_ && k == 0 ? timeW + gap : 0.0f), phone_ && k == 1 ? mixBtnH : mixRowH));
      const std::string time = roomy && !phone_ ? std::string("TIME ") + kEchoNames[mix.echo(t)] : std::string(kEchoNames[mix.echo(t)]);
      echo(t, phone_ ? "TIME" : nullptr, time, ImVec2(phone_ ? x + cellW - timeW : x, phone_ ? volY : btnY), ImVec2(phone_ ? timeW : cellW, phone_ ? mixRowH : mixBtnH));
    } else if (page == 1) {
      // The EQ, then the filter.
      equalizer(t, x, volY, phone_ ? mixRowH : panY + mixRowH - volY);
      if (phone_) {
        // FILTER and PAN side by side, name over value. Dragged sideways, never placed: the cells are small for that.
        for (int k = 0; k < 2; k++) {
          const bool pan = k == 1;
          const int key = 1 + 2 * t + k;
          const ImVec2 at(x + (pan ? half + gap : 0.0f), btnY), size(pan ? cellW - half - gap : half, mixBtnH);
          ImGui::SetCursorScreenPos(at);
          ImGui::InvisibleButton(pan ? "##pan" : "##filter", size);
          keep(pan ? MixControl::Pan : MixControl::Filter, t);
          if (ImGui::IsItemActivated()) turnStart(turn_, t, pan, io.MousePos.x, io.MousePos.y);
          if (turn_.key == key) {
            if (ImGui::IsItemActive()) turnMove(turn_, io.MousePos.x);
            if (ImGui::IsItemDeactivated()) turnEnd(turn_);
          }
          const std::string value = pan ? panText(mix.pan(t)) : filterText(mix.filter(t));
          drawCell(dl, at, ImVec2(at.x + size.x, at.y + size.y), pan ? "PAN" : "FILT", value.c_str(),
                   turn_.key == key ? kDim : kPanel, kInk);
        }
      } else {
        filter(t, ImVec2(x, btnY), ImVec2(cellW, mixBtnH));
      }
    } else {
      volume(t, x);
      if (!phone_) panner(t, ImVec2(x, panY), ImVec2(cellW, mixRowH));
      buttons(t, x);
    }
    ImGui::PopID();
  }

}

// ---- the STEMS page (decision 62): a fader a group of the stem clip on the picked track, and REST ----------------------

// Unfolded and on a desk: the tabs stay where the mixer has them, at the left, with whose stems these are and GROUPS over
// them; the strips stand beside, and the picked strip's cuts are under them, in the faders' last row. Folded: the strips are
// over the row of tabs, and GROUPS and the cuts under it. `tabsY` is where the faders start on every page, `bottom` their end.
void Ui::stemsBand(float left, float top, float width, float tabsY, float bottom, float row, float buttons, bool aside, bool over) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  const session::Set& set = perform_.set();
  const float gap = S(4), small = tiny();
  const bool column = !folded_;   // there is a column at the left of the strips
  const bool lowBand = column ? bottom - top < S(190) : tabsY - top < S(130);
  const float headH = lowBand ? S(26) : S(30);
  const auto keep = [this](MixControl which, int at) { mixBox_[(int)which][(size_t)at] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax()); };
  // A double tap resets. The fader is let go of then: a finger still down would put it back where it is on the next frame.
  const auto twice = [] {
    const bool is = ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0);
    if (is) ImGui::ClearActiveID();
    return is;
  };

  const float under = tabsY + S(compact_ ? 30 : 36) + gap;   // folded: below the tabs
  const float x0 = column ? gridX_ : left, across = left + width - x0;
  const float cutRowY = over ? tabsY - gap - buttons : column ? bottom - buttons : under;
  const bool head = !column && tabsY - top >= S(130);

  const int track = selectedTrack_ >= 0 && selectedTrack_ < set.trackCount() ? selectedTrack_ : 0;
  const int index = stemClip();
  const session::Clip* clip = index >= 0 ? set.clip(index) : nullptr;
  const bool hasStems = clip && !clip->stemGroups.empty();

  // Whose stems these are, how far they are, and the way to their groups.
  char status[48] = "";
  if (clip) {
    if (const double done = songProgress(index); done >= 0.0 && (hasStems || clip->audio.empty()))
      std::snprintf(status, sizeof status, "RENDERING THE SONG %d%%", (int)(done * 100.0));
    else if (const double made = stemProgress(index); made >= 0.0) std::snprintf(status, sizeof status, "MAKING STEMS %d%%", (int)(made * 100.0));
  }
  std::string why;
  if (hasStems && !*status && !perform_.layered(index)) {
    why = perform_.stemNote(index);
    if (why.empty()) {
      const auto failed = stemFail_.find(index);
      if (failed != stemFail_.end()) why = failed->second + " It plays as one file.";
      else if (!clip->layers.empty() && !fileExists(session::resolveSetPath(setFolder_, clip->layers[0].file).c_str()))
        why = "Its stem files are not there, so it plays as one file.";
    }
  }
  const float titleSize = small * 1.12f;
  const std::string& trackName = set.tracks[(size_t)track].name;
  float areaTop = over ? under : top, cutsX = x0;
  // The strips are the groups and REST. Cuts that stand aside have what the strips leave, within reason.
  const int count = hasStems ? (int)clip->stemGroups.size() + 1 : 0;
  const float between = S(2);
  const float sideW = aside && hasStems ? std::min(S(280), std::max(S(160), across - (float)count * S(94))) : 0.0f;
  const float stripsW = across - (sideW > 0.0f ? sideW + gap : 0.0f);
  const auto groupsButton = [&](const ImVec2& at, const ImVec2& size) {
    if (cellButton("##groups", nullptr, "GROUPS", at, size)) openGroups(index);
    groupsBox_ = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    tip("which tracks are in which group");
    spot(groupsBox_, [this, index] { openGroups(index); });
  };
  if (column) {
    float columnEnd = tabsY - gap;
    if (hasStems) {
      const float h = std::min(S(44), columnEnd - top);
      if (h >= S(32)) {
        groupsButton(ImVec2(left, columnEnd - h), ImVec2(sceneW_, h));
        columnEnd -= h + gap;
      } else if (aside) {   // no room over the tabs: at the top of the cuts' column
        groupsButton(ImVec2(x0 + across - sideW, top), ImVec2(sideW, S(32)));
      } else {   // no room over the tabs: at the start of the cuts' row
        groupsButton(ImVec2(x0, cutRowY), ImVec2(S(74), buttons));
        cutsX += S(74) + gap;
      }
    }
    float y = top + S(2);
    const auto line = [&](const std::string& text, ImU32 color) {
      if (y + titleSize > columnEnd) return;
      write(dl, gBold, titleSize, ImVec2(left, y), color, fit(text, gBold, titleSize, sceneW_).c_str());
      y += titleSize + S(3);
    };
    if (*status) {
      std::string lines[2];
      twoLines(status, titleSize, sceneW_, lines);
      for (const std::string& text : lines)
        if (!text.empty()) line(text, kPink);
    } else {
      line(trackName, kInk);
      if (clip) line(clip->name, kMuted);
    }
  } else if (head) {
    const std::string title = *status ? std::string(status) : trackName + (clip ? " / " + clip->name : std::string());
    write(dl, gBold, titleSize, ImVec2(x0 + S(2), top + (headH - titleSize) * 0.5f), *status ? kPink : kInk, fit(title, gBold, titleSize, across - S(4)).c_str());
    areaTop += headH + gap;
  }
  // Folded: GROUPS at the left of the cuts, as high as they are.
  if (!column && hasStems) {
    groupsButton(ImVec2(left, cutRowY), ImVec2(sceneW_, over ? buttons : bottom - under));
    cutsX += sceneW_ + gap;
  }

  const float areaBottom = over || aside ? bottom : (column ? (hasStems ? cutRowY : bottom) : tabsY) - gap;
  if (!hasStems) {
    const char* const say = clip ? "THIS SONG HAS NO STEMS YET" : "PICK A SONG CLIP ON A TRACK";
    const float mid = (areaTop + areaBottom) * 0.5f;
    const float w = gBold->CalcTextSizeA(small, FLT_MAX, 0.0f, say).x;
    const float bh = std::max(S(32), std::min(S(40), areaBottom - areaTop - small - S(6)));
    write(dl, gBold, small, ImVec2(x0 + std::max(0.0f, (across - w) * 0.5f), clip ? std::max(areaTop, mid - (bh + small + S(6)) * 0.5f) : mid - small * 0.5f), kMuted, say);
    if (clip) {
      const float bw = std::min(across, S(180));
      const float y = std::max(areaTop + small + S(6), mid - (bh + small + S(6)) * 0.5f + small + S(6));
      if (cellButton("##groups", nullptr, "MAKE STEMS", ImVec2(x0 + (across - bw) * 0.5f, y), ImVec2(bw, bh), true)) openGroups(index);
      groupsBox_ = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
      spot(groupsBox_, [this, index] { openGroups(index); });
    }
    return;
  }
  if (!why.empty()) {   // two lines at most
    const float size = small * 0.95f;
    dl->PushClipRect(ImVec2(x0, areaTop), ImVec2(x0 + across, areaTop + 2.0f * size + S(2)), true);
    write(dl, gFont, size, ImVec2(x0 + S(2), areaTop), kPink, why.c_str(), nullptr, across - S(4));
    const float tall = gFont->CalcTextSizeA(size, FLT_MAX, across - S(4), why.c_str()).y;
    dl->PopClipRect();
    areaTop += std::min(tall, 2.0f * size) + gap;
  }

  // The strips: the groups in id order, REST last.
  std::vector<std::pair<int, std::string>> strips;
  for (int id = 1; id <= session::kMaxStemGroups; id++)
    for (const session::StemGroup& g : clip->stemGroups)
      if (g.id == id) strips.push_back({id, g.name.empty() ? "Group " + std::to_string(id) : g.name});
  strips.push_back({0, "REST"});
  if (!hasGroup(index, stemPick_)) stemPick_ = strips.front().first;
  const int n = (int)strips.size();
  const float colW = std::min(S(92), (stripsW - (float)(n - 1) * between) / (float)n);
  const float numberSize = readable(small * 0.86f);
  // Very low (a folded window on its side): one line of name and no numbers, so that the faders keep some height.
  const bool flat = areaBottom - areaTop < S(over ? 84 : 64);
  const float nameH = flat ? S(20) : lowBand ? S(24) : S(34), valueH = flat ? 0.0f : small + S(2);
  const float faderTop = areaTop + nameH + S(2), faderH = std::max(S(16), areaBottom - faderTop - valueH);
  for (int i = 0; i < n; i++) {
    const int id = strips[(size_t)i].first;
    const float x = x0 + (float)i * (colW + between);
    ImGui::PushID(30000 + id);
    ImGui::SetCursorScreenPos(ImVec2(x, areaTop));
    if (ImGui::InvisibleButton("##name", ImVec2(colW, nameH))) stemPick_ = id;
    keep(MixControl::StemName, id);
    const bool picked = id == stemPick_;
    dl->AddRectFilled(ImVec2(x, areaTop), ImVec2(x + colW, areaTop + nameH), fade(picked ? kInk : kPanel2));
    std::string lines[2];
    // 12 points where the whole name fits, on one line or broken between words.
    const float nameSize = [&] {
      const std::string& text = strips[(size_t)i].second;
      const auto fits = [&](const std::string& part) { return gBold->CalcTextSizeA(S(12), FLT_MAX, 0.0f, part.c_str()).x <= colW - S(4); };
      if (fits(text)) return S(12);
      for (size_t at = text.find(' '); !lowBand && !flat && at != std::string::npos; at = text.find(' ', at + 1))
        if (fits(text.substr(0, at)) && fits(text.substr(at + 1))) return S(12);
      return readable(small * 0.86f);
    }();
    twoLines(strips[(size_t)i].second, nameSize, colW - S(4), lines);
    // Two words or more break between words only: a first word too long for its line is cut, the rest goes under it.
    const std::string& whole = strips[(size_t)i].second;
    if (const size_t space = whole.find(' '); space != std::string::npos && gBold->CalcTextSizeA(nameSize, FLT_MAX, 0.0f, whole.substr(0, space).c_str()).x > colW - S(4)) {
      lines[0] = fit(whole.substr(0, space), gBold, nameSize, colW - S(4));
      lines[1] = fit(whole.substr(space + 1), gBold, nameSize, colW - S(4));
    }
    if (flat && !lines[1].empty()) lines[0] = fit(strips[(size_t)i].second, gBold, nameSize, colW - S(4)), lines[1].clear();
    const float block = lines[1].empty() ? nameSize : 2.0f * nameSize + S(1);
    for (int k = 0; k < 2; k++) {
      const float w = gBold->CalcTextSizeA(nameSize, FLT_MAX, 0.0f, lines[k].c_str()).x;
      write(dl, gBold, nameSize, ImVec2(x + (colW - w) * 0.5f, areaTop + (nameH - block) * 0.5f + (float)k * (nameSize + S(1))), fade(picked ? kInverse : kInk), lines[k].c_str());
    }

    const session::StemFader f = perform_.stemFader(index, id);
    int v = (int)std::lround(session::MixerState::faderFor(f.level));
    ImGui::SetCursorScreenPos(ImVec2(x, faderTop));
    const int stood = v;
    const bool slid = ImGui::VSliderInt("##level", ImVec2(colW, faderH), &v, 0, 255, "");
    if (heldInt(true, 0, 255, stood, &v, slid)) {
      // 0 dB catches a finger or the mouse; the keys step past it.
      if (ImGui::GetIO().MouseDown[0]) v = notched(v, session::MixerState::kUnityVolume, 4);
      stemPut(index, session::MidiTarget::StemLevel, id, v / 255.0);
    }
    heldWrote((float)(int)std::lround(session::MixerState::faderFor(perform_.stemFader(index, id).level)));
    if (twice()) stemPut(index, session::MidiTarget::StemLevel, id, session::MixerState::kUnityVolume / 255.0);
    keep(MixControl::StemLevel, id);
    const double level = perform_.stemFader(index, id).level;
    const float at = (float)(session::MixerState::faderFor(level) / 255.0);
    {
      const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
      const float cap = S(6), y = b.y - cap * 0.5f - S(2) - (b.y - a.y - cap - S(4)) * at;
      const float unity = b.y - cap * 0.5f - S(2) - (b.y - a.y - cap - S(4)) * (session::MixerState::kUnityVolume / 255.0f);
      const bool gone = at <= 0.0f;
      dl->AddRectFilled(a, b, fade(kPanel));
      if (gone) hatch(dl, a, b);
      else dl->AddRectFilled(ImVec2(a.x, y), b, fade(kPanel2));
      dl->AddLine(ImVec2(a.x, unity), ImVec2(b.x, unity), fade(kMuted), S(1));
      dl->AddRect(a, b, fade(kInk), 0.0f, 0, S(1));
      dl->AddRectFilled(ImVec2(a.x + S(1), y - cap * 0.5f), ImVec2(b.x - S(1), y + cap * 0.5f), ImGui::IsItemActive() ? kPink : fade(kInk));
    }
    char number[16];
    const double db = level > 0.0005 ? 20.0 * std::log10(level) : 0.0;
    if (!(level > 0.0005)) std::snprintf(number, sizeof number, "OFF");
    else if (std::fabs(db) < 0.05) std::snprintf(number, sizeof number, "0 dB");
    else std::snprintf(number, sizeof number, std::fabs(db) >= 9.95 ? "%+.0f" : "%+.1f", db);
    const float w = gFont->CalcTextSizeA(numberSize, FLT_MAX, 0.0f, number).x;
    if (!flat) write(dl, gFont, numberSize, ImVec2(x + (colW - w) * 0.5f, faderTop + faderH + S(2)), fade(kInk), number);
    ImGui::PopID();
  }

  // The picked strip's cuts: side by side under the strips (or, low and folded, over the tabs), folded one over the
  // other, or one over the other in a column beside the strips.
  const bool oneRow = column ? !aside : over;
  const float cutW = aside ? sideW : oneRow ? (left + width - cutsX - gap) * 0.5f : left + width - cutsX;
  const float sideH = std::min(S(36), (bottom - top - gap) * 0.5f);
  for (int k = 0; k < 2; k++) {
    const bool high = k == 1;
    const session::MidiTarget target = high ? session::MidiTarget::StemHighCut : session::MidiTarget::StemLowCut;
    const float x = aside ? x0 + across - sideW : oneRow ? cutsX + (float)k * (cutW + gap) : cutsX;
    const float y = aside ? bottom - (float)(2 - k) * sideH - (float)(1 - k) * gap : oneRow ? cutRowY : under + (float)k * (row + gap);
    const float h = aside ? sideH : oneRow || high ? buttons : row;
    ImGui::PushID(31000 + k);
    int v = (int)std::lround(stemPlace(index, target, stemPick_) * 1000.0);
    slot(ImVec2(x, y), ImVec2(cutW, h));
    const int cut = v;
    const bool slid = ImGui::SliderInt("##cut", &v, 0, 1000, "");
    if (heldInt(false, 0, 1000, cut, &v, slid)) stemPut(index, target, stemPick_, v / 1000.0);
    heldWrote((float)(int)std::lround(stemPlace(index, target, stemPick_) * 1000.0));
    endSlot();
    if (twice()) stemPut(index, target, stemPick_, high ? 1.0 : 0.0);
    keep(high ? MixControl::StemHigh : MixControl::StemLow, 0);
    const session::StemFader f = perform_.stemFader(index, stemPick_);
    const bool named = cutW > S(130);
    const std::string value = (named ? std::string() : std::string(high ? "HC " : "LC ")) + cutText(high ? f.highCutHz : f.lowCutHz);
    drawFader(dl, (float)stemPlace(index, target, stemPick_), high ? 1.0f : 0.0f, high ? "HIGH CUT" : "LOW CUT", value.c_str(), named);
    ImGui::PopID();
  }
}

// ---- the group editor: which of the song's tracks are in which group ----------------------------------------------------

// What its tracks are called when they share a name, else the first track's name or first sound: a phone has no way to
// type one here, and "Kick" says more than "Group 3".
std::string Ui::autoName(int id) const {
  std::string shared, lead;
  bool first = true;
  for (const SongTrack& t : groups_.tracks) {
    if (groups_.of[t.track] != id) continue;
    if (first) shared = t.name;
    else if (t.name != shared) shared.clear();
    first = false;
    if (lead.empty()) lead = !t.name.empty() ? t.name : t.sound.substr(0, t.sound.find(','));
  }
  if (!shared.empty()) return shared;
  return lead.empty() ? "Group " + std::to_string(id) : lead;
}

bool Ui::openGroups(int index) {
  const session::Clip* clip = perform_.set().clip(index);
  if (!clip || !clip->fromSong()) return false;
  setMapping(false);
  finger(0, Touch::Cancel, 0.0f, 0.0f);
  groups_ = Groups();
  groups_.clip = index;
  groups_.song = clip->song;
  std::string why;
  const bool read = trackReader_(session::resolveSetPath(setFolder_, clip->song), &groups_.tracks, &why);
  if (!read) groups_.why = why.empty() ? "The song could not be read." : why;
  std::string ignored;
  if (read && !stemReader_(session::resolveSetPath(setFolder_, clip->song), &groups_.stems, &ignored)) groups_.stems = SongStems();
  // The song's own groups first, unless the clip has tracks that were picked here.
  groups_.pick = !clip->stemGroups.empty() && clip->stemGroups.front().kind == session::StemGroup::Kind::Tracks;
  // What the clip has now, tracks that are not listed included.
  for (const session::StemGroup& g : clip->stemGroups)
    for (int t = 0; t < session::kMaxTracks; t++)
      if (g.tracks >> t & 1u) groups_.of[t] = g.id;
  for (const session::StemGroup& g : clip->stemGroups)
    if (g.kind == session::StemGroup::Kind::Tracks && g.id >= 1 && g.id <= session::kMaxStemGroups && g.name != autoName(g.id))
      groups_.names[g.id] = g.name;
  if (!read) errorSerial_++, error_ = groups_.why;
  return read;
}

std::string Ui::groupLabel(int id) const {
  if (!id) return "REST";
  const std::string name = groups_.names[id].empty() ? autoName(id) : groups_.names[id];
  return name == "Group " + std::to_string(id) ? name : std::to_string(id) + " " + name;
}

void Ui::setTrackGroup(int track, int group) {
  if (groupsOpen() && track >= 0 && track < session::kMaxTracks) groups_.of[track] = std::min(session::kMaxStemGroups, std::max(0, group));
}

void Ui::nameGroup(int id, const std::string& name) {
  if (groupsOpen() && id >= 1 && id <= session::kMaxStemGroups) groups_.names[id] = name.substr(0, 40);
}

std::vector<session::StemGroup> Ui::editedGroups() const {
  if (songStemsShown()) return groups_.stems.groups;
  std::vector<session::StemGroup> out;
  for (int id = 1; id <= session::kMaxStemGroups; id++) {
    session::StemGroup g;
    g.id = id;
    for (int t = 0; t < session::kMaxTracks; t++)
      if (groups_.of[t] == id) g.tracks |= 1u << t;
    if (!g.tracks) continue;
    g.name = groups_.names[id].empty() ? autoName(id) : groups_.names[id];
    out.push_back(std::move(g));
  }
  return out;
}

bool Ui::makeStems() {
  if (!groupsOpen()) return false;
  std::vector<session::StemGroup> groups = editedGroups();
  if (groups.empty() || !setClipStems(groups_.clip, std::move(groups))) return false;
  closeGroups();
  return true;
}

bool Ui::clearStems() {
  if (!groupsOpen() || !setClipStems(groups_.clip, {})) return false;
  closeGroups();
  return true;
}

void Ui::groupsEditor(const ImVec2& origin, float width, float height) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  const session::Clip* clip = perform_.set().clip(groups_.clip);
  const float gap = S(4), small = tiny(), body = small * 1.12f;
  makeBox_ = cancelBox_ = clearBox_ = pagesBox_ = fromSongBox_ = pickBox_ = Box();
  for (Box& b : rowBox_) b = Box();
  for (Box& b : nameBox_) b = Box();
  for (Box& b : groupBox_) b = Box();
  for (Box& b : listBox_) b = Box();
  const int want = std::exchange(groups_.want, -2);   // a second finger's, for this frame
  int opened = want >= 0 ? want : -1;
  const bool low = height < S(480);
  const bool hasStems = !clip->stemGroups.empty();

  dl->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + S(26)), kInk);
  write(dl, gBold, body, ImVec2(origin.x + S(8), origin.y + (S(26) - body) * 0.5f), kInverse, fit("STEM GROUPS  ·  " + clip->name, gBold, body, width - S(16)).c_str());
  float top = origin.y + S(26) + gap;

  // A song with STEM groups of its own: those, or tracks picked here.
  if (!groups_.stems.groups.empty()) {
    const float w = (width - gap) * 0.5f, h = S(low ? 30 : 36);
    for (int k = 0; k < 2; k++) {
      const bool pick = k == 1;
      if (cellButton(pick ? "##picktracks" : "##songstems", nullptr, pick ? "PICK TRACKS" : "SONG'S STEMS",
                     ImVec2(origin.x + (float)k * (w + gap), top), ImVec2(w, h), groups_.pick == pick))
        groups_.pick = pick;
      (pick ? pickBox_ : fromSongBox_) = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    }
    top += h + gap;
  }
  const bool fromSong = songStemsShown();

  // From the bottom up: the buttons, what MAKE does, and the names.
  const float buttonH = S(low ? 32 : 40), bottom = origin.y + height;
  const std::vector<session::StemGroup> groups = editedGroups();
  float y = bottom - buttonH;
  const int buttons = hasStems ? 3 : 2;
  const float bw = std::min(S(140), (width - (float)(buttons - 1) * gap) / (float)buttons);
  ImGui::BeginDisabled(groups.empty() || !groups_.why.empty());
  const bool make = cellButton("##make", nullptr, "MAKE", ImVec2(origin.x, y), ImVec2(bw, buttonH), !groups.empty());
  makeBox_ = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  ImGui::EndDisabled();
  const bool cancel = cellButton("##cancel", nullptr, "CANCEL", ImVec2(origin.x + bw + gap, y), ImVec2(bw, buttonH));
  cancelBox_ = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  bool clear = false;
  if (hasStems) {
    clear = cellButton("##clearstems", nullptr, "CLEAR", ImVec2(origin.x + width - bw, y), ImVec2(bw, buttonH));
    clearBox_ = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  }
  char say[200];
  const int renders = (int)groups.size();
  std::snprintf(say, sizeof say, renders ? "MAKE renders the song %d more time%s, once per group.%s" : "Put a track in a group. MAKE renders the song once more per group.",
                renders, renders == 1 ? "" : "s", hasStems ? " CLEAR goes back to the plain clip." : "");
  const float sayH = gFont->CalcTextSizeA(small, FLT_MAX, width, say).y;
  y -= sayH + gap;
  write(dl, gFont, small, ImVec2(origin.x, y), kInk, say, nullptr, width);

  const int across = width > S(600) ? 4 : 2;
  const float nameH = S(low ? 26 : 32);
  if (!groups.empty() && !fromSong) {
    y -= (float)((renders + across - 1) / across) * (nameH + gap) + gap;
    const float w = (width - (float)(across - 1) * gap) / (float)across, numberW = S(18);
    for (int i = 0; i < renders; i++) {
      const int id = groups[(size_t)i].id;
      const ImVec2 at(origin.x + (float)(i % across) * (w + gap), y + gap + (float)(i / across) * (nameH + gap));
      write(dl, gBold, body, ImVec2(at.x + S(4), at.y + (nameH - body) * 0.5f), kInk, std::to_string(id).c_str());
      char typed[41];
      std::snprintf(typed, sizeof typed, "%s", groups_.names[id].c_str());
      ImGui::PushID(32000 + id);
      slot(ImVec2(at.x + numberW, at.y), ImVec2(w - numberW, nameH));
      if (ImGui::InputTextWithHint("##gname", autoName(id).c_str(), typed, sizeof typed)) groups_.names[id] = typed;
      endSlot();
      nameBox_[id] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
      ImGui::PopID();
    }
  }

  // The tracks, a page at a time.
  const float roomBottom = y - gap;
  if (fromSong) {
    // The song's groups as they are: their names and numbers are set in Thunder Plus.
    if (groups_.stems.inner) {
      char hint[80];
      std::snprintf(hint, sizeof hint, "STEM %d is inside STEM %d's bus: number it lower.", groups_.stems.inner, groups_.stems.outer);
      write(dl, gFont, small, ImVec2(origin.x, top), kPink, fit(hint, gFont, small, width).c_str());
      top += small + gap;
    }
    const int columns = width > S(600) ? 4 : renders > 4 && low ? 2 : 1;
    const int rows = (renders + columns - 1) / columns;
    const float rowH = std::max(S(20), std::min(S(40), (roomBottom - top - (float)(rows - 1) * gap) / (float)rows));
    const float colW = (width - (float)(columns - 1) * gap) / (float)columns, numberW = S(24);
    for (int i = 0; i < renders; i++) {
      const session::StemGroup& g = groups[(size_t)i];
      const ImVec2 at(origin.x + (float)(i / rows) * (colW + gap), top + (float)(i % rows) * (rowH + gap));
      const ImVec2 end(at.x + colW, at.y + rowH);
      dl->AddRectFilled(at, end, kPanel);
      dl->AddRect(at, end, kInk, 0.0f, 0, S(1));
      write(dl, gBold, body, ImVec2(at.x + S(8), at.y + (rowH - body) * 0.5f), kInk, std::to_string(g.id).c_str());
      write(dl, gBold, body, ImVec2(at.x + numberW, at.y + (rowH - body) * 0.5f), kInk, fit(g.name, gBold, body, colW - numberW - S(6)).c_str());
      nameBox_[g.id] = rectOf(at, end);
    }
  } else if (!groups_.why.empty()) {
    write(dl, gFont, small, ImVec2(origin.x, top), kPink, groups_.why.c_str(), nullptr, width);
  } else if (groups_.tracks.empty()) {
    write(dl, gFont, small, ImVec2(origin.x, top), kMuted, "No track of this song has a note.");
  } else {
    const float rowH = S(low ? 32 : 40), pagerH = S(26);
    const int columns = width > S(700) ? 2 : 1;
    const int total = (int)groups_.tracks.size();
    int rows = std::max(1, (int)((roomBottom - top + gap) / (rowH + gap)));
    if (rows * columns < total) rows = std::max(1, (int)((roomBottom - top - pagerH) / (rowH + gap)));
    else rows = (total + columns - 1) / columns;   // all of them fit: the columns are filled evenly
    const int per = rows * columns, pages = (total + per - 1) / per;
    groups_.page = std::min(groups_.page, pages - 1);
    const float colW = (width - (float)(columns - 1) * gap) / (float)columns, groupW = std::floor(std::min(S(180), colW * 0.5f));
    for (int i = groups_.page * per; i < std::min(total, (groups_.page + 1) * per); i++) {
      const SongTrack& t = groups_.tracks[(size_t)i];
      const int k = i - groups_.page * per;
      const ImVec2 at(origin.x + (float)(k / rows) * (colW + gap), top + (float)(k % rows) * (rowH + gap));
      const ImVec2 end(at.x + colW, at.y + rowH);
      int& of = groups_.of[t.track];
      // A press opens the list of the groups; a drag to the side goes through them.
      ImGui::SetCursorScreenPos(at);
      ImGui::PushID(33000 + t.track);
      const bool pressed = ImGui::InvisibleButton("##track", ImVec2(colW, rowH));
      rowBox_[t.track] = rectOf(at, end);
      if (ImGui::IsItemActivated()) dragRow_ = t.track, dragFrom0_ = of, dragged_ = false;
      if (ImGui::IsItemActive() && dragRow_ == t.track) {
        const float dx = ImGui::GetMouseDragDelta(0, 0.0f).x;
        if (std::fabs(dx) > S(12)) dragged_ = true;
        if (dragged_) of = std::min(session::kMaxStemGroups, std::max(0, dragFrom0_ + (int)std::lround(dx / S(20))));
      }
      if ((pressed && !dragged_) || (ImGui::IsItemHovered() && ImGui::IsMouseClicked(1))) opened = t.track;
      ImGui::PopID();
      dl->AddRectFilled(at, end, kPanel);
      dl->AddRect(at, end, kInk, 0.0f, 0, S(1));
      std::string name = t.name.empty() ? "Track " + std::to_string(t.track + 1) : t.name;
      std::string about = t.name.empty() ? t.sound : "Track " + std::to_string(t.track + 1) + (t.sound.empty() ? "" : "  ·  " + t.sound);
      float textX = at.x + S(8);
      float room = colW - groupW - S(14);
      if (t.bus) {
        const float chip = gBold->CalcTextSizeA(small, FLT_MAX, 0.0f, "BUS").x + S(8);
        dl->AddRectFilled(ImVec2(textX, at.y + S(4)), ImVec2(textX + chip, at.y + S(6) + small), kGreen);
        write(dl, gBold, small, ImVec2(textX + S(4), at.y + S(5)), kInverse, "BUS");
        textX += chip + S(6);
        room -= chip + S(6);
      }
      write(dl, gBold, body, ImVec2(textX, about.empty() && !t.bus ? at.y + (rowH - body) * 0.5f : at.y + S(5)), kInk, fit(name, gBold, body, room).c_str());
      const float aboutSize = readable(small * 0.9f);
      if (!about.empty()) write(dl, gFont, aboutSize, ImVec2(at.x + S(8), end.y - S(3) - aboutSize), kMuted, fit(about, gFont, aboutSize, colW - groupW - S(14)).c_str());
      // The button: the group's name, cut at a letter, and a mark that there is a list (the atlas is Latin text only).
      const ImVec2 button(end.x - groupW, at.y);
      groupBox_[t.track] = rectOf(button, end);
      const ImU32 ink = of ? kInverse : kInk;
      dl->AddRectFilled(button, end, of ? kInk : kPanel2);
      dl->AddRect(button, end, kInk, 0.0f, 0, S(1));
      const std::string group = fit(groupLabel(of), gBold, body, groupW - S(26));
      const float wide = gBold->CalcTextSizeA(body, FLT_MAX, 0.0f, group.c_str()).x;
      const float gx = button.x + (groupW - S(14) - wide) * 0.5f, cy = at.y + rowH * 0.5f;
      write(dl, gBold, body, ImVec2(gx, cy - body * 0.5f), ink, group.c_str());
      dl->AddTriangleFilled(ImVec2(end.x - S(15), cy - S(2)), ImVec2(end.x - S(7), cy - S(2)), ImVec2(end.x - S(11), cy + S(3)), ink);
    }
    if (pages > 1) {
      char page[40];
      std::snprintf(page, sizeof page, "TRACKS %d / %d  >", groups_.page + 1, pages);
      const float py = top + (float)rows * (rowH + gap);
      if (cellButton("##trackpage", nullptr, page, ImVec2(origin.x, py), ImVec2(std::min(width, S(200)), pagerH))) groups_.page = (groups_.page + 1) % pages;
      pagesBox_ = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    }
  }

  if (opened >= 0) {
    groups_.list = opened;
    dragRow_ = -1;
    ImGui::ClearActiveID();   // a finger that is held on a row drags nothing from under the list
    ImGui::OpenPopup("##groups");
  }
  groupList(origin, width, height, want);

  if (make) makeStems();
  else if (clear) clearStems();
  else if (cancel) closeGroups();
}

// The eight groups by name and REST, under the track's button, over it or beside it, inside the window. It is a popup: a press
// outside it closes it and is heard by nothing else, as is a second press of its button.
void Ui::groupList(const ImVec2& origin, float width, float height, int want) {
  const int track = groups_.list;
  if (track < 0) return;
  const Box button = track < session::kMaxTracks ? groupBox_[track] : Box();
  const int items = session::kMaxStemGroups + 1;
  const float itemH = std::min(S(40), std::floor((height - S(2)) / (float)items));
  const ImVec2 size(std::min(S(240), width), (float)items * itemH + S(2));
  float x = std::min(std::max(button.max.x - size.x, origin.x), origin.x + width - size.x);
  float y = button.max.y;
  if (y + size.y > origin.y + height) y = button.min.y - size.y;
  if (y < origin.y) {   // too high for under or over: beside the button, which stays to be pressed again
    y = origin.y + height - size.y;
    x = button.min.x - size.x - S(2);
    if (x < origin.x) x = std::min(button.max.x + S(2), origin.x + width - size.x);
  }
  ImGui::SetNextWindowPos(ImVec2(x, y));
  ImGui::SetNextWindowSize(size);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(1), S(1)));
  ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 0.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 0.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1.0f, 1.0f));
  if (ImGui::BeginPopup("##groups", ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    int& of = groups_.of[track];
    bool done = want == -1 || !button.valid;
    for (int id = 0; id < items; id++) {
      const ImVec2 a(x + S(1), y + S(1) + (float)id * itemH), b(x + size.x - S(1), a.y + itemH);
      ImGui::SetCursorScreenPos(a);
      ImGui::PushID(id);
      if (ImGui::InvisibleButton("##group", ImVec2(b.x - a.x, itemH))) of = id, done = true;
      ImGui::PopID();
      listBox_[id] = rectOf(a, b);
      const bool on = id == of;
      dl->AddRectFilled(a, b, on ? kInk : ImGui::IsItemActive() ? kDim : ImGui::IsItemHovered() && !gDisplay.touch ? kPanel2 : kPanel);
      dl->AddRect(a, b, kInk, 0.0f, 0, S(1));
      const float body = tiny() * 1.12f;
      write(dl, gBold, body, ImVec2(a.x + S(8), a.y + (itemH - body) * 0.5f), on ? kInverse : kInk, fit(groupLabel(id), gBold, body, b.x - a.x - S(16)).c_str());
    }
    if (done) ImGui::CloseCurrentPopup(), groups_.list = -1;
    ImGui::EndPopup();
  } else {
    groups_.list = -1;   // a press outside it, or Escape
  }
  ImGui::PopStyleVar(5);
}

// (the first finger is ImGui's mouse; the others open the list, pick from it and close it here)
void Ui::groupsTouch(const ImVec2& at) {
  if (groups_.list >= 0) {
    for (int id = 0; id <= session::kMaxStemGroups; id++)
      if (listBox_[id].contains(at)) groups_.of[groups_.list] = id;
    groups_.want = -1;   // any press closes it, and nothing under it hears it
    return;
  }
  for (int t = 0; t < session::kMaxTracks; t++)
    if (rowBox_[t].contains(at)) groups_.want = t;
}

// ---- the clip panel: the pad picked last, its file and how it launches (decision 26: the stored file is re-checked
// here, where a person can act on the answer, and nowhere on the audio path)
// The picked clip, in three groups with their names at the left (decision 69): PLAY, TEMPO, FILE. A desk has them in one row,
// with a second for what belongs to the wave while that is open; unfolded they are two rows; folded, four.
void Ui::clipPanel(const ImVec2& at, float width, float h, bool wave) {
  const session::Set& set = perform_.set();
  const bool picked = set.inGrid(selectedTrack_, selectedScene_);
  const session::Cell sel = picked ? set.cell(selectedTrack_, selectedScene_) : session::Cell{};
  const session::Clip* target = sel.kind == session::CellKind::Clip ? set.clip(sel.clip) : nullptr;
  const session::Clip shown = target ? *target : session::Clip();
  const std::function<void(const std::function<void(session::Clip*)>&)> change = [this, index = sel.clip](const std::function<void(session::Clip*)>& f) {
    edit([&](session::Set* s, std::string*) {
      session::Clip* c = s->clip(index);
      if (c) f(c);
      return c != nullptr;
    }, "clip");
  };
  const bool known = target && target->bpm > 0.0;
  const bool file = target && !target->audio.empty() && target->frames > 0;
  const bool song = target && target->fromSong();
  const float gap = S(4);
  char text[32];
  // A list a second finger asked for is opened here, where its id is (finger() is outside the frame).
  const int opening = opening_;
  const auto opensFor = [this](int which, const Box& box) { spot(box, [this, which] { openCell_ = which; }); };

  const auto cell = [&](int which, const ImVec2& p, const ImVec2& size) {
    const auto box = [&] { return rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax()); };
    // A button, which a second finger presses too.
    const auto button = [&](const char* id, const char* label, const char* value, bool enabled, const std::function<void()>& act,
                            bool on = false, ImU32 onFill = 0, ImU32 onInk = 0) {   // 0: the usual ink on, and white type
      // (not as default values: MSVC refuses them in this lambda, C2648 and C2587)
      ImGui::BeginDisabled(!enabled);
      const bool hit = cellButton(id, label, value, p, size, on, onFill ? onFill : kInk, onInk ? onInk : kInverse);
      clipCell_[which] = box();
      ImGui::EndDisabled();
      if (enabled) spot(clipCell_[which], act);
      if (hit) act();
    };
    const bool narrow = size.x < S(80);
    switch (which) {
      case kMode:
        ImGui::BeginDisabled(!target);
        if (cellButton("##mode", "MODE", modeShort(shown.mode), p, size) || (opening == which && target)) ImGui::OpenPopup("##modes");
        clipCell_[which] = box();
        if (target) opensFor(which, clipCell_[which]);
        tip("what a press does");
        if (ImGui::BeginPopup("##modes")) {
          for (int i = 0; i <= (int)session::LaunchMode::Repeat; i++) {
            const session::LaunchMode m = (session::LaunchMode)i;
            if (ImGui::Selectable(modeShort(m), m == shown.mode) && m != shown.mode) change([m](session::Clip* c) { c->mode = m; });
          }
          ImGui::EndPopup();
        }
        ImGui::EndDisabled();
        break;
      case kQuantize: {
        ImGui::BeginDisabled(!target);
        session::Quantize q = shown.quantize;
        const bool picks = quantizeCell("##clipq", narrow ? "QUANT" : "QUANTIZE", p, size, true, &q, opening == which && target);
        ImGui::EndDisabled();
        clipCell_[which] = rectOf(p, ImVec2(p.x + size.x, p.y + size.y));
        if (target) opensFor(which, clipCell_[which]);
        if (picks) change([q](session::Clip* c) { c->quantize = q; });
        break;
      }
      case kLegato:
        button("##legato", nullptr, "LEGATO", target != nullptr, [change] { change([](session::Clip* c) { c->legato = !c->legato; }); }, shown.legato && target);
        tip("goes on from where the last clip was");
        break;
      case kLoop:
        button("##loop", nullptr, "LOOP", target != nullptr, [change] { change([](session::Clip* c) { c->loop = !c->loop; }); }, shown.loop && target);
        loopBox_ = clipCell_[which];
        break;
      case kGain: {
        // The gain is applied when the finger lets go: it is baked into the samples, so a drag would rebuild them each frame.
        ImGui::BeginDisabled(!target);
        if (!gainHeld_) gainDb_ = (float)shown.gainDb;
        std::snprintf(text, sizeof text, std::fabs(gainDb_) < 0.05f ? "0 dB" : "%+.1f dB", (double)gainDb_);
        dragCell("##gain", "GAIN", text, p, size, &gainDb_, 0.1f, -24.0f, 12.0f, "%.1f");
        clipCell_[which] = box();
        gainHeld_ = ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit()) {
          const double g = std::round((double)gainDb_ * 10.0) / 10.0;
          change([g](session::Clip* c) { c->gainDb = g; });
        }
        tip("drag, or double-click to type");
        ImGui::EndDisabled();
        break;
      }
      case kFree:
      case kSpeed:
      case kStretch: {
        // Whether it follows the set's tempo: not at all, by speed, or stretched, which keeps the pitch.
        static const char* const kNames[3] = {"FREE", "SPEED", "STRETCH"};
        const int i = which - kFree, now = !shown.sync ? 0 : shown.keepPitch ? 2 : 1;
        button(kNames[i], nullptr, kNames[i], known, [change, i, now] {
          if (i != now) change([i](session::Clip* c) { c->sync = i > 0; c->keepPitch = i == 2; });
        }, known && i == now, kGreen, kInverse);
        tip(i == 0 ? "does not follow the set's tempo" : i == 1 ? "follows the set's tempo by speed" : "follows the set's tempo and keeps the pitch");
        break;
      }
      case kFileBpm:
        // The file's own BPM: drag to correct it.
        ImGui::BeginDisabled(!known || shown.warped());   // a warped one comes from the markers
        if (!clipBpmHeld_) clipBpm_ = (float)shown.bpm;
        std::snprintf(text, sizeof text, known ? "%.2f" : detecting() ? "..." : "?", (double)clipBpm_);
        dragCell("##clipbpm", "FILE BPM", text, p, size, &clipBpm_, 0.05f, 30.0f, 400.0f, "%.2f");
        clipCell_[which] = box();
        clipBpmHeld_ = ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit()) {
          const double bpm = std::min(400.0, std::max(30.0, (double)clipBpm_));
          change([bpm](session::Clip* c) { c->bpm = bpm; });
        }
        ImGui::EndDisabled();
        break;
      case kHalf:
        button("##half", nullptr, "/ 2", known, [change] { change([](session::Clip* c) { for (session::WarpMarker& m : c->warp) m.beat *= 0.5; c->bpm *= 0.5; }); });
        tip("heard twice too fast");
        break;
      case kDouble:
        button("##double", nullptr, "x 2", known, [change] { change([](session::Clip* c) { for (session::WarpMarker& m : c->warp) m.beat *= 2.0; c->bpm *= 2.0; }); });
        tip("heard twice too slow");
        break;
      case kFind:
        if (!song) {
          button("##find", nullptr, detecting() ? "..." : "FIND", target && !target->audio.empty() && !detecting(),
                 [this, clip = sel.clip] { if (!detecting()) detectTempo(clip, false); });
          tip("listen for the tempo again");
        } else {   // its tempo is written in it: here is what the render leaves out
          const double done = songProgress(sel.clip);
          const size_t notes = target->songNotes.size();
          if (done >= 0.0) std::snprintf(text, sizeof text, "%d%%", (int)(done * 100.0));
          else if (notes) std::snprintf(text, sizeof text, notes == 1 ? "1 NOTE" : "%d NOTES", (int)notes);
          else std::snprintf(text, sizeof text, "%s", target->songKey.empty() ? "NONE" : "WHOLE");
          if (cellButton("##song", "SONG", text, p, size, notes > 0 && done < 0.0, kPink, kInk) || opening == which) ImGui::OpenPopup("##songnotes");
          songBox_ = clipCell_[which] = box();
          opensFor(which, songBox_);
          tip("the Thunder Plus song this clip is, and what is missing from it here");
          ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f), ImVec2(FLT_MAX, ImGui::GetIO().DisplaySize.y * 0.6f));
          if (ImGui::BeginPopup("##songnotes")) {
            const float wrap = std::min(width - S(24), S(420));
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + wrap);
            ImGui::TextUnformatted(target->song.substr(target->song.find_last_of("/\\") + 1).c_str());
            ImGui::Separator();
            if (target->songNotes.empty())
              ImGui::TextUnformatted(done >= 0.0 ? "It is being rendered." : target->songKey.empty() ? "It has not been rendered." : "Everything in the song is in the clip.");
            for (const std::string& line : target->songNotes) ImGui::TextUnformatted(line.c_str());
            ImGui::PopTextWrapPos();
            ImGui::EndPopup();
          }
        }
        break;
      case kWarp: {
        const bool warped = target && target->warped();
        button("##warp", nullptr, detecting() ? "..." : "WARP", file && !detecting(), [this, warped] { if (!detecting()) setWarp(!warped); }, warped, kGreen, kInverse);
        warpBox_ = clipCell_[which];
        tip(warped ? "back to one steady tempo" : "find every beat and even them out, for a tempo that wanders");
        break;
      }
      case kWave:
        button("##waveopen", nullptr, "WAVE", true, [this] { waveOpen_ = !waveOpen_; }, waveOpen_);
        waveButtonBox_ = clipCell_[which];
        tip("the clip's wave, in the mixer's place");
        break;
      case kImport: {
        const bool enabled = picked && sel.kind != session::CellKind::Stop;
        const bool has = target && (!target->audio.empty() || song);
        ImGui::BeginDisabled(!enabled);
        const bool hit = cellButton("##import", nullptr, has ? "REPLACE" : "IMPORT", p, size, picked && !target && sel.kind == session::CellKind::Empty);
        if (hit || (opening == which && enabled)) {
          std::string why;
          if (chooser_) browseImport(&why);   // a refusal lands in error_, which is shown; a cancel says nothing
          else ImGui::OpenPopup("##path");
        }
        clipCell_[which] = box();
        if (enabled) opensFor(which, clipCell_[which]);
        tip("a sound file, or a Thunder Plus song, for this pad");
        ImGui::EndDisabled();
        if (ImGui::BeginPopup("##path")) {   // no dialog in this build: the path is typed
          ImGui::SetNextItemWidth(std::min(width, S(420)));
          if (ImGui::InputTextWithHint("##importpath", "path to an audio file", importPath_, sizeof importPath_, ImGuiInputTextFlags_EnterReturnsTrue)) {
            std::string why;
            if (importSelected(importPath_, &why)) ImGui::CloseCurrentPopup();
          }
          ImGui::EndPopup();
        }
        break;
      }
      case kTrim:
        button("##trim", nullptr, detecting() ? "..." : "TRIM", file && !detecting(), [this, clip = sel.clip] { if (!detecting()) detectTempo(clip, false, true); });
        trimBox_ = clipCell_[which];
        tip("find the whole beats in the file and use those");
        break;
      case kClear:
        if (picked && sel.kind == session::CellKind::Empty) {
          button("##makestop", nullptr, "STOP PAD", true, [this, t = selectedTrack_, s = selectedScene_] {
            edit([&](session::Set* set2, std::string*) { set2->setStopCell(t, s); return true; }, "stop pad");
          });
          tip("make this pad stop its track");
        } else {
          button("##clear", nullptr, narrow ? "CLEAR" : "CLEAR PAD", picked, [this] { clearSelected(); });
        }
        break;
      case kZoomOut:
      case kZoomIn: {
        const int i = which - kZoomOut;
        // Folded they stand in the FILE row with no name beside them, so each says what it does.
        button(i ? "##zoomin" : "##zoomout", folded_ ? "ZOOM" : nullptr, i ? "+" : "-", wave && file, [this, i] { zoomStep(i ? 2.0 : 0.5); });
        zoomBox_[i] = clipCell_[which];
        tip("how much of the file the wave shows");
        break;
      }
      default: break;
    }
  };

  struct Group {
    const char* name;
    std::vector<int> cells;
  };
  // What each takes of its row, as the mockups have them.
  static const float kDeskW[kClipCells] = {82, 82, 68, 56, 66, 56, 60, 72, 76, 42, 42, 60, 62, 84, 94, 62, 106, 44, 44};
  static const float kFlatW[kClipCells] = {84, 84, 74, 64, 74, 84, 84, 84, 98, 50, 50, 60, 69, 0, 84, 62, 92, 90, 91};
  const bool desk = !phone_;
  std::vector<std::vector<Group>> rows;
  if (desk && tightDesk_) {   // no room for a wave: WAVE would open nothing, and TRIM and WARP need none
    rows.push_back({{"PLAY", {kMode, kQuantize, kLegato, kLoop, kGain}},
                    {"TEMPO", {kFree, kSpeed, kStretch, kFileBpm, kHalf, kDouble, kFind}},
                    {"FILE", {kImport, kClear, kTrim, kWarp}}});
  } else if (desk) {
    rows.push_back({{"PLAY", {kMode, kQuantize, kLegato, kLoop, kGain}},
                    {"TEMPO", {kFree, kSpeed, kStretch, kFileBpm, kHalf, kDouble, kFind}},
                    {"FILE", {kWave, kImport, kClear}}});
    if (wave) rows.push_back({{"WAVE", {kWarp, kTrim}}, {"ZOOM", {kZoomOut, kZoomIn}}});
  } else if (!folded_) {
    rows.push_back({{"PLAY", {kMode, kQuantize, kLegato, kLoop, kGain}}, {"FILE", {kImport, kClear, kTrim, kWarp}}});
    rows.push_back({{"TEMPO", {kFree, kSpeed, kStretch, kFileBpm, kHalf, kDouble, kFind}}});
    if (wave) rows.back().push_back({"ZOOM", {kZoomOut, kZoomIn}});
  } else {
    rows.push_back({{"PLAY", {kMode, kQuantize, kLegato, kLoop, kGain}}});
    rows.push_back({{"TEMPO", {kFree, kSpeed, kStretch, kWarp}}});
    rows.push_back({{"", {kFileBpm, kHalf, kDouble, kFind}}});
    rows.push_back({{"FILE", {kImport, kTrim, kClear}}});
    if (wave) rows.back()[0].cells.insert(rows.back()[0].cells.end(), {kZoomOut, kZoomIn});
  }
  const float small = tiny();
  const float labelW = folded_ ? std::max(S(40), sceneW_ + gap) : S(44);
  for (size_t r = 0; r < rows.size(); r++) {
    float x = at.x;
    const float y = r && oneDesk_ ? waveRowY_ : at.y + (float)r * (h + gap);   // one page: under the wave
    float weights = 0.0f;
    int count = 0;
    for (const Group& g : rows[r])
      for (int c : g.cells) weights += folded_ ? 1.0f : desk ? kDeskW[c] : kFlatW[c], count++;
    // A desk's second row keeps its cells the size of the first's.
    float unit = (width - (float)rows[r].size() * labelW - (float)(count - 1) * gap) / weights;
    if (desk && !tightDesk_) unit = std::min(unit, (width - 3.0f * labelW - 14.0f * gap) / 1036.0f);
    for (const Group& g : rows[r]) {
      write(ImGui::GetWindowDrawList(), gFont, small, ImVec2(x, y + (h - small) * 0.5f), kMuted, g.name);
      x += labelW;
      for (int c : g.cells) {
        const float w = std::floor((folded_ ? 1.0f : desk ? kDeskW[c] : kFlatW[c]) * unit);
        ImGui::PushID(c);
        cell(c, ImVec2(x, y), ImVec2(w, h));
        ImGui::PopID();
        x += w + gap;
      }
    }
  }

  if (!desk || wave || oneDesk_) return;   // a phone has no room for more, and no tooltips either; nor has one page
  const char* const hint = !picked   ? "Press a pad to play it. EDIT, or the right mouse button, picks one without playing it."
                           : !target ? "IMPORT puts a sound on this pad."
                           : target->audio.empty() ? "This pad has a name and no sound yet: IMPORT a file into it."
                                                   : tightDesk_   ? "Double-click a fader to reset it."
                                                   : "WAVE shows the wave. Double-click a fader to reset it.";
  write(ImGui::GetWindowDrawList(), gFont, tiny() * 1.05f, ImVec2(at.x, at.y + (float)rows.size() * (h + gap) + S(4)), kMuted, hint);
}

// ---- the question before unsaved work is left (decision 67): in the panel's place, so the grid plays on above it
void Ui::askPanel(const ImVec2& at, float width, float height) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  const bool quit = ask_ == Ask::Quit, wide = width > S(560);
  const float frame = S(3), pad = S(10), gap = S(6);
  const bool row = oneDesk_;   // the question and its answers side by side
  const float btnH = row ? height - S(8) : std::min(S(36), wide ? height - S(48) : (height - S(56) - gap) * 0.5f);
  const float body = tiny() * 1.3f, small = tiny();
  const float h = row ? height : std::min(height, S(48) + (wide ? btnH : 2.0f * btnH + gap) + S(8));
  const float rowW = std::min(S(210), (width * 0.55f - 2.0f * gap) / 3.0f);
  dl->AddRectFilled(at, ImVec2(at.x + width, at.y + h), kPanel);
  dl->AddRect(ImVec2(at.x + S(1), at.y + S(1)), ImVec2(at.x + width - S(1), at.y + h - S(1)), kPink, 0.0f, 0, frame);
  const float inner = width - 2.0f * pad - (row ? 3.0f * rowW + 2.0f * gap + pad : 0.0f);
  const bool copy = openReplaces_ && !quit, dirty = !copy || checkUnsaved(true);
  const std::string head = copy ? "Keep a copy of \"" : "Save \"";
  const std::string tail = quit ? "\" before quitting?" : "\" before opening another?";
  const float tailW = gBold->CalcTextSizeA(body, FLT_MAX, 0.0f, (head + tail).c_str()).x;
  const std::string title = head + fit(perform_.set().name, gBold, body, inner - tailW) + tail;
  write(dl, gBold, body, ImVec2(at.x + pad, at.y + S(row ? 6 : 9)), kInk, fit(title, gBold, body, inner).c_str());
  const int changes = savedSteps_ >= 0 ? std::abs(steps_ - savedSteps_) : 0;
  char count[64] = "Changes are not saved.";
  if (changes) std::snprintf(count, sizeof count, changes == 1 ? "%d change is not saved." : "%d changes are not saved.", changes);
  const std::string about = copy ? (dirty ? std::string(count) + " " : std::string()) + "OPEN replaces the set on this phone."
                                 : std::string(count) + (quit ? " The music stops when the app quits." : " The music stops when a set opens.");
  write(dl, gFont, small, ImVec2(at.x + pad, at.y + (row ? h - small - S(6) : S(29))), kMuted, fit(about, gFont, small, inner).c_str());

  const char* const labels[3] = {quit ? "SAVE AND QUIT" : copy ? "KEEP A COPY, THEN OPEN" : "SAVE, THEN OPEN",
                                 quit ? "QUIT WITHOUT SAVING" : dirty ? "OPEN WITHOUT SAVING" : "OPEN", "CANCEL"};
  const float y = at.y + S(48);
  ImVec2 where[3], size[3];
  if (row) {
    for (int i = 0; i < 3; i++) where[i] = ImVec2(at.x + width - S(4) - (float)(3 - i) * rowW - (float)(2 - i) * gap, at.y + S(4)), size[i] = ImVec2(rowW, btnH);
  } else if (wide) {
    const float w = std::min(S(220), (inner - 2.0f * gap) / 3.0f);
    for (int i = 0; i < 3; i++) where[i] = ImVec2(at.x + pad + (float)i * (w + gap), y), size[i] = ImVec2(w, btnH);
  } else {
    const float w = std::floor(inner * 0.6f);
    where[0] = ImVec2(at.x + pad, y), size[0] = ImVec2(inner, btnH);
    where[1] = ImVec2(at.x + pad, y + btnH + gap), size[1] = ImVec2(w, btnH);
    where[2] = ImVec2(at.x + pad + w + gap, y + btnH + gap), size[2] = ImVec2(inner - w - gap, btnH);
  }
  int chosen = -1;
  for (int i = 0; i < 3; i++) {
    ImGui::PushID(i);
    if (cellButton("##ask", nullptr, labels[i], where[i], size[i], i == 0)) chosen = i;
    askBox_[i] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    ImGui::PopID();
  }
  if (chosen >= 0) answer((Answer)chosen);
}

// ---- the set's own panel: its file, its size, and what is only needed when something is wrong
void Ui::setPanel(const ImVec2& at, float width, float h, float bottom) {
  const session::Set& set = perform_.set();
  const float gap = S(4);
  const int across = width > S(560) ? 8 : 4;
  const float w = std::min(S(120), (width - (float)(across - 1) * gap) / (float)across);
  int n = 0;
  const auto next = [&] {
    const ImVec2 p(at.x + (float)(n % across) * (w + gap), at.y + (float)(n / across) * (h + gap));
    n++;
    return p;
  };
  const ImVec2 size(w, h);
  std::string why;   // a refusal lands in error_; a cancelled dialog says nothing
  ImGui::BeginDisabled(!chooser_);
  if (cellButton("##open", nullptr, "OPEN", next(), size)) requestOpen();
  openBox_ = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  tip("open a .tpset");
  ImGui::EndDisabled();
  ImGui::BeginDisabled(setPath_.empty() && !chooser_);
  if (cellButton("##save", nullptr, "SAVE", next(), size, true)) save(&why);
  saveBox_ = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  ImGui::EndDisabled();
  static const char* const kGrid[4][2] = {{"TRACK", "-"}, {"TRACK", "+"}, {"SCENE", "-"}, {"SCENE", "+"}};
  for (int i = 0; i < 4; i++) {
    ImGui::PushID(i);
    if (cellButton("##size", kGrid[i][0], kGrid[i][1], next(), size))
      resizeGrid(set.trackCount() + (i == 0 ? -1 : i == 1 ? 1 : 0), set.sceneCount() + (i == 2 ? -1 : i == 3 ? 1 : 0));
    ImGui::PopID();
  }
  // The engine's test tone: it proves the audio path with no clip and no grid.
  if (cellButton("##tone", "TEST TONE", tonePlaying_ ? "ON" : "OFF", next(), size, tonePlaying_, kPink, kInk)) toggleTone();
  if (width <= S(1060)) masterCell(next(), size);   // a phone's bar has no room for it
  if (gDisplay.platform == "android" || speed_.offered) {   // levels on against off, on the phone itself (decision 73)
    char how[24] = "START";
    if (speedTesting()) {
      const double in = std::min(speed_.seconds, std::max(0.0, nowSeconds() - speed_.from));
      std::snprintf(how, sizeof how, "%d%% STOP", std::min(99, (int)(100.0 * ((double)speed_.window * speed_.seconds + in) / (8.0 * speed_.seconds))));
    }
    if (cellButton("##speed", "SPEED TEST", how, next(), size, speedTesting())) toggleSpeedTest();
    speedBox_ = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
    tip("what the audio costs with the track levels on and off: about 20 seconds");
  }

  ImDrawList* dl = ImGui::GetWindowDrawList();
  const float line = tiny() * 1.05f, step = line + S(oneDesk_ ? 1 : 3);
  // One page has the one row: what it says stands beside the buttons.
  const float textX = oneDesk_ ? at.x + (float)n * (w + gap) + S(8) : at.x;
  float y = oneDesk_ ? at.y : at.y + std::ceil((float)n / (float)across) * (h + gap) + S(4);
  const auto say = [&](const std::string& text, ImU32 color) {
    if (y + line > bottom + 0.5f) return;
    write(dl, gFont, line, ImVec2(textX, y), color, fit(text, gFont, line, at.x + width - textX).c_str());
    y += step;
  };
  char about[160];
  std::snprintf(about, sizeof about, "%d tracks x %d scenes  ·  engine %s", set.trackCount(), set.sceneCount(), host_.options().enginePin.c_str());
  const std::string file = setPath_.empty() ? std::string("not saved yet") : setPath_;
  // The last speed test's result comes first, so that a short panel does not cut it off.
  for (int i = 0; i < 2; i++)
    if (!speed_.line[i].empty()) say(speed_.line[i], kInk);
  if (oneDesk_) {   // one line for both: the two under it are the log's
    say(file + "  ·  " + about, kInk);
    const std::string news = errorShown() ? error_ : news_;
    std::vector<const std::string*> last;
    bool skipped = false;
    for (size_t i = log_.size(); i-- > 0 && last.size() < 2;) {
      if (log_[i].empty() || log_[i][0] == '{') continue;
      if (!skipped && log_[i] == news) skipped = true;   // the news line has it
      else last.push_back(&log_[i]);
    }
    for (size_t i = last.size(); i-- > 0;) say(*last[i], kMuted);
    return;
  }
  say(file, kInk);
  say(about, kMuted);
  if (gDisplay.platform == "android") {   // to be read out: what the phone gave us to draw in
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    std::snprintf(about, sizeof about, "window %.0f x %.0f at %g, clear of %.0f %.0f %.0f %.0f", size.x, size.y, gDisplay.d, inset_[0], inset_[1], inset_[2], inset_[3]);
    say(about, kMuted);
    if (!gDisplay.build.empty()) say("build " + gDisplay.build, kMuted);
  }
  for (size_t i = log_.size() > 5 ? log_.size() - 5 : 0; i < log_.size(); i++)
    if (log_[i][0] != '{') say(log_[i], kMuted);
}

ImVec2 Ui::padOrigin(int track, int scene) const {
  return ImVec2(gridX_ + (float)(track - firstTrack_) * padStepX_, gridY_ + (float)(scene - firstScene_) * padStepY_);
}

Ui::CellBox Ui::cellBox(int track, int scene) const {
  CellBox box;
  if (track < firstTrack_ || scene < firstScene_ || track >= std::min(gridTracks_, firstTrack_ + shownTracks_) ||
      scene >= std::min(gridScenes_, firstScene_ + shownScenes_) || padW_ <= 0.0f || padH_ <= 0.0f) {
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
  if (tab == 2 && (mixPage_ == 2 || mixPage_ == 3)) fxPage_ = mixPage_ == 2 ? 3 : 2;
  mixPage_ = tab == 3 ? 4 : tab == 2 ? fxPage_ : tab;
}

void Ui::setCueing(bool on) {
  if (cueing_ == on) return;
  cueing_ = on;
  if (!on) {
    perform_.stopCue();
    if (cueFirst_ >= 0) firstScene_ = cueFirst_;   // (frame() keeps it on the grid)
    cueFirst_ = -1;
    return;
  }
  cueFirst_ = firstScene_;
  editing_ = waveOpen_ = false;
  setMapping(false);
  // An interface with a second pair has an obvious place for it. Split changes what the room hears, so that is asked for.
  if (host_.cueOut() == CueOut::None && host_.outputChannels() >= 4) host_.setCueOut(CueOut::Outs34);
}

void Ui::cuePad(int track, int scene) {
  std::string why;
  if (!perform_.cue(track, scene, &why)) refuse(why);
}

void Ui::cuePanel(float width, bool helped) {
  const float gap = ImGui::GetStyle().ItemSpacing.x * 0.5f;
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, S(6)));
  const session::Clip* clip = perform_.set().clip(perform_.cuedClip());
  const float left = ImGui::GetCursorScreenPos().x, top = ImGui::GetCursorScreenPos().y;
  if (!phone_ && !oneDesk_) ImGui::TextUnformatted(fit(clip ? "IN THE HEADPHONES  ·  " + clip->name : std::string("PRESS A PAD TO HEAR IT IN THE HEADPHONES"), gFont, ImGui::GetFontSize(), width).c_str());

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
  if (width > S(700)) ImGui::SameLine();
  if (phone_) {
    if (width <= S(700)) ImGui::SetCursorScreenPos(ImVec2(left, top + h + S(4)));
    ImGui::SetNextItemWidth(width > S(700) ? std::max(S(80), width - 3.0f * (each + gap)) : 3.0f * each + 2.0f * gap);
  } else {
    ImGui::SetNextItemWidth(3.0f * each + 2.0f * gap);
  }
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(6), std::max(S(8), phone_ ? (h - ImGui::GetFontSize()) * 0.5f : S(8))));
  const int before = perform_.cuePlayer().level();
  bool changed = ImGui::SliderInt("##cuelevel", &level, 0, 255, "CUE LEVEL %d");
  float to = (float)level;
  if (heldSlider(false, 0.0f, 255.0f, (float)before, &to, changed)) perform_.cuePlayer().setLevel((int)std::lround(to));
  heldWrote((float)perform_.cuePlayer().level());
  ImGui::PopStyleVar();
  const char* const help = host_.cueOut() == CueOut::Split    ? "Left is the cue, right is the mix, both in mono: use a splitter cable."
                           : host_.cueOut() == CueOut::Outs34 ? "The mix stays on outputs 1 and 2."
                           : pair                             ? "Pick where the headphones are."
                                                              : "This output is stereo only. SPLIT makes the mix mono, on the right side.";
  if (oneDesk_) {   // one row: the help is beside the level
    const float x = left + 6.0f * each + 5.0f * gap + S(10), size = tiny();
    std::string lines[2];
    if (left + width - x > S(120)) twoLines(help, size, left + width - x, lines);
    for (int i = 0; i < 2; i++)
      write(ImGui::GetWindowDrawList(), gFont, size, ImVec2(x, top + (h - 2.0f * size - S(2)) * 0.5f + (float)i * (size + S(2))), kMuted, lines[i].c_str());
  } else if (phone_ && !helped) {
  } else if (phone_) {   // one line under the buttons
    const float y = top + (width > S(700) ? h : 2.0f * h + S(4)) + S(4), size = tiny();
    write(ImGui::GetWindowDrawList(), gFont, size, ImVec2(left, y), kMuted, fit(help, gFont, size, width).c_str());
  } else {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(kMuted));
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
    ImGui::TextUnformatted(help);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
  }
  ImGui::PopStyleVar();
}

Ui::Box Ui::stopBox(int track) const {
  if (track < firstTrack_ || track >= std::min(gridTracks_, firstTrack_ + shownTracks_) || stopH_ <= 0.0f) return Box();
  const float x = padOrigin(track, firstScene_).x;
  return rectOf(ImVec2(x, stopY_), ImVec2(x + padW_, stopY_ + stopH_));
}

double Ui::repeatAt(int track, float x, float y) const {
  const Box box = mixBox(track, MixControl::Repeat);
  if (!box.valid) return 0.0;
  return kRepeatBeats[(x >= (box.min.x + box.max.x) * 0.5f ? 1 : 0) + (y >= (box.min.y + box.max.y) * 0.5f ? 2 : 0)];
}

void Ui::applyRepeats() {
  for (int t = 0; t < session::kMaxTracks; t++) {
    double beats = mouseRepeat_[t] > 0.0 ? mouseRepeat_[t] : midiRepeat_[t];
    for (const Finger& f : fingers_)
      if (f.id >= 0 && f.track == t && f.repeat > 0.0) beats = f.repeat;
    if (beats != perform_.repeat(t)) perform_.setRepeat(t, beats);
  }
}

// The value of a mixer control, in the units its slider has, and how far it goes.
float Ui::sliderValue(const Finger& f, float* lo, float* hi) const {
  const session::MixerState& mix = perform_.mixer();
  *lo = 0.0f;
  *hi = 255.0f;
  switch (f.control) {
    case MixControl::Volume: return (float)mix.volume(f.track);
    case MixControl::Pan: return (float)mix.pan(f.track);
    case MixControl::Delay:
    case MixControl::Reverb: return (float)mix.send(f.track, (int)f.control - (int)MixControl::Delay);
    case MixControl::Crossfader: *hi = 1.0f; return (float)mix.crossfader();
    case MixControl::Low:
    case MixControl::Mid:
    case MixControl::High: return (float)mix.eq(f.track, (int)f.control - (int)MixControl::Low);
    case MixControl::Filter: *lo = -1000.0f, *hi = 1000.0f; return (float)mix.filter(f.track);
    case MixControl::StemLevel: return (float)session::MixerState::faderFor(perform_.stemFader(f.clip, f.track).level);
    case MixControl::StemLow: *hi = 1.0f; return (float)stemPlace(f.clip, session::MidiTarget::StemLowCut, stemPick_);
    case MixControl::StemHigh: *hi = 1.0f; return (float)stemPlace(f.clip, session::MidiTarget::StemHighCut, stemPick_);
    default: return 0.0f;
  }
}

void Ui::sliderPut(const Finger& f, float value) {
  session::MixerState& mix = perform_.mixer();
  const int v = (int)std::lround(value);
  switch (f.control) {
    case MixControl::Volume: mix.setVolume(f.track, v); break;
    case MixControl::Pan: mix.setPan(f.track, v); break;
    case MixControl::Delay:
    case MixControl::Reverb: mix.setSend(f.track, (int)f.control - (int)MixControl::Delay, v); break;
    case MixControl::Crossfader: mix.setCrossfader(value); break;
    case MixControl::Low:
    case MixControl::Mid:
    case MixControl::High: mix.setEq(f.track, (int)f.control - (int)MixControl::Low, v); break;
    case MixControl::Filter: mix.setFilter(f.track, std::abs(v) < 60 ? 0 : v); break;
    case MixControl::StemLevel: stemPut(f.clip, session::MidiTarget::StemLevel, f.track, notched(v, session::MixerState::kUnityVolume, 4) / 255.0); break;
    case MixControl::StemLow: stemPut(f.clip, session::MidiTarget::StemLowCut, stemPick_, value); break;
    case MixControl::StemHigh: stemPut(f.clip, session::MidiTarget::StemHighCut, stemPick_, value); break;
    default: break;
  }
}

// A slider under a finger that ImGui does not know about: the value is the place on it, as ImGui's own would be, until the
// slider moves or changes size under the finger; from then on it goes by how far the finger moves (heldSlider).
void Ui::slide(Finger& f, float x, float y) {
  if (f.master) {
    const float v = std::min((float)session::MixerState::kUnityVolume, std::max(0.0f, f.from + (x - f.x0) * 0.5f / S(1)));
    if (masterBox_.valid && x != f.x0) perform_.mixer().setMasterVolume(notched((int)std::lround(v), session::MixerState::kUnityVolume, 3));
    return;
  }
  const Box box = mixBox(f.track, f.control);
  if (!box.valid) {   // its page is away: when it is back the finger goes on from there
    f.lx = x;
    f.ly = y;
    f.box = Box();
    return;
  }
  const bool vertical = f.control == MixControl::Low || f.control == MixControl::Mid || f.control == MixControl::High || f.control == MixControl::StemLevel;
  const float edge = ImGui::GetStyle().GrabMinSize * 0.5f + 2.0f;
  const float extent = std::max(1.0f, (vertical ? box.max.y - box.min.y : box.max.x - box.min.x) - 2.0f * edge);
  float lo = 0.0f, hi = 0.0f;
  if (!same(box, f.box)) {
    f.from = sliderValue(f, &lo, &hi);
    f.x0 = f.lx;
    f.y0 = f.ly;
    f.box = box;
    f.relative = true;
    f.wrote = f.from;
  }
  // Something else moved it (a controller): on from there.
  if (const float now = sliderValue(f, &lo, &hi); f.relative && now != f.wrote) {
    f.from = f.wrote = now;
    f.x0 = f.lx;
    f.y0 = f.ly;
  }
  f.lx = x;
  f.ly = y;
  if (f.relative) {
    const float along = vertical ? f.y0 - y : x - f.x0;
    if (along == 0.0f) return;
    sliderValue(f, &lo, &hi);
    sliderPut(f, std::min(hi, std::max(lo, f.from + along * (hi - lo) / extent)));
    f.wrote = sliderValue(f, &lo, &hi);
    return;
  }
  sliderValue(f, &lo, &hi);
  const float along = vertical ? box.max.y - edge - y : x - box.min.x - edge;
  sliderPut(f, lo + std::min(1.0f, std::max(0.0f, along / extent)) * (hi - lo));
}

void Ui::finger(int id, Touch what, float x, float y) {
  const auto letGo = [this](Finger& f) {
    if (f.pad) perform_.release(f.track, f.clip);
    f = Finger();
  };
  if (what == Touch::Cancel)
    for (Finger& f : fingers_) f.turn.key = 0;   // the system took the touch: no tap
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
    turnEnd(f->turn);
    letGo(*f);
    applyRepeats();
    return;
  }
  if (what == Touch::Move) {
    if (f->turn.key) turnMove(f->turn, x);
    if (f->slider) slide(*f, x, y);
    if (f->repeat > 0.0) {
      if (const double beats = repeatAt(f->track, x, y); beats > 0.0) f->repeat = beats;
      applyRepeats();
    }
    return;
  }

  // Down. Something open over the grid (a menu) keeps the grid from every finger, as it does from the first.
  if (stripShown_ && errorBox_.contains(ImVec2(x, y))) return dismissStrip();   // nothing under it hears the tap
  if (mapping_) {
    if (scenePageBox_.contains(ImVec2(x, y))) return turnScenes();
    if (trackPageBox_.contains(ImVec2(x, y))) return turnTracks();
    return (void)pickAt(x, y);
  }
  if (groupsOpen()) return groupsTouch(ImVec2(x, y));
  if (ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) return;
  const ImVec2 at(x, y);
  if (scenePageBox_.contains(at)) return turnScenes();
  if (trackPageBox_.contains(at)) return turnTracks();
  // EDIT and MASTER work with EDIT on as well: the first is the way out of it.
  if (editBox_.contains(at)) return toggleEdit();
  if (masterBox_.contains(at)) {
    f->id = id;
    f->master = f->slider = true;
    f->x0 = x;
    f->from = (float)std::min(perform_.mixer().masterVolume(), session::MixerState::kUnityVolume);
    return;
  }
  if (stopAllBox_.contains(at)) return stopAll();   // with EDIT on too, as the mouse does
  if (viewBox_[0].contains(at)) return toggleView(2);
  if (viewBox_[1].contains(at)) return toggleView(4);
  // The crossfader and its curve are there with EDIT on too.
  if (mixBox(0, MixControl::Curve).contains(at)) return turnCurve();
  if (mixBox(0, MixControl::Crossfader).contains(at)) {
    f->id = id;
    f->track = 0;
    f->control = MixControl::Crossfader;
    f->slider = true;
    f->box = mixBox(0, MixControl::Crossfader);
    f->lx = x;
    f->ly = y;
    slide(*f, x, y);
    return;
  }
  // The panel's buttons, the wave's marks, GROUPS: what spots_ holds. What one does may move them, so it is a copy.
  for (const Spot& one : spots_)
    if (one.box.contains(at)) {
      const std::function<void()> act = one.act;
      return act();
    }
  // The panel's undo and the question, with EDIT on too.
  if (undoBox_[0].contains(at)) return (void)undo();
  if (undoBox_[1].contains(at)) return (void)redo();
  for (int i = 0; i < 3; i++)
    if (askBox_[i].contains(at)) return answer((Answer)i);
  if (editing_) return;
  const session::Set& set = perform_.set();
  f->id = id;   // held even over nothing, so its Up finds it
  for (int t = 0; t < gridTracks_; t++) {
    if (stopBox(t).contains(at)) {
      if (perform_.stopTrack(t) < 0) refuse("that did not stop: press it again");
      return;
    }
    for (int s = 0; s < gridScenes_; s++) {
      if (!cellBox(t, s).contains(at) || !set.inGrid(t, s)) continue;
      f->track = t;
      f->clip = padDown(t, s);
      f->pad = f->clip >= 0;
      return;
    }
    if (mixBox(t, MixControl::Repeat).contains(at)) {
      f->track = t;
      f->repeat = repeatAt(t, x, y);
      applyRepeats();
      return;
    }
    if (mixBox(t, MixControl::Mute).contains(at)) return setMute(t, !perform_.mixer().mute(t));
    if (mixBox(t, MixControl::Echo).contains(at)) return perform_.mixer().setEcho(t, (perform_.mixer().echo(t) + 1) % 4);
    if (mixBox(t, MixControl::Solo).contains(at)) return setSolo(t, !perform_.mixer().solo(t));
    if (mixBox(t, MixControl::Assign).contains(at)) return turnSide(t);
    for (MixControl c : {MixControl::Volume, MixControl::Pan, MixControl::Low, MixControl::Mid, MixControl::High, MixControl::Filter, MixControl::Delay, MixControl::Reverb}) {
      if (!mixBox(t, c).contains(at)) continue;
      f->track = t;
      f->control = c;
      if (phone_ && (c == MixControl::Pan || c == MixControl::Filter)) return turnStart(f->turn, t, c == MixControl::Pan, x, y);
      f->slider = true;
      f->box = mixBox(t, c);
      f->lx = x;
      f->ly = y;
      slide(*f, x, y);
      return;
    }
  }
  for (int s = 0; s < gridScenes_; s++) {
    if (targetBox(session::MidiTarget::Scene, 0, s).contains(at)) return launchScene(s);
  }
  for (int i = 0; i < 4; i++)
    if (mixBox(i, MixControl::Page).contains(at)) return pressTab(i);
  for (int id = 0; id < session::kStemIds; id++) {
    if (mixBox(id, MixControl::StemName).contains(at)) {
      stemPick_ = id;
      return;
    }
    for (MixControl c : {MixControl::StemLevel, MixControl::StemLow, MixControl::StemHigh}) {
      if (!mixBox(id, c).contains(at)) continue;
      f->track = id;
      f->clip = stemClip();
      f->slider = true;
      f->control = c;
      f->box = mixBox(id, c);
      f->lx = x;
      f->ly = y;
      slide(*f, x, y);
      return;
    }
  }
  if (cueBox_.contains(at)) setCueing(!cueing_);
}

Ui::Box Ui::stemBox(StemSpot which, int index) const {
  switch (which) {
    case StemSpot::Groups: return groupsBox_;
    case StemSpot::Make: return groupsOpen() ? makeBox_ : Box();
    case StemSpot::Cancel: return groupsOpen() ? cancelBox_ : Box();
    case StemSpot::Clear: return groupsOpen() ? clearBox_ : Box();
    case StemSpot::Pages: return groupsOpen() ? pagesBox_ : Box();
    case StemSpot::FromSong: return groupsOpen() ? fromSongBox_ : Box();
    case StemSpot::PickTracks: return groupsOpen() ? pickBox_ : Box();
    case StemSpot::TrackRow: return groupsOpen() && index >= 0 && index < session::kMaxTracks ? rowBox_[index] : Box();
    case StemSpot::GroupButton: return groupsOpen() && index >= 0 && index < session::kMaxTracks ? groupBox_[index] : Box();
    case StemSpot::ListItem: return groupsOpen() && groups_.list >= 0 && index >= 0 && index <= session::kMaxStemGroups ? listBox_[index] : Box();
    case StemSpot::Name: return groupsOpen() && index >= 0 && index <= session::kMaxStemGroups ? nameBox_[index] : Box();
  }
  return Box();
}

Ui::Box Ui::mixBox(int track, MixControl which) const {
  // The crossfader and its curve are the band's own: one box each, kept in the first column.
  const int column = which == MixControl::Crossfader || which == MixControl::Curve ? 0 : track;
  const int columns = which == MixControl::Page ? 4 : which >= MixControl::StemLevel ? session::kStemIds : gridTracks_;
  if (column < 0 || column >= columns || column >= session::kMaxTracks) return Box();
  return mixBox_[(int)which][(size_t)column];
}

// ---- the controller (docs/DECISIONS.md, 47) ---------------------------------------------------------------------

using session::MidiAction;
using session::MidiBinding;
using session::MidiMode;
using session::MidiTarget;

namespace {

// The mixer band's controls that can be mapped, and what each is called in the map.
struct MixSpot {
  Ui::MixControl control;
  MidiTarget target;
};
constexpr MixSpot kMixSpots[] = {
    {Ui::MixControl::Volume, MidiTarget::Volume}, {Ui::MixControl::Pan, MidiTarget::Pan},
    {Ui::MixControl::Mute, MidiTarget::Mute},     {Ui::MixControl::Solo, MidiTarget::Solo},
    {Ui::MixControl::Low, MidiTarget::Low},       {Ui::MixControl::Mid, MidiTarget::Mid},
    {Ui::MixControl::High, MidiTarget::High},     {Ui::MixControl::Filter, MidiTarget::Filter},
    {Ui::MixControl::Delay, MidiTarget::Delay},   {Ui::MixControl::Reverb, MidiTarget::Reverb}};

}  // namespace

void Ui::setMidiInput(midi::Input* input) {
  letGoMidi();
  mapper_.forgetKnobs();
  midi_ = input;
  midiGeneration_ = input ? input->generation() : 0;
}

std::string Ui::midiMapPath() const { return profileFolder_ + "/controller.tpmidi"; }

void Ui::setProfileFolder(const std::string& folder) {
  profileFolder_ = folder;
  if (songJobs_.empty()) askSongs();   // a set that was open before there was somewhere to render to
  addDemo();
  if (!folder.empty() && perform_.set().midi.empty() && fileExists(midiMapPath().c_str())) recallMidi();
}

// The set the app opens with gets its sounds as soon as there is a folder to keep them in.
void Ui::addDemo() {
  if (profileFolder_.empty() || !session::isSilentStarter(perform_.set())) return;
  const bool clean = !checkUnsaved(false);
  apply([this](session::Set* s, std::string* why) { return session::addDemoSounds(s, profileFolder_ + "/demo", why); }, "demo", Change::App, nullptr);
  perform_.mixer().setCrossfader(0.5);   // half its tracks are on either side: both are heard from the first press
  if (clean) markSaved();
}

bool Ui::storeMidi(std::string* error) {
  std::string why = "there is no folder to keep it in";
  const bool ok = !profileFolder_.empty() && session::saveMidiMap(perform_.set().midi, midiMapPath(), &why);
  if (ok) tell("MIDI map stored for every set without its own");
  else refuse("the MIDI map was not stored: " + why);
  if (error) *error = ok ? "" : why;
  return ok;
}

bool Ui::recallMidi(std::string* error) {
  std::vector<MidiBinding> map;
  std::string why = "nothing is stored yet";
  bool ok = !profileFolder_.empty() && fileExists(midiMapPath().c_str()) && session::loadMidiMap(midiMapPath(), &map, &why);
  if (ok) ok = changeMap([&](std::vector<MidiBinding>* m) { *m = map; });
  else refuse("no MIDI map to recall: " + why);
  if (error) *error = ok ? "" : why;
  return ok;
}

bool Ui::changeMap(const std::function<void(std::vector<MidiBinding>*)>& change) {
  letGoMidi();
  return apply([&](session::Set* s, std::string*) { change(&s->midi); return true; }, "midi", Change::Aside, nullptr);
}

const MidiBinding* Ui::bindingFor(const MidiBinding& target) const {
  for (const MidiBinding& b : perform_.set().midi)
    if (b.sameTarget(target)) return &b;
  return nullptr;
}

void Ui::setMapping(bool on) {
  if (on && !phone_) waveOpen_ = false;   // a desk's faders are there to be picked
  if (mapping_ == on) return;
  if (on) ask_ = Ask::None;
  letGoMidi();
  mapper_.forgetKnobs();
  if (on) {
    setCueing(false);
    editing_ = false;
    finger(0, Touch::Cancel, 0.0f, 0.0f);   // what a finger holds would never see its lift
  }
  mapping_ = on;
  hasPicked_ = askClear_ = rangeHeld_ = false;
  heard_.clear();
}

// Everything the controller holds comes up.
void Ui::letGoMidi() {
  std::vector<MidiAction> out;
  mapper_.letGo(&out);
  for (const MidiAction& a : out) act(a);
  for (const HeldPad& p : midiPads_) perform_.release(p.track, p.clip);
  midiPads_.clear();
  for (double& r : midiRepeat_) r = 0.0;
  for (unsigned char& steps : midiSteps_) steps = 0;
  midiSlower_ = midiFaster_ = false;
  applyRepeats();
  applyNudge();
}

void Ui::readMidi() {
  if (!midi_) return;
  midi_->poll();
  if (midi_->generation() != midiGeneration_) {
    midiGeneration_ = midi_->generation();
    letGoMidi();   // the lift of what was held on one that is gone will not come
    mapper_.forgetKnobs();
    const std::vector<std::string> names = midi_->devices();
    std::string all;
    for (const std::string& n : names) all += (all.empty() ? "" : ", ") + n;
    say(all.empty() ? std::string("no controller is plugged in") : "controller: " + all);
  }
  session::MidiMessage m;
  // No more than the queue holds, so a controller that never stops talking cannot keep the window from drawing.
  for (int i = 0; i < 1024 && midi_->read(&m); i++) midiMessage(m);
}

void Ui::midiMessage(const session::MidiMessage& m) {
  if (mapping_) {
    MidiBinding b;
    // In words even when nothing is picked: a controller that says nothing here is not connected.
    if (session::midiLearn(m, m.kind() == 0x90 ? MidiTarget::Pad : MidiTarget::Crossfader, 0, 0, &b)) {
      char value[24];
      std::snprintf(value, sizeof value, "  =  %d", (int)m.data2);
      heard_ = session::midiSourceText(b) + value;
    }
    if (!hasPicked_ || !session::midiLearn(m, picked_.target, picked_.track, picked_.index, &b)) return;
    const MidiBinding* has = bindingFor(b);
    if (has && has->source == b.source && has->channel == b.channel && has->number == b.number) return;
    if (has && midiTargetIsFader(b.target)) b.low = has->low, b.high = has->high;
    if (changeMap([&](std::vector<MidiBinding>* map) {
          map->erase(std::remove_if(map->begin(), map->end(), [&](const MidiBinding& x) { return x.sameTarget(b); }), map->end());
          map->push_back(b);
        }))
      tell(targetText(b) + " learned " + session::midiSourceText(b));
    return;
  }
  mapper_.follow(perform_.set().midi);
  noteStems();
  std::vector<MidiAction> out;
  mapper_.handle(m, [this](const MidiBinding& b) { return faderNow(b); }, &out);
  for (const MidiAction& a : out) act(a);
}

double Ui::faderNow(const MidiBinding& b) const {
  const session::MixerState& mix = perform_.mixer();
  if (b.target == MidiTarget::Crossfader) return mix.crossfader();
  // MASTER's way ends at 0 dB.
  if (b.target == MidiTarget::Master) return std::min(mix.masterVolume(), session::MixerState::kUnityVolume) / (double)session::MixerState::kUnityVolume;
  if (b.track >= perform_.set().trackCount()) return -1.0;
  switch (b.target) {
    case MidiTarget::Volume: return mix.volume(b.track) / 255.0;
    case MidiTarget::Pan: return mix.pan(b.track) / 255.0;
    case MidiTarget::Low: return mix.eq(b.track, 0) / 255.0;
    case MidiTarget::Mid: return mix.eq(b.track, 1) / 255.0;
    case MidiTarget::High: return mix.eq(b.track, 2) / 255.0;
    case MidiTarget::Filter: return (mix.filter(b.track) + 1000) / 2000.0;
    case MidiTarget::Delay: return mix.send(b.track, 0) / 255.0;
    case MidiTarget::Reverb: return mix.send(b.track, 1) / 255.0;
    case MidiTarget::StemLevel: case MidiTarget::StemLowCut: case MidiTarget::StemHighCut: {
      const int clip = stemTarget(b.track);
      return hasGroup(clip, b.index) ? stemPlace(clip, b.target, b.index) : -1.0;
    }
    default: return -1.0;
  }
}

void Ui::setFader(const MidiBinding& b, double value) {
  session::MixerState& mix = perform_.mixer();
  if (b.target == MidiTarget::Crossfader) return mix.setCrossfader(std::abs(value - 0.5) < 0.005 ? 0.5 : value);
  if (b.track >= perform_.set().trackCount()) return;
  const int v = (int)std::lround(value * 255.0);
  if (b.target == MidiTarget::Master) return mix.setMasterVolume(notched((int)std::lround(value * session::MixerState::kUnityVolume), session::MixerState::kUnityVolume, 1));
  switch (b.target) {
    // A knob has 128 places and none of them is 0 dB or the middle, so those two have a little width.
    case MidiTarget::Volume: return mix.setVolume(b.track, notched(v, session::MixerState::kUnityVolume, 1));
    case MidiTarget::Pan: return mix.setPan(b.track, notched(v, session::MixerState::kCentrePan, 1));
    case MidiTarget::Low: return mix.setEq(b.track, 0, v);
    case MidiTarget::Mid: return mix.setEq(b.track, 1, v);
    case MidiTarget::High: return mix.setEq(b.track, 2, v);
    case MidiTarget::Filter: {
      // The same width at off as under a finger. An encoder's steps are smaller than that and could never leave it.
      const bool steps = b.mode == MidiMode::Rel1 || b.mode == MidiMode::Rel2 || b.mode == MidiMode::Rel3;
      return mix.setFilter(b.track, notched((int)std::lround(value * 2000.0) - 1000, 0, steps ? 7 : 59));
    }
    case MidiTarget::Delay: return mix.setSend(b.track, 0, v);
    case MidiTarget::Reverb: return mix.setSend(b.track, 1, v);
    case MidiTarget::StemLevel: case MidiTarget::StemLowCut: case MidiTarget::StemHighCut: {
      const int clip = stemTarget(b.track);
      if (!hasGroup(clip, b.index)) return;
      // 0 dB has a little width for a knob too.
      if (b.target == MidiTarget::StemLevel) value = notched(v, session::MixerState::kUnityVolume, 1) == session::MixerState::kUnityVolume ? session::MixerState::kUnityVolume / 255.0 : value;
      return stemPut(clip, b.target, b.index, value);
    }
    default: return;
  }
}

int Ui::padDown(int track, int scene) {
  const session::Set& set = perform_.set();
  if (!set.inGrid(track, scene)) return -1;
  if (cueing_) {
    cuePad(track, scene);
    return -1;
  }
  const session::Cell cell = set.cell(track, scene);
  if (cell.kind == session::CellKind::Stop && perform_.stopTrack(track) < 0) refuse("that did not stop: press it again");
  if (cell.kind != session::CellKind::Clip) return -1;
  if (const session::Clip* clip = set.clip(cell.clip); !clip || clip->audio.empty())
    refuse((clip ? clip->name : std::string("this pad")) + (songProgress(cell.clip) >= 0.0 ? " is still being rendered" : " has no sound yet: EDIT, then IMPORT"));
  std::string why;
  if (perform_.press(track, scene, &why, songProgress(cell.clip) >= 0.0) < 0 && !why.empty()) refuse(why);
  return cell.clip;
}

void Ui::act(const MidiAction& a) {
  if (a.kind == MidiAction::Kind::Value) setFader(a.binding, a.value);
  else actButton(a.binding, a.kind == MidiAction::Kind::Down);
}

void Ui::actButton(const MidiBinding& b, bool down) {
  const session::Set& set = perform_.set();
  const bool toggle = b.mode == MidiMode::Toggle;
  if (midiTargetHasTrack(b.target) && b.track >= set.trackCount()) return;
  switch (b.target) {
    case MidiTarget::Pad:
      if (down) {
        const int clip = padDown(b.track, b.index);
        if (clip >= 0) midiPads_.push_back({b.track, b.index, clip});
        return;
      }
      for (size_t i = 0; i < midiPads_.size(); i++) {
        const HeldPad p = midiPads_[i];
        if (p.track != b.track || p.scene != b.index) continue;
        midiPads_.erase(midiPads_.begin() + (long)i);
        perform_.release(p.track, p.clip);
        return;
      }
      return;
    case MidiTarget::Scene:
      if (down) launchScene(b.index);
      return;
    case MidiTarget::Stop:
      if (down && perform_.stopTrack(b.track) < 0) refuse("that did not stop: press it again");
      return;
    case MidiTarget::Mute:
      if (down || !toggle) setMute(b.track, toggle ? !perform_.mixer().mute(b.track) : down);
      return;
    case MidiTarget::Solo:
      if (down || !toggle) setSolo(b.track, toggle ? !perform_.mixer().solo(b.track) : down);
      return;
    case MidiTarget::Repeat: {
      double& held = midiRepeat_[b.track];
      const double beats = kRepeatBeats[b.index];
      unsigned char& steps = midiSteps_[b.track];
      if (!toggle) steps = (unsigned char)(down ? steps | 1 << b.index : steps & ~(1 << b.index));
      if (down) {
        held = toggle && held == beats ? 0.0 : beats;
      } else if (!toggle && held == beats) {   // back to a step that is still held, if there is one
        held = 0.0;
        for (int k = 0; k < 4; k++)
          if (steps & 1 << k) held = kRepeatBeats[k];
      }
      applyRepeats();
      return;
    }
    case MidiTarget::StopAll:
      if (down) stopAll();
      return;
    case MidiTarget::Play:
      if (!down) return;
      if (perform_.playing()) stopGrid();
      else start();
      return;
    case MidiTarget::Tap:
      if (down && perform_.tapTempo(nowSeconds()) > 0.0) bpm_ = perform_.bpm();
      return;
    case MidiTarget::NudgeDown: midiSlower_ = down; return applyNudge();
    case MidiTarget::NudgeUp: midiFaster_ = down; return applyNudge();
    case MidiTarget::Cue:
      if (down || !toggle) setCueing(toggle ? !cueing_ : down);
      return;
    default: return;
  }
}

Ui::Box Ui::targetBox(MidiTarget target, int track, int index) const {
  switch (target) {
    case MidiTarget::Pad: return cellBox(track, index);
    case MidiTarget::Scene: {
      if (index < firstScene_ || index >= std::min(gridScenes_, firstScene_ + shownScenes_)) return Box();
      const float top = padOrigin(firstTrack_, index).y;
      return rectOf(ImVec2(sceneX_, top), ImVec2(sceneX_ + sceneW_, top + padH_));
    }
    case MidiTarget::Stop: return stopBox(track);
    case MidiTarget::StopAll: return stopAllBox_;
    case MidiTarget::Repeat: {
      const Box all = mixBox(track, MixControl::Repeat);
      if (!all.valid || index < 0 || index > 3) return Box();
      const ImVec2 mid((all.min.x + all.max.x) * 0.5f, (all.min.y + all.max.y) * 0.5f);
      return rectOf(ImVec2(index % 2 ? mid.x : all.min.x, index / 2 ? mid.y : all.min.y),
                    ImVec2(index % 2 ? all.max.x : mid.x, index / 2 ? all.max.y : mid.y));
    }
    case MidiTarget::Crossfader: return mixBox(0, MixControl::Crossfader);
    case MidiTarget::Play: return playBox_;
    case MidiTarget::Tap: return tapBox_;
    case MidiTarget::NudgeDown: return nudgeBox_[0];
    case MidiTarget::NudgeUp: return nudgeBox_[1];
    case MidiTarget::Cue: return cueBox_;
    // A phone's mapping panel is where MASTER would be, so the output's meter stands for it while controls are mapped.
    case MidiTarget::Master: return masterBox_.valid ? masterBox_ : mapping_ ? outBox_ : Box();
    case MidiTarget::StemLevel: case MidiTarget::StemLowCut: case MidiTarget::StemHighCut: {
      // Only for the track the page is about; a cut only for the picked strip.
      if (track != (selectedTrack_ >= 0 && selectedTrack_ < gridTracks_ ? selectedTrack_ : 0)) return Box();
      if (target == MidiTarget::StemLevel) return mixBox(index, MixControl::StemLevel);
      return index == stemPick_ ? mixBox(0, target == MidiTarget::StemLowCut ? MixControl::StemLow : MixControl::StemHigh) : Box();
    }
    default: break;
  }
  for (const MixSpot& spot : kMixSpots)
    if (spot.target == target) return mixBox(track, spot.control);
  return Box();
}

bool Ui::pickAt(float x, float y) {
  const ImVec2 at(x, y);
  MidiBinding found;
  for (int id = 0; id < session::kStemIds; id++)
    if (mixBox(id, MixControl::StemName).contains(at)) {   // ... and to a strip's cuts
      stemPick_ = id;
      return true;
    }
  for (int i = 0; i < 4; i++)
    if (mixBox(i, MixControl::Page).contains(at)) {   // the way to the controls on the other pages
      pressTab(i);
      return true;
    }
  for (int i = 0; i < 2; i++)
    if (viewBox_[i].contains(at)) {
      toggleView(i ? 4 : 2);
      return true;
    }
  if (!targetAt(x, y, &found)) return false;
  picked_ = found;
  hasPicked_ = true;
  askClear_ = rangeHeld_ = false;
  return true;
}

bool Ui::targetAt(float x, float y, MidiBinding* out) const {
  const ImVec2 at(x, y);
  for (int t = 0; t < (int)MidiTarget::Count; t++) {
    const MidiTarget target = (MidiTarget)t;
    const int tracks = midiTargetHasTrack(target) ? gridTracks_ : 1;
    const bool stem = target == MidiTarget::StemLevel || target == MidiTarget::StemLowCut || target == MidiTarget::StemHighCut;
    const int indexes = target == MidiTarget::Repeat ? 4 : stem ? session::kStemIds : midiTargetHasIndex(target) ? gridScenes_ : 1;
    for (int track = 0; track < tracks; track++)
      for (int index = 0; index < indexes; index++) {
        if (!targetBox(target, track, index).contains(at)) continue;
        *out = MidiBinding();
        out->target = target;
        out->track = track;
        out->index = index;
        return true;
      }
  }
  return false;
}

double Ui::shownValue(const MidiBinding& b) const {
  const double now = std::max(0.0, faderNow(b));
  switch (b.target) {
    case MidiTarget::Volume: case MidiTarget::Master: {
      const double top = b.target == MidiTarget::Master ? session::MixerState::kUnityVolume : 255;
      return 20.0 * std::log10(std::max(1e-3, session::MixerState::faderGain((int)std::lround(now * top))));
    }
    case MidiTarget::Pan: case MidiTarget::Filter: return now * 200.0 - 100.0;
    case MidiTarget::StemLevel: return 20.0 * std::log10(std::max(1e-3, (double)perform_.stemFader(stemTarget(b.track), b.index).level));
    case MidiTarget::StemLowCut: return perform_.stemFader(stemTarget(b.track), b.index).lowCutHz;
    case MidiTarget::StemHighCut: return perform_.stemFader(stemTarget(b.track), b.index).highCutHz;
    default: return now * 100.0;
  }
}

bool Ui::typeValue(const MidiBinding& b, const std::string& text) {
  if (!midiTargetIsFader(b.target) || faderNow(b) < 0.0) return false;
  std::string plain = text;   // a comma for a point, as half the world types it
  std::replace(plain.begin(), plain.end(), ',', '.');
  char* end = nullptr;
  const double v = std::strtod(plain.c_str(), &end);
  if (end == plain.c_str() || !std::isfinite(v)) return false;
  if (b.target == MidiTarget::StemLevel || b.target == MidiTarget::StemLowCut || b.target == MidiTarget::StemHighCut) {
    // As typed: dB up to +6, or Hz with 0 for off.
    const int clip = stemTarget(b.track);
    session::StemFader f = perform_.stemFader(clip, b.index);
    if (b.target == MidiTarget::StemLevel) f.level = v <= -60.0 ? 0.0 : std::pow(10.0, std::min(6.0, v) / 20.0);
    else (b.target == MidiTarget::StemLowCut ? f.lowCutHz : f.highCutHz) = v > 0.0 ? std::min(kCutHigh, std::max(kCutLow, v)) : 0.0;
    perform_.setStemFader(clip, b.index, f);
    return true;
  }
  double to = v / 100.0;
  if (b.target == MidiTarget::Pan || b.target == MidiTarget::Filter) to = (v + 100.0) / 200.0;
  if (b.target == MidiTarget::Volume || b.target == MidiTarget::Master) {   // the fader's place whose gain is nearest
    const double gain = std::pow(10.0, v / 20.0);
    const int top = b.target == MidiTarget::Master ? session::MixerState::kUnityVolume : 255;
    int best = 0;
    for (int i = 1; i <= top; i++)
      if (std::abs(session::MixerState::faderGain(i) - gain) < std::abs(session::MixerState::faderGain(best) - gain)) best = i;
    to = best / (double)top;
  }
  to = std::min(1.0, std::max(0.0, to));
  if (b.target == MidiTarget::Filter) perform_.mixer().setFilter(b.track, (int)std::lround(to * 2000.0) - 1000);   // typed: no notch
  else setFader(b, to);
  return true;
}

bool Ui::resetValue(const MidiBinding& b) {
  if (faderNow(b) < 0.0) return false;
  double to = 0.0;   // a send
  switch (b.target) {
    case MidiTarget::Volume: to = session::MixerState::kUnityVolume / 255.0; break;
    case MidiTarget::Master: to = 1.0; break;
    case MidiTarget::Pan: to = session::MixerState::kCentrePan / 255.0; break;
    case MidiTarget::Filter: case MidiTarget::Crossfader: to = 0.5; break;
    case MidiTarget::Low: case MidiTarget::Mid: case MidiTarget::High: case MidiTarget::StemHighCut: to = 1.0; break;
    case MidiTarget::StemLevel: to = session::MixerState::kUnityVolume / 255.0; break;
    default: break;
  }
  setFader(b, to);
  return true;
}

void Ui::learnControl(const MidiBinding& b) {
  setMapping(true);
  picked_ = MidiBinding();
  picked_.target = b.target;
  picked_.track = b.track;
  picked_.index = b.index;
  hasPicked_ = true;
}

void Ui::controlMenu() {
  const ImGuiIO& io = ImGui::GetIO();
  for (Box& box : menuBox_) box = Box();
  MidiBinding at;
  if (!mapping_ && ImGui::IsMouseClicked(1) && ImGui::IsWindowHovered() && targetAt(io.MousePos.x, io.MousePos.y, &at) && at.target != MidiTarget::Pad) {
    menuFor_ = at;
    menuOpened_ = true;
    std::snprintf(typed_, sizeof typed_, "%.1f", shownValue(at));
    ImGui::OpenPopup("##control");
  }
  if (!ImGui::BeginPopup("##control")) return;
  const MidiBinding b = menuFor_;
  const bool fader = midiTargetIsFader(b.target);
  ImGui::TextUnformatted(targetText(b).c_str());
  const ImVec2 size(S(170), S(28));
  if (fader) {
    if (menuOpened_) ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(size.x);
    if (ImGui::InputText("##value", typed_, sizeof typed_, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll)) {
      typeValue(b, typed_);
      ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    ImGui::TextUnformatted(b.target == MidiTarget::Volume || b.target == MidiTarget::Master || b.target == MidiTarget::StemLevel ? "dB"
                           : b.target == MidiTarget::Pan || b.target == MidiTarget::Filter     ? "-100..100"
                           : b.target == MidiTarget::StemLowCut || b.target == MidiTarget::StemHighCut ? "Hz, 0 off" : "%");
    if (ImGui::Button("RESET", size)) {
      resetValue(b);
      ImGui::CloseCurrentPopup();
    }
    menuBox_[0] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  }
  menuOpened_ = false;
  if (ImGui::Button("LEARN MIDI", size)) {
    learnControl(b);
    ImGui::CloseCurrentPopup();
  }
  menuBox_[1] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  if (const MidiBinding* has = bindingFor(b)) {
    if (ImGui::Button(("FORGET " + session::midiSourceText(*has)).c_str(), size)) {
      changeMap([&](std::vector<MidiBinding>* map) {
        map->erase(std::remove_if(map->begin(), map->end(), [&](const MidiBinding& x) { return x.sameTarget(b); }), map->end());
      });
      ImGui::CloseCurrentPopup();
    }
    menuBox_[2] = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  }
  ImGui::EndPopup();
}

std::string Ui::targetText(const MidiBinding& b) const {
  static const char* const kNames[(int)MidiTarget::Count] = {
      "PAD", "SCENE", "STOP", "VOLUME", "PAN", "MUTE", "SOLO", "LOW", "MID", "HIGH", "FILTER", "DELAY", "REVERB", "REPEAT",
      "CROSSFADER", "PLAY / STOP", "TAP", "SLOWER", "FASTER", "CUE", "STEM LEVEL", "STEM LOW CUT", "STEM HIGH CUT", "MASTER", "STOP ALL"};
  const session::Set& set = perform_.set();
  std::string text = kNames[(int)b.target];
  if (b.target == MidiTarget::Repeat) text += std::string(" ") + kRepeatNames[b.index];
  if (midiTargetHasTrack(b.target) && b.track < set.trackCount()) text += "  " + set.tracks[(size_t)b.track].name;
  if ((b.target == MidiTarget::Pad || b.target == MidiTarget::Scene) && b.index < set.sceneCount())
    text += (b.target == MidiTarget::Pad ? " / " : "  ") + set.scenes[(size_t)b.index].name;
  if (b.target == MidiTarget::StemLevel || b.target == MidiTarget::StemLowCut || b.target == MidiTarget::StemHighCut) {
    std::string group = b.index ? "Group " + std::to_string(b.index) : std::string("REST");
    if (const session::Clip* clip = set.clip(stemTarget(b.track)))
      for (const session::StemGroup& g : clip->stemGroups)
        if (g.id == b.index && !g.name.empty()) group = g.name;
    text += " / " + group;
  }
  return text;
}

// What each control on the screen listens to, over it, and a frame on the picked one.
void Ui::drawMidiMarks(ImDrawList* dl) {
  const float size = ImGui::GetFontSize() * 0.82f;
  for (const MidiBinding& b : perform_.set().midi) {
    const Box box = targetBox(b.target, b.track, b.index);
    if (!box.valid) continue;
    std::string text = session::midiSourceText(b);
    // A pad has its tag in the top right corner, left of its block, so the name stays readable. A small control keeps it
    // at the bottom left, as does a pad too low to have the name under it.
    PadMarks* pad = b.target == MidiTarget::Pad ? marksOf(b.track, b.index) : nullptr;
    const bool corner = pad && (!pad->name.valid || pad->name.min.y >= box.min.y + size + S(2) - 0.5f);
    const float right = corner && pad->block.valid ? pad->block.min.x : box.max.x;
    const float room = right - box.min.x - S(6);
    if (gFont->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str()).x > room) text = text.substr(0, text.find(" ch "));
    text = fit(text, gFont, size, room);
    const ImVec2 t = gFont->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str());
    // A folded scene's name is at its foot: its tag goes in the top corner.
    const bool high = folded_ && b.target == MidiTarget::Scene;
    const ImVec2 at = corner ? ImVec2(right - t.x - S(3), box.min.y + S(1)) : ImVec2(box.min.x + S(3), high ? box.min.y + S(1) : box.max.y - t.y - S(2));
    const Box tag = corner ? rectOf(ImVec2(at.x - S(3), box.min.y), ImVec2(right, at.y + t.y + S(1)))
                    : high ? rectOf(box.min, ImVec2(at.x + t.x + S(3), at.y + t.y + S(1)))
                           : rectOf(ImVec2(box.min.x, at.y - S(1)), ImVec2(at.x + t.x + S(3), box.max.y));
    if (pad) pad->tag = tag;
    dl->AddRectFilled(tag.min, tag.max, kGreen);
    dl->AddRect(box.min, box.max, kGreen, 0.0f, 0, S(2));
    write(dl, gFont, size, at, kInverse, text.c_str());
  }
  if (!hasPicked_) return;
  const Box box = targetBox(picked_.target, picked_.track, picked_.index);
  if (box.valid) dl->AddRect(ImVec2(box.min.x - S(1), box.min.y - S(1)), ImVec2(box.max.x + S(1), box.max.y + S(1)), kGreen, 0.0f, 0, S(5));
}

// The longest of the MIDI panel's help lines, as it wraps.
float Ui::midiHelpHeight(float width) const { return gFont->CalcTextSizeA(ImGui::GetFontSize(), FLT_MAX, width, kMidiHelp).y; }

float Ui::midiPanelHigh(float width, int lines) const {
  const float sp = S(lines == 3 ? 6 : 4), line = ImGui::GetFontSize() + sp;
  const float buttons = width > S(700) ? S(34) : 2.0f * S(34) + sp;
  return (float)std::min(lines, 2) * line + buttons + (lines == 3 ? sp + midiHelpHeight(width) : 0.0f) + S(2);
}

void Ui::midiPanel(float width, int lines) {
  const float gap = ImGui::GetStyle().ItemSpacing.x * 0.5f;
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, S(lines == 3 ? 6 : 4)));
  // (all seven in one row where the window is over 700)
  const float each = width > S(700) ? std::min(S(110), (width - 6.0f * gap) / 7.0f) : std::min(S(110), (width - 3.0f * gap) / 4.0f), h = S(34);

  std::string devices;
  if (midi_)
    for (const std::string& n : midi_->devices()) devices += (devices.empty() ? "" : ", ") + n;
  const std::string from = !midi_ ? "THIS BUILD HAS NO MIDI" : devices.empty() ? "NO CONTROLLER IS PLUGGED IN" : devices;
  if (lines > 1) ImGui::TextUnformatted(fit(heard_.empty() ? from : heard_ + "  ·  " + from, gFont, ImGui::GetFontSize(), width).c_str());

  // A copy: the buttons below change the set it is in.
  const MidiBinding* found = hasPicked_ ? bindingFor(picked_) : nullptr;
  const bool learned = found != nullptr;
  const MidiBinding b = found ? *found : picked_;
  const std::string what = !hasPicked_ ? std::string("PRESS A CONTROL ON THE SCREEN")
                                       : targetText(b) + "  <  " + (learned ? session::midiSourceText(b) : std::string("move one on the controller"));
  if (lines > 0) ImGui::TextUnformatted(fit(what, gFont, ImGui::GetFontSize(), width).c_str());

  const auto change = [&](const std::function<void(MidiBinding*)>& f) {
    changeMap([&](std::vector<MidiBinding>* map) {
      for (MidiBinding& x : *map)
        if (x.sameTarget(b)) f(&x);
    });
  };
  static const char* const kModes[7] = {"PICKUP", "JUMP", "REL 1", "REL 2", "REL 3", "HOLD", "TOGGLE"};
  static const char* const kHelp[7] = {
      "Moves once the knob has met the fader, so nothing jumps.", "Goes where the knob is, at once.",
      "An endless encoder that sends 1 and 127.", "An endless encoder that sends 65 and 63.",
      "An endless encoder that sends 1 and 65.", "On while it is held down.", "On with one press, off with the next."};
  ImGui::BeginDisabled(!learned);
  const bool choice = learned && session::midiNextMode(b) != b.mode;
  ImGui::BeginDisabled(!choice);
  if (ImGui::Button(!learned ? "MODE" : choice ? kModes[(int)b.mode] : "PRESS", ImVec2(each, h)))
    change([](MidiBinding* x) { x->mode = session::midiNextMode(*x); });
  midiModeBox_ = rectOf(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button("FORGET", ImVec2(each, h)))
    changeMap([&](std::vector<MidiBinding>* map) {
      map->erase(std::remove_if(map->begin(), map->end(), [&](const MidiBinding& x) { return x.sameTarget(b); }), map->end());
    });
  // The part of the way the knob covers. From above to turns it round. Taken when the finger lets go: it is an edit.
  ImGui::BeginDisabled(!midiTargetIsFader(b.target));
  if (!rangeHeld_) rangeLow_ = (float)b.low * 100.0f, rangeHigh_ = (float)b.high * 100.0f;
  bool held = false, done = false;
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(S(4), (h - ImGui::GetFontSize()) * 0.5f));
  for (int i = 0; i < 2; i++) {
    ImGui::SameLine();
    ImGui::SetNextItemWidth(each);
    ImGui::SliderFloat(i ? "##high" : "##low", i ? &rangeHigh_ : &rangeLow_, 0.0f, 100.0f, each < S(100) ? "%.0f%%" : i ? "TO %.0f%%" : "FROM %.0f%%", ImGuiSliderFlags_AlwaysClamp);
    held = held || ImGui::IsItemActive();
    done = done || ImGui::IsItemDeactivatedAfterEdit();
  }
  ImGui::PopStyleVar();
  rangeHeld_ = held;
  if (done) change([&](MidiBinding* x) { x->low = std::round(rangeLow_) / 100.0, x->high = std::round(rangeHigh_) / 100.0; });
  ImGui::EndDisabled();
  ImGui::EndDisabled();

  if (width > S(700)) ImGui::SameLine();
  const std::vector<MidiBinding>& map = perform_.set().midi;
  ImGui::BeginDisabled(profileFolder_.empty());
  if (ImGui::Button("STORE", ImVec2(each, h))) storeMidi();
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("keep this map for every set that has none");
  ImGui::SameLine();
  if (ImGui::Button("RECALL", ImVec2(each, h))) recallMidi();
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("the stored map in place of this one");
  ImGui::EndDisabled();
  ImGui::SameLine();
  ImGui::BeginDisabled(map.empty());
  if (ImGui::Button(askClear_ ? "SURE?" : "WIPE ALL", ImVec2(each, h))) {
    if (askClear_) changeMap([](std::vector<MidiBinding>* m) { m->clear(); });
    askClear_ = !askClear_;
  }
  const ImVec2 end = ImGui::GetItemRectMax();
  ImGui::EndDisabled();
  if (lines == 0 && learned && choice) {   // no line under the buttons: what the mode does is beside them
    const float x = end.x + S(10), room = ImGui::GetWindowPos().x + ImGui::GetWindowSize().x - x - S(12), size = tiny();
    if (room > S(120)) {
      std::string help[2];
      twoLines(kHelp[(int)b.mode], size, room, help);
      for (int i = 0; i < 2; i++)
        write(ImGui::GetWindowDrawList(), gFont, size, ImVec2(x, end.y - h + (h - 2.0f * size - S(2)) * 0.5f + (float)i * (size + S(2))), kMuted, help[i].c_str());
    }
  }
  if (lines == 3) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(kMuted));
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
    ImGui::TextUnformatted(learned && choice ? kHelp[(int)b.mode] : kMidiHelp);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
  }
  ImGui::PopStyleVar();
}

}  // namespace ui
}  // namespace tp
