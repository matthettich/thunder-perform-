// The phase 1 launch scheduler, driven the way the audio callback will drive it: a TimePoint in, the exact frames
// the launches and stops land on out. No engine, no window, no finger — the grid's presses and the engine's `at`
// frames both sit on either side of this code.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <string>
#include <vector>

#include "launcher.h"
#include "session.h"
#include "transport.h"

// The audio callback may not allocate (docs/ARCHITECTURE.md), so advance() must not either. Counting every operator
// new in the process is the blunt way to hold it to that: the test at the end queues a trigger and a held repeat, so
// launches, re-triggers and a one-shot's end all run, and measures the count across the blocks.
static long g_allocations = 0;

void* operator new(std::size_t n) {
  g_allocations++;
  void* p = std::malloc(n ? n : 1);
  if (!p) throw std::bad_alloc();
  return p;
}
void* operator new[](std::size_t n) { return operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace {

int failures = 0;

void check(bool ok, const std::string& what) {
  std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
  if (!ok) failures++;
}

bool near(double a, double b, double eps = 1e-9) { return std::fabs(a - b) <= eps; }

using EventKind = tp::session::Launcher::EventKind;
using tp::session::Launcher;
using tp::session::LaunchMode;
using tp::session::Quantize;
using tp::session::Set;
using tp::session::TimePoint;

struct Rig {
  Set set;
  Launcher launcher;
  TimePoint t;

  Rig() {
    set.reset();
    set.bpm = 120.0;
    set.quantize = Quantize::Bar1;
    t.sampleRate = 48000;
    t.bpm = 120.0;
    t.nudge = 1.0;
    t.playing = true;
    t.frame = 0;
    t.beat = 0.0;
  }

  void ready() { launcher.setSet(set); }

  // One callback's worth: ask the launcher, then move the clock like the audio thread would. The test copies the
  // events out of the launcher's buffer, as the host will once it has handed them to the engine.
  std::vector<Launcher::Event> block(int frames = 128) {
    const int count = launcher.advance(t, frames);
    std::vector<Launcher::Event> events(launcher.events(), launcher.events() + count);
    t.frame += frames;
    t.beat += (double)frames / (t.sampleRate * 60.0 / (t.bpm * t.nudge));
    return events;
  }

  // Run to `frames` (exclusive), one callback at a time.
  std::vector<Launcher::Event> runTo(int64_t frames, int blockFrames = 128) {
    std::vector<Launcher::Event> all;
    while (t.frame < frames) {
      const int n = (int)std::min<int64_t>(blockFrames, frames - t.frame);
      for (auto& e : block(n)) all.push_back(e);
    }
    return all;
  }

  void seek(int64_t frame) {
    t.frame = frame;
    t.beat = (double)frame / (t.sampleRate * 60.0 / (t.bpm * t.nudge));
  }
};

bool anyAt(const std::vector<Launcher::Event>& events, int64_t frame, EventKind kind, int track, int clip) {
  for (const auto& e : events)
    if (e.frame == frame && e.kind == kind && e.track == track && (clip < 0 || e.clip == clip)) return true;
  return false;
}

}  // namespace

int main() {
  Set base;
  base.reset();
  base.bpm = 120.0;
  base.quantize = Quantize::Bar1;

  tp::session::Clip a;
  a.name = "A";
  a.frames = 96000;   // 2 s at 48 kHz
  a.rate = 48000;
  const int ca = base.addClip(0, 0, a);

  tp::session::Clip b;
  b.name = "B";
  b.frames = 72000;
  b.rate = 48000;
  b.legato = true;
  const int cb = base.addClip(0, 1, b);

  tp::session::Clip c;
  c.name = "C";
  c.frames = 48000;
  const int cc = base.addClip(1, 0, c);

  tp::session::Clip d;
  d.name = "D";
  d.frames = 192000;
  d.mode = LaunchMode::Toggle;
  const int cd = base.addClip(2, 0, d);

  tp::session::Clip e;
  e.name = "E";
  e.frames = 96000;
  e.mode = LaunchMode::Gate;
  const int ce = base.addClip(3, 0, e);

  tp::session::Clip f;
  f.name = "F";
  f.frames = 96000;
  f.mode = LaunchMode::Repeat;
  f.quantize = Quantize::Quarter;
  const int cf = base.addClip(4, 0, f);

  tp::session::Clip g;
  g.name = "G";
  g.frames = 48000;
  g.quantize = Quantize::None;
  const int cg = base.addClip(5, 0, g);

  base.setStopCell(6, 0);
  base.setStopCell(1, 1);

  // ---- a press exactly on the line lands now
  {
    Rig r;
    r.set = base;
    r.ready();
    const int64_t at = r.launcher.requestLaunch(0, 0, r.t);
    check(at == 0, "a press on the bar line is due at once");
    const auto events = r.block(128);
    check(events.size() == 1 && events[0].kind == EventKind::Launch && events[0].frame == 0 &&
              events[0].clip == ca,
          "the launch is reported at frame 0");
    check(r.launcher.playing(0) && r.launcher.playingClip(0) == ca, "the track plays the clip");
  }

  // ---- half a beat into the bar waits for the next bar, to the frame
  {
    Rig r;
    r.set = base;
    r.ready();
    r.seek(12000);   // beat 0.5 at 120 BPM
    const int64_t at = r.launcher.requestLaunch(0, 1, r.t);
    check(at == 96000, "a press at beat 0.5 is due on the next bar: frame 96000");
    const auto events = r.runTo(12000 + 84000);   // stop exactly at the boundary
    check(events.empty(), "nothing lands before the boundary");
    check(r.launcher.queued(0), "the launch is still queued");
    const auto after = r.block(128);
    check(after.size() == 1 && after[0].frame == 96000 && after[0].clip == cb, "it lands exactly on frame 96000");
    check(r.launcher.playingClip(0) == cb, "the track now plays B");
  }

  // ---- a per-clip override (1/4) and the tight grid at a tempo that does not divide
  {
    Rig r;
    r.set = base;
    r.ready();
    r.seek(12000);
    // G is on track 5, scene 0; its quantize is none, so it is due at once.
    check(r.launcher.requestLaunch(5, 0, r.t) == 12000, "quantize none is due at the current frame");
    const auto ev = r.block(128);
    check(ev.size() == 1 && ev[0].frame == 12000, "and it is reported there");
  }
  {
    Rig r;
    r.set = base;
    r.set.bpm = 131.0;
    r.t.bpm = 131.0;
    tp::session::Clip h;
    h.name = "H";
    h.frames = 48000;
    h.quantize = Quantize::Sixteenth;
    const int ch = r.set.addClip(7, 7, h);
    r.ready();
    const double fpb = 48000.0 * 60.0 / 131.0;
    r.t.beat = 0.1;
    r.t.frame = (int64_t)std::llround(0.1 * fpb);
    const int64_t at = r.launcher.requestLaunch(7, 7, r.t);
    check(at == r.t.frame + (int64_t)std::llround(0.15 * fpb), "a 1/16 at 131 BPM is due on the 0.25 beat line");
    const auto ev = r.runTo(at + 256);
    check(!ev.empty() && ev[0].clip == ch && ev[0].frame == at, "the 1/16 lands on exactly the frame it was due");
  }

  // ---- a bar line at a tempo that does not divide the sample rate, in small blocks
  {
    Rig r;
    r.set = base;
    r.set.bpm = 137.0;
    r.t.bpm = 137.0;
    r.ready();
    const double fpb = 48000.0 * 60.0 / 137.0;
    r.t.beat = 3.0 + 1.0 / 3.0;   // a third of a beat into bar 1
    r.t.frame = (int64_t)std::llround((3.0 + 1.0 / 3.0) * fpb);
    const int64_t at = r.launcher.requestLaunch(0, 0, r.t);
    check(at == (int64_t)std::llround(4.0 * fpb), "a bar at 137 BPM is due on the frame of beat 4");
    const auto ev = r.runTo(at + 512);
    check(ev.size() == 1 && ev[0].frame == at, "and it lands on that exact frame");
  }

  // ---- decision 23: a clip with the loop flag on restarts at its own length, through the loop boundary
  {
    Rig r;
    r.set = base;
    tp::session::Clip looped;
    looped.name = "L";
    looped.frames = 50000;   // 2.5 beats at 120 BPM: an unwarped loop, so its end lands off the bar line
    const int cl = r.set.addClip(6, 3, looped);
    r.ready();
    r.launcher.requestLaunch(6, 3, r.t);
    std::vector<Launcher::Event> ev = r.block(128);
    check(ev.size() == 1 && ev[0].kind == EventKind::Launch && ev[0].frame == 0 && ev[0].clip == cl,
          "a loop's first pass is a Launch, at 0");
    check(!r.launcher.queued(6), "a running loop is not reported as a queued press");
    for (const auto& e : r.runTo(150000 + 256)) ev.push_back(e);
    check(anyAt(ev, 50000, EventKind::Retrigger, 6, cl) && anyAt(ev, 100000, EventKind::Retrigger, 6, cl) &&
              anyAt(ev, 150000, EventKind::Retrigger, 6, cl),
          "it restarts at its own length exactly (50000, 100000, 150000), not on the 96000 bar line");
    bool stopped = false;
    for (const auto& x : ev)
      if (x.kind == EventKind::Stop && x.track == 6) stopped = true;
    check(!stopped, "a loop reports no stop at its end");
    check(r.launcher.playingSince(6) == 150000 && r.launcher.playingClip(6) == cl,
          "the last restart restarts the clip on the track");
  }

  // ---- the restart is the clip's own frames, so a tempo change before it does not move it
  {
    Rig r;
    r.set = base;
    tp::session::Clip looped;
    looped.name = "L";
    looped.frames = 96000;   // 2 s at 48 kHz: a whole bar at 120 BPM, two at 60
    const int cl = r.set.addClip(6, 4, looped);
    r.ready();
    r.launcher.requestLaunch(6, 4, r.t);
    r.runTo(48000);   // beat 2
    r.t.bpm = 60.0;   // half the tempo before the loop's end
    const auto ev = r.runTo(96000 + 256);
    check(anyAt(ev, 96000, EventKind::Retrigger, 6, cl), "at 60 BPM the loop still restarts at frame 96000");
  }

  // ---- a loop goes on while another change waits for its line: a one-bar loop, with a stop four bars away
  {
    Rig r;
    r.set.quantize = Quantize::Bar4;
    tp::session::Clip bar;
    bar.frames = 96000;   // one bar at 120 BPM
    const int c1 = r.set.addClip(0, 0, bar);
    tp::session::Clip next = bar;
    const int c2 = r.set.addClip(0, 1, next);
    r.ready();
    r.launcher.requestLaunch(0, 0, r.t);
    r.runTo(48000);
    r.launcher.requestLaunch(0, 1, r.t);   // queued for bar 5
    auto ev = r.runTo(384000 + 128);
    check(anyAt(ev, 96000, EventKind::Retrigger, 0, c1) && anyAt(ev, 192000, EventKind::Retrigger, 0, c1) &&
              anyAt(ev, 288000, EventKind::Retrigger, 0, c1),
          "a loop keeps restarting while the next clip waits for its line");
    check(anyAt(ev, 384000, EventKind::Launch, 0, c2) && !anyAt(ev, 384000, EventKind::Retrigger, 0, c1),
          "and on that line the new clip takes over, with no restart of the old one");
    r.launcher.requestStop(0, r.t);
    ev = r.runTo(768000 + 128);
    check(anyAt(ev, 672000, EventKind::Retrigger, 0, c2) && anyAt(ev, 768000, EventKind::Stop, 0, -1),
          "and it loops up to a queued stop as well");
  }

  // ---- legato after legato: the third clip takes the real position, not the time since the second one's launch
  {
    Rig r;
    r.set.quantize = Quantize::Quarter;
    tp::session::Clip lg;
    lg.frames = 192000;
    lg.legato = true;
    r.set.addClip(0, 0, lg);
    r.set.addClip(0, 1, lg);
    const int third = r.set.addClip(0, 2, lg);
    r.ready();
    r.launcher.requestLaunch(0, 0, r.t);
    r.runTo(20000);
    r.launcher.requestLaunch(0, 1, r.t);   // lands at 24000, 24000 in
    r.runTo(70000);
    r.launcher.requestLaunch(0, 2, r.t);   // lands at 72000
    auto ev = r.runTo(192000 + 128);
    bool position = false;
    for (const auto& e : ev) position |= e.kind == EventKind::Launch && e.clip == third && e.frame == 72000 && e.offset == 72000;
    check(position, "a chain of legato launches keeps the position (72000 frames in at frame 72000)");
    check(anyAt(ev, 192000, EventKind::Retrigger, 0, third), "and the loop still closes where the first clip's would have");
  }

  // ---- an edit while it plays: what sounds goes on, a new clip can be launched at once, a removed track stops
  {
    Rig r;
    r.set.reset(3, 2);
    r.set.quantize = Quantize::None;
    tp::session::Clip bar;
    bar.frames = 96000;
    const int c1 = r.set.addClip(0, 0, bar);
    const int c3 = r.set.addClip(2, 0, bar);
    r.ready();
    r.launcher.requestLaunch(0, 0, r.t);
    r.launcher.requestLaunch(2, 0, r.t);
    r.runTo(48000);
    Set edited = r.launcher.set();
    const int fresh = edited.addClip(1, 1, bar);
    r.launcher.updateSet(edited);
    check(r.launcher.requestLaunch(1, 1, r.t) >= 0, "a clip added by an edit can be pressed before the next block");
    auto ev = r.runTo(96000 + 128);
    check(anyAt(ev, 48000, EventKind::Launch, 1, fresh), "and it launches");
    check(anyAt(ev, 96000, EventKind::Retrigger, 0, c1) && anyAt(ev, 96000, EventKind::Retrigger, 2, c3),
          "while the clips that were playing loop on");
    edited = r.launcher.set();
    edited.clip(c1)->loop = false;
    r.launcher.updateSet(edited);
    ev = r.runTo(192000 + 128);
    check(anyAt(ev, 192000, EventKind::Stop, 0, -1), "a clip whose loop is turned off plays to its end and stops");
    Set fewer = r.launcher.set();
    fewer.tracks.resize(2);
    fewer.cells.resize(4);   // tracks x scenes, a row per track
    const int64_t at = r.t.frame;
    r.launcher.updateSet(fewer);
    ev = r.runTo(at + 1024);
    check(anyAt(ev, at, EventKind::Stop, 2, -1), "a playing track that the edit removed is stopped");
  }

  // ---- a finger that lands while the callback is between reading the clock and draining: its press is stamped one block
  // ahead of the block that takes it, and that must not look like a restarted transport (which drops every queue)
  {
    Rig r;
    tp::session::Clip bar;
    bar.frames = 96000;
    const int c0 = r.set.addClip(0, 0, bar);
    const int c1 = r.set.addClip(1, 0, bar);
    r.ready();
    r.runTo(48000);
    r.launcher.requestLaunch(0, 0, r.t);
    r.block();
    TimePoint ahead = r.t;
    ahead.frame += 128;
    ahead.beat += 128.0 / 24000.0;
    r.launcher.requestLaunch(1, 0, ahead);
    auto ev = r.runTo(96000 + 128);
    check(anyAt(ev, 96000, EventKind::Launch, 0, c0), "a press from inside the callback's own window leaves the other queues alone");
    check(anyAt(ev, 96000, EventKind::Launch, 1, c1), "and lands on its own line");
  }

  // ---- a clip that follows the set's tempo: a 4-beat loop recorded at 90 BPM, in a 120 BPM set
  {
    Rig r;
    tp::session::Clip loop;
    loop.frames = 128000;   // 4 beats at 90 BPM, 48 kHz
    loop.bpm = 90.0;
    loop.sync = true;
    const int c = r.set.addClip(0, 0, loop);
    r.ready();
    check(loop.beats() == 4.0, "its length is 4 beats");
    r.launcher.requestLaunch(0, 0, r.t);
    auto ev = r.runTo(192000 + 128);
    auto rateAt = [&](int64_t frame, EventKind kind) {
      for (const auto& e : ev) if (e.frame == frame && e.kind == kind && e.clip == c) return e.rate;
      return 0.0;
    };
    check(near(rateAt(0, EventKind::Launch), 120.0 / 90.0), "it is launched at 120 / 90 of its speed");
    check(near(rateAt(96000, EventKind::Retrigger), 120.0 / 90.0) && near(rateAt(192000, EventKind::Retrigger), 120.0 / 90.0),
          "and restarts on every bar line, not at its own length");

    // half way through its third pass the tempo drops to 60: the loop goes on from its middle, slower
    r.runTo(240000);
    const double half = r.t.beat;
    r.t.bpm = 60.0;
    const int64_t change = r.t.frame;
    ev = r.runTo(change + 96000 + 128);
    bool went = false;
    for (const auto& e : ev) went |= e.kind == EventKind::Resync && e.frame == change && std::llabs(e.offset - 64000) < 8 && near(e.rate, 60.0 / 90.0);
    check(near(half, 10.0, 1e-6) && went, "a tempo change moves its speed at once, from the place it is at");
    check(near(rateAt(change + 96000, EventKind::Retrigger), 60.0 / 90.0), "and its next restart is still on the bar line");

    // a dragged slider: many changes, few restarts of the sound
    int resyncs = 0;
    for (int i = 0; i < 100; i++) {
      r.t.bpm = 60.0 + i * 0.5;
      for (const auto& e : r.block()) resyncs += e.kind == EventKind::Resync ? 1 : 0;
    }
    check(resyncs >= 3 && resyncs <= 7, "a dragged tempo changes its speed a few times, not every block (" + std::to_string(resyncs) + ")");
  }

  // ---- it stays on the grid: a 7-beat loop at an awkward tempo, a thousand bars on
  {
    Rig r;
    r.t.bpm = 133.7;
    tp::session::Clip loop;
    loop.bpm = 97.3;
    loop.frames = (int64_t)std::llround(7.0 * 60.0 / 97.3 * 44100.0);
    loop.rate = 44100;
    loop.sync = true;
    r.set.addClip(0, 0, loop);
    r.ready();
    r.launcher.requestLaunch(0, 0, r.t);
    const double fpb = 48000.0 * 60.0 / 133.7;
    int64_t worst = 0;
    int passes = 0;
    for (const auto& e : r.runTo((int64_t)(4000.0 * fpb), 512)) {
      worst = std::max<int64_t>(worst, std::llabs(e.frame - std::llround(7.0 * passes * fpb)));
      passes++;
    }
    check(passes >= 571 && worst <= 1, "571 passes of a 7-beat loop are each on their beat within a frame (" + std::to_string(worst) + ")");
  }

  // ---- SYNC pressed while the clip plays: it goes on from the same place in the file
  {
    Rig r;
    tp::session::Clip loop;
    loop.frames = 128000;
    loop.bpm = 90.0;
    const int c = r.set.addClip(0, 0, loop);
    r.ready();
    r.launcher.requestLaunch(0, 0, r.t);
    r.runTo(32000);   // a quarter of the file: one of its beats
    Set edited = r.launcher.set();
    edited.clip(c)->sync = true;
    r.launcher.updateSet(edited);
    auto ev = r.runTo(32000 + 72000 + 128);
    bool went = false;
    for (const auto& e : ev) went |= e.kind == EventKind::Resync && e.frame == 32000 && std::llabs(e.offset - 32000) < 8;
    check(went, "SYNC while it plays keeps the place in the file");
    check(anyAt(ev, 32000 + 72000, EventKind::Retrigger, 0, c), "and the three beats left take three beats of the set");
  }

  // ---- the clip's part of the file is moved while it plays: it goes on from the same place in the file
  {
    Rig r;
    tp::session::Clip loop;
    loop.frames = 200000;
    loop.bpm = 120.0;   // a beat is 24000 frames
    loop.sync = true;
    loop.setRegion(4000, 100000);   // four beats
    const int c = r.set.addClip(0, 0, loop);
    r.ready();
    check(loop.beats() == 4.0 && loop.lengthFrames(48000) == 96000, "a clip is as long as its part of the file");
    r.launcher.requestLaunch(0, 0, r.t);
    r.runTo(48000);   // at file frame 52000
    Set edited = r.launcher.set();
    edited.clip(c)->setRegion(28000, 76000);   // two beats, a beat later
    r.launcher.updateSet(edited);
    auto ev = r.runTo(72000 + 128);
    bool went = false;
    for (const auto& e : ev) went |= e.kind == EventKind::Resync && e.frame == 48000 && std::llabs(e.offset - 24000) < 8;
    check(went, "moving the start and end keeps the place in the file (24000 into the new part)");
    check(anyAt(ev, 72000, EventKind::Retrigger, 0, c), "and it loops at the new end");
    tp::session::Clip odd;
    odd.frames = 1000;
    odd.setRegion(990, 995);
    check(odd.start >= 0 && odd.regionFrames() >= tp::session::Clip::kMinRegion && odd.regionEnd() <= 1000, "a part is kept inside the file");
  }

  // ---- STOP: nothing is heard, so nothing is shown playing and the next PLAY starts empty
  {
    Rig r;
    tp::session::Clip bar;
    bar.frames = 96000;
    r.set.addClip(0, 0, bar);
    r.ready();
    r.launcher.requestLaunch(0, 0, r.t);
    r.runTo(10000);
    check(r.launcher.playing(0) && r.launcher.playingOrigin(0) == 0, "the clip plays from its first sample");
    r.t.playing = false;
    r.block();
    check(!r.launcher.playing(0), "after STOP the grid shows nothing playing");
    r.t.playing = true;
    r.t.beat = 0.0;
    auto ev = r.runTo(r.t.frame + 200000);
    check(ev.empty(), "and PLAY does not bring the old clip back by itself");
  }

  // ---- loop off: the clip plays once and reports its Stop at its end
  {
    Rig r;
    r.set = base;
    tp::session::Clip once;
    once.name = "O";
    once.frames = 96000;
    once.loop = false;
    const int co = r.set.addClip(7, 2, once);
    r.ready();
    r.launcher.requestLaunch(7, 2, r.t);
    const auto ev = r.runTo(96000 + 128);
    check(anyAt(ev, 0, EventKind::Launch, 7, co), "a one-shot clip launched at 0");
    check(anyAt(ev, 96000, EventKind::Stop, 7, -1), "loop off stopped it at its 2 s end");
    check(!r.launcher.playing(7), "the track is silent after the one-shot");
  }

  // ---- the stop button lands on the boundary
  {
    Rig r;
    r.set = base;
    r.ready();
    r.launcher.requestLaunch(0, 0, r.t);
    r.runTo(48000);   // beat 2
    const int64_t at = r.launcher.requestStop(0, r.t);
    check(at == 96000, "a stop at beat 2 is due on bar 2");
    const auto ev = r.runTo(96000 + 128);
    int stops = 0;
    for (const auto& x : ev)
      if (x.kind == EventKind::Stop && x.track == 0) stops++;
    check(stops == 1 && anyAt(ev, 96000, EventKind::Stop, 0, -1), "exactly one stop, at 96000");
  }

  // ---- a scene launches its row, including a stop slot
  {
    Rig r;
    r.set = base;
    r.ready();
    std::vector<int64_t> frames;
    r.launcher.requestScene(0, r.t, &frames);
    const auto ev = r.block(128);
    check(anyAt(ev, 0, EventKind::Launch, 0, ca) && anyAt(ev, 0, EventKind::Launch, 1, cc),
          "the scene launched tracks 0 and 1 at once");
    check(anyAt(ev, 0, EventKind::Stop, 6, -1), "the scene's stop slot stopped track 6");
    check(frames.size() == 8 && frames[0] == 0 && frames[6] == 0, "the estimates cover every track");
  }

  // ---- legato takes over the position
  {
    Rig r;
    r.set = base;
    r.ready();
    r.launcher.requestLaunch(0, 0, r.t);
    r.runTo(48000);   // A has played 48000 frames (beat 2)
    const int64_t at = r.launcher.requestLaunch(0, 1, r.t);
    check(at == 96000, "B is queued for the next bar");
    const auto ev = r.runTo(96000 + 128);
    check(anyAt(ev, 96000, EventKind::Launch, 0, cb), "B launched on the bar");
    bool offsetOk = false;
    for (const auto& x : ev)
      if (x.kind == EventKind::Launch && x.clip == cb && x.frame == 96000) offsetOk = x.offset == 24000;
    check(offsetOk, "legato starts B 24000 frames in (the position A had reached)");
    check(r.launcher.playingSince(0) == 96000, "the playing track's start is the launch frame");
  }

  // ---- toggle: the second press is the stop
  {
    Rig r;
    r.set = base;
    r.ready();
    r.launcher.requestLaunch(2, 0, r.t);
    r.runTo(48000);
    const int64_t at = r.launcher.requestLaunch(2, 0, r.t);
    check(at == 96000, "the second toggle press queues a stop on the bar");
    const auto ev = r.runTo(96000 + 128);
    check(anyAt(ev, 96000, EventKind::Stop, 2, -1), "the toggle stopped on the bar");
    check(!r.launcher.playing(2), "the track is silent");
  }

  // ---- gate: a release before the line cancels the launch
  {
    Rig r;
    r.set = base;
    r.ready();
    r.seek(12000);   // beat 0.5; the gate's launch is due at bar 2
    check(r.launcher.requestLaunch(3, 0, r.t) == 96000, "the gate is queued for the bar");
    r.runTo(24000);   // beat 1
    r.launcher.release(3, r.t);
    check(!r.launcher.queued(3), "the release cancelled the queued gate");
    const auto ev = r.runTo(100000);
    check(ev.empty(), "a cancelled gate never sounds");
  }

  // ---- gate: a release while it plays stops it on the next boundary
  {
    Rig r;
    r.set = base;
    r.ready();
    r.launcher.requestLaunch(3, 0, r.t);
    r.runTo(48000);   // beat 2
    r.launcher.release(3, r.t);
    const auto ev = r.runTo(96000 + 128);
    check(anyAt(ev, 96000, EventKind::Stop, 3, -1), "the released gate stopped on the bar");
    check(!r.launcher.playing(3), "the gate's track is silent");
  }

  // ---- repeat: re-triggers on its grid while held, and the release stops it
  {
    Rig r;
    r.set = base;
    r.ready();
    r.launcher.requestLaunch(4, 0, r.t);
    const auto ev = r.runTo(72000 + 128);
    int launches = 0;
    int retriggers = 0;
    for (const auto& x : ev) {
      if (x.track != 4) continue;
      if (x.kind == EventKind::Launch) launches++;
      if (x.kind == EventKind::Retrigger) retriggers++;
    }
    check(launches == 1 && anyAt(ev, 0, EventKind::Launch, 4, cf), "a repeat's first launch is a Launch, at 0");
    check(retriggers == 3 && anyAt(ev, 24000, EventKind::Retrigger, 4, cf) &&
              anyAt(ev, 48000, EventKind::Retrigger, 4, cf) && anyAt(ev, 72000, EventKind::Retrigger, 4, cf),
          "and its later re-triggers are Retrigger events, every beat while held");
    check(r.launcher.playingSince(4) == 72000 && r.launcher.playingClip(4) == cf,
          "a re-trigger restarts the clip on the track");
    r.launcher.release(4, r.t);   // just past beat 3
    const auto stopped = r.runTo(96000 + 128);
    check(anyAt(stopped, 96000, EventKind::Stop, 4, -1), "the release stopped it on the next bar");
    check(!anyAt(stopped, 96000, EventKind::Launch, 4, cf) && !anyAt(stopped, 96000, EventKind::Retrigger, 4, cf),
          "no re-trigger after the release");
  }

  // ---- repeat: a release before the first launch lands cancels it too
  {
    Rig r;
    r.set = base;
    r.ready();
    r.seek(12000);   // beat 0.5; the repeat's own 1/4 grid puts it on beat 1 (frame 24000)
    check(r.launcher.requestLaunch(4, 0, r.t) == 24000, "the repeat is queued for beat 1");
    r.launcher.release(4, r.t);   // still before the line, and nothing is playing yet
    check(!r.launcher.queued(4), "the release cancelled the queued repeat");
    const auto ev = r.runTo(96000 + 128);
    check(ev.empty(), "a repeat cancelled before its first launch never sounds");
    check(!r.launcher.playing(4), "the repeat's track stays silent");
  }

  // ---- a scene launch has no finger to hold a repeat: its grid re-triggers never, so its own length governs
  {
    Rig r;
    r.set = base;
    r.ready();
    r.launcher.requestScene(0, r.t, nullptr);
    const auto ev = r.runTo(96000 + 128);   // F is 2 s (96000 frames) and on a 1/4 grid
    int launches = 0;
    int retriggers = 0;
    for (const auto& x : ev) {
      if (x.track != 4) continue;
      if (x.kind == EventKind::Launch) launches++;
      if (x.kind == EventKind::Retrigger) retriggers++;
    }
    check(launches == 1, "a scene-launched repeat launched once, and its grid re-triggered it never");
    check(retriggers == 1 && anyAt(ev, 96000, EventKind::Retrigger, 4, cf),
          "its loop flag still restarts it at its own 2 s length");
    check(r.launcher.playing(4) && !r.launcher.queued(4), "it is still playing, and not queued");
  }

  // ---- a tempo change moves the frame, not the musical boundary
  {
    Rig r;
    r.set = base;
    r.ready();
    r.seek(12000);   // beat 0.5
    check(r.launcher.requestLaunch(0, 1, r.t) == 96000, "queued for bar 2 at 120 BPM");
    r.t.bpm = 60.0;   // half the tempo before the boundary
    const auto ev = r.runTo(200000);
    check(anyAt(ev, 180000, EventKind::Launch, 0, cb), "at 60 BPM the same bar line is frame 180000");
  }

  // ---- queued presses: the latest press wins the track
  {
    Rig r;
    r.set = base;
    r.ready();
    r.seek(12000);
    r.launcher.requestLaunch(0, 0, r.t);
    r.seek(24000);
    r.launcher.requestLaunch(0, 1, r.t);
    const auto ev = r.runTo(96000 + 128);
    int launches = 0;
    for (const auto& x : ev)
      if (x.kind == EventKind::Launch && x.track == 0) launches++;
    check(launches == 1 && anyAt(ev, 96000, EventKind::Launch, 0, cb), "only the later press launched");
  }

  // ---- a restart is a new musical grid: old presses do not leak into it
  {
    Rig r;
    r.set = base;
    r.ready();
    r.seek(12000);
    r.launcher.requestLaunch(0, 1, r.t);
    check(r.launcher.queued(0), "a press is queued on the old grid");
    r.t.frame += 48000;
    r.t.beat = 0.0;   // the transport restarted
    const auto ev = r.block(128);
    check(ev.empty() && !r.launcher.queued(0), "a restart drops the old grid's queued press");
  }

  // ---- an empty slot is an error, not a silent no-op
  {
    Rig r;
    r.set = base;
    r.ready();
    std::string error;
    check(r.launcher.requestLaunch(7, 7, r.t, &error) == -1 && !error.empty(), "an empty slot returns an error");
    check(r.launcher.requestLaunch(99, 0, r.t, &error) == -1, "a track outside the set returns an error");
  }

  // ---- a stop cell is a stop, not an empty slot: requestLaunch says which
  {
    Rig r;
    r.set = base;
    r.ready();
    std::string error;
    check(r.launcher.requestLaunch(6, 0, r.t, &error) == -1, "requestLaunch refuses a stop cell");
    check(error.find("stop") != std::string::npos, "and says it is a stop, not an empty slot: " + error);
    check(r.launcher.requestStop(6, r.t) >= 0, "requestStop is the call that slot wants");
  }

  // ---- the Phase 1 review's findings (docs/REVIEW-PHASE-1.md), each of which failed before its fix
  {
    const auto grid = [](LaunchMode mode, Quantize q, int64_t frames, bool loop) {
      Rig r;
      r.set.reset(1, 3);
      r.set.quantize = q;
      for (int i = 0; i < 3; i++) {
        tp::session::Clip c;
        c.name = "c";
        c.frames = frames;
        c.mode = mode;
        c.loop = loop;
        r.set.addClip(0, i, c);
      }
      return r.set;
    };
    const auto run = [](Rig& r, int blocks) {
      std::vector<Launcher::Event> all;
      for (int i = 0; i < blocks; i++)
        for (const Launcher::Event& e : r.block(256)) all.push_back(e);
      return all;
    };
    const auto stopFor = [&](Rig& r, int blocks) {   // as the transport does: the frames go on, the beat stands still
      r.t.playing = false;
      for (int i = 0; i < blocks; i++) {
        const double beat = r.t.beat;
        r.block(256);
        r.t.beat = beat;
      }
    };
    const auto start = [](Rig& r) { r.t.playing = true; r.t.beat = 0.0; };
    {
      Rig r;
      r.set = grid(LaunchMode::Trigger, Quantize::None, 96000, true);
      r.ready();
      run(r, 400);
      stopFor(r, 10);
      start(r);
      r.launcher.requestLaunch(0, 0, r.t);
      const auto ev = run(r, 2);
      check(ev.size() == 1 && ev[0].kind == EventKind::Launch && r.launcher.playing(0), "the first press after a STOP plays");
    }
    {
      Rig r;
      r.set = grid(LaunchMode::Trigger, Quantize::Bar1, 96000, true);
      r.ready();
      run(r, 400);
      stopFor(r, 10);
      r.launcher.requestLaunch(0, 0, r.t);
      stopFor(r, 5);
      check(r.launcher.queued(0), "a press while it stands still waits");
      start(r);
      const int64_t at = r.t.frame;
      const auto ev = run(r, 2);
      check(ev.size() == 1 && ev[0].frame == at, "and is the first thing PLAY starts");
    }
    {
      Rig r;
      r.set = grid(LaunchMode::Gate, Quantize::Bar1, 96000, true);
      r.ready();
      r.launcher.requestLaunch(0, 0, r.t);
      run(r, 20);
      r.launcher.release(0, r.t, 0);
      run(r, 10);
      r.launcher.requestLaunch(0, 0, r.t);
      run(r, 10);
      r.launcher.release(0, r.t, 0);
      run(r, 800);
      check(!r.launcher.playing(0), "a gate tapped twice before its line does not stick");
    }
    {
      Rig r;
      r.set = grid(LaunchMode::Gate, Quantize::Bar1, 96000, true);
      r.ready();
      r.launcher.requestLaunch(0, 0, r.t);
      run(r, 20);
      r.launcher.requestLaunch(0, 1, r.t);
      run(r, 10);
      r.launcher.release(0, r.t, 0);
      run(r, 800);
      check(r.launcher.playingClip(0) == 1, "a gate held on another pad of the track is not let go by the first one's finger");
      r.launcher.release(0, r.t, 1);
      run(r, 800);
      check(!r.launcher.playing(0), "and by its own it is");
    }
    {
      Rig r;
      r.set = grid(LaunchMode::Trigger, Quantize::None, 200, false);
      r.ready();
      run(r, 1);
      r.launcher.requestLaunch(0, 0, r.t);
      const int64_t at = r.t.frame;
      const auto ev = run(r, 20);
      check(ev.size() == 2 && ev[1].kind == EventKind::Stop && ev[1].frame == at + 200 && !r.launcher.playing(0), "a click shorter than a block ends");
    }
  }

  // ---- beat repeat: held from beat 1.3 to 3.6 on a synced 4-beat loop recorded at 90 BPM (32000 frames a beat)
  {
    Rig r;
    r.set.reset(1, 2);
    tp::session::Clip c;
    c.name = "loop";
    c.loop = true;
    c.sync = true;
    c.bpm = 90.0;
    c.frames = 4 * 32000;
    r.set.addClip(0, 0, c);
    r.set.addClip(0, 1, c);
    r.ready();
    r.launcher.requestLaunch(0, 0, r.t);
    std::vector<Launcher::Event> all;
    auto to = [&](double beat) {
      while (r.t.beat < beat - 1e-9)
        for (const Launcher::Event& e : r.block(240)) all.push_back(e);
    };
    to(1.3);
    r.launcher.setRepeat(0, 0.5);
    all.clear();
    to(3.6);
    // the step the finger came down in is 1.0 .. 1.5: heard once already, then again on 1.5, 2.0, 2.5, 3.0, 3.5
    bool grid = all.size() == 5;
    for (size_t i = 0; i < all.size() && grid; i++)
      grid = all[i].frame == 36000 + (int64_t)i * 12000 && all[i].offset == 32000 && near(all[i].rate, 120.0 / 90.0) && all[i].kind == EventKind::Resync;
    check(grid, "a held repeat plays the 1/8 the finger came down in again on every 1/8 (" + std::to_string(all.size()) + ")");
    r.launcher.setRepeat(0, 0.125);
    all.clear();
    to(3.8);
    check(all.size() == 2 && all[0].frame == 87000 && all[1].frame == 90000 && all[0].offset == 32000, "a shorter step takes over on its next line, on the same part");
    all.clear();
    to(5.0);   // past the loop's own end at beat 4
    bool silentLoop = !all.empty();
    for (const Launcher::Event& e : all) silentLoop = silentLoop && e.kind == EventKind::Resync && e.offset == 32000;
    check(silentLoop, "the loop goes round in silence under it");
    r.launcher.setRepeat(0, 0.0);
    all.clear();
    to(5.2);
    check(all.size() == 1 && all[0].frame == 120000 && all[0].offset == 32000, "letting go brings the clip back where it would have been (beat 5 is its beat 1)");
    all.clear();
    to(8.1);
    check(all.size() == 1 && all[0].kind == EventKind::Retrigger && all[0].frame == 192000, "and its next restart is on time");

    // let go before the first repeat: nothing was heard, so nothing is moved
    to(9.1);
    r.launcher.setRepeat(0, 1.0);
    all.clear();
    to(9.6);
    r.launcher.setRepeat(0, 0.0);
    to(10.2);
    check(all.empty(), "a repeat let go before its first line changes nothing");

    // a clip launched under a held repeat is taken from its start; a stop ends the sound and nothing comes back
    r.launcher.setRepeat(0, 0.25);
    r.launcher.requestLaunch(0, 1, r.t);   // lands on beat 12
    to(11.99);
    all.clear();
    to(12.6);
    check(all.size() == 3 && all[0].kind == EventKind::Launch && all[0].frame == 288000 && all[1].frame == 294000 && all[1].offset == 0 && all[2].frame == 300000,
          "a clip launched under it repeats from its own start (" + std::to_string(all.size()) + ")");
    r.launcher.requestStop(0, r.t);
    to(16.0);
    all.clear();
    to(18.0);
    check(all.size() == 1 && all[0].kind == EventKind::Stop, "a stop under a held repeat is a stop");
    r.launcher.setRepeat(0, 0.0);

    // a tempo change under it: the lines move with the beat and the speed follows
    r.launcher.requestLaunch(0, 0, r.t);   // beat 20
    to(20.6);
    r.launcher.setRepeat(0, 0.5);
    to(21.2);
    r.t.bpm = 100.0;
    all.clear();
    const double b0 = r.t.beat;
    const int64_t f0 = r.t.frame;
    for (int i = 0; i < 300; i++) {
      const int n = r.launcher.advance(r.t, 240);
      for (int k = 0; k < n; k++) all.push_back(r.launcher.events()[k]);
      r.t.frame += 240;
      r.t.beat += 240.0 / 28800.0;
    }
    bool moved = all.size() >= 4;
    for (size_t i = 0; i < all.size() && moved; i++) {
      const double beat = b0 + (double)(all[i].frame - f0) / 28800.0;
      moved = std::fabs(beat - (21.5 + 0.5 * (double)i)) < 1e-4 && near(all[i].rate, 100.0 / 90.0) && all[i].offset == 16000;
    }
    check(moved, "a tempo change under a held repeat keeps it on the grid (" + std::to_string(all.size()) + ")");
  }

  // ---- beat repeat on a one-shot that does not follow the tempo: it ends when it would have
  {
    Rig r;
    r.set.reset(1, 1);
    tp::session::Clip c;
    c.name = "hit";
    c.loop = false;
    c.frames = 60000;   // 2.5 beats
    r.set.addClip(0, 0, c);
    r.ready();
    r.launcher.requestLaunch(0, 0, r.t);
    r.launcher.setRepeat(0, 1.0);
    std::vector<Launcher::Event> all;
    for (int i = 0; i < 400; i++)
      for (const Launcher::Event& e : r.block(240)) all.push_back(e);
    check(all.size() == 4 && all[1].frame == 24000 && all[1].offset == 0 && all[2].frame == 48000 && all[3].kind == EventKind::Stop && all[3].frame == 60000,
          "a one-shot under a repeat still ends on time (" + std::to_string(all.size()) + ")");
  }

  // ---- advance() allocates nothing: it is the call the audio callback makes every block
  {
    Rig r;
    r.set = base;
    r.ready();
    r.launcher.requestLaunch(0, 0, r.t);   // A loops: a launch, then a restart at its 2 s length
    r.launcher.requestLaunch(4, 0, r.t);   // a repeat: a launch, then a re-trigger every beat while held
    const long before = g_allocations;
    for (int b = 0; b < 800; b++) {   // ~4.3 s, past A's 2 s end and its first restart
      r.launcher.advance(r.t, 128);
      r.t.frame += 128;
      r.t.beat += 128.0 / 24000.0;
    }
    const long allocated = g_allocations - before;
    check(allocated == 0, "advance() allocates nothing across 800 blocks");
  }

  std::printf("\n%s (%d failures)\n", failures ? "FAILED" : "PASS", failures);
  return failures ? 1 : 0;
}
