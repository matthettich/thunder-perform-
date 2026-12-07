# Progress

Updated after every PR (plan, section 0). **Phase 0: repo reset, engine submodule, architecture, native UI, CI — work complete,
waiting on review** (`docs/REVIEW-PHASE-0.md`). **Phase 1: the session core is on `phase1/session-core`** (set
model, `.tpset`, transport and launch scheduler); the grid input waits for the Fold, and the engine publication is
the next slice.

**Picking this up in a new session?** Read "Picking up tomorrow" first: it names the branch, the commit, the checks, the
open review findings and the next slice. The full history is under **Done**.

## Picking up tomorrow (last session: 7 Dec 2026, later)

**Where the work is.** Branch `phase1/session-core`, pushed; `42ac002` is the code state it was at, `e1ffff3` carries
decision 23, `e5ce8e1` makes the tempo range one constant, `03f8b00` builds decision 23's loop flag, and the phase 0
code-review fixes were merged in on top (`phase0/review-fixes`, `47341ab`). Working tree
clean. It is stacked on `phase0/review-fixes` (`47341ab`, which sits on `phase0/native-ui` at `65a8cee`), not on `dev`
and not on the input spike (decision 16), so the phase 0 PRs land before this one — one branch per item. Nothing is merged, and nothing is merged by the agent: one item per branch, PRs into `dev` only.

**What the last sessions settled** (oldest first, on top of the session core `d84c0f1`):

| Commit | What it settled |
|---|---|
| `da9fb38` | `Launcher::advance()` allocates nothing, so the audio callback may call it (`docs/ARCHITECTURE.md`:34) |
| `ec09372` | A repeat released before its first frame never starts |
| `5049e0a` | A scene-launched repeat plays once, not forever |
| `89ba30c` | `saveSet` refuses a set `valid()` rejects (nan / inf) before it opens the file |
| `984bb29` | A stop cell pressed through `requestLaunch` is refused, naming the cell and pointing at `requestStop()` |
| `6b20e66` | A held repeat re-triggers with `Retrigger`, not a second `Launch` (decision 20) |
| `7319399` | Numbers are read off the bytes rather than by `strtod`, and a leading UTF-8 BOM is skipped (decision 21) |
| `0e95f41` | A set reads back the very doubles it was written from: `toJson` after a load is byte-identical, through `saveSet`/`loadSet` too; the reader is the submodule's vendored `fast_float` (decision 22) |
| `25ee4f3` | Decisions 20–22, the session paragraph of `ARCHITECTURE.md`, the fast_float row in `IF-SOLD.md` |
| `42ac002` | The session core is safe across threads: presses go through a bounded lock-free queue into `advance()`, the scheduler's state is audio-thread only, the grid reads an atomic view, the transport's start/stop/tempo are requests committed at the top of the block. `tests/test_session_threads` + a `tsan` CI job, and the contract is in `ARCHITECTURE.md` |
| `e1ffff3` | Decision 23: a loop restarts at its own length (a `Retrigger`), not on the musical grid, and phase 1 does not correct the drift |
| `e5ce8e1` | The tempo range is one pair of constants (`tp::session::kMinBpm`/`kMaxBpm`) the set, the transport and the UI read |
| `03f8b00` | Decision 23 built: a clip's `loop` flag restarts it at its own length on the exact frame (a fixed-frame `Retrigger`), the `.tpset` field defaults to on, and a running loop is not reported as queued |
| merge `phase0/review-fixes` | The phase 0 code-review fixes (windowed RMS, escaped report, atomic engine pointer, font atlas, Android pause) are on this branch too: `tests/test_report` joins the suite, `ctest` 8/8. A second merge (`4a04922`) brings the shells pass: Android EGL teardown, the Windows render target, `--null-audio`, the shared tempo range |

**Checks that were green at `03f8b00`** — run the same before the next push, in this workspace:

