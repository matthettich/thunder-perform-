// See render.h. The engine's offline renderer (thunder/render.h) makes the sound; this decides how long the clip is,
// hands the pads over and writes the file.
#include "render.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <new>

#include <vector>

#include "engine/sample_b64.h"
#include "length.h"
#include "pads.h"
#include "rt/json.h"
#include "song/song.h"
#include "thunder/render.h"
#include "wavfile.h"

namespace tp {
namespace {

constexpr double kTailSeconds = 8;      // as Thunder Plus's own export
constexpr double kQuietSeconds = 2;     // this much silence after the end and the tail is over
constexpr float kAudible = 1e-5f;       // -100 dB
constexpr int kBlock = 4096;
constexpr double kPadShare = 0.2, kAudioShare = 0.79;   // of the progress bar

const char* const kNoWrite = "The clip could not be written. Is the disk full, or the folder read-only?";

struct Stop {
  std::string why;   // empty: cancelled
};

struct Job {
  const SongFile& file;
  const RenderOptions& options;
  const std::function<void(double)>& progress;
  const std::atomic<bool>* cancel;
  PadCache* pads;
  RenderResult result;
  double done = 0;
  uint32_t stemSilence = 0;

  void check() const {
    if (cancel && cancel->load()) throw Stop{};
  }
  void report(double fraction) {
    done = std::max(done, std::min(1.0, fraction));
    if (progress) progress(done);
    check();
  }
};

struct FreeHandle {
  void operator()(thunder_render* r) const { thunder_render_free(r); }
};
using Handle = std::unique_ptr<thunder_render, FreeHandle>;

Handle openRender(Job& job, int64_t musical, int64_t frames) {
  const char* const vars = thunder_default_vars_json();   // so that LFOs, macros and scenes find the effects' controls
  thunder_render_opts opts = {};
  opts.size = sizeof opts;
  opts.sample_rate = job.options.sampleRate;
  opts.effects = opts.master_chain = opts.chains = opts.has_seed = 1;
  opts.pdc_mode = 1;
  opts.stem_silence = job.stemSilence;
  opts.seed = job.options.seed;
  opts.use_frames = 1;
  opts.frames = frames;
  opts.live_release_frame = musical;   // a held live note rings to the end of the loop, whatever the last step's length
  opts.vars_json = reinterpret_cast<const uint8_t*>(vars);
  opts.vars_bytes = std::strlen(vars);
  const std::string& song = job.file.renderSong;
  const auto* bytes = reinterpret_cast<const uint8_t*>(song.data());
  char error[256] = "";
  Handle handle(thunder_render_create(bytes, song.size(), &opts, error, sizeof error));
  if (!handle && std::string(error).rfind("chains", 0) == 0) {
    opts.chains = 0;
    handle.reset(thunder_render_create(bytes, song.size(), &opts, error, sizeof error));
    if (handle) job.result.warnings.push_back("The song's chains patch could not be set up. It plays without it.");
  }
  if (!handle) {
    const bool big = song.size() > THUNDER_RENDER_MAX_SONG_BYTES;
    throw Stop{big ? "The song is too big to render." : "The song could not be set up for rendering."};
  }
  return handle;
}

// The song's own impulse responses, for the Convolution reverbs of its tracks, its master and its chains (decision 57).
void setImpulses(const SongFile& file, thunder_render* handle, std::vector<std::string>* warnings) {
  thunder::JsonDoc doc;
  if (file.song.find("\"irs\"") == std::string::npos || !doc.parse(file.song)) return;
  const thunder::Json irs = doc.root().arr("irs");
  for (int k = 0; k < 4; k++) {
    const thunder::Json ir = irs.at(static_cast<size_t>(k));
    thunder::SavedSample left, right;
    const char* bad = thunder::saved_sample_read(ir.get("L"), left);
    if (!bad) bad = thunder::saved_sample_read(ir.get("R"), right);
    if (!bad && left.l.empty()) {
      if (ir.get("L").str("ref").empty()) continue;   // an empty slot
      bad = "only named in the file";
    }
    const double said = ir.num("sr", 48000);   // the page's rule: the entry's own rate, held to this range
    const double rate = std::isfinite(said) && said != 0 ? std::min(192000.0, std::max(8000.0, std::trunc(said))) : 48000.0;
    const size_t frames = right.l.empty() ? left.l.size() : std::min(left.l.size(), right.l.size());
    if (bad || thunder_render_set_ir(handle, k, left.l.data(), right.l.empty() ? nullptr : right.l.data(),
                                     static_cast<int64_t>(frames), rate) != THUNDER_RENDER_OK)
      warnings->push_back("Song IR " + std::to_string(k + 1) + " could not be read. Its reverb plays the dry sound.");
  }
}

// Reads the render block by block: the loop goes to the file, what comes after it is kept (at most 8 s).
void renderAudio(Job& job, thunder_render* handle, int64_t musical, int64_t total, WavPart* out,
                 std::vector<float>* tail) {
  std::vector<float> left(kBlock), right(kBlock), both(2 * kBlock);
  const auto quiet = static_cast<int64_t>(kQuietSeconds * job.options.sampleRate);
  int64_t at = 0, heard = 0;
  bool broken = false;
  while (at < total) {
    const int64_t n = thunder_render_read(handle, left.data(), right.data(), std::min<int64_t>(kBlock, total - at));
    if (n <= 0) throw Stop{"The render stopped early. There may not be enough memory."};
    for (int64_t i = 0; i < n; i++) {
      float l = left[static_cast<size_t>(i)], r = right[static_cast<size_t>(i)];
      if (!std::isfinite(l) || !std::isfinite(r)) l = r = 0, broken = true;
      both[static_cast<size_t>(2 * i)] = l;
      both[static_cast<size_t>(2 * i + 1)] = r;
      if (std::fabs(l) > kAudible || std::fabs(r) > kAudible) heard = at + i + 1;
    }
    const int64_t inLoop = std::max<int64_t>(0, std::min(n, musical - at));
    if (inLoop > 0 && !out->append(both.data(), inLoop)) throw Stop{kNoWrite};
    tail->insert(tail->end(), both.begin() + 2 * inLoop, both.begin() + 2 * n);
    at += n;
    job.report(kPadShare + kAudioShare * static_cast<double>(at) / static_cast<double>(total));
    if (at < musical + quiet || at - heard < quiet) continue;
    thunder_render_stats stats = {};
    stats.size = sizeof stats;
    thunder_render_stats_get(handle, &stats);
    if (stats.song_over && stats.voices_active == 0) break;
  }
  if (broken) job.result.warnings.push_back("Part of the sound came out broken and was replaced with silence.");
  tail->resize(static_cast<size_t>(2 * std::max<int64_t>(0, heard - musical)));
}

// The tail added onto the start of the loop; one longer than the loop goes round again.
std::vector<float> folded(const std::vector<float>& tail, int64_t musical) {
  const size_t loop = static_cast<size_t>(musical) * 2;
  std::vector<float> start(std::min(tail.size(), loop), 0.0f);
  for (size_t i = 0; i < tail.size(); i++) start[i % loop] += tail[i];
  return start;
}

void addStats(thunder_render* handle, std::vector<std::string>* warnings) {
  thunder_render_stats s = {};
  s.size = sizeof s;
  if (thunder_render_stats_get(handle, &s) != THUNDER_RENDER_OK) return;
  const auto say = [warnings](uint64_t n, const char* what) {
    if (n > 0) warnings->push_back(std::to_string(n) + " " + what);
  };
  say(static_cast<uint64_t>(s.notes_no_pad), "notes are on a pad with no sound and are silent.");
  say(static_cast<uint64_t>(s.notes_var_missing), "notes with MUT or GEN are silent.");
  say(static_cast<uint64_t>(s.notes_unshaped), "notes of sliced or synced instruments play without their changes.");
  say(static_cast<uint64_t>(s.notes_shaped_rev), "reversed notes with other changes are silent.");
  say(static_cast<uint64_t>(std::max(0, s.notes_live - s.notes_live_played)), "live instrument notes are silent.");
  say(static_cast<uint64_t>(std::max(0, s.notes_sf - s.notes_sf_played)), "SoundFont notes are silent.");
  say(s.live_failed, "live instruments stopped working part way through.");
  say(s.live_queue_dropped, "live instrument events were dropped.");
  say(uint64_t(s.voices_refused) + s.voice_track_full + s.sf_voices_refused + s.sf_voice_track_full,
      "notes were dropped because too many were sounding at once.");
  say(s.seq_dropped, "events were dropped because one step held too many.");
  say(s.seq_chop_skipped, "notes of sliced or synced instruments play without their slicing.");
  say(s.seq_chop_no_hits, "notes of sliced instruments are cut evenly instead of at the hits.");
  say(static_cast<uint64_t>(std::max(0, s.notes_stretched)), "notes of synced instruments play without their stretch.");
  say(static_cast<uint64_t>(s.stretch_refused), "time-stretched sounds could not be made.");
  say(s.chains_refused, "parts of the chains patch could not be set up.");
  say(s.chains_events_dropped, "changes to the chains patch were dropped.");
  say(s.chains_failed_blocks, "short gaps were left where the chains patch failed.");
}

void run(Job& job, const std::string& outPath) {
  const int rate = job.options.sampleRate;
  if (rate < 8000 || rate > 192000) throw Stop{"That sample rate is not supported."};
  if (!(job.options.maxSeconds > 0)) throw Stop{"The length limit must be above zero."};
  job.check();
  WavPart out;
  if (!out.open(outPath, rate)) throw Stop{kNoWrite};

  auto song = std::make_unique<thunder::Song>();
  const std::string& json = job.file.renderSong;
  if (!song->load(json.data(), json.size(), nullptr)) throw Stop{"The song could not be read."};
  SongLength length;
  if (!measureSong(*song, job.options.seed, std::min(job.options.maxSeconds, 1200.0), job.cancel, &length))
    throw Stop{};
  const int64_t musical = std::llround(length.seconds * rate);
  if (musical <= 0) throw Stop{"This song has nothing to play from its start row."};
  const int64_t total = musical + (length.cut ? 0 : static_cast<int64_t>(kTailSeconds * rate));

  RenderResult& result = job.result;
  result.sampleRate = rate;
  result.musicalFrames = musical;
  result.bpm = song->bpm;
  result.tempoChanges = length.tempoChanges;
  result.cut = length.cut;
  if (!length.cut && !length.tempoChanges) result.beats = static_cast<double>(musical) / rate * song->bpm / 60;
  if (length.cut) result.warnings.push_back("The song is longer than the limit and was cut, so it may not loop well.");

  const Handle handle = openRender(job, musical, total);
  setImpulses(job.file, handle.get(), &result.warnings);
  job.report(0);
  const auto tick = [&job](double fraction) { job.report(kPadShare * fraction); };
  fillPads(handle.get(), job.file, *song, job.options, tick, &result.warnings, job.pads);
  job.report(kPadShare);

  std::vector<float> tail;
  renderAudio(job, handle.get(), musical, total, &out, &tail);
  addStats(handle.get(), &result.warnings);
  if (!job.options.foldTail && !tail.empty() && !out.append(tail.data(), static_cast<int64_t>(tail.size() / 2)))
    throw Stop{kNoWrite};
  result.fileFrames = musical + (job.options.foldTail ? 0 : static_cast<int64_t>(tail.size() / 2));
  const std::vector<float> start = job.options.foldTail ? folded(tail, musical) : std::vector<float>();
  if (!out.finish(start, &result.peak)) throw Stop{kNoWrite};
  job.report(0.995);
  if (!out.commit()) throw Stop{kNoWrite};
  result.ok = true;
}

}  // namespace

RenderResult renderSong(const SongFile& file, const RenderOptions& options, const std::string& outPath,
                        const std::function<void(double)>& progress, const std::atomic<bool>* cancel, PadCache* pads,
                        uint32_t stemSilence) {
  Job job{file, options, progress, cancel, pads, RenderResult()};
  job.stemSilence = stemSilence;
  try {
    try {
      run(job, outPath);
    } catch (const Stop& stop) {
      job.result.cancelled = stop.why.empty();
      job.result.error = stop.why;
    } catch (const std::bad_alloc&) {
      job.result.error = "There is not enough memory to render this song.";
    } catch (...) {
      job.result.error = "The song could not be rendered.";
    }
    if (job.result.ok && progress) progress(1.0);
  } catch (...) {   // the callback threw after the file was in place: the render stands
  }
  return job.result;
}

}  // namespace tp
