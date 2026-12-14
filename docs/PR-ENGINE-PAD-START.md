# PR for `thunder-plus/native`: the scheduled pad start (decision 19)

The work is one commit on **`feature/live-pad-start`** in `thunder-plus/` (the submodule). The patch is
in [`docs/patches/0001-live-a-scheduled-pad-start.patch`](patches/0001-live-a-scheduled-pad-start.patch): the submodule's
remote wants a token this workspace does not have, so the branch could not be pushed.

**The app pins the submodule to `6b9dc96` on `native` and needs this patch to build.** Measured on 13 Dec from a tree
with no local engine objects (the app's `git archive` plus a shallow fetch of that pin): the pin alone fails with
`'thunder_live_pad_start' was not declared in this scope` in `app/perform/live_pads.cpp`; with the patch the build is
clean and `ctest` is 11/11. `cmake/engine.cmake` refuses to configure when the patch is missing and prints the command.

Apply it (this is the one command the recipe, `cmake/engine.cmake` and CI all use), then push it as the PR:

```
git -C thunder-plus apply ../docs/patches/0001-live-a-scheduled-pad-start.patch
git -C thunder-plus push -u origin feature/live-pad-start        # then open the PR against `native`
```

When it lands, the patch step goes and the app's pin moves to the merge commit.

Everything below the rule is the PR description, ready to paste.

---

**Title:** `live: a pad starts on a host frame (thunder_live_pad_start)`

## Why

The live API has no way for a host to start a pad: `note.on` / `note.off` are listed in NOT IN THIS API (D16), and the
sequencer only plays pads from song rows. A clip launcher needs the opposite: a pad starts when a person taps a clip,
on the frame the tap was quantized to, with nothing else scheduled. Thunder Perform's plan needs exactly one addition
for this (`docs/CLIP-LAUNCHER-PLAN.md`, decision 19 in its repo): a pad start at a host frame, with the same timing
rules that `stop`, `stop_track`, `mix_set` and `fx_param` already use.

The alternatives inside today's API are worse, and Thunder Perform measured them: `song_publish` is adopted at a quantum
(up to 127 frames early, and it parses a song on every press); `mix_set` mute/unmute is sample-accurate but
position-blind, so a one-shot enters wherever its buffer happens to be — the wrong instrument for a clip launcher.

## What

```c
int thunder_live_pad_start(thunder_live* L, int track, int pad, int64_t at, int64_t offset_frames);
```

- **A command, like every other timed call.** `at` is a HOST frame or `THUNDER_LIVE_NOW`. It is validated on the control
  thread and queued (E_BUSY when the ring is full: nothing changed, retry after the next process call). It is applied at
  the top of the quantum that contains `at`, and the voice then starts on the **exact frame** `at` inside that quantum:
  the voice pools start a voice on its own frame, so nothing is rounded to a quantum. An `at` in the past starts at the
  top of the next quantum. A `stop` or a `play` that starts clears a waiting pad start, as it clears every timed command
  (`stats.cmds_cleared`).
- **A mono note.** The pad's other voices on that track — sampler, SoundFont and live pools — let go over 4 ms at `at`.
  That is what one clip per track wants, and it is `Players::note`'s own mono rule, not a new one.
- **No song and no sequencer needed.** The event carries no instrument (NaN, "none") and no arpeggio, and
  `Players::note` now takes `seq` and `song` as pointers: a host pad start passes null and reads neither. The pads
  snapshot, the pad and its kit entry are the whole input, so a clip plays with no song published and no play running.
  A pad with no audio, or a live-engine / SoundFont pad with no node or preset, is silent and counted as its note would be.
- **An offset.** `offset_frames` (0 .. `THUNDER_LIVE_MAX_PAD_FRAMES`) is where in the pad the voice begins, carried as the
  same slice offset a sequenced note carries (`SH_CHOP`), so a legato launch starts where the clip it replaces was. A
  start past the pad's first 0.5 ms fades in over 1.5 ms (the sampler's own rule).
- **Stopping stays `thunder_live_stop_track`.** No new stop call: it is sample-accurate already, and a clip's stop is
  that call at the quantized frame.
- **A caps bit.** `THUNDER_LIVE_CAP_PAD_START` (bit 14, `0x4000`) says the function exists. It is set in every build.

Everything the audio thread does here allocates nothing, locks nothing and frees nothing: one command, one event, one
voice start. No struct crosses the ABI (no `size` rule needed), and no existing call changes behaviour.

## Changes

