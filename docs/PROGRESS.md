# Progress

Updated after every PR (plan, section 0). **Phase 0: repo reset, engine submodule, architecture, native UI, CI — work complete,
waiting on review** (`docs/REVIEW-PHASE-0.md`).

## Now

| Phase | Content | Percent complete | State |
|---|---|---|---|
| 0 | Repo reset, submodule, architecture doc, native UI, CI, test tone on 3 platforms | **100%** (review pending) | Reset, submodule, native app (Dear ImGui, no web view), tests and CI are pushed and CI is green on Linux/Windows/macOS; the tone is measured on Linux, the Windows and Mac apps pass their own self-test in CI, the phone needs the Fold |
| 1 | Grid, scenes, launch quantization, mixer, crossfader, audio clips | 0% | Starts after the phase 0 review |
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

## Next

1. Review phase 0 (branches above, into `dev` in that order); `phase0/review-fixes` goes after `phase0/native-ui`,
   since it is the phase 0 code the review was about. Every finding has now been acted on; #11, #12 and the rest of
   the second pass live in the platform shells, which this workspace cannot compile, so CI is their first build.
2. Phase 1: the grid and the clock — `thunder/live.h` in the host, a song model and `.tpset` in the app, launch
   quantization with its tests.

## Blocked / needs Matt

- **PRs** cannot be opened by the agent (no token): the four branches are pushed and described in
  `docs/REVIEW-PHASE-0.md`.
- **GitHub Pages** for the old site should be turned off (repo settings).
- **The Fold** is the one test nobody here can do: install the rolling APK (it publishes from a `phase*` branch too,
  so no merge is needed) —
  `https://github.com/matthettich/thunder-perform-/releases/download/android-test/thunder-perform-test.apk` — and
  follow `docs/REVIEW-PHASE-0.md` ("What to test on the Fold").
- **CI on the lower branches**: `ci.yml` arrives with `phase0/ci`, so the two PRs under it will show no checks at all
  (no workflow in their trees, and `dev` has none for `pull_request`); they are stacked and the green run on
  `phase0/ci` builds the same host, audio and test code. Expected, not a failure.
- **Review of the UI choice**: the app is native (Dear ImGui) rather than web views like the native port
  (`docs/DECISIONS.md` item 15). If the reviewer wants platform-native widgets instead, that is a phase 0 decision to
  reopen, not a phase 1 detail.
