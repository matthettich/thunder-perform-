// The UI's own test: the native window is built headlessly (ImGui with no renderer backend: the frames are built
// and thrown away) and driven the way a finger would drive it — the audio starts, the pad toggles the engine's test
// tone, the tempo moves, the log fills. No display, no GPU, no window on a CI runner.
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

#include "host.h"
#include "imgui.h"
#include "transport.h"   // the session's tempo range: what the UI has to clamp to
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

  // ---- the display scaling (review finding #1): the atlas is points x d device pixels, once
  // On macOS the window's coordinates are points and the framebuffer is `d` times bigger, so the atlas is built at
  // `d` and drawn at 1/d. On Windows and Android the coordinates are already pixels, so the atlas is the coordinate
  // size. Both want 15 px * d; multiplying S() by the density a second time asked for 15 px * d * d.
  {
    tp::ui::Display mac;
    mac.d = 2.0f;
    mac.unitsArePixels = false;
    mac.platform = "test";
    tp::ui::init(mac);
    ImGuiIO& m = ImGui::GetIO();
    m.Fonts->Build();   // the atlas carries each font's pixel size; it is known once it is built
    check(m.FontGlobalScale == 0.5f, "a points display draws the atlas at 1/d");
    const std::string sizes = "fonts: " + std::to_string(m.Fonts->Fonts.Size) + " -> " +
                              std::to_string(m.Fonts->Fonts[0]->FontSize) + " px, " +
                              std::to_string(m.Fonts->Fonts[1]->FontSize) + " px";
    check(m.Fonts->Fonts.Size == 2 && m.Fonts->Fonts[0]->FontSize == 30.0f && m.Fonts->Fonts[1]->FontSize == 54.0f,
          "a 15 pt body and a 27 pt heading are a 30 px and a 54 px atlas at d=2 (" + sizes + ")");
  }
  {
    tp::ui::Display win;
    win.d = 2.0f;
    win.unitsArePixels = true;
    win.platform = "test";
    tp::ui::init(win);
    ImGuiIO& w = ImGui::GetIO();
    w.Fonts->Build();
    check(w.FontGlobalScale == 1.0f, "a pixels display draws the atlas as it is");
    const std::string sizes = "fonts: " + std::to_string(w.Fonts->Fonts.Size) + " -> " +
                              std::to_string(w.Fonts->Fonts[0]->FontSize) + " px, " +
                              std::to_string(w.Fonts->Fonts[1]->FontSize) + " px";
    check(w.Fonts->Fonts.Size == 2 && w.Fonts->Fonts[0]->FontSize == 30.0f && w.Fonts->Fonts[1]->FontSize == 54.0f,
          "and asks for 15 px x d, not 15 px x d x d (" + sizes + ")");
  }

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

  bool sawHello = false;
  for (const std::string& line : ui.log()) {
    if (line.find("\"t\":\"hello\"") != std::string::npos) sawHello = true;
  }
  check(sawHello, "the host's hello line reached the log");

  ui.toggleTone();
  check(ui.tonePlaying(), "the tone button starts the test tone" + (ui.error().empty() ? std::string() : ": " + ui.error()));
  for (int i = 0; i < 20; i++) {
    frame(ui);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  const int64_t playingFrames = host.frames();
  check(playingFrames > 0, "the engine renders while the tone plays");

  ui.setBpm(200);
  check(ui.bpm() == 200.0, "the tempo moves");
  ui.setBpm(500);
  check(ui.bpm() == tp::session::kMaxBpm, "the UI clamps to the session's range (400), not 240");
  ui.setBpm(10);
  check(ui.bpm() == tp::session::kMinBpm, "and to its floor (20), not 40");
  ui.setBpm(200);
  check(ui.error().empty(), "no error from the tempo command");

  ui.toggleTone();
  frame(ui, 3);
  check(!ui.tonePlaying(), "the tone button stops the test tone");

  // ---- the grid: a press is the performance's, and the launch comes back into the log with its frame
  {
    ui.setBpm(400);   // a bar is 600 ms at 400 BPM: the press lands inside this test's patience
    std::string why;
    const int64_t at = ui.perform().press(0, 0, &why);
    check(at >= 0, "a press on the grid is accepted" + (why.empty() ? std::string() : ": " + why));
    const int64_t framesBefore = host.frames();
    for (int i = 0; i < 400 && !ui.perform().trackPlaying(0); i++) {
      frame(ui);
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    check(host.frames() > framesBefore, "the audio clock runs while the grid waits for its boundary");
    check(ui.perform().trackPlaying(0), "the pad lights when the launch lands");
    check(ui.perform().playingClip(0) == 0, "with the clip the cell holds");
    // The launch lands between two UI frames as often as not: the pad lights from a published atomic, the log line
    // comes from the pad ring, which the next pump drains. Two frames is the UI's own delay, not a missing event.
    frame(ui, 2);
    bool sawLaunch = false;
    for (const std::string& line : ui.log()) {
      if (line.find("DRUMS / Intro Beat @") != std::string::npos) sawLaunch = true;
    }
    check(sawLaunch, "and the launch is in the log with its frame");
    check(ui.perform().padEventsDropped() == 0, "no pad event was dropped");
  }

  check(!ui.log().empty(), "the log has the commands in it");

  // ---- the host stopped underneath the UI: Android's pause destroys the engine (review finding #6)
  ui.toggleTone();
  check(ui.tonePlaying(), "the tone plays again before the host is stopped");
  host.stop();
  ui.onHostStopped();
  check(!ui.tonePlaying(), "a host stop puts the tone back to off instead of a stale ON");

  tp::ui::shutdown();

  std::printf("%s\n", failures == 0 ? "PASS" : "FAIL");
  return failures == 0 ? 0 : 1;
}
