# ...Thunder Perform

A native clip launcher for **Android (Galaxy Z Fold first), Mac and Windows**. Clips on a grid, scenes, a
crossfader and a mixer, laid out like a DJ setup and Ableton's Session View, running on the ...Thunder Plus
native engine (the same C++ engine as the Thunder Plus native apps — one engine, no fork).

**Native, not a web app.** The interface is C++ drawn with Dear ImGui (MIT) — Win32/Direct3D 11 on Windows,
Cocoa/Metal on the Mac, NativeActivity/OpenGL ES 3 on Android. There is no web view and no HTML; on Android the only
Java is one activity subclass that forwards the file picker's result to native code (`docs/DECISIONS.md` 29).
See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

**Status:** phase 1 is nearly done: import samples, launch clips and scenes in time, mix and crossfade them, edit the
set while it plays, save it. Clips do not follow the tempo yet; that is phase 2. See
[docs/PROGRESS.md](docs/PROGRESS.md) for where things stand and what is next.

![The phase 1 window: the clip grid with one scene playing, the mixer band and the clip panel](docs/images/ui-phase1.png)

## Documents

| File | What it is |
|---|---|
| [docs/CLIP-LAUNCHER-PLAN.md](docs/CLIP-LAUNCHER-PLAN.md) | The plan for the whole app, phase by phase |
| [docs/PROGRESS.md](docs/PROGRESS.md) | Done, next, blocked, percent complete per phase |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | Threads, the audio graph, the session and how it is clocked |
| [docs/DECISIONS.md](docs/DECISIONS.md) | The decisions taken where the plan was open |
| [docs/PR-PHASE-1.md](docs/PR-PHASE-1.md) | The phase 1 branches, their order and what to review in each |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | Threads, the audio graph, the native UI, how clips and engine instances fit |
| [docs/CORE-BRIDGE.md](docs/CORE-BRIDGE.md) | The host's command language |
| [docs/DECISIONS.md](docs/DECISIONS.md) | Decisions taken where the plan was open (starting with "the app is native") |
| [docs/IF-SOLD.md](docs/IF-SOLD.md) | What may be shipped in a closed build |
| [docs/REVIEW-PHASE-0.md](docs/REVIEW-PHASE-0.md) | What changed in a phase, what to test, known issues |

## The old app

The browser-based Thunder Perform (HTML + the `deck` branch of Thunder Plus, played with two engines per
side) is archived: branch [`archive/web-perform`](https://github.com/matthettich/thunder-perform-/tree/archive/web-perform),
tag `archive-web-perform-2026-12-05`. It is kept as history, not developed.

## Building

The Android APK, Mac and Windows builds come from [`.github/workflows/ci.yml`](.github/workflows/ci.yml) (the
workflow's artifacts are the test builds), and the phone gets one rolling link that always serves the newest APK:
`https://github.com/matthettich/thunder-perform-/releases/download/android-test/thunder-perform-test.apk`.

Locally, on any machine with CMake and the submodule checked out:

```
git clone --recursive https://github.com/matthettich/thunder-perform- && cd thunder-perform-
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j
ctest --test-dir build                       # the tone, the host's commands, the UI headless
cmake -S . -B build -DTHUNDER_BUILD_SHELLS=ON && cmake --build build   # Windows / macOS: the real window
./build/app/thunder_perform_shot --out ui.ppm --playing                 # Linux: the window as an image
```

The first configure fetches the engine's effects and ...pump (git and network). `-DTHUNDER_ENGINE_FULL=OFF` builds without
them, faster, but then a Thunder Plus song loses its effects.

**A Mac** needs GNU sed for that: `brew install gnu-sed`.

**Windows** needs Visual Studio with its clang-cl tools and Git's `sh` on the PATH. cl.exe cannot compile the effects, so
clang-cl makes them first:

```
cmake -S . -B build-clang -A x64 -T ClangCL -DTP_BUILD_TESTS=OFF
cmake --build build-clang --config Release --target thunder_dsp_tfx thunder_dsp_pe thunder_dsp_mods thunder_pump thunder_pump_synth thunder_pump_pffft
cmake -S . -B build -A x64 -DCMAKE_CONFIGURATION_TYPES=Release -DTHUNDER_BUILD_SHELLS=ON -DTHUNDER_DSP_PREBUILT_DIR=%CD%\build-clang\engine\dsp\Release -DTHUNDER_PUMP_PREBUILT_DIR=%CD%\build-clang\engine\pump\Release
cmake --build build --config Release
```

## Licensing

Only MIT, BSD, Apache-2.0 and similar permissive code, with two exceptions: the engine's chip cores (LGPL, kept as
separate shared libraries) and Ableton Link (GPLv2+, used by Thunder Plus, not here yet), kept optional. See `docs/IF-SOLD.md` (phase 0).
