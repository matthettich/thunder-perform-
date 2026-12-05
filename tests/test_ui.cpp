// The UI's own test: the native window is built headlessly (ImGui with no renderer backend: the frames are built
// and thrown away) and driven the way a finger would drive it — the audio starts, the pad toggles the engine's test
// tone, the tempo moves, the log fills. No display, no GPU, no window on a CI runner.
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

#include "host.h"
#include "imgui.h"
#include "ui.h"

namespace {

int failures = 0;

void check(bool ok, const std::string& what) {
  std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
  if (!ok) failures++;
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

}  // namespace

int main() {
  tp::HostOptions options;
  options.nullAudio = true;
  options.platform = "test";
  options.enginePin = "test";
  tp::HostCore host(options);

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

  ui.togglePlay();
  check(ui.playing(), "the pad starts the test tone" + (ui.error().empty() ? std::string() : ": " + ui.error()));
  for (int i = 0; i < 20; i++) {
    frame(ui);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  const int64_t playingFrames = host.frames();
  check(playingFrames > 0, "the engine renders while the tone plays");

  ui.setBpm(200);
  check(ui.bpm() == 200.0, "the tempo moves");
  check(ui.error().empty(), "no error from the tempo command");

  ui.togglePlay();
  frame(ui, 3);
  check(!ui.playing(), "the pad stops the test tone");

  bool sawHello = false;
  for (const std::string& line : ui.log()) {
    if (line.find("\"t\":\"hello\"") != std::string::npos) sawHello = true;
  }
  check(sawHello, "the host's hello line reached the log");
  check(!ui.log().empty(), "the log has the commands in it");

  host.stop();
  tp::ui::shutdown();

  std::printf("%s\n", failures == 0 ? "PASS" : "FAIL");
  return failures == 0 ? 0 : 1;
}
