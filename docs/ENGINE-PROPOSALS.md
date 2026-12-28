# Two engine problems: what they are, and what I propose

**Built, 24 Dec 2026** (Matt's OK for all four): part 1 is `thunder-plus` PR #1000, part 2 is PR #999. See decision 59. What follows is the proposal as it was.

23 Dec 2026, read at engine `208d70a0`. Nothing here is built. Each has a step that cannot change Thunder Plus, and a step that
fixes Thunder Plus too and so needs Matt's OK. This app works around both today.

## 1. Held live notes stop one step early at the song's end

**What is heard.** A long bass, voice or acid note that should ring to the end of the song is let go one step before it
(a 16th at 4 lines a beat). In a looping clip that is a small dip just before the loop starts again.

**Why.** `native/core/src/render/render.cpp:162` lets go of the live voices at `seq_->time()` once the song is over. The
sequencer's time stops at the **start** of the last step, not its end. The page knows this: `walkSong` (index.html) counts the
end as the last step's start **plus its line**. The live host does the same thing as the render (`live_host.cpp`, `songEnded`).

**Who has it.** This app's rendered songs; Thunder Plus's native WAV export; and Thunder Plus's native apps when a song plays
once to its end.

**Proposal.**
- **1a, cannot change Thunder Plus.** A new field at the end of `thunder_render_opts`: `live_release_frame`. 0, or an older
  host, is today's behaviour. Otherwise held live voices are let go at that frame. This app passes the loop length it already
  measures, which is also right for swung and odd-length last steps. About 15 lines and a test.
- **1b, needs your OK.** The export and the live host let go at the end of the last step by themselves (its start plus its
  line). It changes the last 16th of songs that end on a held live note, towards what is written.

**I recommend 1a now, and 1b with the next batch of Thunder Plus native work.**

## 2. A kit with more than 16 voices is taken for "a kit slot per track"

**What is heard.** In a kit of more than 16 slots, a slot changed from One-shot to Held, or back, is treated as if it had not
been: a one-shot is cut when its note ends, or a held sound plays on.

**Why.** `native/android/app/src/main/cpp/pad_filler.cpp:94` and `:293` guess the "A kit slot per track" setting from the number
of voices, and with that setting on, which slots are held goes by position only (slot 08 and up). It is a setting of one
machine and not of the song, and kits of 17 to 128 slots are ordinary now (`ELECTRO` has 40).

**Who has it.** Thunder Plus's native desktop and Android apps: the pads they fill themselves, and the choke / held / release
of every pad the page sends them (`live_host.cpp`, `padTake`; `live_jni.cpp`, `nativePadTake`). Neither bundled song shows it,
because neither changes a slot's kind. This app avoids it by handing the filler one voice at a time.

**Proposal.**
- **2a, cannot change Thunder Plus.** `renderPads`, `renderOnePad` and `kitEntryOf` take the setting as an argument: *guess* (the
  default, as today), *on* or *off*. This app passes *off* and could drop its workaround.
- **2b, needs your OK.** The two shells stop guessing. They already receive the real setting with every song
  (`vars.vtrk`, read by `liveVarsVtrk`), so they keep the last one, pass it on, and fill the kit again when it changes. Before the
  first song arrives it counts as off, which is the page's default.

**I recommend 2a and 2b together,** since 2a alone fixes nothing anyone hears. It needs one test: a 20-slot kit with slot 09 set
to One-shot and slot 02 to Held, with the setting on and off.

# 3. A level per track: the engine already has it

25 Dec 2026, engine `6e4c0ec`. Read, not built or run. Line numbers may move (the app is being edited). `live` = `native/core/src/live/live_host.cpp`; `live.h` = `native/core/include/thunder/live.h`.

## 3.1 What is missing

**What is heard / seen.** One OUT meter for everything. No way to see which track is playing.

**Cause.** Not the engine. The live host reports levels with or without a song (`live:1978`, `2731`, `2386`: no song test).
The launcher never asks: it creates the engine without `THUNDER_LIVE_F_METERS` (`app/perform/live_pads.cpp:134`) and never
calls `thunder_live_poll`.

Two reports exist, and they measure different things:

| | `FXLVL` (`live.h:909`) | `METERS` (`thunder_live_meters_want`) |
|---|---|---|
| Point | out of each effect slot: after EQ, filter, delay, reverb; **before** fader, mute, crossfader, pan | after all of them and pan (`mix.cpp:420-424`, `310`) |
| Channels | stereo, the larger of L and R, capped at 8 | mono (L+R)/2: a hard-panned sound reads 6 dB low |
| Coverage | every sample; about 31 records a second per track at 48 kHz | the last 512 samples, at most 30 a second: about 1/3 of the audio |

(`mix.h:175` says the `METERS` point is "before its fader". The code at `mix.cpp:424` applies the fader first.)

## 3.2 Proposal: no engine change, use `FXLVL` slot 7

**Measure the peak before the fader, after the EQ.** A performer can then see a track playing while its fader is down, muted
or crossfaded away, and bring it in. Every launcher track already has eight slots, the last being `lverb` (`live_pads.cpp:166`),
so `lvl[7]` is the track's chain output. Short drum hits are not missed.

- **In `open()`** (`live_pads.cpp:134-177`): add the `F_METERS` flag; before `setPadRender`, call `thunder_live_meters_set` once
  with `kinds = THUNDER_LIVE_MK_FXLVL`, `fx_tracks = 0xffffffff`, `rate_hz = 0`. It must be here: it uses the command ring,
  whose one producer is the audio thread once rendering starts. If it fails, there are no track meters and nothing else changes.
- **On the UI thread** (`EnginePads::collect`, `live_pads.cpp:569`): `thunder_live_poll` until it returns 0; for each `FXLVL`
  record keep the largest `lvl[7]` per track. Expose `float takeTrackPeak(int track)`, like `HostCore::takePeak`.
- **No lock, nothing new on the audio side of the app.** The engine's own single-producer event ring crosses the threads.
- **Poll every UI turn.** At 32 sounding tracks it is about 1,000 records a second into a ring of 1,024. After a gap over
  0.25 s (app in the background), drain and throw away: a full ring keeps the oldest and drops the newest.

**Cost per block (128 frames), estimated, not measured.** The engine takes a peak after each of 8 slots: at most
32 x 8 x 256 = 65,536 float compares, about 25 million a second at 48 kHz. A track whose effects are asleep does no work and
posts nothing. The records are 56 bytes. Measure on the phone before merging.

## 3.3 Why Thunder Plus and its apps cannot change

- No engine file changes, so no golden can move. The submodule pin stays.
- In the launcher the watch only reads samples: `lvl_` is used to take peaks and time the post (`fx/fxhost.cpp:507, 525, 599`).
- The engine's `tests/test_live_meters2.cpp` states that audio is bit-equal with and without watching (its header; not run here).

## 3.4 Alternatives

- **`METERS`, no engine change.** One record for all tracks, so less traffic. But it is after the fader, mono and gappy.
- **No engine meters at all.** The launcher cannot measure it: it gets only the stereo sum. The most it could do is read the
  file's waveform at the playhead times the fader, which ignores EQ, filter, delay and reverb tails. Not recommended.
- **A new engine call, only if 3.2 costs too much on the phone:** `int thunder_live_track_peaks(thunder_live*, float out[32])`
  plus a switch `thunder_live_track_peaks_want(thunder_live*, int on)`, off by default. One stereo peak per track taken just
  before the fader in `Mixer::track` (a new tap, in the render path, read only), kept as relaxed atomics (max; the reader
  exchanges with 0). About 32 x 256 = 8,192 compares a block, no ring. It needs an engine PR, goldens and Matt's yes.

A fader-following level needs neither: the UI can multiply the pre-fader peak by `MixerState::trackGain(t)` (pan aside).

## 3.5 The launcher's side

- **Hold and decay**, as OUT does (`ui.cpp:1516-1519`): level = max(new, level x exp(-5 dt)); hold falls 0.35 a second.
  A track that posts nothing decays to zero by itself.
- **Drawing:** a bar about 3 points high inside the bottom of the VOL trough, after `drawFader` (`ui.cpp:2257`), on OUT's -48 dB
  scale, pink above the same hot point. Dimmed when the track is not heard (`!audible(t)` or gain 0). No number.
- **Phone:** draining a few dozen records a frame and drawing 2 small rectangles per visible strip should be negligible
  (not measured). The only cost worth measuring is the engine's peak scan above.

## 3.6 Tests

- `test_engine_pads`: a clip on track 3 with its fader at 0: peak 3 above zero, others zero; OUT silent.
- Same, muted and crossfaded out: still above zero. Stop the clip, wait past the tails: no new peaks.
- Same render with and without the watch: output bit-equal.
- 32 tracks playing, polled 60 times a second for 10 s: `evt_dropped` does not grow.
- `test_ui` / `render_ui`: the bar at silence, mid, hot and muted.
- On Matt's phone: CPU and underruns with 32 tracks, watch on and off (a debug switch, not a user control).

## 3.7 Size and what needs Matt's yes

- **PR 1, the launcher, about 80 lines:** subscribe, drain, `takeTrackPeak`, engine tests.
- **PR 2, the launcher, about 40 lines:** hold, decay, the bar, UI tests, a line in `DECISIONS.md`.
- **For Matt to decide:** pre-fader (recommended) or following the fader. Nothing here changes Thunder Plus, so nothing needs
  his OK for the engine. The new call in 3.4, or fixing the `mix.h:175` comment, would be an engine change to ask about.

## 3.8 Built and verified (28 Dec 2026, 3.2; decision 73)

**Matt chose the fader-following level** (the last line of 3.4), against 3.2's recommendation: the engine's peak is as in
3.2 and the window multiplies it by `MixerState::trackGain` where it draws. The watch can be switched while it plays, for
SET's SPEED TEST.

Built and run on a Linux build machine (2 cores), engine `6e4c0ec`, offline and on the null device. Not on a phone.

- **Slot 7 carries the level:** with the fader at 0 dB it equals the peak heard (0.250 for 0.250); it stays with the fader
  at 0, muted and crossfaded out; it follows the EQ and a reverb's tail.
- **The command ring:** after `open()` 33 of 256 places are taken (32 commits and the subscription), and
  `thunder_live_meters_set` returns OK.
- **The unpolled ring, before:** it filled with the engine's own records and dropped its first after 104 s (950 dropped in
  200 s), with no effect the app could see, since it reads none. Watched and not polled, 32 tracks drop after 1.0 s.
- **Watched and polled 60 times a second,** 32 tracks, 10 s: `evt_dropped` 0.
- **Output:** bit-equal with and without the watch (eight tracks, sends and a filter in use).
- **Cost,** 32 sounding tracks, 128 frames at 48 kHz, median of 14 runs each: flat knobs 854 us a block without, 915 us
  with (+62 us, +7.2%); EQ, filter and sends in use 881 and 953 us (+72 us, +8.2%). That is about 2.5% of the block's
  2,667 us. "Without" is no `F_METERS` and no subscription. The signal was noise. **The phone is still to be measured.**