| File | What |
|---|---|
| `core/include/thunder/live.h` | The contract: the function, its timing, voice and error rules, the caps bit. |
| `core/src/live/live_api.cpp` | The wrapper (the `ctl` pattern, as every other call) and the caps bit. |
| `core/src/live/live_host.h` | `LiveCmdType::PadStart`, `LiveHost::padStart`, the `applyOne` note. |
| `core/src/live/live_host.cpp` | Validation (track 0..31, pad 0..255, offset 0..2^28, `at` above 2^62 is E_ARG through `push`), the queue, and the `applyOne` case. |
| `core/src/render/players.h` | `Players::startPad`; `note()` takes `const Seq*` / `const Song*`. |
| `core/src/render/players.cpp` | `startPad` builds the event and routes it through the existing `note()`; `note()` reads `seq` / `song` only when they are there. |
| `tests/test_live_pad_start.cpp`, `tests/CMakeLists.txt` | The new test below, with the takeover, two-track and song-playing cases. |
| `tests/rt_harness.cpp` | `run_live_pad_start`: the pad-start path under the allocation guard, with no song and with ELECTRO playing. The harness's own `malloc` / `free` wrapper now stays out of ThreadSanitizer builds (TSan brings its own `malloc`, and the wrapped `free` crashed the run before `main`; ASan was already excluded). |

`Players::note` is private and its only caller is `Players::dispatch`, so the signature change stays inside the class.

