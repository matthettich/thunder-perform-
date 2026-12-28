// See stemrender.h. The renders are render.h's own, so a pass is exactly the plain render of a song with some mutes.
#include "stemrender.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <new>
#include <system_error>

#include "json.h"
#include "mix/mix.h"
#include "pad_filler.h"
#include "rt/json.h"
#include "song/song.h"

namespace tp {
namespace {

namespace fs = std::filesystem;

constexpr int kWavHeader = 44;
constexpr int64_t kBlock = 4096;
constexpr float kSilent = 1e-5f;    // -100 dB, as render.cpp's kAudible
constexpr double kRenderShare = 0.98;

const char* const kNoWrite = "The stems could not be written. Is the disk full, or the folder read-only?";

struct Stop {
  std::string why;   // empty: cancelled
};

// A render's file (wavfile.cpp: a 44-byte header, then stereo float).
struct FloatWav {
  std::ifstream file;
  int64_t frames = 0;
  uint32_t rate = 0;
  bool open(const std::string& path) {
    std::error_code failed;
    const uintmax_t size = fs::file_size(path, failed);
    file.open(path, std::ios::binary);
    unsigned char h[kWavHeader];
    if (failed || size < kWavHeader || !file.read(reinterpret_cast<char*>(h), kWavHeader)) return false;
    std::memcpy(&rate, h + 24, 4);
    frames = static_cast<int64_t>((size - kWavHeader) / 8);
    return std::memcmp(h, "RIFF", 4) == 0 && h[20] == 3 && h[22] == 2;
  }
  void rewind() {
    file.clear();
    file.seekg(kWavHeader);
  }
  // `n` frames, silence past the end.
  bool read(float* out, int64_t n, int64_t at) {
    const int64_t have = std::max<int64_t>(0, std::min(n, frames - at));
    std::fill(out + 2 * have, out + 2 * n, 0.0f);
    if (have > 0) file.read(reinterpret_cast<char*>(out), static_cast<std::streamsize>(have * 8));
    return static_cast<bool>(file);
  }
};

// Calls `use` with the next block of a - b (b null: a), `frames` long in all.
template <class Use>
void forDifference(FloatWav& a, FloatWav* b, int64_t frames, const Use& use) {
  std::vector<float> x(2 * kBlock), y(2 * kBlock);
  a.rewind();
  if (b) b->rewind();
  for (int64_t at = 0; at < frames; at += kBlock) {
    const int64_t n = std::min(kBlock, frames - at);
    if (!a.read(x.data(), n, at) || (b && !b->read(y.data(), n, at))) throw Stop{"A pass of the stem render could not be read."};
    if (b)
      for (int64_t i = 0; i < 2 * n; i++) x[static_cast<size_t>(i)] -= y[static_cast<size_t>(i)];
    use(x.data(), n);
  }
}

// a - b as 16-bit, its scale taken from its peak, so it never clips and a quiet stem keeps its bits.
void writeLayer(FloatWav& a, FloatWav* b, int64_t frames, const std::string& path, session::StemLayer* layer) {
  float peak = 0;
  forDifference(a, b, frames, [&peak](const float* v, int64_t n) {
    for (int64_t i = 0; i < 2 * n; i++) peak = std::max(peak, std::fabs(v[i]));
  });
  layer->silent = !(peak >= kSilent);
  layer->scale = layer->silent ? 0.0 : static_cast<double>(peak) * 32768.0 / 32767.0;
  layer->file = path;

  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  const auto data = static_cast<uint32_t>(frames * 4);
  unsigned char h[kWavHeader];
  const auto le = [&h](int at, uint32_t v, int bytes) {
    for (int i = 0; i < bytes; i++) h[at + i] = static_cast<unsigned char>(v >> (8 * i));
  };
  std::memcpy(h, "RIFF", 4);
  le(4, 36 + data, 4);
  std::memcpy(h + 8, "WAVEfmt ", 8);
  le(16, 16, 4);
  le(20, 1, 2);
  le(22, 2, 2);
  le(24, a.rate, 4);
  le(28, a.rate * 4, 4);
  le(32, 4, 2);
  le(34, 16, 2);
  std::memcpy(h + 36, "data", 4);
  le(40, data, 4);
  out.write(reinterpret_cast<const char*>(h), kWavHeader);
  std::vector<int16_t> samples(2 * kBlock);
  const float to = layer->silent ? 0.0f : 32767.0f / peak;
  forDifference(a, b, frames, [&](const float* v, int64_t n) {
    for (int64_t i = 0; i < 2 * n; i++)
      samples[static_cast<size_t>(i)] = static_cast<int16_t>(std::lround(std::max(-32767.0f, std::min(32767.0f, v[i] * to))));
    out.write(reinterpret_cast<const char*>(samples.data()), static_cast<std::streamsize>(n * 4));
  });
  out.close();
  if (!out) throw Stop{kNoWrite};
}

}  // namespace

bool silenceTracks(const SongFile& file, uint32_t mask, SongFile* out) {
  auto song = std::make_unique<thunder::Song>();
  if (!song->load(file.renderSong.data(), file.renderSong.size(), nullptr)) return false;
  uint32_t mute = 0, solo = 0;
  for (int t = 0; t < thunder::kSongNT; t++) {
    if (song->mix[t].mute) mute |= 1u << t;
    if (song->mix[t].solo) solo |= 1u << t;
  }
  // With a solo, who is heard depends on who else is soloed and on the buses: write down who is heard now.
  const uint32_t heard = solo ? thunder::mix_audible(thunder::bus_plan(song->chainPatch, song->chainOn), mute, solo) : ~mute;

  const std::string_view text = file.renderSong, member = tpa::extractMember(text, "mix");
  json::Value mix = json::Value::arrayOf();
  if (!member.empty()) {
    json::Value found;
    if (!json::parse(std::string(member), &found)) return false;
    if (found.isArray()) mix = std::move(found);
  }
  if (mix.array.size() < static_cast<size_t>(thunder::kSongNT)) mix.array.resize(thunder::kSongNT);
  for (int t = 0; t < thunder::kSongNT; t++) {
    json::Value& one = mix.array[static_cast<size_t>(t)];
    const bool quiet = (mask >> t & 1u) || !(heard >> t & 1u);
    if (!solo && !(mask >> t & 1u)) continue;   // as it was
    if (!one.isObject()) one = json::Value::objectOf();   // the engine reads such an entry as the defaults
    one.set("mute", json::Value::of(quiet));
    one.set("solo", json::Value::of(false));
  }
  const std::string written = json::write(mix);
  *out = file;
  if (!member.empty()) {
    out->renderSong.replace(static_cast<size_t>(member.data() - text.data()), member.size(), written);
  } else {
    const size_t brace = out->renderSong.find('{');
    if (brace == std::string::npos) return false;
    const bool more = out->renderSong.find_first_not_of(" \t\r\n", brace + 1) != out->renderSong.find('}', brace + 1);
    out->renderSong.insert(brace + 1, "\"mix\":" + written + (more ? "," : ""));
  }
  return true;
}

StemResult renderStems(const SongFile& file, const RenderOptions& options, const std::vector<session::StemGroup>& groups,
                       const std::string& plainWav, const std::string& prefix,
                       const std::function<void(double)>& progress, const std::atomic<bool>* cancel) {
  StemResult result;
  std::vector<std::string> made;   // what to remove when it does not come to the end
  const std::string passes[2] = {prefix + ".pass0.wav", prefix + ".pass1.wav"};
  const auto drop = [](const std::string& path) {
    std::error_code ignored;
    fs::remove(path, ignored);
  };
  try {
    if (groups.empty() || !session::validStemGroups(groups)) throw Stop{"Those stem groups cannot be used."};
    std::vector<session::StemGroup> order = groups;
    std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.id < b.id; });

