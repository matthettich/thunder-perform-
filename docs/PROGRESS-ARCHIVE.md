# Progress archive (up to 13 Dec 2026)

The log of phases 0 and 1 as the first agent left it. It is history: where it disagrees with `PROGRESS.md`, that file is right (the engine patch and its PR, in particular, were never needed).

Updated after every PR (plan, section 0). **Phase 0: repo reset, engine submodule, architecture, native UI, CI — work
complete, waiting on review** (`docs/REVIEW-PHASE-0.md`). **Phase 1: the set, the transport, the launch scheduler, the
grid on the audio clock, and now a clip's length read from its own file** (`phase1/session-core`, then
`phase1/host-session`, then `phase1/clip-import`); a launch is exact and visible but not yet audible — the engine's
scheduled pad start is the open PR — and the app now opens a `.tpset` and imports a WAV into a picked pad
(`phase1/clip-import-app`, decision 26), so a clip's length can come from a file a person chose.

**The mixer band (this branch, `phase1/mixer-crossfader`, off `dev` at `5015ea5`).** Under the grid, on its own
columns: volume and pan per track, `M` (mute, the skin's pink kill), `S` (solo, the green bus block decision 27 kept
for the mixer), the crossfader side (`-`/`A`/`B`, one cycled button), then the crossfader across the whole band with
its curve beside it. The values are `session::MixerState`'s, in `app/session/mixer.h` — atomics, so a fader drag never
stops the device — and the gain rules (mute, solo, the crossfader's law at the set's curve, a track's side) live in
the same class, where phase 3's engine call will read them (decision 28). Every fader draws its number beside it — 224, a pan of 128, the crossfader's percent — because a
slider alone on a strip that narrow says nothing about where it sits. The set's state row carries **SAVE**, which
writes the open set back to the `.tpset` it came from with the faders in it, and says why when there is no set file to
write. `tests/test_ui` drives the band and SAVE with real mouse presses aimed at `Ui::mixBox()` and `Ui::saveBox()`,
the same way the grid's section aims at `Ui::cellBox()`: 32 checks, from a click on a fader's end to the file a SAVE
leaves on disk. `ctest` 10/10 on Linux, the TSan run and the comma-locale run green; the shot tool renders it at
1280x800 and at the Fold's 344-wide cover (`docs/images/ui-mixer.png`).

**The skin (this branch, `phase1/idm-pg-skin`).** The whole UI now wears Thunder Plus's IDM Pink & Green skin
(`data-skin="idmpg"`): paper `#e9e8e3`, panels `#f2f1ec`/`#dddcd5`, ink `#141414`, pink `#ff2d8a` for playing/hot and
green `#1f9e5a` reserved; square corners, 1px ink lines, no shadows or gradients; JetBrains Mono everywhere, bundled
in `app/fonts/` (OFL) and embedded in the binary at build time (`cmake/embed_fonts.cmake`). Playing pads and the
running transport are pink with ink type; the meter runs ink and turns pink; errors are a pink block and ink words.
Decision 27 has the mapping and what it costs. `ctest` 10/10 on Linux; the shot tool renders the new skin at
1280x800 and at the Fold's 344-wide cover (`docs/images/ui-idm-pink-green.png`).

**This branch (`phase1/file-dialog-save`, decision 28).** The rest of the clip-import slice: each desktop shell installs
its native file dialog through `Ui::setFileChooser()` — Win32's `GetOpenFileNameW`/`GetSaveFileNameW` owned by the
window's HWND (`comdlg32`), macOS's `NSOpenPanel`/`NSSavePanel` run modal with the Metal draw held off while a panel's
nested loop runs — so the footer has a BROWSE button beside its path field. SAVE writes the open set, imports and the
transport's tempo included, to its own file (a `--set` file or the last save), asks the shell for a path only when a
set has none, and re-bases stored audio paths when a first save lands in another folder; the footer says which file the
set saves to. `ctest` 10/10 on Linux and in a comma locale. The two shells themselves are compiled by CI, not here.

**And the phone (`phase1/android-saf`, decision 29).** Android's picker is the Storage Access Framework through the
same `FileChooser`: one Java class (`ThunderActivity`) forwards the activity result to `saf.cpp`, which opens
`ACTION_OPEN_DOCUMENT` for audio, copies the chosen document into the set's `media` folder (or the app's own, for a
set that has no folder) once `readAudioFileInfo` accepts it, and hands that path to the footer's import.
Saving a set on the phone is refused with a reason: a SAF document is not a path. `saf.cpp` and `main_android.cpp`
compile here with NDK r27's clang, and the Java class with `android.jar` 35; the APK itself is CI's, and its first
attempt found the one thing the file-by-file check cannot: the generated font headers were missing from the Android
CMake, which is fixed on the branch.

