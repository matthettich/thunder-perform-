# Phase 0 pull requests

Copy-paste text for the four stacked branches, in merge order, all against `dev`. Titles and bodies are kept accurate to
the branch contents and to the runs that proved them; update them if a branch changes.

Why a file: the agent that did the work cannot open pull requests (no token), so the text lives here instead of in the
GitHub UI. Delete this file once the PRs exist.

The branches:

| # | Branch | Head | Base |
|---|---|---|---|
| 1 | `phase0/engine-submodule` | `4512f7f` | `dev` |
| 2 | `phase0/app-skeleton` | `09c3980` | `phase0/engine-submodule` |
| 3 | `phase0/ci` | `22eeca5` | `phase0/app-skeleton` |
| 4 | `phase0/native-ui` | `68a3006` | `phase0/ci` |

Merge 1 → 2 → 3 → 4. GitHub retargets each open PR onto `dev` as the one under it merges, so the stack can also be
opened all at once with the bases above.

Heads are the branch heads as pushed. `phase0/native-ui`'s code head is still `73a3ede`; `df50586` and `68a3006` on
top of it are docs-only (this file among them), which do not start CI, so the green run quoted under PR 4 covers all
of its code.

## 1. Engine submodule

**Title:** `Engine: Thunder Plus as a submodule, pinned to native`

```
Phase 0, step 1 of 4, stacked on `dev`.

Adds `thunder-plus` as a git submodule pinned to `6b9dc963ee39e7aa6f050cc76fe3c55a40fa5782` on its `native` branch.
The pin, not a branch name, is what a build uses, so the app and the engine can move independently and every build is
reproducible.

`docs/DECISIONS.md` records the phase 0 decisions: the engine is the whole Thunder Plus repo built from `native/core`,
the app is native C++ with a Dear ImGui UI rather than a web view (item 15, with its alternatives and costs), and the
host and the UI are in one process talking line-delimited JSON. `docs/IF-SOLD.md` records the licensing rules the
dependency list has to keep: MIT/BSD/Apache-style only, with GPL confined to Ableton Link.

Nothing compiles yet; this PR is the pin and the papers.

**Checks.** None in CI, and that is expected: `ci.yml` arrives with PR 3, and GitHub reads `pull_request` workflows from
the base branch, which has none. Verified here: `git submodule update --init` resolves `6b9dc963` from the submodule URL,
and the engine's tree at that commit is the one the app builds against in PRs 2 to 4.
```

## 2. Host, shells and tests

**Title:** `Host: the engine, the audio and the bridge, with a shell per platform`

```
Phase 0, step 2 of 4, stacked on `phase0/engine-submodule`.

`app/host/` is the whole app minus its presentation, one implementation for all three platforms:

- `tp::HostCore` owns the engine (`thunder_core` from the submodule) and the audio output, carries the command
  language, measures peak/RMS, logs events, and has a headless `selfTest()`.
- `audio.cpp` is miniaudio — AAudio on Android, WASAPI on Windows, CoreAudio on macOS — with a paced null device so CI
  can run the same callback without a sound card.
- `app/dev/main_linux.cpp` is the development harness: `--selftest` (the phase 0 gate as a command) and `--demo`.

Three thin shells: Win32, Cocoa, and an Android activity with its JNI bridge. The UI they show at this point is the old
page (`app/web/index.html`); PR 4 deletes it and the UI becomes native, so review the host here and the presentation
there.

`tests/test_tone` proves the engine's tone through the host's audio path and then silence; `tests/test_bridge` proves
commands, replies and events. `docs/ARCHITECTURE.md` and `docs/CORE-BRIDGE.md` describe the split and the wire format.

**Checks.** None in CI, for the same reason as PR 1. Measured on Linux: the engine's 1.8 kHz pattern at 48 kHz,
RMS 0.0411, peak 0.7724, 47 872 frames, silence after stop 0.000000000; `ctest` green (2 tests at this point).
```

## 3. CI

**Title:** `CI: build all three platforms, test them, and publish a rolling Android APK`

