// Phase 6, P1: this build's engine has the track effects and ...pump, and they are heard. A song is rendered offline three
// times (no effect, one from the effects library, one from ...pump): what an engine built without them does is render all
// three the same, with no error, which is why this is a test and not an assumption.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "thunder/live.h"
#include "thunder/render.h"

namespace {
int failures = 0;
void check(bool ok, const char* what) {
  if (!ok) {
    std::printf("FAIL: %s\n", what);
    failures++;
  }
}

// Eight notes on one track, with `slot` (a track effect's JSON, or nothing) on it.
std::string song(const std::string& slot) {
  std::string s = "{\"v\":6,\"bpm\":120,\"lpb\":4,\"ntr\":8,\"song\":[[0]],\"chains\":[[[0,0]]],\"plen\":[8],";
  if (!slot.empty()) s += "\"tfx\":[[" + slot + "]],";
  s += "\"phrases\":[[";
  for (int i = 0; i < 8; i++) s += std::string(i ? "," : "") + "[60,-1,-1,-1,-1,0,-1,-1,-1,-1,-1,-1]";
  return s + "]]}";
}

std::vector<float> render(const std::string& json) {
  constexpr int64_t kFrames = 48000;
  std::vector<float> pad(12000);
  for (size_t i = 0; i < pad.size(); i++) pad[i] = 0.4f * (float)std::sin(0.03 * (double)i) * (1.0f - (float)i / (float)pad.size());

  thunder_render_opts opts = {};
  opts.size = sizeof opts;
  opts.sample_rate = 48000;
  opts.effects = 1;
  opts.use_frames = 1;
  opts.frames = kFrames;
  char err[256] = "";
  thunder_render* r = thunder_render_create((const uint8_t*)json.data(), json.size(), &opts, err, sizeof err);
  if (!r) {
    std::printf("create: %s\n", err);
    return {};
  }
  for (int p = 0; p < 64; p++) thunder_render_set_pad(r, p, pad.data(), nullptr, (int64_t)pad.size(), 48000);
  std::vector<float> left((size_t)kFrames), right((size_t)kFrames);
  int64_t got = 0;
  while (got < kFrames) {
    const int64_t n = thunder_render_read(r, left.data() + got, right.data() + got, (int)(kFrames - got));
    if (n <= 0) break;
    got += n;
  }
  thunder_render_free(r);
  left.resize((size_t)got);
  return left;
}

double rms(const std::vector<float>& a) {
  double sum = 0;
  for (float v : a) sum += (double)v * v;
  return a.empty() ? 0 : std::sqrt(sum / (double)a.size());
}
double difference(const std::vector<float>& a, const std::vector<float>& b) {
  std::vector<float> d(a.size() < b.size() ? a.size() : b.size());
  for (size_t i = 0; i < d.size(); i++) d[i] = a[i] - b[i];
  return rms(d);
}
}  // namespace

int main() {
  check((thunder_live_caps() & THUNDER_LIVE_CAP_EFFECTS) != 0, "the engine says it has the effects library");

  const std::vector<float> dry = render(song(""));
  const std::vector<float> again = render(song(""));
  const std::vector<float> effect = render(song("{\"type\":\"ladder\",\"on\":true,\"cut\":0,\"res\":0}"));
  const std::vector<float> pump = render(song("{\"type\":\"peq\",\"on\":true,\"pump\":{\"out_gain\":-12}}"));
  std::printf("rms: dry %.5f, ladder filter shut %.5f, ...pump EQ at -12 dB %.5f\n", rms(dry), rms(effect), rms(pump));

  check(dry.size() == 48000 && effect.size() == 48000 && pump.size() == 48000, "every render is as long as it was asked for");
  check(rms(dry) > 0.01, "the song is heard");
  check(difference(dry, again) == 0, "the same song renders the same twice");
  check(rms(effect) < 0.5 * rms(dry), "a shut filter takes most of the sound away");
  // the last half: the gain glides to its value at the start
  const std::vector<float> dryEnd(dry.begin() + (long)(dry.size() / 2), dry.end());
  const std::vector<float> pumpEnd(pump.begin() + (long)(pump.size() / 2), pump.end());
  const double db = 20 * std::log10(rms(pumpEnd) / rms(dryEnd));
  std::printf("...pump EQ, second half: %.2f dB\n", db);
  check(std::fabs(db + 12) < 0.5, "...pump's EQ takes off the 12 dB it was told to");

  std::printf(failures == 0 ? "PASS\n" : "%d FAILED\n", failures);
  return failures == 0 ? 0 : 1;
}
