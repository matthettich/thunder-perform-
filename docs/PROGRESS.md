# Progress

Updated after every PR (plan, section 0). **Phase 0: repo reset, engine submodule, architecture, native UI, CI — work complete,
waiting on review** (`docs/REVIEW-PHASE-0.md`). **Phase 1: the session core is on `phase1/session-core`** (set
model, `.tpset`, transport and launch scheduler); the grid input waits for the Fold, and the engine publication is
the next slice.

**Picking this up in a new session?** Read "Picking up tomorrow" first: it names the branch, the commit, the checks, the
open review findings and the next slice. The full history is under **Done**.

## Picking up tomorrow (last session: 7 Dec 2026)

**Where the work is.** Branch `phase1/session-core`, pushed; `25ee4f3` is the code state it is at, and this note is a
docs commit on top of it. Working tree clean. It is stacked on
`phase0/native-ui` (`65a8cee`), not on `dev` and not on the input spike (decision 16), so the phase 0 PRs land before
this one. Nothing is merged, and nothing is merged by the agent: one item per branch, PRs into `dev` only.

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

**Checks that were green at `25ee4f3`** — run the same before the next push, in this workspace:

```
export PATH="$HOME/.venv/bin:$PATH"          # ctest needs the venv's python
cmake --build build -j 6 && ctest --test-dir build --output-on-failure    # 6/6
localedef -i de_DE -f UTF-8 /tmp/loc/de_DE.UTF-8
LOCPATH=/tmp/loc ctest --test-dir build      # the comma-locale lines of test_session
```

`tests/test_session` is 71 checks; neither it nor the others need a network or an audio device. The six targets are
`test_tone`, `test_bridge`, `test_ui`, `test_session`, `test_transport`, `test_launcher`.

**Open review findings — reported, agreed, not applied.** Each is its own branch and PR:

1. The session tests link `tp_host` and so the whole engine, and need neither.
2. `app/session/transport.cpp` (`:14`, `:70`): the `kTapResetFrames` conversion re-derives the tap-reset window at the
   set's rate in a way that reads like a dance; one expression and a comment would say the same.
3. `Transport::last_` doubles as "the block start" and "the press time" — two meanings, one variable.
4. `toJson` itself does not guard nan / inf: only `saveSet` validates first, so calling `toJson` directly writes
   `"bpm":nan`, which is not JSON.

**Known gap for a later slice.** The Android CMake root (`app/platform/android/app/src/main/cpp/CMakeLists.txt`) does
not compile `app/session` yet, so it carries no `third_party` include path. When the session joins that build it needs
the same `target_include_directories(... SYSTEM PRIVATE ".../thunder-plus/native/core/third_party")` line that
`app/CMakeLists.txt` gives `tp_session` for `fast_float`.

**Next slice, in order.** The engine's scheduled pad start as a small PR into `thunder-plus/native` (decision 19) — the
one thing that makes a clip audible, and it needs a merge the agent cannot do; then the host wiring (pads from the set,
launcher events applied at their frames); then clip file import; then the mixer and crossfader UI. The grid's touch
handling still waits on the Fold.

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
  Linux and in a comma locale. The file never writes nan or inf, reads numbers and a leading BOM correctly whatever
  the locale, and reloads to the same bytes it was saved from; a held repeat reports `Retrigger` on every line after
  its first `Launch` (decisions 16–22). Not yet audible and not yet on the grid: no engine publication, no clip
  import, no touch input.

## Next

1. The Fold results for the input spike, then the Android input decision in `docs/DECISIONS.md`; the grid input
   follows that answer.
2. The four open review findings of the session core, one branch each (see "Picking up tomorrow").
3. Phase 1, next slice: the engine's scheduled pad start as a small PR into `thunder-plus/native` (`docs/DECISIONS.md`
   19), then the host wiring (pads from the set, launcher events applied at their frames), clip file import, and the
   mixer/crossfader UI.
4. Review phase 0 (branches above, into `dev` in that order).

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
