// See length.h. The engine's "song end" (render.h, thunder_render_song_end) is the START of the last step. The step's
// own length is not part of its interface, but a sequencer that loops shows it: it starts the song again exactly where
// the last step ends. So one sequencer that plays once counts the steps, and one that loops is stepped as often.
#include "length.h"

#include <cmath>
#include <memory>

#include "seq/seq.h"
#include "rt/json.h"
#include "thunder/render.h"

namespace tp {
namespace {

constexpr int64_t kMaxSteps = 20000000;   // as render_api.cpp's own walk

thunder::SeqOpts seqOpts(const thunder::Song& song, uint32_t seed, bool once) {
  thunder::SeqOpts so;   // the same as render_api.cpp gives the render's sequencer
  so.row = song.renderFrom;
  so.once = once;
  so.wake = true;        // a looping sequencer must still wake late tracks as a playing-once one does
  so.hasSeed = true;
  so.seed = seed;
  so.seedRand = true;
  return so;
}

// What the render is given too (render.cpp), so that both sequencers take the same turns.
thunder::SeqVars pageVars() {
  thunder::SeqVars vars;
  thunder::JsonDoc doc;
  if (doc.parse(thunder_default_vars_json())) vars.load(doc.root());
  return vars;
}

struct Walker {
  thunder::SeqVars vars;   // no voice per track: it is a setting of one machine, not of the song
  thunder::Seq seq;
  std::unique_ptr<thunder::SeqEvent[]> events{new thunder::SeqEvent[thunder::kSeqStepEvents]};
  std::unique_ptr<thunder::SeqStep> step{new thunder::SeqStep};

  Walker(const thunder::Song& song, uint32_t seed, bool once)
      : vars(pageVars()), seq(song, vars, thunder::SeqMode::Song, seqOpts(song, seed, once)) {}
  void next() { seq.step(events.get(), thunder::kSeqStepEvents, step.get()); }
  // Whether the last step read any row: END and a backward JMP stop the song before one plays.
  bool playedRow() const {
    for (const auto& pos : step->pos)
      if (pos.valid) return true;
    return false;
  }
};

bool cancelled(const std::atomic<bool>* cancel) { return cancel && cancel->load(); }

}  // namespace

bool measureSong(const thunder::Song& song, uint32_t seed, double maxSeconds, const std::atomic<bool>* cancel,
                 SongLength* out) {
  *out = SongLength();
  auto once = std::make_unique<Walker>(song, seed, true);
  int64_t steps = 0;
  while (once->seq.alive()) {
    if (once->seq.time() >= maxSeconds || steps >= kMaxSteps) {
      out->cut = true;
      break;
    }
    if (std::fabs(once->seq.bpm() - song.bpm) > 1e-9) out->tempoChanges = true;
    once->next();
    if ((++steps & 255) == 0 && cancelled(cancel)) return false;
  }
  out->seconds = once->seq.time();
  if (!out->cut && steps > 0 && once->playedRow()) {
    auto loop = std::make_unique<Walker>(song, seed, false);
    for (int64_t i = 0; i < steps; i++) {
      loop->next();
      if ((i & 255) == 0 && cancelled(cancel)) return false;
    }
    out->seconds = loop->seq.time();
  }
  if (out->seconds > maxSeconds) out->cut = true;
  if (out->cut) out->seconds = maxSeconds;
  return !cancelled(cancel);
}

void forEachNote(const thunder::Song& song, uint32_t seed, double maxSeconds, const std::function<void()>& check,
                 const std::function<void(const thunder::SeqEvent&)>& note) {
  thunder::SeqOpts opts = seqOpts(song, seed, true);
  opts.wake = false;   // exactly render_api.cpp's
  thunder::SeqVars vars = pageVars();
  thunder::Seq seq(song, vars, thunder::SeqMode::Song, opts);
  std::unique_ptr<thunder::SeqEvent[]> events{new thunder::SeqEvent[thunder::kSeqStepEvents]};
  auto step = std::make_unique<thunder::SeqStep>();
  for (int64_t steps = 0; seq.alive() && seq.time() <= maxSeconds && steps < kMaxSteps; steps++) {
    const int n = seq.step(events.get(), thunder::kSeqStepEvents, step.get());
    for (int i = 0; i < n; i++)
      if (events[static_cast<size_t>(i)].type == thunder::SEV_NOTE) note(events[static_cast<size_t>(i)]);
    if ((steps & 255) == 0) check();
  }
}

}  // namespace tp