```
export PATH="$HOME/.venv/bin:$PATH"          # ctest needs the venv's python
cmake --build build -j 6 && ctest --test-dir build --output-on-failure    # 8/8
localedef -i de_DE -f UTF-8 /tmp/loc/de_DE.UTF-8
LOCPATH=/tmp/loc ctest --test-dir build      # the comma-locale lines of test_session
# The session's thread contract, under the sanitizer (its own build, session target only):
cmake -S . -B build-tsan -DTP_TSAN=ON -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build-tsan --target test_session_threads -j 6
setarch $(uname -m) -R ./build-tsan/tests/test_session_threads   # setarch: this kernel's ASLR entropy trips TSan
```

`tests/test_session` is 74 checks and `tests/test_launcher` is 63; none of them need a network or an audio device. The eight targets are `test_tone`,
`test_bridge`, `test_report`, `test_ui`, `test_session`, `test_transport`, `test_launcher`, `test_session_threads`.
The TSan run was clean at `42ac002` (0 warnings, exit 0) and CI now has a `tsan` job for it.

**Open review findings — reported, agreed, not applied.** Each is its own branch and PR:

1. The session tests link `tp_host` and so the whole engine, and need neither.
2. `app/session/transport.cpp` (`:14`, `:70`): the `kTapResetFrames` conversion re-derives the tap-reset window at the
   set's rate in a way that reads like a dance; one expression and a comment would say the same.
3. ~~`Transport::last_` doubles as "the block start" and "the press time"~~ — done in `42ac002`: presses no longer
touch the launcher's clock at all.
4. `toJson` itself does not guard nan / inf: only `saveSet` validates first, so calling `toJson` directly writes
   `"bpm":nan`, which is not JSON.

**Known gap for a later slice.** The Android CMake root (`app/platform/android/app/src/main/cpp/CMakeLists.txt`) does
not compile `app/session` yet, so it carries no `third_party` include path. It does now carry `app/session` itself as an
include directory, which `app/ui/ui.cpp` needs for the shared tempo range in `transport.h`; that build broke when the
range became shared (`e5ce8e1`) and CI's Android job is what said so. When the session's sources join that build it
needs the same `target_include_directories(... SYSTEM PRIVATE ".../thunder-plus/native/core/third_party")` line that
`app/CMakeLists.txt` gives `tp_session` for `fast_float`.

**Next slice, in order.** (1) The engine's scheduled pad start as a small PR into `thunder-plus/native` (decision 19)
— the one thing that makes a clip audible, and it needs a merge the agent cannot do. (2) The host wiring (pads from the
set, launcher events applied at their frames, the grid drawing the published view; a `Retrigger` restarts the pad it
already has, it does not relaunch it). (3) Clip file import, then the mixer and crossfader UI. The grid's touch
handling still waits on the Fold.

**Two notes for whoever wires the host.** `Launcher::setSet` needs the audio thread stopped (it copies the set and
clears the queue); `HostCore::stop` closes the device first, so load a set through that. And the session's clock is
the transport's `now()` taken **before** `transport.advance()` for the block — the press queue and the restart check
both assume that is the block's start.

## Now

| Phase | Content | Percent complete | State |
|---|---|---|---|
| 0 | Repo reset, submodule, architecture doc, native UI, CI, test tone on 3 platforms | **100%** (review pending) | Reset, submodule, native app (Dear ImGui, no web view), tests and CI are pushed and CI is green on Linux/Windows/macOS; the tone is measured on Linux, the Windows and Mac apps pass their own self-test in CI, the phone needs the Fold |
| 1 | Grid, scenes, launch quantization, mixer, crossfader, audio clips | **25%** | `phase1/session-core`: the set model + `.tpset`, the transport and the launch scheduler with exact-frame tests. Grid input waits for the Fold; engine publication, clip import and the mixer UI are next |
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

## Next

1. The Fold results for the input spike, then the Android input decision in `docs/DECISIONS.md`; the grid input
   follows that answer.
2. The three open review findings of the session core, one branch each (see "Picking up tomorrow").
3. Phase 1, next slice: the engine's scheduled pad start as a small PR into `thunder-plus/native` (`docs/DECISIONS.md`
   19), then the host wiring (pads from the set, launcher events applied at their frames, a `Retrigger` restarting the
   pad it already has), clip file import, and the mixer/crossfader UI.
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