**And its set file (`phase1/android-set-file`, decision 30).** The phone now keeps one set of its own, in the app's
private storage: SAVE writes `performance.tpset` there instead of refusing, and the app opens that file before the
audio starts, so an import made with the picker is still there after a restart. SAF keeps the reading job. The set and
its `media` copies share the one folder the app can write without a permission, so nothing moves on the first save.

**Picking this up in a new session?** Read "Picking up tomorrow" first: it names the branches, the commits, the
checks, the gotchas that cost time and the next slice in order. The full history is under **Done**.

## Picking up tomorrow (last session: 8 Dec 2026, latest)

**Where the work is.** `dev` is at `5015ea5`: the phase 1 stack merged (session core, the host wiring, clip import, the
app's import footer and the IDM Pink & Green skin; decisions 24–27). Four branches are stacked on it and pushed:
`phase1/file-dialog-save` (`02eba35`: the desktop dialogs and SAVE, decision 28), `phase1/android-saf` on top of it
(the phone's picker, decision 29), `phase1/android-set-file` on top of that (the phone's set file, decision 30) and
`phase1/android-set-open` on top of that (sets from elsewhere, decision 31). Merge them in that order; each is a thin
commit on the one below. The three
phase 1 review-fix branches (`phase1/session-test-links`, `phase1/tap-reset`, `phase1/tojson-guard`) are still one
commit each and still unmerged, and they rebase onto `dev` cleanly.

**What these sessions added** — the rest of the clip-import slice, on two branches:

| Commit | What it settled |
|---|---|
| `02eba35` | The shell owns the dialog: `Ui::setFileChooser()` takes a plain function pointer and the shell's own pointer, installed by the Win32 shell (`GetOpenFileNameW`/`GetSaveFileNameW`, the window's HWND, `OFN_NOCHANGEDIR`, `comdlg32`) and the Cocoa shell (`NSOpenPanel`/`NSSavePanel` `runModal`, with `-drawInMTKView` held off while a panel's nested loop runs). The footer's BROWSE fills the path field and imports through the same `importSelected()` a typed path uses. SAVE writes the open set — imports and the tempo the transport is at — to the file it came from, asks the shell only for a set that has none and adopts that path, and re-bases stored audio paths through a copy and `setSet` when a first save lands in another folder. Decision 28. |
| `phase1/android-saf` | The phone's picker: `ThunderActivity`, the app's one Java class, forwards the activity result to
  `saf.cpp`, which asks the Storage Access Framework for an audio document, copies it into the set's `media` folder —
  or the app's own, for a set with no folder — after `readAudioFileInfo` accepts it (a refused file leaves
  nothing behind), names it through `uniqueImportPath()` so a copy never lands on a file a clip points at, and hands
  that path to the footer's import. SAVE on the phone is refused with a reason: a SAF document is not a path.
  Decision 29. |
