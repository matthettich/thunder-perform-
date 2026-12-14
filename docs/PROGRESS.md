# Progress

Updated after every PR (plan, section 0). **Phase 0: repo reset, engine submodule, architecture, native UI, CI — work
complete, waiting on review** (`docs/REVIEW-PHASE-0.md`). **Phase 1: the set, the transport, the launch scheduler, the
grid on the audio clock, and now a clip's length read from its own file** (`phase1/session-core`, then
`phase1/host-session`, then `phase1/clip-import`); a launch is exact and visible but not yet audible — the engine's
scheduled pad start is the open PR — and the app now opens a `.tpset` and imports a WAV into a picked pad
(`phase1/clip-import-app`, decision 26), so a clip's length can come from a file a person chose.

**Picking this up in a new session?** Read "Picking up tomorrow" first: it names the branches, the commits, the
checks, the gotchas that cost time and the next slice in order. The full history is under **Done**.

## Picking up tomorrow (last session: 7 Dec 2026, latest)

**Where the work is.** Three phase 1 branches hold everything, all pushed: `phase1/host-session` at `6f8d19d` (the
grid on the audio clock), `phase1/clip-import` at `57258e7` (a clip's length from its file), and
`phase1/clip-import-app` at `d567ba0` (the app's set path and import footer, on top of it). Under them:
`phase1/session-core` (`90bc4eb`) and the phase 0 branches (decision 16). Nothing is merged, and the agent cannot
merge: one item per branch, PRs into `dev` only, no force-push. The working tree is clean. In a new workspace,
`git fetch origin` and start from `phase1/clip-import-app` — it holds everything the others do.

**What the last session added.**

| Commit | Branch | What it settled |
|---|---|---|
| `d567ba0` | `phase1/clip-import-app` | The app's side of clip import (decision 26): `--set FILE.tpset` in the dev harness, the shot tool and both desktop shells (`Perform::loadSet`, the folder = the file's parent, `starterSet()` without it), and the grid's footer — a path field that imports a WAV into the pad picked last through `importClipAudio()` and shows why a file is refused. The footer re-checks a stored file once per selection or stored-path change, never per frame and never on the audio path. `tests/test_clip_import` covers `setFolderFor()`/`resolveSetPath()`; `tests/test_ui` writes a real WAV and `.tpset` and drives load → pick → import → refusals. |
| `57258e7` | `phase1/clip-import` | A clip's length comes from its file (decision 25): `app/session/audiofile.{h,cpp}` reads a WAV's RIFF/WAVE header — frames, rate, channels, bits, float or PCM — with no decode and no samples, and `importClipAudio()` writes those onto a clip and stores its path through `setRelativePath()` (relative to the set's folder inside it, forward slashes, unchanged outside). PCM 8/16/24/32, float 32/64 and `WAVE_FORMAT_EXTENSIBLE`, chunks in any order; a compressed codec, a streamed file with no length, a file cut short, a data chunk that is not whole frames, no channels and a rate outside `kMinRate..kMaxRate` are refused with a reason, and a refused file leaves the clip untouched. `tests/test_clip_import` writes the WAVs itself. |
| `6f8d19d` | `phase1/host-session` | The pointer test's set holds only the pad it presses: the unused one-shot clip is gone, so the gate clip it aims at is index 0. |
| `d89e8dd` | `phase1/host-session` | The grid's own click handling is tested, not just `Perform::press`: `Ui::cellBox(track, scene)` answers where the last frame drew a pad, from the same arithmetic the drawing uses, and `tests/test_ui` aims a real mouse press at it through ImGui's own input events (a position, a button down, a frame; a button up, a frame), following the gate clip from queued to playing to its stop at frame 96000. |

Before those, `phase1/host-session` added `2781725` (`tp_perform`, the clip grid and `session::starterSet()`) and
`0254303` (the host-restart guard); both are described under **Done**.

**Checks that were green at `d567ba0`** — run the same before the next push (this workspace had no python3, cmake,
ninja or C++ compiler; `apt-get update && apt-get install -y cmake ninja-build g++` was how they arrived, and the venv
recipe below is what earlier workspaces used):

```
python3 -m venv ~/.venv && ~/.venv/bin/pip install cmake ninja   # or apt-get install cmake ninja-build g++
git submodule update --init thunder-plus     # the engine, pinned to 6b9dc96 on native
git -C thunder-plus apply ../docs/patches/0001-live-a-scheduled-pad-start.patch   # the pads: needed until the engine PR lands
export PATH="$HOME/.venv/bin:$PATH"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j 6 && ctest --test-dir build --output-on-failure    # 12/12
mkdir -p /tmp/loc && localedef -i de_DE -f UTF-8 /tmp/loc/de_DE.UTF-8
LOCPATH=/tmp/loc ctest --test-dir build      # 12/12, the comma-locale lines of test_session
# The session's thread contract, under the sanitizer (its own build, session target only):
cmake -S . -B build-tsan -DTP_TSAN=ON -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build-tsan --target test_session_threads -j 6
setarch $(uname -m) -R ./build-tsan/tests/test_session_threads   # setarch: this kernel's ASLR entropy trips TSan
# The window, headlessly: the PPM the docs' PNG was made from.
./build/app/thunder_perform_shot --out /tmp/ui.ppm --playing --seconds 3 --size 1280 800
```

The twelve targets are `test_tone`, `test_bridge`, `test_report` (10 checks), `test_ui` (55), `test_session` (74),
`test_transport` (30), `test_launcher` (63), `test_session_threads` (9), `test_host_session` (37),
`test_clip_import` (62), `test_engine_pads` (79) and `test_patch_command` (a text check, no compiler: the engine patch
command must be the same in CI, `cmake/engine.cmake`, this file's recipe and `docs/PR-ENGINE-PAD-START.md`). None of them needs a network, a window or a real audio device: the
ones that touch a device use the null one. TSan was re-run at `d567ba0` and is clean (9/9, 0 failures).

**Where a new session should start, in order.**

1. **The engine's scheduled pad start** (decision 19) as a small PR into `thunder-plus/native` — the one thing between
   the grid and a sound, with `PadOutput::padEvent` as its single plug-in point. The agent cannot open or merge that
   PR, so a session can draft it and hand it over, but nothing is audible until it lands.
   **Drafted** (11 Dec): `docs/PR-ENGINE-PAD-START.md` is the paste-ready PR text and
   `docs/patches/0001-live-a-scheduled-pad-start.patch` is the change, tested on Linux (`live_pad_start` 63 checks, the
   takeover, two tracks and a start while a song plays included; `live_equals_render`, `live_pads`, `live_notes` still
   green; `rt_harness` exit 0, its new `run_live_pad_start` shows no allocation in `process`). The sanitizer builds ran
   too (11 Dec, Debug): `live_pad_start` 63 checks, 0 failed and `rt_harness` exit 0 under ASan + UBSan and under TSan, no
   report in any of them. TSan found one fault, in the harness: its `malloc` / `free` counting wrapper crashed TSan at
   startup, so the wrapper now stays out of TSan builds (as it already did for ASan). It is a local branch only
   (`feature/live-pad-start` in the submodule, commit `1236865`): the submodule's remote needs a token this workspace
   does not have.
   **The app's pad output is done too, and a clip is audible** (13 Dec): `app/perform/live_pads.cpp` (`EnginePads`) is the performance's default
   `PadOutput` (one line in `app/perform/perform.cpp`): Launch and Retrigger call `thunder_live_pad_start`, Stop calls
   `thunder_live_stop_track`, `allPadsStopped` calls `thunder_live_stop`, and the host renders that engine in the same
   callback (`HostCore::setPadRender`, and the block sink now runs before the render so a start lands in its own block).
   `tests/test_engine_pads` (79 checks) drives it frame by frame — silent up to the frame, sound on it, the legato
   offset inside the pad, stop_track silent 48 ms later, the stop command 50 ms — and on the null device: a press on the
   grid is a measured peak, and STOP is silence.
   **A clip plays from its file** (13 Dec): `session::readAudioSamples` reads the clip's WAV (PCM 8/16/24/32, float
   32/64, mono or stereo), and `EnginePads::loadPads` gives each clip's samples to `thunder_live_pad_set` with the
   clip's index and publishes the set once — when the engine opens and when a set is adopted, so an import is audible as
   soon as the grid restarts. The test writes real WAVs (8-, 16-, 24- and 32-bit PCM, 32- and 64-bit float, mono or
   stereo), presses a pad on that set, and measures the peak (0.354) with `notes_played 1, notes_no_pad 0`; a clip whose
   file is missing stays silent and says why in `Perform::padError()`. A clip past the engine's 256 pads is said too,
   and a press on it is refused with the reason instead of launching silence (13 Dec).
   Two things this slice taught: the engine applies a quantum's commands before it adopts that quantum's pads (the
   performance waits at most 10 ms for the adoption before the grid starts, or the first launch is silent), and the first
   play anchors the clock after the device started (the transport is caught up to the host's frame once).
   **Reviewed** (13 Dec, the three pad commits): both of those were measured with the code taken out — without the wait
   the first launch is silent in 6 runs of 6, and without the catch-up the mismatch counter grows by one per block — so
   neither goes. What did change: `NullPads` and `Perform::folder()` are gone (nothing used them), the wait runs only
   when the pads were actually published (it was paid on every play), and a pause frees the engine — the device can come
   back at another rate, so the next play makes the engine again at that rate and loads the clips (measured: the clip is
   heard again after the pause, 0.354).
   **The app branch needs the engine patch**: the pin is `6b9dc96` on `native` plus the one `git apply` in the recipe
   above, so a fresh clone builds, and the branch is not mergeable until the engine PR lands.
   **Checks on a fresh clone** (13 Dec, a tree with no local engine objects: the app's `git archive HEAD` plus a shallow
   fetch of `6b9dc96`): without the patch the build stops with `'thunder_live_pad_start' was not declared in this scope`
   at `app/perform/live_pads.cpp:166`; with the patch the build is clean and `ctest` is 11/11. The pin is a commit the
   remote has, because a clean clone can only fetch those — the patch commit itself is local, so pinning it would leave a
   clone unable to check the submodule out at all. `cmake/engine.cmake` now stops a configure when the pad API is
   missing and prints that command, and the pin goes back to a plain commit when the engine PR lands. CI runs the same
   command after checkout in all five jobs. It is `git apply`, not `git am`, because a fresh clone and the runner have
   no git identity (and CI does not build a commit). In this workspace
   the submodule directory holds the patch as a local commit on the pin, so `git status` lists `thunder-plus` as
   modified (`+` in `git submodule status`): that is the patch, not a stray edit.
2. **Clip import's app side — done on `phase1/clip-import-app` (`d567ba0`).** `--set FILE.tpset` loads a set
   (the folder = the file's parent, `starterSet()` without it), the grid's footer imports a WAV into the pad picked
   last and shows why a file is refused, and decision 26 answers who re-checks a stored file. What is left of this
   slice is (c): a native dialog per shell (Win32 `GetOpenFileName`, Cocoa `NSOpenPanel`) and, on Android, a `SAF`
   picker through JNI — plus a Save action for the set, since an import changes the open set only (`saveSet` is still
   not wired to a button).
3. **The phase 1 reviews** (`docs/PR-PHASE-1.md`, six branches now): the session core first, the three review fixes
   independently after it, then `phase1/host-session` and `phase1/clip-import` in either order.
4. **The mixer and crossfader UI**, then the Fold's touch results for the grid and the Android input decision.

**Gotchas that cost time here** — each is already written into the code or a doc; they are repeated because each one
looks like a bug the first time:

- **A gate's release is not a queued change** on the frame the finger comes up: `trackQueued()` stays false and
  `trackPlaying()` true until the audio thread has applied it; one block later the queued entry is a stop
  (`queuedClip() == -1`) and the event carries the next line's frame. That is the launcher's rule, not a lag.
- **Exact frames need `Perform::anchorClock()`.** Through the real null device a launch lands on the block boundary,
  not on the frame you named; `test_host_session` keeps both paths for that reason, and `test_ui`'s pointer section
  drives `advanceBlock()` itself.
- **Clip indices move** when a clip is added or removed: use the index `Set::addClip` returns, never assume the second
  clip is 1 (that is what `6f8d19d` was about).
- **Push** with `cloud_git push branch=<the branch that should move>`: commits are made on the chat's own branch and
  pushed onto the phase branch.
- **The Android CMake root lists `app/` sources by hand** (no glob): a new file in `app/session` or `app/perform` has to
  be added there too, or CI's Android job is the first to notice.
- **A file's length belongs to `importClipAudio()`**: do not write `clip.frames` or `clip.audio` by hand, and do not
  parse a file in the UI — the model reads headers, the UI only shows what the set says.
- **Never edit a clip in the open set in place.** The launcher reads the set on the audio thread (a loop's length, a
  clip's quantize), so the footer imports into a copy and `Perform::setSet` adopts it — which stops and restarts the
  audio, as loading a set does. An import also changes the open set only: nothing saves it back to the `--set` file
  yet, so a restart re-opens the file as it was.

## Now

| Phase | Content | Percent complete | State |
|---|---|---|---|
| 0 | Repo reset, submodule, architecture doc, native UI, CI, test tone on 3 platforms | **100%** (review pending) | Reset, submodule, native app (Dear ImGui, no web view), tests and CI are pushed and CI is green on Linux/Windows/macOS; the tone is measured on Linux, the Windows and Mac apps pass their own self-test in CI, the phone needs the Fold |
| 1 | Grid, scenes, launch quantization, mixer, crossfader, audio clips | **50%** | `phase1/session-core` + `phase1/host-session`: the set model and `.tpset`, the transport, the launch scheduler and the grid, all on the audio clock with exact-frame tests and a pad seam for the engine. `phase1/clip-import`: a clip's length read from a real audio file (decision 25). `phase1/clip-import-app`: the app opens a `.tpset` and imports a WAV into the pad picked last (decision 26). A clip is audible (13 Dec): the grid's press starts the pad and the clip's file is in the engine's pad pool, unwarped. What is missing around it: the clip's gain and the mixer, a native file dialog / Android SAF, a set Save action, the Fold's touch input and a re-load of the pads when a saved set's files changed |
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
  app runs `EnginePads` (the engine, with each clip's file in its pad pool) and a test runs a recorder. The window is the clip grid — a scene button per row, a pad per
  track, a stop row, PLAY/STOP, the tempo and a launch log — drawn from the launcher's published state, with a press
  starting the transport and `session::starterSet()` as the set a session opens with. `tests/test_host_session` proves
  the wires: a mid-bar press on a bar line at frame 96000, a 96000-frame loop restarting at 192000 as a `Retrigger`, a
  stop slot at 384000, the transport's frame equal to each block's start (0 mismatches), and a launch from the real
  null-device callback on a 1/16 line. `tests/test_ui` presses through the grid and finds the launch in the log, and its last
  section drives a real mouse press on a pad (a position, a button down, a frame; a button up, a frame) aimed at
  `Ui::cellBox()`, from a queued launch to playing to a gate clip's stop at frame 96000; `ctest` 9/9. Not yet audible: nothing is handed to the engine until the pad-start PR lands. The Android CMake
  root compiles `app/perform`'s sources into its one library rather than linking `tp_perform`.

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

- **`phase1/clip-import-app` (phase 1, the app's side of clip import; decision 26).** `--set FILE.tpset` in
  `thunder_perform_dev`, `thunder_perform_shot` and both desktop shells loads the set through `Perform::loadSet`
  (the audio stops first), keeps the file's folder as the base a set's stored audio paths resolve against, and opens
  `starterSet()` without the flag. The grid has an import footer: pressing a pad picks it (a white hairline), the path
  field and its IMPORT button run `importClipAudio()` on the clip with the set folder — on a copy of the set that
  `Perform::setSet` adopts, because the launcher reads the set on the audio thread — and a refusal's reason appears in
  the state line. Decision 26: the footer re-checks a stored file once per selection or stored-path change, never per
  frame and never on the audio path, and the import re-reads the header, so the footer's cached answer can never let a
  bad file in. `setFolderFor()`/`resolveSetPath()` live next to `setRelativePath()` in `app/session/audiofile`.
  `tests/test_clip_import` covers both path helpers (62 checks); `tests/test_ui` writes a real WAV and `.tpset` and
  drives load → pick with a mouse press → import → a missing file → a pad with no clip (55 checks); `ctest` 10/10 on
  Linux and in a comma locale. Not done: a native dialog per shell, the Android `SAF` picker, and a Save action (the
  import changes the open set only; `saveSet` is not wired to a button yet).

## Next

1. The engine's scheduled pad start as a small PR into `thunder-plus/native` (`docs/DECISIONS.md` 19) — the one thing
   between the grid and a sound. `PadOutput::padEvent` is the single place it plugs in.
2. The phase 1 reviews: `docs/PR-PHASE-1.md` names the seven branches and their order; #1–#4 merge independently of
   #5, #6 and #7.
3. Clip import's app side is done through the grid's footer (`phase1/clip-import-app`); what is left of that slice is
   a native dialog per desktop shell and the Android `SAF` picker, plus a Save action for the imported set. Then the
   mixer and crossfader UI, then the Fold's touch results for the grid and the Android input decision.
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
- **How a clip's file is chosen, and whether a set re-checks one**: decided as 26 on `phase1/clip-import-app` — the
  app has a `--set` path, the grid's footer types a path and imports it, and the stored file is re-checked only there,
  once per selection, never per frame or on the audio path. What is still a product call for Matt is the polish: a
  native file dialog per desktop shell, the Android `SAF` picker, and a Save action for the set (the import changes the
  open set only today).
- **Review of the UI choice**: the app is native (Dear ImGui) rather than web views like the native port
  (`docs/DECISIONS.md` item 15). If the reviewer wants platform-native widgets instead, that is a phase 0 decision to
  reopen, not a phase 1 detail.