    FloatWav wav[2];
    FloatWav plain;
    if (!plain.open(plainWav) || plain.frames < 1) throw Stop{"The song's own render could not be read."};
    const int64_t frames = plain.frames;
    const std::shared_ptr<PadCache> pads = makePadCache();
    FloatWav* before = &plain;
    const bool effect = order.front().kind == session::StemGroup::Kind::Effect;
    uint32_t silent = 0, silentGroups = 0;   // tracks muted, or STEM groups the engine silences
    const size_t count = order.size();
    for (size_t n = 0; n < count; n++) {
      if (cancel && cancel->load()) throw Stop{};
      SongFile quieter;
      if (effect) {
        silentGroups |= 1u << (order[n].id - 1);
      } else {
        silent |= order[n].tracks;
        if (!silenceTracks(file, silent, &quieter)) throw Stop{"The song's mixer could not be read."};
      }
      const int at = static_cast<int>(n & 1);
      wav[at] = FloatWav();   // closed, so that the file may be written again
      const auto part = [&](double p) {
        if (progress) progress(kRenderShare * (static_cast<double>(n) + p) / static_cast<double>(count));
      };
      const auto t0 = std::chrono::steady_clock::now();
      const RenderResult r = renderSong(effect ? file : quieter, options, passes[at], part, cancel, pads.get(), silentGroups);
      result.passSeconds.push_back(std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
      if (!r.ok) throw Stop{r.cancelled ? std::string() : r.error};
      if (!wav[at].open(passes[at])) throw Stop{"A pass of the stem render could not be read."};
      session::StemLayer layer;
      layer.id = order[n].id;
      made.push_back(prefix + ".s" + std::to_string(layer.id) + ".wav");
      writeLayer(*before, &wav[at], frames, made.back(), &layer);
      result.layers.push_back(std::move(layer));
      before = &wav[at];
    }
    session::StemLayer rest;
    made.push_back(prefix + ".rest.wav");
    writeLayer(*before, nullptr, frames, made.back(), &rest);
    result.layers.push_back(std::move(rest));
    result.ok = true;
  } catch (const Stop& stop) {
    result.cancelled = stop.why.empty();
    result.error = stop.why;
  } catch (const std::bad_alloc&) {
    result.error = "There is not enough memory to render the stems.";
  } catch (...) {
    result.error = "The stems could not be rendered.";
  }
  drop(passes[0]);
  drop(passes[1]);
  if (!result.ok) {
    for (const std::string& p : made) drop(p);
    result.layers.clear();
  } else if (progress) {
    try {
      progress(1.0);
    } catch (...) {
    }
  }
  return result;
}

}  // namespace tp
