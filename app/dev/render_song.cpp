// A developer tool: renders a Thunder Plus project to a WAV and says what the fit check found, how long it took and
// what came out. `thunder_perform_song in.thunder out.wav [--max=SECONDS] [--font=FILE] [--no-fold]`
// Without --font it takes the General MIDI font of the engine submodule.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

#include "cache.h"
#include "fit.h"
#include "render.h"
#include "songfile.h"
#include "stemrender.h"
#include "tracks.h"
#include "audiofile.h"

namespace {

bool readAll(const std::string& path, std::string* out) {
  std::ifstream f(path, std::ios::binary);
  out->assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  return f.good() || f.eof();
}

// "1-4,5-8": a group for each part, its tracks numbered from 1 as the page shows them.
bool parseStems(const std::string& text, std::vector<tp::session::StemGroup>* out) {
  for (size_t at = 0; at <= text.size();) {
    const size_t comma = std::min(text.find(',', at), text.size());
    int from = 0, to = 0;
    char dash = 0, extra = 0;
    const int got = std::sscanf(text.substr(at, comma - at).c_str(), "%d%c%d%c", &from, &dash, &to, &extra);
    if (got == 1) to = from;
    else if (got != 3 || dash != '-') return false;
    if (from < 1 || to > 32 || to < from) return false;
    tp::session::StemGroup g;
    g.id = static_cast<int>(out->size()) + 1;
    for (int t = from; t <= to; t++) g.tracks |= 1u << (t - 1);
    out->push_back(g);
    at = comma + 1;
  }
  return tp::session::validStemGroups(*out);
}

// The layers added up, against the plain render: the largest and the RMS difference, in dB of full scale.
bool sumError(const std::string& plain, const std::vector<tp::session::StemLayer>& layers, double* peakDb, double* rmsDb) {
  std::vector<float> left, right;
  tp::session::AudioFileInfo info;
  std::string why, file;
  // The plain render is read here: the session's reader holds float samples to -1 .. 1, and a render may pass that.
  if (!readAll(plain, &file) || file.size() < 44) return false;
  std::vector<double> l((file.size() - 44) / 8), r(l.size());
  for (size_t i = 0; i < l.size(); i++) {
    float two[2];
    std::memcpy(two, file.data() + 44 + 8 * i, 8);
    l[i] = two[0], r[i] = two[1];
  }
  for (const tp::session::StemLayer& layer : layers) {
    if (!tp::session::readAudioSamples(layer.file, &left, &right, &info, &why) || left.size() != l.size() ||
        right.size() != l.size())
      return false;
    for (size_t i = 0; i < l.size(); i++) l[i] -= left[i] * layer.scale, r[i] -= right[i] * layer.scale;
  }
  double peak = 0, square = 0;
  for (const auto* side : {&l, &r})
    for (double v : *side) peak = std::max(peak, std::fabs(v)), square += v * v;
  *peakDb = 20 * std::log10(peak + 1e-30);
  *rmsDb = 10 * std::log10(square / (2.0 * static_cast<double>(l.size())) + 1e-30);
  return true;
}

double since(std::chrono::steady_clock::time_point t) {
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::printf("usage: %s in.thunder out.wav [--max=SECONDS] [--font=FILE] [--no-fold] [--stems=song|1-4,5-8]\n", argv[0]);
    return 2;
  }
  tp::RenderOptions options;
  std::string font;
  std::vector<tp::session::StemGroup> groups;
  bool songStems = false;
  for (int i = 3; i < argc; i++) {
    const std::string a = argv[i];
    if (a.rfind("--max=", 0) == 0) options.maxSeconds = std::atof(a.c_str() + 6);
    else if (a.rfind("--font=", 0) == 0 && readAll(a.substr(7), &font)) {}
    else if (a == "--no-fold") options.foldTail = false;
    else if (a == "--stems=song") songStems = true;
    else if (a.rfind("--stems=", 0) == 0 && parseStems(a.substr(8), &groups)) {}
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
  if (songStems) {
    tp::SongStems own;
    if (!tp::readSongStems(file, &own) || own.groups.empty()) {
      std::printf("this song has no STEM groups\n");
      return 1;
    }
    groups = own.groups;
    for (const tp::session::StemGroup& g : groups) std::printf("stem group %d: %s\n", g.id, g.name.c_str());
    if (own.inner) std::printf("group %d is inside the bus of group %d: give it the lower number\n", own.inner, own.outer);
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
  if (groups.empty()) return 0;

  // Beside the output: out.wav.s1.wav .. and out.wav.rest.wav.
  const auto t1 = std::chrono::steady_clock::now();
  const tp::StemResult stems = tp::renderStems(file, options, groups, argv[2], argv[2]);
  if (!stems.ok) {
    std::printf("stems failed: %s\n", stems.error.c_str());
    return 1;
  }
  std::printf("stems: %.2f s, passes", since(t1));
  for (double s : stems.passSeconds) std::printf(" %.2f", s);
  std::printf(" s\n");
  for (const tp::session::StemLayer& l : stems.layers)
    std::printf("  %s peak %.4f%s\n", l.file.c_str(), l.scale * 32767 / 32768, l.silent ? " (silent)" : "");
  double peakDb = 0, rmsDb = 0;
  if (!sumError(argv[2], stems.layers, &peakDb, &rmsDb)) {
    std::printf("the sum could not be checked\n");
    return 1;
  }
  std::printf("sum of stems minus the song: peak %.1f dBFS, RMS %.1f dBFS\n", peakDb, rmsDb);
  return 0;
}
