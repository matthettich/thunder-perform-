# Progress

Updated after every PR (plan, section 0). **Phase 0: repo reset, engine submodule, architecture, CI — work complete,
waiting on review** (`docs/REVIEW-PHASE-0.md`).

## Now

| Phase | Content | Percent complete | State |
|---|---|---|---|
| 0 | Repo reset, submodule, architecture doc, CI, test tone on 3 platforms | **100%** (review pending) | Reset, submodule, app + shells, tests and CI are pushed and CI is green on Linux/Windows/macOS; the tone is measured on Linux, the Windows and Mac apps pass their own self-test in CI, the phone needs the Fold |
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
- **`phase0/ci`.** Windows (WebView2), macOS (WKWebView) and Android (WebView + JNI) shells; `.github/workflows/ci.yml`
  building all three and running the tests and each desktop app's `--selftest`; the rolling Android test link.
  **CI green:** [run 47567887945](https://github.com/matthettich/thunder-perform-/actions/runs/47567887945) — tests,
  APK, Windows and macOS all pass, the last two including the app's own `--selftest`.

## Next

1. Review phase 0 (branches above, into `dev` in that order).
2. Phase 1: the grid and the clock — `thunder/live.h` in the host, a song model and `.tpset` in the page, launch
   quantization with its tests.

## Blocked / needs Matt

- **PRs** cannot be opened by the agent (no token): the three branches are pushed and described in
  `docs/REVIEW-PHASE-0.md`.
- **GitHub Pages** for the old site should be turned off (repo settings).
- **The Fold** is the one test nobody here can do: install the rolling APK (it publishes from `phase0/ci` too, so
  no merge is needed) —
  `https://github.com/matthettich/thunder-perform-/releases/download/android-test/thunder-perform-test.apk` — and
  follow `docs/REVIEW-PHASE-0.md` ("What to test on the Fold").
- **CI on the two lower branches**: `ci.yml` arrives with `phase0/ci`, so only it has a run; the branches are stacked
  and the green run covers the same content.
