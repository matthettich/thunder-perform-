# Progress

Updated after every PR (plan, section 0). **Phase 0: repo reset, engine submodule, architecture, CI — work complete,
waiting on review** (`docs/REVIEW-PHASE-0.md`).

## Now

| Phase | Content | Percent complete | State |
|---|---|---|---|
| 0 | Repo reset, submodule, architecture doc, CI, test tone on 3 platforms | **100%** (review pending) | Reset, submodule, app + shells, tests and CI are pushed; the tone is measured on Linux, the desktop shells are CI-tested, the phone needs the Fold |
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
  Measured on Linux: the engine's tone at 48 kHz, RMS 0.047, peak 0.77, silence after stop 0.000000000.
- **`phase0/ci`.** Windows (WebView2), macOS (WKWebView) and Android (WebView + JNI) shells; `.github/workflows/ci.yml`
  building all three and running the tests and each desktop app's `--selftest`; the rolling Android test link.

## Next

1. Review phase 0 (branches above, into `dev` in that order).
2. Phase 1: the grid and the clock — `thunder/live.h` in the host, a song model and `.tpset` in the page, launch
   quantization with its tests.

## Blocked / needs Matt

- **PRs** cannot be opened by the agent (no token): the three branches are pushed and described in
  `docs/REVIEW-PHASE-0.md`.
- **The archive tag** is created by a one-shot workflow; if workflow permissions are read-only it needs one
  `git push origin archive-web-perform-2026-12-05` from a clone with a tag-pushing credential.
- **GitHub Pages** for the old site should be turned off (repo settings).
- **Windows / macOS / Android runs**: the Windows and Mac shells are compiled and self-tested by CI, but nobody has
  watched a run yet; the APK's audio needs the Fold.