```
Phase 0, step 3 of 4, stacked on `phase0/app-skeleton`.

`.github/workflows/ci.yml`, five jobs on every push and PR:

- `tests` (Linux): configure, build, `ctest`, then `thunder_perform_dev --selftest --report`, uploaded as
  `tone-selftest-linux`.
- `windows`: MSVC build, `ctest` including the headless UI test, then `ThunderPerform.exe --selftest` on the null
  audio device (runners have no sound card); artifacts `windows-x64` and `windows-build-log`.
- `macos`: the .app bundle, `ctest`, the app's `--selftest`; artifacts `macos` and `macos-build-log`.
- `android`: the NDK build and Gradle assembly of `thunder-perform-test.apk` (arm64-v8a, debug-signed), artifact
  `apk-android` with its SHA-256.
- `rolling`: publishes that APK to the fixed `android-test` release from `dev`, `main` and any `phase*` branch, with
  `BUILD.txt` naming the branch and commit, so a phase can reach the phone before it is merged:

  `https://github.com/matthettich/thunder-perform-/releases/download/android-test/thunder-perform-test.apk`

Because the Actions log needs a login, build failures are echoed as run annotations and the full compile logs are
artifacts. The one-shot workflow that created the archive tag is removed (the tag is already on the remote).
`docs/PROGRESS.md` and `docs/REVIEW-PHASE-0.md` are updated.

What this branch caught before the phone did, all fixed in it: a YAML step name containing a colon, `miniaudio.h` and the
engine's commit lookup resolving one directory too high, miniaudio's platform libraries missing from the link lines.

**Checks.** Run [47570118110](https://github.com/matthettich/thunder-perform-/actions/runs/47570118110) on `22eeca5`:
all five jobs green.
```

## 4. Native UI

**Title:** `UI: Dear ImGui in C++, replacing the web view on all three platforms`

```
Phase 0, step 4 of 4, stacked on `phase0/ci`.

The app is native. The web layer is gone — `app/web`, the three web views, the Android JNI bridge and its Kotlin
activity — and replaced by one C++ UI drawn with Dear ImGui (MIT, pinned to `f5befd2d29e66809cd1110a152e375a7f1981f06`,
v1.91.9b, fetched by `cmake/imgui.cmake`):

- `app/ui/ui.cpp` + `ui.h`: header, the test-tone pad, tempo, output meter, state line, event log. One file, all three
  targets.
- Windows: Win32 + Direct3D 11 (`main_win.cpp`). macOS: Cocoa + Metal (`main_mac.mm`). Android:
  `android.app.NativeActivity` + OpenGL ES 3 (`main_android.cpp`) — no Kotlin, no Java, no assets, `hasCode="false"`,
  one `.so`; the APK is 2.6 MB.
- `tests/test_ui.cpp` builds the window headlessly and drives it the way a finger would.
- `app/dev/render_ui.cpp`: `thunder_perform_shot`, which rasterises the UI to a PPM offscreen —
  `docs/images/ui-phase0-native.png` is its output.

Also here: the version lives in `app/VERSION` and is read by both CMake and Gradle; `cmake/engine.cmake` holds the
engine policy and the pin lookup in one place, so the desktop and Android builds cannot drift; `stats.playing` now means
the tone is playing rather than the device being open (the bridge docs say so); and a docs-only push (`docs/**`,
`**.md`) skips the workflow instead of queueing five jobs.

Deliberate departure from the plan's "same UI framework as the native port", which is web views: the app must not be a
web app. Reasoning, alternatives and costs are in `docs/DECISIONS.md` item 15, the design in `docs/ARCHITECTURE.md`.
`docs/REVIEW-PHASE-0.md` is the phase review and lists what only the phone can answer.

**Checks.** Run [47606649184](https://github.com/matthettich/thunder-perform-/actions/runs/47606649184) on `73a3ede`:
all five jobs green — Linux tests, Windows (build, `ctest`, `--selftest`), macOS (same), Android APK, rolling publish.
Here: build clean, `ctest` 3/3, the tone measured unchanged (RMS 0.041120, peak 0.772352, silence 0.000000000, 47 872
frames at 48 kHz), and the UI rendered offscreen to the image above. Not tested by the agent: any real window — the
Windows and Mac windows are compiled and self-tested in CI but never opened, and the Fold test is outstanding.
```

## Not part of the stack

`phase0/android-input-spike` (`b39b823`) is a throwaway experiment on top of PR 4: `TP_INPUT_SPIKE` (off everywhere by
default) draws two pads, a fader, an `InputText` and the raw `AMotionEvent` log, to find out whether ImGui's Android
backend — one folded pointer, no IME — can carry phase 1's two-thumb grid. Its run
[47606940565](https://github.com/matthettich/thunder-perform-/actions/runs/47606940565) is green and published that build
to the rolling link. Do not open a PR for it; the answer belongs in `docs/DECISIONS.md`, and the branch can be deleted
afterwards.
