// The app's interface: one native window, drawn in C++ with Dear ImGui (MIT) by the platform's own renderer.
// No web view, no HTML, no JavaScript: the UI calls the host directly, in process.
//
// The same file draws on all three targets. A shell (app/platform/<os>) owns the window, the GPU context and the
// event loop; it creates the ImGui context through `init()` and calls `Ui::frame()` between `ImGui::NewFrame()` and
// `ImGui::Render()`. The shell never draws anything itself.
#ifndef TP_UI_H
#define TP_UI_H

#include <cstdint>
#include <string>
#include <vector>

namespace tp {

class HostCore;

namespace ui {

// The window's background, #14161A: the style's window colour, and the colour every shell clears its framebuffer to
// before ImGui draws. One value for the whole app, not a copy of three floats in each renderer.
inline constexpr float kBackground[3] = {0.078f, 0.086f, 0.102f};

// The tempo range is the session's (`tp::session::kMinBpm`/`kMaxBpm`, 20 .. 400 BPM, in session/transport.h): one pair
// of constants for a `.tpset`, the transport and this window. The UI used to clamp 40 .. 240 and offer those, so it
// could not ask for a tempo the engine accepts and offered ones a set may refuse (phase 0 code review, "smaller
// items").

// The display the UI is drawn on: `d` is device pixels per point (Windows DPI scale, Android density, macOS
// backing scale). `unitsArePixels` says what the window's coordinates are: device pixels on Windows and Android,
// points on macOS (where the framebuffer is `d` times the window and the backend applies that itself).
struct Display {
  float d = 1.0f;
  bool unitsArePixels = true;
  std::string platform = "unknown";
  bool touch = false;
};

// Creates the ImGui context, the style and the fonts. Call once per context, on the thread that will build the
// frames, before the shell initialises its renderer backend (fonts must be in place for the first frame).
void init(const Display& display);

// Destroys the context (Android does this when its surface goes away).
void shutdown();

// The phase 0 window: the engine's state, the test-tone pad, the tempo, the output meter, the event log.
// One frame is `pump()` (drain the host, read the meter) then the drawing.
class Ui {
 public:
  explicit Ui(HostCore& host);

  // Opens the audio output and starts the engine at the UI's tempo. Idempotent; `start()` calls it.
  void start();
  // What the big pad does: start the engine's test pattern, or stop it.
  void togglePlay();
  void setBpm(double bpm);

  // The host was stopped underneath the UI (Android pauses the activity, which stops the audio): whatever was playing
  // went with the engine, so the pad goes back to PLAY and the meter falls (review finding #6).
  void onHostStopped();

  double bpm() const { return bpm_; }
  bool playing() const { return playing_; }
  // The last command's failure, "" when there is none. The UI shows it; tests read it.
  const std::string& error() const { return error_; }
  const std::vector<std::string>& log() const { return log_; }

  void pump();    // host events + meters; frame() calls it first, the tests call it themselves
  void frame();   // one frame of the whole window

 private:
  void handleLine(const std::string& line);
  void note(const std::string& text);
  std::string send(const std::string& command);

  tp::HostCore& host_;
  double bpm_ = 120.0;
  bool playing_ = false;
  float level_ = 0.0f;   // the meter, fast attack and a slow decay
  float hold_ = 0.0f;    // the peak tick, slower still
  double lastMeter_ = 0.0;
  std::string error_;
  std::vector<std::string> log_;   // oldest first, at most 8
};

}  // namespace ui
}  // namespace tp
#endif