## Tests

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DTHUNDER_WITH_LXR=OFF
cmake --build build --target test_live_pad_start -j
./build/tests/test_live_pad_start        # live_pad_start: 63 checks, 0 failed
```

`tests/test_live_pad_start.cpp` proves:

1. With **no song published and no play** (state IDLE), a pad start at host frame 1000 is silent up to 1000, sounds from
   1000, plays the pad's own samples in step, and is centred on both channels.
2. The start frame is exact: at 1043 (inside a quantum) frame 1042 is silent and 1043 sounds, also when the host is called
   with 4096-frame blocks (cut into quanta).
3. `offset_frames` 4000 starts the pad 4000 frames in (the sample at 1200 is the pad's sample 4200, scaled by the same gain).
4. A pad with no audio is accepted, silent and counted in `stats.notes_no_pad` (a silent pad is not an error).
5. `thunder_live_stop_track` stops it (silent 48 ms after the stop: the kill's 12 tc end), and a bad track, pad or offset
   is `E_ARG`.
6. **The takeover.** A start on a track that already plays ends the old voice over 4 ms. A second host that starts only
   the new pad is bit-identical to the first one from 48 ms after the second start.
7. **Two tracks at once.** Pads on tracks 0 and 1 together are the sum of each alone, and `stop_track` on track 0 leaves
   track 1 bit-identical 48 ms later.
8. **A start while a song plays.** ELECTRO plays; a pad start on track 0 at frame 48000 changes nothing before 48000,
   is heard on 48000 itself (the first sample differs), the song keeps stepping, and the run has exactly one more note
   played than the same run without the start.

Results on this machine (Linux x86-64, RelWithDebInfo, Ninja, 2 jobs):

| Test | Result |
|---|---|
| `live_pad_start` (new) | 63 checks, 0 failed |
| `live_equals_render` (LiveHost bit-equal to `SongRenderer`) | 108 checks, 0 failed; 0 samples differ of 1920000 in every call size |
| `live_pads` | 47 checks, 0 failed |
| `live_notes` | 270 checks, 0 failed |
| `rt_harness` (the whole gate, the pad start included) | exit 0; `rt_harness --selftest` kills all 5 cases |
| `live_pad_start` under ASan + UBSan | 63 checks, 0 failed; no report, no leak |
| `live_pad_start` under TSan | 63 checks, 0 failed; no race |
| `rt_harness` under ASan + UBSan | exit 0, both pad-start passes; no report, no leak |
| `rt_harness` under TSan | exit 0, both pad-start passes; no race |

The new `run_live_pad_start` part of `rt_harness` runs two passes with `process()` inside the allocation guard (any
`new`, `malloc` or `free` there aborts the run). Pass 0 has no song and no play: 67 starts, 66 notes played (one note
the full 64-voice pool refused, which touches nothing), 0 busy, no allocation. Pass 1 plays ELECTRO and starts pads on
top of it: 137 starts, 275 notes played, 213 song steps, no allocation. Both passes print `no allocation in process`.

### The sanitizer runs

GCC 13, Linux x86-64, Debug, Ninja, 2 jobs. ASan + UBSan come from `-DTHUNDER_SANITIZE=ON` (UB fatal). ThreadSanitizer
comes from `-fsanitize=thread` flags passed by hand: the repo has no TSan switch. Both binaries link their runtime
(`libasan.so.8`, `libtsan.so.2`).

- `test_live_pad_start`: exit 0 under ASan + UBSan and under TSan, 63 checks, 0 failed in both. No report of any kind.
- `rt_harness`: exit 0 under both. The `live pad start` lines are the same as in the Release run (67 starts / 66 notes
  and 137 starts / 275 notes / 213 steps), and ASan's LeakSanitizer found no leak at exit.

The TSan run found one thing, in the harness, not in the engine. `rt_harness` wraps `malloc` and `free` to count
allocations, and ThreadSanitizer brings its own `malloc`. The wrapped `free` gave TSan's memory to glibc, and the process
died with SIGSEGV before `main`. The wrapper now stays out of TSan builds, as it already did for ASan. The `new` /
`delete` guard stays in every build; only the malloc counter is off there, so a TSan run checks memory and races, and
counts allocations only in the normal build.

On this machine TSan also needs `setarch $(uname -m) -R`: without it the runtime stops with "unexpected memory mapping"
(this kernel's ASLR). That is a run setting, not a code change.

## Not in this PR

- No per-start gain, velocity or pan: the mixer owns the level, and the launcher's clip gain arrives with the mixer slice.
- No SoundFont or live-engine pad sound of its own: those routes behave exactly as a sequenced note on the same pad.
- No loop: a clip's loop is the launcher's own re-trigger (`Retrigger`), which is a second `pad_start` with offset 0 and
  takes the pad over — the plan's rule, not a pad loop.
- No `note.off` / `note.on` generalisation (D16 stays as it is). If a later host needs keys through the core, this command
  is the shape to grow, and the review should say so now rather than after.

## How a clip launcher plugs in

Thunder Perform already carries the frame and the legato offset for every launch (`perform::PadEvent`), and it has one
seam for the engine: `PadOutput::padEvent`. This PR is what that seam was waiting for. **Its app side is written and
tested on top of this branch** (`app/perform/live_pads.cpp`, class `EnginePads`, one line in
`app/perform/perform.cpp`):

```
Launch, Retrigger  at (frame, offset)  ->  thunder_live_pad_start(L, track, pad, frame, offset)
Stop               at frame            ->  thunder_live_stop_track(L, track, frame)
allPadsStopped()                       ->  thunder_live_stop(L, THUNDER_LIVE_NOW)
```

Nothing in the launcher's model, the grid or the tests' timing changes. `tests/test_engine_pads` (79 checks, PASS) drives
it frame by frame and through the app's null device: silent up to the named frame and sound on it, the legato offset
starting inside the pad, `stop_track` silent 48 ms later, `allPadsStopped` silent 50 ms later, a clip with no pad audio
accepted and silent (`notes_no_pad`), a clip above 255 refused and counted, and a press on the grid measured as a peak
at the host's output with STOP as silence. The clip's audio is a pad too: the test writes real WAVs, the performance
reads the set's files into `thunder_live_pad_set` (with the clip's index and the file's rate) and publishes the set
once, and the press that starts the audio is the measured peak (`notes_played 1, notes_no_pad 0`); a clip whose file is
missing stays silent with the reason in `Perform::padError()`. Every sample size the reader takes is covered by a file
of its own (8-, 16-, 24- and 32-bit PCM, 32- and 64-bit float). `THUNDER_LIVE_PADS` is the app's limit too: a clip at or
past 256 has no pad, so the performance says so (`padError`) and refuses a press on it with the reason, instead of
launching a clip that can never be heard.

Three things this side taught us, for the app rather than for this PR: the engine's command ring has one producer, so
the app keeps the audio thread as its only engine caller for commands (a stop from the UI is a flag the audio thread
empties; the pads' staging and publish are the control side's own path); the host calls its block sink **before** it
renders, so a start names a frame of the block the engine is about to render; and a quantum applies its commands BEFORE
it adopts that quantum's pads, so a pads publish and a pad start in the same quantum find the previous snapshot — the
app waits for the adoption (at most 10 ms) before it starts the grid. If a later engine change can adopt the pads first,
that wait goes away. Measured on this branch: `stop_track`'s kill ends 48 ms after its frame, the stop command's release
ends 50 ms after it — both are silence.
