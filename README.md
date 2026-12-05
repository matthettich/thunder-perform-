# ...Thunder Perform

A native clip launcher for **Android (Galaxy Z Fold first), Mac and Windows**. Clips on a grid, scenes, a
crossfader and a mixer, laid out like a DJ setup and Ableton's Session View, running on the ...Thunder Plus
native engine (the same C++ engine as the Thunder Plus native apps — one engine, no fork).

**Status:** Phase 0 — repo reset, engine submodule, architecture and CI. See [docs/PROGRESS.md](docs/PROGRESS.md).

## Documents

| File | What it is |
|---|---|
| [docs/CLIP-LAUNCHER-PLAN.md](docs/CLIP-LAUNCHER-PLAN.md) | The plan for the whole app, phase by phase |
| [docs/PROGRESS.md](docs/PROGRESS.md) | Done, next, blocked, percent complete per phase |

Arriving with the rest of phase 0: `docs/ARCHITECTURE.md` (threads, the audio graph, how clips and engine
instances fit, how the engine is shared), `docs/DECISIONS.md` (decisions taken where the plan was open),
`docs/IF-SOLD.md` (what may be shipped in a closed build) and `docs/REVIEW-PHASE-N.md` at each phase end.

## The old app

The browser-based Thunder Perform (HTML + the `deck` branch of Thunder Plus, played with two engines per
side) is archived: branch [`archive/web-perform`](https://github.com/matthettich/thunder-perform-/tree/archive/web-perform),
tag `archive-web-perform-2026-12-05`. It is kept as history, not developed.

## Building

Nothing to run yet. The Android APK, Mac and Windows builds come from
[`.github/workflows/ci.yml`](.github/workflows/ci.yml) once Phase 0's app skeleton lands; the workflow's
artifacts are the test builds.

## Licensing

Only MIT, BSD, Apache-2.0 and similar permissive code. The one exception is Ableton Link (GPLv2+, used by
Thunder Plus), kept optional. See `docs/IF-SOLD.md` (phase 0).
