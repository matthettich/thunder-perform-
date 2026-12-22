# Pull requests, phase 1

The agent that does this work can push branches but cannot open pull requests, comment or merge (decision 1). This is
the phase 1 half of that arrangement — the phase 0 half is [PR-PHASE-0.md](PR-PHASE-0.md) — so every branch can be
reviewed and merged without anyone reconstructing it from the log.

**Order.** Phase 0's branches first (engine submodule, app skeleton, CI, native UI, review fixes; see
[PR-PHASE-0.md](PR-PHASE-0.md)). Then:

| # | Branch | Based on | What it is |
|---|---|---|---|
| 1 | `phase1/session-core` | `phase0/review-fixes` | The set model and its `.tpset` file, the transport, the launch scheduler, and the thread contract across all three. Decisions 16–23. |
| 2 | `phase1/session-test-links` | `phase1/session-core` | Review finding 1: the session's tests link `tp_session`, not `tp_host`, so they no longer carry the engine. |
| 3 | `phase1/tap-reset` | `phase1/session-core` | Review finding 2: the tap-reset window is three seconds, written as seconds. |
| 4 | `phase1/tojson-guard` | `phase1/session-core` | Review finding 3: `toJson` refuses a set `valid()` refuses, instead of writing `"bpm":nan`. |
| 5 | `phase1/host-session` | `phase1/session-core` | The grid on the audio clock: `app/perform` (`tp_perform`), the host's `BlockSink`, the `PadOutput` seam for the engine's scheduled pad start, the clip-grid window and `session::starterSet()`. Decision 24. |
| 6 | `phase1/clip-import` | `phase1/host-session` | A clip's length from a real audio file: `app/session/audiofile.{h,cpp}` reads a WAV's RIFF/WAVE header and `importClipAudio()` fills the clip's `audio`, `frames` and `rate`, with `tests/test_clip_import`. Decision 25. |
| 7 | `phase1/clip-import-app` | `phase1/clip-import` | The app's side of clip import: `--set FILE.tpset` in the dev harness, the shot tool and both desktop shells (`Perform::loadSet`, the folder = the file's parent, `starterSet()` without it), the `setFolderFor()`/`resolveSetPath()` helpers, and the grid's import footer — a path field that imports a WAV into the pad picked last and says why a file is refused. Decision 26. |
| 8 | `phase1/file-dialog-save` | `dev` (it holds 1–7) | The rest of the clip-import slice: `Ui::setFileChooser()` and a native dialog in each desktop shell (Win32 `GetOpenFileNameW`/`GetSaveFileNameW` with `comdlg32`, macOS `NSOpenPanel`/`NSSavePanel`), the footer's BROWSE, and SAVE writing the set back to its own file or asking once where it should go. Decision 28. |
| 9 | `phase1/android-saf` | `phase1/file-dialog-save` | Android's document picker through the same seam: `ThunderActivity` (the app's one Java class) forwards the activity result to `saf.cpp`, which opens `ACTION_OPEN_DOCUMENT` for audio, copies the document into the set's media folder once the WAV header accepts it, and hands that path to the footer's import. Decision 29. |
| 10 | `phase1/android-set-file` | `phase1/android-saf` | The phone's set file: SAVE writes `<the app's private storage>/performance.tpset` instead of refusing, and `main_android.cpp` opens that file before the audio starts, so an import survives a restart. Decision 30. |
| 11 | `phase1/android-set-open` | `phase1/android-set-file` | A set from somewhere else: the footer's OPEN asks the shell for a `.tpset` and loads it as `--set` does; on the phone the picked document is copied into the app's storage and parsed before it replaces the phone's set file. Decision 31. |
| 8 | `phase1/mixer-crossfader` | `dev` (`5015ea5`) | The mixer band: `session::MixerState` (per-track volume, pan, mute, solo, crossfader side, plus the crossfader and its curve, all atomics), `Perform::mixer()`, `saveSet` writing the faders and the import carrying them across its swap, `Ui::mixBox()` and the band under the grid, each fader with its number. Then SAVE (`Ui::saveSet`/`saveOpenSet`, `Ui::saveBox()`) on the set's state row: it writes the `.tpset` the set came from, faders and tempo included, and refuses with a reason when there is none. Decision 28. 8 is independent of 2–7: it starts from `dev`, which already holds 1, 5, 6 and 7. |

2, 3 and 4 are independent of each other and of 5, and merge in any order after 1. 6 adds `session/audiofile.cpp` to
`tp_session` (and to the Android CMake root), one test target, and docs; it does not touch a file 1–5 changes except
the docs, so it can merge before or after 5. 7 is stacked on 6 and touches `app/ui`, the two desktop shells, the two
Linux dev tools, the path helpers in `audiofile.{h,cpp}` and its own tests, so it merges after 6 by itself. 5 touches
`tests/CMakeLists.txt` (adds a target), `app/session/session.{h,cpp}` (adds the starter set) and `app/session/
transport.cpp` does not change at all; 2–4 touch different parts of the same files, so the merges should be clean.
Where they do overlap, both sides are wanted — nothing is superseded.

**What to look at, branch by branch.**

- **1, the session core.** `app/session/launcher.cpp`'s `advance()` (does it allocate? it must not) and the press
  queue's single-producer rule; `app/session/transport.cpp`'s anchor arithmetic (a tempo change keeps the beat);
  `tests/test_session_threads` and the `tsan` CI job; decisions 18 and 23, which are the two places the plan left a
  timing question open.
- **2–4, the review findings.** One commit each; the diff is the whole argument.
- **6, clip import.** `readAudioFileInfo()`'s chunk walk — fmt and data in either order, padded chunks, the
  extensible subformat — and each refusal's reason; `importClipAudio()` writing nothing when the header fails;
  `setRelativePath()`'s rule for a file outside the set. Nothing in the app chooses a file yet: this is the model and
  its test, and the dialog (or the path the phone hands over) is the next slice.
- **5, the host wiring.** `app/perform/perform.cpp`'s `advanceBlock()` — the order (`now()`, then
  `transport.advance()`, then `launcher.advance()`) and the fact that the block's frame is the transport's;
  `PadOutput` being the only place an event becomes an engine call; the UI drawing the launcher's published state and
  never its own click; `session::starterSet()` having no audio in it, which is honest and temporary.
- **8, the mixer band.** `MixerState`'s atomics and the two ways the set and the mixer meet (`Perform::saveSet`
  writing them, `Ui::importSelected` carrying them across a swap); `audible()`/`soloed()`/`trackGain()` as the single
  place the rules live, and the linear volume fader with unity at the engine's 224 (decision 28's "what it costs");
  the band's layout arithmetic — it shares the grid's columns, so the grid's `reserve` now pays for it — and
  `Ui::mixBox()` returning the rect each control was actually drawn at, which is what the test presses. Then SAVE:
  `Ui::saveOpenSet` writing through `Perform::saveSet` with `setPath_` set only by `loadSet` (a successful save), the
  "no set file" refusal that writes nothing, and `Ui::saveBox()`; the test moves a fader with a click, presses SAVE
  with a click and reads the `.tpset` back — the end-to-end path a restart takes.
- **7, the app's import.** `Ui::importSelected()` importing into a *copy* of the set and `Perform::setSet` adopting
  it (the launcher reads the set on the audio thread, so an in-place edit would race); `loadSet()` keeping the set's
  folder only when the load succeeded; the footer's stored-file check running once per selection, not per frame
  (decision 26); the shells' `--set` parse reaching the same `Ui::loadSet`; `tests/test_ui`'s load → pick → import →
  refusal path with a WAV it writes itself.
- **8, the dialog and SAVE.** `Ui::setFileChooser()`'s contract (a function pointer, the shell's own pointer, a cancel
  that is not an error) and `browseImport()`/`save()` sharing `importSelected()`'s copy-and-adopt path; `save()`'s
  folder rule (only a set with no file can change folders, and then each relative stored path is re-based); the
  Windows `OFN_NOCHANGEDIR`; the macOS `gDialogOpen` guard, which is what stops a display-link callback from starting a
  second frame under the one that opened the panel.
- **9, the phone's picker.** `ThunderActivity` being the only Java and doing only the forward; `RegisterNatives` on the
  activity's class rather than a `Java_…` symbol (NativeActivity `dlopen`s the library); the wait on the frame thread
  with the Java main thread free, and the lifecycle commands it deliberately does not pump; the copy into `media/`
  after the header check and `uniqueImportPath()`'s naming.
- **10, the phone's set file.** `setPath()` being one name shared by SAVE and the start of the app; why a
  `FilePurpose::SaveSet` answer is a path and not a SAF document; `loadSet()` running before `start()` and a bad file
  leaving the starter set open; the first save moving nothing (the set already names its media absolutely).
- **11, a set from elsewhere.** `Ui::openSet()` ending in the same `loadSet()` as `--set`; `pickDocument(mime, copy)`
  replacing the audio-only picker; the parser running on the temporary before `performance.tpset` is written over;
  OPEN having no prompt (the phone keeps one set); the desktop `.tpset` filters.

**Checks.** Every branch is green on its own base, on Linux with the null output: `ctest` 8/8 for 1–4, 9/9 for 5 (which adds `tests/test_host_session`), 10/10 for 6
(which adds `tests/test_clip_import`) 10/10 for 7 (which extends both `test_ui` and `test_clip_import`) 10/10 for 8 (which extends `test_ui` with the
dialog sections) and 10/10 for 9 (whose `test_clip_import` additions cover `uniqueImportPath()`; its Android code is
compiled with the NDK's clang and its Java class with `android.jar`, in the agent's workspace). The
(which adds `tests/test_clip_import`), 10/10 for 7 (which extends both `test_ui` and `test_clip_import`) and 10/10 for
8 (which adds 32 checks to `test_ui`'s mixer and SAVE sections). The
commands are in the pick-up note at the top of
[PROGRESS.md](PROGRESS.md). CI's three-platform job arrives with `phase0/ci`, so all of these branches have it; the
Android job is the first build of 5's Android CMake change (that file is compiled nowhere in the agent's workspace —
there is no NDK there), and 7's shells are first compiled by CI's Windows and macOS jobs. 9's C++ and Java compile
here, but Gradle, the APK and the Fold are CI's and Matt's. That job's first run reported two things the workspace
could not see; both are fixed on `phase1/android-saf`: the Android CMake now generates the font headers `ui.cpp`
includes (`tp_fonts`, as the desktop build does), and the three test checks that compared a forward-slash path with a
Windows temp path compare `generic_string()`. The Windows `Tests` step also writes `test.log` and turns a failure into
annotations, so a red test is readable without the login-only log. With those in, run 58 is green on all five jobs,
the APK included. 10 is 10/10 on Linux (it changes no shared code), its two Android files compile with NDK r27's clang,
and its CI run (59) is green on all six jobs, the APK included. 11 is 10/10 on Linux with an OPEN section in `test_ui`
and both Android files compile here; its CI run (60) is green on all six jobs, the two shell dialogs and the APK
included.

**Not done here.** Nothing is audible yet: a launch is exact and drawn, and it reaches `NullPads`. Making a clip
sound needs the engine's scheduled pad start (decision 19), which is a PR into `thunder-plus/native` that the agent
cannot open or merge either; clip import is complete on the desktop — 6 its model, 7 the footer, 8 the native
dialogs and SAVE — and on the phone through the picker (9), the app's own set file (10) and a set from elsewhere (11).
The Fold's run of the picker, SAVE and OPEN is Matt's test, and a whole set with its audio needs a SAF folder pick
(decision 31).
cannot open or merge either; clip import's model is 6 and its app side is 7, so a file can be typed into the grid
today, while a native dialog (or the phone's `SAF` picker) and a Save action for the imported set are the next polish.
8 has the band and its rules, but no per-track audio: the engine's mixer is phase 3, and the band's values wait for it.
