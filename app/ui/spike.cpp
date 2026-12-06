// The input spike, drawn with Dear ImGui like the app: see spike.h and docs/SPIKE-INPUT.md. Throwaway by design —
// it exists to be looked at on a Galaxy Z Fold, not to ship.
#include "spike.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "host.h"
#include "imgui.h"

namespace tp {
namespace spike {
namespace {

const ImU32 kPadIdle = IM_COL32(38, 42, 51, 255);
const ImU32 kPadHeld = IM_COL32(255, 176, 32, 255);
const ImU32 kPadEdge = IM_COL32(90, 96, 110, 255);
const ImU32 kPadInk = IM_COL32(18, 20, 25, 255);
const ImU32 kPadText = IM_COL32(230, 233, 238, 255);

std::vector<std::string> gRaw;   // what Android delivered, oldest first, at most 12 lines
int gMultiPointer = 0;           // motion events that carried more than one pointer
int gPresses[2] = {0, 0};        // presses ImGui saw on pad A and pad B
char gName[64] = "";
bool gAskedForKeyboard = false;
KeyboardProbe gProbe = nullptr;

// android/input.h's AMOTION_EVENT_ACTION_* values, spelled out so this file also compiles for the desktop renderer.
const char* actionName(int action) {
  switch (action) {
    case 0: return "DOWN";
    case 1: return "UP";
    case 2: return "MOVE";
    case 3: return "CANCEL";
    case 5: return "POINTER_DOWN";
    case 6: return "POINTER_UP";
    case 8: return "SCROLL";
    default: return "OTHER";
  }
}

void pushLine(const std::string& line) {
  gRaw.push_back(line);
  if (gRaw.size() > 12) gRaw.erase(gRaw.begin(), gRaw.begin() + (long)(gRaw.size() - 12));
}

}  // namespace

void touchEvent(int action, int pointerIndex, int pointerCount, const int64_t* pointerIds) {
  if (pointerCount > 1) gMultiPointer++;
  if (pointerIndex < 0 || pointerIndex >= 16) pointerIndex = 0;
  const long long id = pointerIds ? (long long)pointerIds[pointerIndex] : -1;
  char b[128];
  std::snprintf(b, sizeof b, "%s  idx=%d  pointers=%d  id=%lld", actionName(action), pointerIndex, pointerCount, id);
  pushLine(b);
}

void setKeyboardProbe(KeyboardProbe probe) { gProbe = probe; }

void frame(HostCore& host) {
  host.drain();   // the engine's event ring keeps moving; this screen shows touches, not events
  ImGuiIO& io = ImGui::GetIO();
  ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
  ImGui::SetNextWindowSize(io.DisplaySize);
  ImGui::Begin("##spike", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                   ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar);
  const float width = ImGui::GetContentRegionAvail().x;

  // ---- what this is
  ImGui::TextUnformatted("INPUT SPIKE");
  ImGui::TextDisabled("two thumbs on the pads, then type in the field");
  ImGui::TextDisabled("%s  ·  engine %s", host.options().platform.c_str(), host.options().enginePin.c_str());
  ImGui::Separator();

  // ---- two pads at once: the question phase 1's grid depends on
  const float gap = 10.0f;
  const float padW = (width - gap) * 0.5f;
  const float padH = std::max(110.0f, padW * 0.5f);
  for (int i = 0; i < 2; i++) {
    if (i == 1) ImGui::SameLine(0.0f, gap);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushID(i);
    ImGui::InvisibleButton("##pad", ImVec2(padW, padH));
    const bool held = ImGui::IsItemActive();
    if (ImGui::IsItemActivated()) gPresses[i]++;
    ImGui::PopID();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + padW, p.y + padH), held ? kPadHeld : kPadIdle, 10.0f);
    dl->AddRect(p, ImVec2(p.x + padW, p.y + padH), kPadEdge, 10.0f, 0, 1.5f);
    char label[96];
    std::snprintf(label, sizeof label, "PAD %c\n%s\n%d presses", (char)('A' + i), held ? "HELD" : "up", gPresses[i]);
    const ImVec2 ts = ImGui::CalcTextSize(label);
    dl->AddText(ImVec2(p.x + (padW - ts.x) * 0.5f, p.y + (padH - ts.y) * 0.5f), held ? kPadInk : kPadText, label);
  }

  // ---- a drag while something else is held
  ImGui::TextDisabled("hold one pad and drag the fader: does the drag keep working?");
  static float fader = 0.5f;
  ImGui::SetNextItemWidth(std::min(width, 560.0f));
  ImGui::SliderFloat("##fader", &fader, 0.0f, 1.0f, "fader %.2f");

  // ---- text entry: no IME path exists in the backend, so this is the honest test
  ImGui::Separator();
  ImGui::TextDisabled("tap the field, then type: on the phone, does a keyboard appear?");
  ImGui::SetNextItemWidth(std::min(width, 560.0f));
  ImGui::InputText("##clipname", gName, sizeof gName);
  ImGui::TextDisabled("field holds %d characters  ·  io.WantTextInput: %s", (int)std::strlen(gName),
                      io.WantTextInput ? "yes" : "no");
  if (ImGui::Button("ask Android for the soft keyboard")) {
    gAskedForKeyboard = true;
    if (gProbe) gProbe();
  }
  if (gAskedForKeyboard) {
    ImGui::SameLine();
    if (gProbe) {
      ImGui::TextDisabled("request sent: ANativeActivity_showSoftInput");
    } else {
      ImGui::TextDisabled("no probe on this build (desktop)");
    }
  }

  // ---- the evidence: ImGui's single pointer against what Android delivered
  ImGui::Separator();
  // No pointer yet means FLT_MAX (the backend never set one); print that as "none", not as a number.
  if (io.MousePos.x > -1.0e6f && io.MousePos.y > -1.0e6f) {
    ImGui::TextDisabled("ImGui sees: pointer 0 %s at %.0f,%.0f", io.MouseDown[0] ? "DOWN" : "up", io.MousePos.x,
                        io.MousePos.y);
  } else {
    ImGui::TextDisabled("ImGui sees: no pointer yet");
  }
  ImGui::TextDisabled("motion events with more than one pointer: %d", gMultiPointer);
  if (ImGui::Button("clear")) {
    gRaw.clear();
    gMultiPointer = 0;
    gPresses[0] = gPresses[1] = 0;
  }
  ImGui::SameLine();
  ImGui::TextDisabled("the raw feed below is Android only");
  for (const std::string& line : gRaw) ImGui::TextUnformatted(line.c_str());
  if (gRaw.empty()) ImGui::TextDisabled("(nothing from Android yet)");

  ImGui::End();
}

}  // namespace spike
}  // namespace tp
