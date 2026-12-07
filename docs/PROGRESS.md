# Progress

Updated after every PR (plan, section 0). **Phase 0: repo reset, engine submodule, architecture, native UI, CI — work complete,
waiting on review** (`docs/REVIEW-PHASE-0.md`). **Phase 1: the set, the transport, the launch scheduler and now the
grid on the audio clock** (`phase1/session-core`, then `phase1/host-session`); a launch is exact and visible but not
yet audible — the engine's scheduled pad start is the open PR, and clip import and the mixer follow it.

**Picking this up in a new session?** Read "Picking up tomorrow" first: it names the branch, the commit, the checks, the
open review findings and the next slice. The full history is under **Done**.

## Picking up tomorrow (last session: 7 Dec 2026, latest)

**Where the work is.** Branch `phase1/host-session` at `0254303`, pushed, stacked on `phase1/session-core`
(`90bc4eb`), which is stacked on the phase 0 branches (decision 16). Nothing is merged, and nothing is merged by the
agent: one item per branch, PRs into `dev` only. Working tree clean.

**What this session added** — the phase 1 "next slice" item 2, the host wiring:

| Commit | What it settled |
|---|---|
| `0254303` | A host that restarts under the session (a reopened device, a resume that skipped `hostStopped()`) takes the clock with it: a block behind the clock re-anchors the transport to zero, catches it up and restarts the grid if it was running, instead of scheduling launches into frames the engine has passed. `frameMismatches()` counts the block, and `test_host_session` drives one. |
| `2781725` | `tp_perform` (decision 24): the set, the transport and the launcher are the host's `BlockSink`, so exactly one session block runs per device callback (the clock taken before the transport advances, the block's frame equal to the transport's, counted by `frameMismatches()`). Every launcher event becomes a `PadEvent` handed to `PadOutput` at the frame it lands on — the seam for the engine's scheduled pad start (item 19). The app runs `NullPads`; the tests run a recorder and assert the frames. The window is the clip grid: a scene button per row, a pad per track, a stop row, PLAY/STOP, the tempo, and a launch log with the frame of each one; a press starts the transport, and the app opens `session::starterSet()` (four tracks, four scenes, no audio yet). `anchorClock()` is the offline path. `tests/test_ui` also drives a real mouse press on a pad — ImGui's own input events, aimed with `Ui::cellBox()` — from queued to playing to a gate's stop at frame 96000. `docs/images/ui-phase1-grid.png` is the window, rendered by `thunder_perform_shot --playing`. |

**Checks that were green at `0254303`** — run the same before the next push (this workspace starts without cmake,
ninja or the venv: `python3 -m venv ~/.venv && ~/.venv/bin/pip install cmake ninja`, and the submodule needs
`git submodule update --init`):

```
export PATH="$HOME/.venv/bin:$PATH"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j 6 && ctest --test-dir build --output-on-failure    # 9/9
localedef -i de_DE -f UTF-8 /tmp/loc/de_DE.UTF-8
LOCPATH=/tmp/loc ctest --test-dir build      # the comma-locale lines of test_session
# The session's thread contract, under the sanitizer (its own build, session target only):
cmake -S . -B build-tsan -DTP_TSAN=ON -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build-tsan --target test_session_threads -j 6
setarch $(uname -m) -R ./build-tsan/tests/test_session_threads   # setarch: this kernel's ASLR entropy trips TSan
# The window, headlessly: a PPM that the docs' PNG was made from.
./build/app/thunder_perform_shot --out /tmp/ui.ppm --playing --seconds 3 --size 1280 800
```

The nine targets are `test_tone`, `test_bridge`, `test_report`, `test_ui`, `test_session`, `test_transport`,
`test_launcher`, `test_session_threads` and the new `test_host_session` (33 checks: exact frames offline, and the
real null-device callback). `test_session` is 74 checks and `test_launcher` 63; none of them need a network, an audio
device or a window. The TSan run was clean at `42ac002` and CI has a `tsan` job for it; this session did not touch the
session core, so it was not re-run.

