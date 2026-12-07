// The app's interface, drawn in C++ with Dear ImGui (MIT) on every platform. See ui.h for the contract with the
// shells. Everything here is UI-thread only, and the host calls are the same JSON commands the headless harness
// sends (docs/CORE-BRIDGE.md), so there is exactly one way into the engine.
#include "ui.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

#include "host.h"
#include "imgui.h"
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
const ImVec4 kErrorText(1.0f, 0.45f, 0.40f, 1.0f);   // the state line's and the error text's red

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

Ui::Ui(HostCore& host) : host_(host) { lastMeter_ = nowSeconds(); }

void Ui::note(const std::string& text) {
  log_.push_back(text.size() > 160 ? text.substr(0, 157) + "..." : text);
  if (log_.size() > 8) log_.erase(log_.begin(), log_.begin() + (long)(log_.size() - 8));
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
  if (host_.running()) return;
  std::string err;
  if (!host_.start(&err)) {
    error_ = err.empty() ? "the audio did not start" : err;
    note("audio: " + error_);
    return;
  }
  error_.clear();
  char b[96];
  std::snprintf(b, sizeof b, "audio started at %d Hz", host_.sampleRate());
  note(b);
}

void Ui::togglePlay() {
  if (!host_.running()) start();
  if (!host_.running()) return;
  char b[96];
  if (playing_) {
    if (jsonString(send("{\"t\":\"test.stop\"}"), "t") != "error") playing_ = false;
  } else {
    std::snprintf(b, sizeof b, "{\"t\":\"test.play\",\"bpm\":%d}", (int)std::lround(bpm_));
    if (jsonString(send(b), "t") != "error") playing_ = true;
  }
}

void Ui::onHostStopped() {
  // The engine is gone (Android pauses the activity and stops the audio), so nothing is playing any more: a pad left
  // on STOP would send `test.stop` to a fresh engine and go on lying about it (review finding #6).
  playing_ = false;
  level_ = 0.0f;
  hold_ = 0.0f;
}

void Ui::setBpm(double bpm) {
  bpm_ = std::min(session::kMaxBpm, std::max(session::kMinBpm, bpm));
  if (!host_.running()) return;
  char b[96];
  std::snprintf(b, sizeof b, "{\"t\":\"bpm\",\"bpm\":%d}", (int)std::lround(bpm_));
  send(b);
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
}

void Ui::frame() {
  pump();

  ImGuiIO& io = ImGui::GetIO();
  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(io.DisplaySize);
  ImGui::Begin("##thunder", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                   ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar |
                   ImGuiWindowFlags_NoScrollWithMouse);

  ImDrawList* dl = ImGui::GetWindowDrawList();
  const float width = ImGui::GetContentRegionAvail().x;

  // ---- header
  {
    ImGui::PushFont(gBig);
    ImGui::TextUnformatted("THUNDER PERFORM");
    ImGui::PopFont();
    const std::string sub = std::string("a native clip launcher  ·  phase 0  ·  ") + gDisplay.platform +
                            "  ·  engine " + host_.options().enginePin;
    ImGui::TextDisabled("%s", sub.c_str());
    ImGui::Dummy(ImVec2(0, S(6)));
    ImGui::Separator();
    ImGui::Dummy(ImVec2(0, S(10)));
  }

  // ---- the test-tone pad: the whole width, tall enough to hit with a thumb on the Fold
  {
    const float h = std::min(S(180), std::max(S(96), width * 0.28f));
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton("##pad", ImVec2(width, h));
    const bool hovered = ImGui::IsItemHovered();
    if (pressed) togglePlay();

    const ImU32 bg = playing_ ? kPadPlaying : (hovered ? kPadHover : kPadIdle);
    const ImU32 ink = playing_ ? kInk : IM_COL32(230, 233, 238, 255);
    dl->AddRectFilled(p, ImVec2(p.x + width, p.y + h), bg, S(10));
    if (!playing_) dl->AddRect(p, ImVec2(p.x + width, p.y + h), kEdge, S(10), 0, S(1.5f));

    const char* label = playing_ ? "STOP" : "PLAY TEST TONE";
    const float fs = gBig->FontSize * io.FontGlobalScale;
    const ImVec2 ts = gBig->CalcTextSizeA(fs, FLT_MAX, 0.0f, label);
    dl->AddText(gBig, fs, ImVec2(p.x + (width - ts.x) * 0.5f, p.y + (h - ts.y) * 0.5f), ink, label);

    if (playing_) {
      const char* hint = "the engine's own click pattern, 1.8 kHz at the tempo below";
      const float hf = gFont->FontSize * io.FontGlobalScale;
      const ImVec2 hs = gFont->CalcTextSizeA(hf, FLT_MAX, 0.0f, hint);
      dl->AddText(gFont, hf, ImVec2(p.x + (width - hs.x) * 0.5f, p.y + h - hs.y - S(14)), kInk, hint);
    }
  }

  ImGui::Dummy(ImVec2(0, S(14)));

  // ---- tempo
  {
    const float bh = S(52);
    const float bw = S(56);
    if (ImGui::Button("-", ImVec2(bw, bh))) setBpm(bpm_ - 1.0);
    ImGui::SameLine();
    int bpm = (int)std::lround(bpm_);
    ImGui::SetNextItemWidth(std::max(S(120), width - 2.0f * (bw + ImGui::GetStyle().ItemSpacing.x)));
    if (ImGui::SliderInt("##bpm", &bpm, (int)session::kMinBpm, (int)session::kMaxBpm, "%d BPM")) setBpm((double)bpm);
    ImGui::SameLine();
    if (ImGui::Button("+", ImVec2(bw, bh))) setBpm(bpm_ + 1.0);
  }

  ImGui::Dummy(ImVec2(0, S(10)));

  // ---- output meter
  {
    const float h = S(14);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    dl->AddRectFilled(p, ImVec2(p.x + width, p.y + h), kMeterBg, S(4));
    const float frac = std::min(1.0f, std::max(0.0f, level_));
    if (frac > 0.001f) dl->AddRectFilled(p, ImVec2(p.x + width * frac, p.y + h), kMeterFill, S(4));
    const float holdX = p.x + width * std::min(1.0f, std::max(0.0f, hold_));
    dl->AddLine(ImVec2(holdX, p.y), ImVec2(holdX, p.y + h), kMeterHold, S(2));
    ImGui::Dummy(ImVec2(width, h));
  }

  ImGui::Dummy(ImVec2(0, S(10)));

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
    if (!error_.empty()) {
      ImGui::PushStyleColor(ImGuiCol_Text, kErrorText);
      ImGui::TextWrapped("%s", error_.c_str());
      ImGui::PopStyleColor();
    }
  }

  ImGui::Dummy(ImVec2(0, S(12)));
  ImGui::Separator();
  ImGui::Dummy(ImVec2(0, S(6)));

  // ---- the log: the last commands and events, newest last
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

}  // namespace ui
}  // namespace tp