| `phase1/android-set-file` | The phone's set file: the answer to `FilePurpose::SaveSet` is `<the app's private
  storage>/performance.tpset`, so SAVE writes there instead of refusing, and `main_android.cpp` opens that file before
  the audio starts, so an import survives a restart. The set and its `media` copies share the one folder the app can
  write without a permission. Decision 30. |
| `phase1/android-set-open` | A set from somewhere else: the footer's OPEN asks the shell for a `.tpset` and loads it
  the way `--set` does (decision 31). The phone's answer is a SAF open whose document is copied into the app's storage
  and parsed first, so a file that is not a set never replaces the phone's. Windows and macOS use the `.tpset` filter. |

**Checks that were green on this branch** — run the same before the next push (this workspace starts without cmake,
ninja or the submodule, and `apt-get` is not available here: `python3 -m venv ~/.venv && ~/.venv/bin/pip install cmake
ninja`, then `git submodule update --init --depth 1`):

```
export PATH="$HOME/.venv/bin:$PATH"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build -j 6 && ctest --test-dir build --output-on-failure    # 10/10
localedef -i de_DE -f UTF-8 /tmp/loc/de_DE.UTF-8
LOCPATH=/tmp/loc ctest --test-dir build      # 10/10, the comma-locale lines of test_session
```

`test_ui` grew its last sections: a stand-in chooser proves what the UI asks for (purpose, title, suggested name and
folder), that a cancel is not an error and a dialog failure is, that BROWSE imports into the picked pad, that SAVE
writes the `--set` file so a reload has the import in it with the transport's tempo, and that a starter set's first
SAVE asks once and then not again. **Not verified here:** the Windows and macOS shells — this workspace has no MSVC or
macOS SDK, so CI's `windows` and `macos` jobs are the first build of each `chooseFile()`, exactly as they were for the
phase 0 shells. The Linux build, the ten tests and the shot tool are the evidence the desktop side could produce.

**The Android side was compiled here**, which the earlier sessions could not do: NDK r27 (arm64-v8a, API 29) compiles
`saf.cpp` and `main_android.cpp` with `-Wall -Wextra` and no warnings, and `ThunderActivity.java` compiles against
`android.jar` 35 with `-Xlint:all`. CI's `android` job then found what a single file cannot show: `ui.cpp` includes
the generated font headers, and only the desktop CMake generated them, so the Android CMake now generates both from
the same fonts and script (`tp_fonts`, as `tp_ui` does). Its Windows job also failed three path comparisons in
`tests/test_ui` and `tests/test_clip_import`: they compared a forward-slash path the code keeps with a Windows temp
path, so all three now compare `generic_string()`. Run 58 is green on all five jobs, the APK and the rolling test
link included. **Not verified:** the picker and SAVE on the Fold, which is still Matt's test.

**Next slice, in order.** (1) The engine's scheduled pad start as a small PR into `thunder-plus/native` (decision 19)
— the one thing between the grid and a sound, with `PadOutput::padEvent` as its single plug-in point; the agent cannot
merge it. (2) The three review-fix branches, which now merge independently of the phase 1 stack. (3) The mixer and
crossfader UI, then the Fold's touch results for the grid and the Android input decision. (4) The Fold's run of the
picker, SAVE and OPEN; whole sets with their audio need a SAF folder pick, which is the next slice if Matt wants it
(decision 31).

## Now

| Phase | Content | Percent complete | State |
|---|---|---|---|
| 0 | Repo reset, submodule, architecture doc, native UI, CI, test tone on 3 platforms | **100%** (review pending) | Reset, submodule, native app (Dear ImGui, no web view), tests and CI are pushed and CI is green on Linux/Windows/macOS; the tone is measured on Linux, the Windows and Mac apps pass their own self-test in CI, the phone needs the Fold |
| 1 | Grid, scenes, launch quantization, mixer, crossfader, audio clips | **52%** | `phase1/session-core` + `phase1/host-session`: the set model and `.tpset`, the transport, the launch scheduler and the grid, all on the audio clock with exact-frame tests and a pad seam for the engine. `phase1/clip-import`: a clip's length read from a real audio file (decision 25). `phase1/clip-import-app`: the app opens a `.tpset` and imports a WAV into the pad picked last (decision 26). `phase1/file-dialog-save`: each desktop shell's native dialog and SAVE, so an import survives a restart (decision 28). `phase1/android-saf`: the phone's document picker through the same seam, copied into the set's media folder (decision 29). `phase1/android-set-file`: the phone's set in the app's own storage, so SAVE works there (decision 30). `phase1/android-set-open`: the footer's OPEN, and the phone's copy of a set that came from elsewhere (decision 31). A clip is not audible yet (engine PR, decision 19); the mixer and the Fold's touch input are next |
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
- **`phase1/mixer-crossfader`** (off `dev` at `5015ea5`). The mixer band (decision 28): `session::MixerState` in
  `app/session/mixer.h` holds per-track volume, pan, mute, solo and crossfader side, the crossfader's position in
  thousandths and its curve, every one an atomic — written by the UI while the audio runs, read by the UI now and by
  the engine's mixer in phase 3. `audible()`, `gains()` and `trackGain()` are the rules in one place; `Perform` owns
  the state, reloads it on a set swap, writes it in `saveSet` and carries it across an import's swap; `Ui::mixBox()`
  answers where each control was drawn and `tests/test_ui` presses all of them with real mouse input. The band sits
  under the grid on its columns, so the grid's reserve now pays for it; each fader draws its number beside it, and the
  set's state row carries SAVE — `loadSet` remembers the `.tpset`, `saveSet` writes it through `Perform::saveSet` (the
  tempo and the faders included), and with no set file the button refuses with a reason instead of inventing a path
  (`docs/images/ui-mixer.png`).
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

- **`phase1/host-session` (phase 1, the host wiring).** `app/perform` (`tp_perform`, decision 24) owns the set, the
  transport and the launcher and is the host's `BlockSink`: one session block per device callback, the clock taken
  before the transport advances, the launcher drained and advanced, and every event handed to a `PadOutput` as a
  `PadEvent` with the frame it lands on. `PadOutput` is where the engine's scheduled pad start goes (decision 19); the
  app runs `EnginePads` (the engine, with each clip's file in its pad pool) and a test runs a recorder. The window is the clip grid — a scene button per row, a pad per
  track, a stop row, PLAY/STOP, the tempo and a launch log — drawn from the launcher's published state, with a press
  starting the transport and `session::starterSet()` as the set a session opens with. `tests/test_host_session` proves
  the wires: a mid-bar press on a bar line at frame 96000, a 96000-frame loop restarting at 192000 as a `Retrigger`, a
  stop slot at 384000, the transport's frame equal to each block's start (0 mismatches), and a launch from the real
  null-device callback on a 1/16 line. `tests/test_ui` presses through the grid and finds the launch in the log, and its last
  section drives a real mouse press on a pad (a position, a button down, a frame; a button up, a frame) aimed at
  `Ui::cellBox()`, from a queued launch to playing to a gate clip's stop at frame 96000; `ctest` 9/9. Not yet audible: nothing is handed to the engine until the pad-start PR lands. The Android CMake
  root compiles `app/perform`'s sources into its one library rather than linking `tp_perform`.

- **`phase1/clip-import` (phase 1, a clip's length from its file).** `app/session/audiofile.{h,cpp}`, part of
  `tp_session`: `readAudioFileInfo()` reads a WAV's RIFF/WAVE header — the chunks' sizes, no samples and no decode —
  and `importClipAudio()` fills a clip's `audio`, `frames` and `rate` from it, so a clip's length is the file's
  instead of the starter set's nominal bar. PCM at 8, 16, 24 and 32 bits and float at 32 and 64, including
  `WAVE_FORMAT_EXTENSIBLE`, chunks in any order and the ones it does not use skipped; a compressed codec, a streamed
  file that never wrote its length, a file cut short, a data chunk that is not whole frames and a rate outside
  `kMinRate .. kMaxRate` are refused with a reason, and a refused file leaves the clip as it was. `setRelativePath()`
  decides what the set stores: relative to the set's folder when the file is inside it, forward slashes, the path as
  given when it is not. `tests/test_clip_import` writes the WAVs itself — real headers, real chunk sizes, silence for
  samples — and takes a file's length through a clip, the set's JSON and `Clip::lengthFrames()`; `ctest` 10/10. Not
  done: nothing in the app chooses a file yet, so the grid still opens `starterSet()`'s audio-less clips, and nothing
  is audible (decision 19).

- **`phase1/clip-import-app` (phase 1, the app's side of clip import; decision 26).** `--set FILE.tpset` in
  `thunder_perform_dev`, `thunder_perform_shot` and both desktop shells loads the set through `Perform::loadSet`
  (the audio stops first), keeps the file's folder as the base a set's stored audio paths resolve against, and opens
  `starterSet()` without the flag. The grid has an import footer: pressing a pad picks it (a white hairline), the path
  field and its IMPORT button run `importClipAudio()` on the clip with the set folder — on a copy of the set that
  `Perform::setSet` adopts, because the launcher reads the set on the audio thread — and a refusal's reason appears in
  the state line. Decision 26: the footer re-checks a stored file once per selection or stored-path change, never per
  frame and never on the audio path, and the import re-reads the header, so the footer's cached answer can never let a
  bad file in. `setFolderFor()`/`resolveSetPath()` live next to `setRelativePath()` in `app/session/audiofile`.
  `tests/test_clip_import` covers both path helpers (62 checks); `tests/test_ui` writes a real WAV and `.tpset` and
  drives load → pick with a mouse press → import → a missing file → a pad with no clip (55 checks); `ctest` 10/10 on
  Linux and in a comma locale. Not done: a native dialog per shell, the Android `SAF` picker, and a Save action (the
  import changes the open set only; `saveSet` is not wired to a button yet).

- **`phase1/file-dialog-save` (phase 1, the rest of clip import; decision 28).** `Ui::setFileChooser()` takes a plain
  function pointer and the shell's own pointer, because the shared UI cannot open a dialog: Win32's
  `GetOpenFileNameW`/`GetSaveFileNameW` are owned by the window's HWND (`OFN_NOCHANGEDIR` keeps the process's working
  directory, which the app's relative paths assume; `comdlg32` is linked), and macOS's `NSOpenPanel`/`NSSavePanel` run
  modal with `-drawInMTKView` held off, so a display-link callback cannot start a second ImGui frame under the one that
  opened the panel. The footer's BROWSE fills the path field and imports through the same `importSelected()` a typed
  path uses; a cancelled dialog is `false` with no error, a failed one is an error. SAVE writes the open set — imports
  and the tempo the transport is at — to the file it came from, or asks the shell for a path when the set has none and
  adopts it, so the next SAVE does not ask; a save into another folder re-bases each stored audio path through a copy
  adopted by `setSet`, the way an import does, and an absolute path stays as stored. `tests/test_ui` gains a stand-in
  chooser: purpose, title, suggested name and folder, cancel, failure, BROWSE into the picked pad, SAVE to the `--set`
  file with a reload proving the import is in it, and a starter set whose first SAVE asks once; `ctest` 10/10 on Linux
  and in a comma locale. Not verified here: the Windows and macOS shells are compiled nowhere in this workspace, so
  CI's three-platform job is their first build; Android's `SAF` picker is not done and uses the same seam.

- **`phase1/android-saf` (phase 1, the phone's picker; decision 29).** Android's Storage Access Framework through the same
  `FileChooser` the desktop shells install. `ThunderActivity` (`app/src/main/java/app/thunderperform`) is the app's one
  Java class: `android.app.NativeActivity` does not forward `onActivityResult` and `ANativeActivity` has no callback for
  it, so the class overrides that one method and forwards the result; `saf.cpp` registers the native method with
  `RegisterNatives` on the activity's own class (a `Java_…` symbol would not resolve: NativeActivity `dlopen`s the
  library, so the app's class loader never sees it), starts `ACTION_OPEN_DOCUMENT` for `audio/*` from the frame thread,
  and waits for the Java main thread's answer with a ten-minute cap. The answer is a `content://` URI and a set stores
  paths (decision 25), so the bytes are copied into a temporary file in the app's own storage first and
  `readAudioFileInfo` decides there — a file
  the import would refuse is deleted and nothing lands in the set or the media folder — then into `<set folder>/media/`
  (or the app's own `media` for a set with no folder, which stores an absolute path) under the provider's `DISPLAY_NAME`
  through `uniqueImportPath()`, which never overwrites a file a clip points at and cannot be made to choose the folder.
  The footer's import takes that path exactly as a typed one. SAVE on the phone is refused with a reason (a SAF document
  is not a path; that is its own slice). Lifecycle commands queue while the picker is open and are handled after the
  frame returns — pumping them inside would let a `TERM_WINDOW` tear the `Ui` down under the frame that opened it.
  `tests/test_clip_import` covers `uniqueImportPath()` (7 checks: numbering, a display name that is a path, dot names);
  `saf.cpp` and `main_android.cpp` compile with NDK r27's clang (arm64-v8a, API 29, `-Wall -Wextra`) and
  `ThunderActivity.java` with `android.jar` 35 (`-Xlint:all`) in this workspace; the APK and the picker on the Fold are
  not verifiable here.

- **`phase1/android-set-file` (phase 1, the phone's set; decision 30).** The phone keeps its set in the app's own
  storage: `saf.cpp`'s answer to `FilePurpose::SaveSet` is `<the app's private storage>/performance.tpset`, so the
  footer's SAVE writes the open set, imports and tempo included, instead of refusing, and the second SAVE needs no
  answer. `main_android.cpp` asks for the same path and opens the file with `Ui::loadSet()` before the audio starts,
  so an import made with the picker is still there after a restart; a first start has no file and keeps the starter
  set, and a file that will not load leaves it open and logs the reason. The set and its `media` copies share the one
  folder the app can write without a permission, and a set with no folder already names them absolutely (decision 25),
  so the first save moves nothing. `saf.cpp` and `main_android.cpp` compile with NDK r27's clang (arm64-v8a, API 29,
  `-Wall -Wextra`) and `ctest` is 10/10 on Linux; CI run 59 is green on all six jobs, the APK included. Not verified:
  SAVE and the picker on the Fold, which are Matt's test.

- **`phase1/android-set-open` (phase 1, a set from elsewhere; decision 31).** The footer's OPEN button asks the shell's
  dialog for a `.tpset` (`FilePurpose::OpenSet`) and runs the same `loadSet()` a `--set` path does: the audio stops, the
  file's folder becomes the base for its stored audio paths, and SAVE writes that file. The Windows and macOS dialogs
  show the `.tpset` filter (the import keeps `.wav`), and a build with no dialog shows no OPEN button. On the phone
  `saf.cpp` picks the document with `ACTION_OPEN_DOCUMENT` and `*/*` (a `.tpset` has no registered type), copies the
  bytes through the same `copyDocument()` the audio import uses, and has `session::loadSet()` parse them: a file that
  is not a set is deleted with the parser's reason and the phone keeps the set it had, and only an accepted set replaces
  `performance.tpset`. The picker code is now one `pickDocument(mime, copy)` for both purposes. `test_ui` gains an OPEN
  section (the purpose the dialog is asked with, the loaded set and its tempo, a cancel, a file that is not a set);
  `ctest` 10/10 on Linux, and both Android files compile here. CI run 60 is green on all six jobs — the Windows and
  macOS jobs build each shell's new `.tpset` filter, and the APK builds the Android side. Not verified: OPEN and the
  picker on the Fold, which are Matt's test.

**And sets that came from elsewhere (`phase1/android-set-open`, decision 31).** The footer has an OPEN button beside
SAVE. It asks the shell's dialog for a `.tpset` (`FilePurpose::OpenSet` on decision 28's seam) and runs the same
`loadSet()` a `--set` path does, so a picked set keeps its folder and SAVE writes it back. On the phone the picked
document is copied into the app's storage, the set's own parser must accept it there, and only then does it replace
`performance.tpset`; a file that is not a set is deleted with the parser's reason, and the phone keeps the set it had.
The Windows and macOS shells show the `.tpset` filter for it. `ctest` 10/10, with an OPEN section in `test_ui`.

## Next

1. The engine's scheduled pad start as a small PR into `thunder-plus/native` (`docs/DECISIONS.md` 19) — the one thing
   between the grid and a sound. `PadOutput::padEvent` is the single place it plugs in.
2. The phase 1 reviews: `docs/PR-PHASE-1.md` names the eight branches and their order; #1–#4 merge independently of
   #5–#8.
3. Clip import's app side is complete — the footer (`phase1/clip-import-app`), a native dialog per desktop shell and
   SAVE (`phase1/file-dialog-save`, decision 28) — and on the phone through the `SAF` picker (`phase1/android-saf`), its
   own set file (`phase1/android-set-file`, decision 30) and a set from elsewhere (`phase1/android-set-open`, decision
   31). Then the mixer and crossfader UI, then the Fold's touch results for the grid and the Android input decision.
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
- **How a clip's file is chosen, and whether a set re-checks one**: decided as 26 on `phase1/clip-import-app` — the
  app has a `--set` path, the grid's footer types a path and imports it, and the stored file is re-checked only there,
  once per selection, never per frame or on the audio path. What is still a product call for Matt is the polish: a
  native file dialog per desktop shell, the Android `SAF` picker, and a Save action for the set (the import changes the
  open set only today).
- **Review of the UI choice**: the app is native (Dear ImGui) rather than web views like the native port
  (`docs/DECISIONS.md` item 15). If the reviewer wants platform-native widgets instead, that is a phase 0 decision to
  reopen, not a phase 1 detail.
