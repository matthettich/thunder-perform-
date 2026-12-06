# Progress

Updated after every PR (plan, section 0). **Phase 0: repo reset, engine submodule, architecture, native UI, CI — work complete,
waiting on review** (`docs/REVIEW-PHASE-0.md`). **Phase 1: the session core is on `phase1/session-core`** (set
model, `.tpset`, transport and launch scheduler); the grid input waits for the Fold, and the engine publication is
the next slice.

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
- **`phase1/session-core` (phase 1, partial).** `app/session/`: the set model and its JSON `.tpset` file, the
  transport (tempo, nudge, tap tempo, no per-block drift) and the launch scheduler (quantize, trigger/gate/toggle/
  repeat, legato, stop slots, scenes), with `tests/test_session`, `test_transport` and `test_launcher`; `ctest` 6/6 on
  Linux. Not yet audible and not yet on the grid: no engine publication, no clip import, no touch input (decisions
  16–19).

## Next

1. The Fold results for the input spike, then the Android input decision in `docs/DECISIONS.md`; the grid input
   follows that answer.
2. Phase 1, next slice: the engine's scheduled pad start as a small PR into `thunder-plus/native` (`docs/DECISIONS.md`
   19), then the host wiring (pads from the set, launcher events applied at their frames), clip file import, and the
   mixer/crossfader UI.
3. Review phase 0 (branches above, into `dev` in that order).

## Blocked / needs Matt

- **PRs** cannot be opened by the agent (no token): the four phase 0 branches are pushed and described in
  `docs/PR-PHASE-0.md`.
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