**The session core's review findings are built**, one branch each and pushed, so they can be merged on their own:

1. `phase1/session-test-links` — the session's tests link the session, not the engine (`ctest` 8/8 on
   `phase1/session-core`).
2. `phase1/tap-reset` — the tap reset is three seconds, written as seconds.
3. `phase1/tojson-guard` — `toJson` refuses a set `valid()` refuses instead of writing `"bpm":nan`, and `saveSet`
   writes nothing if it ever comes back empty.

All five phase 1 branches (the session core, those three, and this session's host wiring) are described, with their
merge order and what to look at, in `docs/PR-PHASE-1.md`.

**Android build.** `app/platform/android/app/src/main/cpp/CMakeLists.txt` now compiles `app/session` and
`app/perform` into its one shared library, with the submodule's `third_party` as a SYSTEM include for `fast_float`
(decision 22). Before this session it carried `app/session` as an include path only, which is why `e5ce8e1`'s shared
tempo range broke that build and CI's Android job is what said so. That file has never been built in this workspace —
there is no NDK here — so the Android CI job is its first build, and the desktop build of the same sources and the
same include paths is the only evidence that it is close.

**Next slice, in order.** (1) The engine's scheduled pad start as a small PR into `thunder-plus/native` (decision 19)
— the one thing that makes a clip audible, and it needs a merge the agent cannot do. (2) The phase 1 reviews
(`docs/PR-PHASE-1.md`): the session core, then this branch, with the three review-fix branches independently after the
first. (3) Clip file import: the model half is built (`phase1/clip-import`) — a WAV's header read into a clip's `audio`,
`frames` and `rate` — so what is left is how the app chooses a file. Then the mixer and crossfader UI, then the
Fold's touch results for the grid.

## Now

| Phase | Content | Percent complete | State |
|---|---|---|---|
| 0 | Repo reset, submodule, architecture doc, native UI, CI, test tone on 3 platforms | **100%** (review pending) | Reset, submodule, native app (Dear ImGui, no web view), tests and CI are pushed and CI is green on Linux/Windows/macOS; the tone is measured on Linux, the Windows and Mac apps pass their own self-test in CI, the phone needs the Fold |
| 1 | Grid, scenes, launch quantization, mixer, crossfader, audio clips | **40%** | `phase1/session-core` + `phase1/host-session`: the set model and `.tpset`, the transport, the launch scheduler and the grid, all on the audio clock with exact-frame tests and a pad seam for the engine. `phase1/clip-import`: a clip's length read from a real audio file (decision 25). A clip is not audible yet (engine PR, decision 19); the app's way to choose a file, the mixer and the Fold's touch input are next |
| 2 | Stretch, tempo detection, warp markers, clip editor | 0% | — |
| 3 | DJ EQ/filter, sends/returns, FX, cue output | 0% | — |
| 4 | MIDI Learn, controller profiles | 0% | — |
| 5 | STEM module (Thunder Plus `beta` + `native`) | 0% | — |
| 6 | Rendered Thunder Plus clips, stem faders, render API | 0% | — |
| 7 | Live Thunder Plus clips, multi-instance, clock, CPU guard | 0% | — |
| 8 | Ableton Link, sample browser, soak tests, alpha | 0% | — |

## Done

- **Reset.** Browser app archived on `archive/web-perform` (tag `archive-web-perform-2026-12-05`); `main` fresh;
  `dev` is the working branch.
- **`phase0/engine-submodule`.** Thunder Plus as a submodule pinned to `6b9dc96` on `native`; `docs/DECISIONS.md`;
  `docs/IF-SOLD.md`.
- **`phase0/app-skeleton`.** `tp::HostCore` (engine + miniaudio audio + bridge), the phase 0 page, the Linux harness,
  `tests/test_tone` + `tests/test_bridge`, `docs/ARCHITECTURE.md`, `docs/CORE-BRIDGE.md`.
  Measured on Linux: the engine's tone at 48 kHz, RMS 0.0411, peak 0.7724, silence after stop 0.000000000.
- **`phase0/ci`.** The three shells, `.github/workflows/ci.yml` building all three and running the tests and each
  desktop app's `--selftest`; the rolling Android test link (published from `dev`, `main` and `phase*` branches).
- **`phase0/native-ui`.** The web layer deleted and replaced by the native interface: `app/ui/ui.cpp` drawn with Dear
  ImGui (MIT, pinned) on Win32/Direct3D 11, Cocoa/Metal and NativeActivity/OpenGL ES 3; Android has no Kotlin, no Java
  and no assets any more. `tests/test_ui` drives the window headlessly, `thunder_perform_shot` renders it to an image
  (`docs/images/ui-phase0-native.png`).
- **`phase0/review-fixes`** (off `phase0/native-ui`). The findings of the phase 0 code review
  (`docs/REVIEW-PHASE-0-CODE.md`, on `kilo/cool-buffer-sjs` at `b8f1e8a`), acted on:
  - **Fixed.** #1 the font atlas is `points x d` device pixels once (it asked for `15 x d x d` on Windows and Android,
    text ~`d` times too big); #2 `stats` RMS is over the same window as its sum of squares, not over all frames since
    start; #3 the selftest's silence RMS divides by its own window, so a non-silent tail can no longer pass the gate;
    #4 the report's `error` is escaped (CI parses that file); #5 `<cstdlib>` for `strtod`; #6 Android's pause clears the
    pad, so a resume starts a fresh engine with PLAY, not a stale STOP; #7 `pending_` removed (nothing ever filled it);
    #8 `core_` is a lock-free `std::atomic` pointer, so the first callback cannot read a half-published engine;
    #10 `enginePost` holds the host lock, so the engine's one-producer ring stays one producer; #13 `writeReport`
    reports failure, and a `--report` that cannot be written fails `--selftest`; #15 the null output says why a second
    open failed; #16 `stop()` clears the frame count and the sample rate, so `stats` after `audio.stop` reports zero.
  - **Rejected, with reasons.** #9 (the peak CAS loop is already correct: the audio thread is its only writer and the
    UI only exchanges it; C++17 has no `fetch_max`, and the loop is the portable form). #14 (the bridge scanner tolerates
    trailing junk and could match a key inside a string value; the format's flatness is already load-bearing, so a
    comment saying so is now in `host.cpp` rather than a parser rewrite).
  - **Second pass: the platform shells.** #11 Android's EGL setup now gives back what it has acquired on every
    failure path (`teardownEgl()`, also used by the surface teardown) instead of leaking it and re-running
    `eglInitialize` on a live display; on the Mac the command queue is created after the device is checked. #12 the
    Windows frame draws only when there is a render target, `GetBuffer`/`CreateRenderTargetView` are checked, and
    `ALLOW_MODE_SWITCH` is gone (it is for exclusive fullscreen, not a window); `--null-audio` is honoured by a
    windowed run on both desktop shells instead of being accepted and ignored. From "smaller items": the tempo range
    is one pair of constants (`kMinBpm`/`kMaxBpm`, 20..400 — the range the host and a `.tpset` accept, where the UI
    used to clamp 40..240), and the Mac stops the host on `applicationWillTerminate` too, so Cmd+Q closes the device
    and destroys the engine in that order.
  - **Checked here:** `cmake --build build-p0 -j 6` and `ctest` **4/4** (the new `tests/test_report` covers #4 and
    #13, and `tests/test_ui` now checks the tempo clamp at both ends), and the RMS test proven to fail against the old
    denominator (`0.0429` then `0.0284`, ratio 0.66). **Not verified:** Windows, macOS and Android — this workspace has
    no toolchain for them, so the shell-side fixes (#11, #12 and the second pass) are compiled nowhere yet: CI's
    three-platform job is their first build. #9 stays rejected (the CAS loop is correct and portable) and #14 stays a
    comment on the scanner's load-bearing flatness.
- **`phase1/session-core` (phase 1, partial).** `app/session/`: the set model and its JSON `.tpset` file, the
  transport (tempo, nudge, tap tempo, no per-block drift) and the launch scheduler (quantize, trigger/gate/toggle/
  repeat, legato, stop slots, scenes), with `tests/test_session`, `test_transport` and `test_launcher`; `ctest` 8/8 on
  Linux and in a comma locale, the two extra targets being `test_session_threads` and the review's `test_report`. The file never writes nan or inf, reads numbers and a leading BOM correctly whatever
  the locale, and reloads to the same bytes it was saved from; a held repeat reports `Retrigger` on every line after
  its first `Launch` (decisions 16–23). It is safe across threads: presses cross into the audio callback through a
  bounded lock-free queue, the scheduler's state has one owner, and the grid reads an atomic view (`ARCHITECTURE.md`,
  `tests/test_session_threads`, the `tsan` CI job). It carries the phase 0 code-review fixes through the merges of
  `phase0/review-fixes` (`47341ab`, then `4a04922` with the shells pass). The tempo range is now one pair of constants,
  `tp::session::kMinBpm`/`kMaxBpm` in `app/session/transport.h`: the set validator, the transport and the UI all read
  it, where the UI had kept its own copy since the review's smaller items. Decision 23 is built: a clip's `loop` flag
  (`.tpset` `"loop"`, on by default) restarts a playing clip at its own length — `launch frame + n x lengthFrames()`,
  as a `Retrigger` on a frame a tempo change cannot move and a transport restart cannot drop — so a set of loops stays
  up while phase 1 has no warping; a held repeat still lets its own grid govern, `loop: false` plays once to its end,
  and `tests/test_launcher` takes an unwarped 50000-frame loop through three boundaries. Not yet audible and not yet
  on the grid: no engine publication, no clip import, no touch input, and nothing draws the loop yet.

- **`phase1/host-session` (phase 1, the host wiring).** `app/perform` (`tp_perform`, decision 24) owns the set, the
  transport and the launcher and is the host's `BlockSink`: one session block per device callback, the clock taken
  before the transport advances, the launcher drained and advanced, and every event handed to a `PadOutput` as a
  `PadEvent` with the frame it lands on. `PadOutput` is where the engine's scheduled pad start goes (decision 19); the
  app runs `NullPads` and a test runs a recorder. The window is the clip grid — a scene button per row, a pad per
  track, a stop row, PLAY/STOP, the tempo and a launch log — drawn from the launcher's published state, with a press
  starting the transport and `session::starterSet()` as the set a session opens with. `tests/test_host_session` proves
  the wires: a mid-bar press on a bar line at frame 96000, a 96000-frame loop restarting at 192000 as a `Retrigger`, a
  stop slot at 384000, the transport's frame equal to each block's start (0 mismatches), and a launch from the real
  null-device callback on a 1/16 line. `tests/test_ui` presses through the grid and finds the launch in the log, and its last
  section drives a real mouse press on a pad (a position, a button down, a frame; a button up, a frame) aimed at
  `Ui::cellBox()`, from a queued launch to playing to a gate clip's stop at frame 96000; `ctest` 9/9. Not yet audible: nothing is handed to the engine until the pad-start PR lands, and the Android CMake
  root does not link `tp_perform` yet.

- **`phase1/clip-import` (phase 1, a clip's length from its file).** `app/session/audiofile.{h,cpp}`, part of
  `tp_session`: `readAudioFileInfo()` reads a WAV's RIFF/WAVE header — the chunks' sizes, no samples and no decode —
  and `importClipAudio()` fills a clip's `audio`, `frames` and `rate` from it, so a clip's length is the file's
  instead of the starter set's nominal bar. PCM at 8, 16, 24 and 32 bits and float at 32 and 64, including
  `WAVE_FORMAT_EXTENSIBLE`, chunks in any order and the ones it does not use skipped; a compressed codec, a streamed
  file that never wrote its length, a file cut short, a data chunk that is not whole frames and a rate outside
  `kMinRate .. kMaxRate` are refused with a reason, and a refused file leaves the clip as it was. `setRelativePath()`
  decides what the set stores: relative to the set's folder when the file is inside it, forward slashes, the path as
  given when it is not. `tests/test_clip_import` writes the WAVs itself — real headers, real chunk sizes, silence for
  samples — and takes a file's length through a clip, the set's JSON and `Clip::lengthFrames()`; `ctest` 10/10. Not
  done: nothing in the app chooses a file yet, so the grid still opens `starterSet()`'s audio-less clips, and nothing
  is audible (decision 19).

## Next

1. The engine's scheduled pad start as a small PR into `thunder-plus/native` (`docs/DECISIONS.md` 19) — the one thing
   between the grid and a sound. `PadOutput::padEvent` is the single place it plugs in.
2. The phase 1 reviews: `docs/PR-PHASE-1.md` names the five branches and their order; #1–#4 merge independently of
   #5.
3. Clip import's app side: the model reads a WAV header into a clip's `audio`, `frames` and `rate`
   (`phase1/clip-import`), so what is left is how a file is chosen — a dialog on the desktop, a file the phone hands
   over — then the mixer and crossfader UI, then the Fold's touch results for the grid and the Android input decision.
4. Review phase 0 (branches above, into `dev` in that order; `phase0/review-fixes` goes after `phase0/native-ui`,
   since it is the phase 0 code the review was about, and `phase1/session-core` after both). Every finding has now been
   acted on; #11, #12 and the rest of the second pass live in the platform shells, which this workspace cannot
   compile, so the three-platform CI run is their first build.

## Blocked / needs Matt

- **PRs** cannot be opened by the agent (no token): the four phase 0 branches are pushed and described in
  `docs/PR-PHASE-0.md`.
- **The remote `phase0/review-fixes` points at the phase 1 merge** (`c79d1f8`) — an agent push sent its HEAD to that
  branch, and this workspace cannot force-push. The same history, starting at `4a04922`, is pushed as
  `phase0/review-fixes-clean`; to put the original back:
  `git push --force-with-lease origin 4a04922:refs/heads/phase0/review-fixes`.
- **GitHub Pages** for the old site should be turned off (repo settings).
- **The Fold** is the one test nobody here can do: install the rolling APK (it publishes from a `phase*` branch too,
  so no merge is needed) —
  `https://github.com/matthettich/thunder-perform-/releases/download/android-test/thunder-perform-test.apk` — and
  follow `docs/REVIEW-PHASE-0.md` ("What to test on the Fold"), then `docs/SPIKE-INPUT.md` for the input spike. The
  grid's touch handling waits on those results.
- **The engine PR for a scheduled pad start** (decision 19) has to be reviewed and merged into `thunder-plus/native`
  before phase 1 can make a clip audible; the agent cannot merge anything in that repo.
- **CI on the lower branches**: `ci.yml` arrives with `phase0/ci`, so the two PRs under it will show no checks at all
  (no workflow in their trees, and `dev` has none for `pull_request`); they are stacked and the green run on
  `phase0/ci` builds the same host, audio and test code. Expected, not a failure.
- **Review of the UI choice**: the app is native (Dear ImGui) rather than web views like the native port
  (`docs/DECISIONS.md` item 15). If the reviewer wants platform-native widgets instead, that is a phase 0 decision to
  reopen, not a phase 1 detail.
