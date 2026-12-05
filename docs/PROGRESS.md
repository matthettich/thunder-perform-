# Progress

Updated after every PR (plan, section 0). **Phase 0: repo reset, engine submodule, architecture, CI.**

## Now

| Phase | Content | Percent complete | State |
|---|---|---|---|
| 0 | Repo reset, submodule, architecture doc, CI, test tone on 3 platforms | 10% | Reset done; submodule, app, CI next |
| 1 | Grid, scenes, launch quantization, mixer, crossfader, audio clips | 0% | — |
| 2 | Stretch, tempo detection, warp markers, clip editor | 0% | — |
| 3 | DJ EQ/filter, sends/returns, FX, cue output | 0% | — |
| 4 | MIDI Learn, controller profiles | 0% | — |
| 5 | STEM module (Thunder Plus `beta` + `native`) | 0% | — |
| 6 | Rendered Thunder Plus clips, stem faders, render API | 0% | — |
| 7 | Live Thunder Plus clips, multi-instance, clock, CPU guard | 0% | — |
| 8 | Ableton Link, sample browser, soak tests, alpha | 0% | — |

## Done

- **Reset.** The browser app is on `archive/web-perform` (tag `archive-web-perform-2026-12-05`); `main` keeps
  the plan and a fresh README. `dev` is the working branch.

## Next

1. `phase0/engine-submodule`: Thunder Plus as a git submodule pinned to a commit on `native`.
2. `phase0/app-skeleton`: the shared host (engine + audio out + bridge) and the UI, with a test tone.
3. `phase0/ci`: Android APK, Mac, Windows builds and the tests.

## Blocked

- Nothing yet. (The archive tag is created by a one-shot workflow; see `docs/DECISIONS.md` when it lands.)
