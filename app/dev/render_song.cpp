// A developer tool: renders a Thunder Plus project to a WAV and says what the fit check found, how long it took and
// what came out. `thunder_perform_song in.thunder out.wav [--max=SECONDS] [--font=FILE] [--no-fold]`
// Without --font it takes the General MIDI font of the engine submodule.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>

#include "cache.h"
#include "fit.h"
#include "render.h"
#include "songfile.h"

namespace {

bool readAll(const std::string& path, std::string* out) {
  std::ifstream f(path, std::ios::binary);
  out->assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  return f.good() || f.eof();
}

double since(std::chrono::steady_clock::time_point t) {
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::printf("usage: %s in.thunder out.wav [--max=SECONDS] [--font=FILE] [--no-fold]\n", argv[0]);
    return 2;
  }
  tp::RenderOptions options;
  std::string font;
  for (int i = 3; i < argc; i++) {
    const std::string a = argv[i];
    if (a.rfind("--max=", 0) == 0) options.maxSeconds = std::atof(a.c_str() + 6);
    else if (a.rfind("--font=", 0) == 0 && readAll(a.substr(7), &font)) {}
    else if (a == "--no-fold") options.foldTail = false;
    else { std::printf("cannot use %s\n", a.c_str()); return 2; }
  }
  options.gmFont = reinterpret_cast<const uint8_t*>(font.data());
  options.gmFontBytes = font.size();
  if (font.empty()) options.gmFontRead = tp::fontFileReader(TP_ENGINE_SOUNDS "/FluidR3Mono_GM.sf3");

  std::string bytes, error;
  tp::SongFile file;
  if (!readAll(argv[1], &bytes) || !tp::readSong(bytes, &file, &error)) {
    std::printf("cannot read %s: %s\n", argv[1], error.c_str());
    return 1;
  }
  tp::FitOptions fitOptions;
  fitOptions.gmFont = !font.empty() || options.gmFontRead;
  const tp::FitReport fit = tp::checkSong(file, fitOptions);
  for (const tp::FitIssue& issue : fit.issues) std::printf("fit: [%s] %s\n", issue.code.c_str(), issue.text.c_str());
  if (!fit.canRender) return 1;

  const auto t0 = std::chrono::steady_clock::now();
  double padsDone = 0;
  const auto progress = [&](double p) {
    if (p <= 0.2) padsDone = since(t0);
  };
  const tp::RenderResult r = tp::renderSong(file, options, argv[2], progress);
  const double total = since(t0);
  for (const std::string& w : r.warnings) std::printf("warning: %s\n", w.c_str());
  if (!r.ok) {
    std::printf("failed: %s\n", r.error.c_str());
    return 1;
  }
  const double seconds = static_cast<double>(r.musicalFrames) / r.sampleRate;
  std::printf("length: %lld frames, %.2f s, %.3f beats, %.2f bars of 4 at %.0f bpm%s\n",
              static_cast<long long>(r.musicalFrames), seconds, r.beats, seconds * r.bpm / 240, r.bpm,
              r.tempoChanges ? " (the tempo changes)" : "");
  std::printf("file: %lld frames, peak %.3f\n", static_cast<long long>(r.fileFrames), static_cast<double>(r.peak));
  std::printf("time: %.2f s (pads %.2f s), %.1f times faster than the song\n", total, padsDone, seconds / total);
  return 0;
}
