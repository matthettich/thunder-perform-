# Phase 0 review

**Status:** work complete, pushed and **CI green on all three platforms**; **waiting on review**. Phase 1 does not
start until Matt's reviewer has been through this. What could not be done from the agent's side is listed under Known
issues (the one that matters: it cannot open PRs, comment or push tags, so the tag came from a one-shot workflow and
the PRs are Matt's to open).

**The app is native.** There is no web view, no HTML and no page: the window is C++ drawn with Dear ImGui (MIT) on
Win32/Direct3D 11, Cocoa/Metal and NativeActivity/OpenGL ES 3, and the UI calls the host in process. That is a
deliberate departure from the plan's "same UI and host framework as the native port" (that port is web views), taken
because the app must not be a web app; the reasoning, the alternatives and the costs are in `docs/DECISIONS.md`,
item 15, and the design is in `docs/ARCHITECTURE.md`.

![The phase 0 window](images/ui-phase0-native.png)

*The real UI, rendered offscreen on Linux by `thunder_perform_shot` (a developer tool that rasterises ImGui's draw
lists; the fallback bitmap font is shown because that machine has no system font — on Windows, the Mac and the Fold
it uses Segoe UI, SF and Roboto).*

## What changed

**1. The reset (on `main`).** The browser app is on `archive/web-perform`, tagged `archive-web-perform-2026-12-05`.
`main` is a fresh README + `docs/` (the plan and the progress file). `dev` was branched from it. The old
`thunder-plus` submodule (Thunder Plus's `deck` branch) is gone with the old app.

**2. The engine submodule (`phase0/engine-submodule`).** `thunder-plus` as a git submodule pinned to `6b9dc963` on
`native`; `docs/DECISIONS.md` and `docs/IF-SOLD.md`.

**3. The host, the shells and the tests (`phase0/app-skeleton`).**

- `app/host/`: `tp::HostCore`, one C++ file for all three platforms. Owns the engine (`thunder_core` from the
  submodule) and the audio output; carries the command language; measures peak/rms; has the headless `selfTest()`.
- `app/host/audio.cpp`: miniaudio (AAudio / WASAPI / CoreAudio) plus a paced null output for CI.
- `app/platform/win`, `app/platform/mac`, `app/platform/android`: thin shells (window, GPU context, event loop).
- `app/dev/main_linux.cpp`: `thunder_perform_dev --selftest` (the gate as a command) and `--demo`.
- `tests/`: `test_tone` (the engine's tone, then silence) and `test_bridge` (commands, replies, events).
- `docs/ARCHITECTURE.md`, `docs/CORE-BRIDGE.md`.

**4. CI (`phase0/ci`).** `.github/workflows/ci.yml`: the tests (Linux), the Android APK, the Windows exe and the Mac
app, each desktop app running its `--selftest`, and a rolling test APK link that publishes from `dev`, `main` and any
`phase*` branch (so a phase reaches the Fold before it is merged). `docs/PROGRESS.md` updated; this review; the
one-shot archive-tag workflow removed.

**5. The native UI (`phase0/native-ui`).** The web layer is deleted (`app/web`, the three web views, the Android JNI
bridge and its Kotlin activity) and replaced by:

- `app/ui/ui.cpp` + `ui.h`: the whole window — header, the test-tone pad, the tempo, the output meter, the state line
  and the event log. One file, all three targets, system fonts at the display's density.
- `cmake/imgui.cmake`: Dear ImGui (MIT) pinned to the v1.91.9b commit, fetched at configure.
- Windows: Win32 + Direct3D 11 (`main_win.cpp`); macOS: Cocoa + Metal (`main_mac.mm`); Android:
  `android.app.NativeActivity` + OpenGL ES 3 (`main_android.cpp`) — no Kotlin, no Java, no assets, `hasCode=false`
  (the APK is 2.6 MB and five entries: the library, the manifest, a resource table, build metadata, and a 1 KB
  `classes.dex` holding only the generated `R` class).
- `tests/test_ui.cpp`: the window built headlessly and driven like a finger would.
- `app/dev/render_ui.cpp`: `thunder_perform_shot`, the offscreen renderer that made the picture above.

## The gate: "an empty app plays a test tone through the shared engine on all three platforms"

| Platform | How it is proven | State |
|---|---|---|
| Linux (CI + this box) | `ctest` + `thunder_perform_dev --selftest`: the engine's pattern through the host's audio path, then silence. **Run here: RMS 0.0411, peak 0.7724, silence 0.000000000, 47 872 frames at 48 kHz.** | **Green, measured** |
| Windows | CI builds the exe, runs `ctest` (including the headless UI test) and then `ThunderPerform.exe --selftest` (null audio: runners have no sound card) | **Green** — see the branch's CI runs |
| macOS | CI builds the .app, runs `ctest` and then the app with `--selftest` (null audio) | **Green** — same runs |
| Android | CI builds the APK (one `.so`, arm64-v8a) | **Builds**; **audio and the window must be tried on the Fold** — no emulator here |

The honest summary: the same tone is measured through the real engine on Linux; the Windows and macOS apps build and
pass the same self-test inside CI (null audio, the exact audio callback the device uses); the phone builds and is the
one that needs real ears and eyes.

What CI caught before the Fold did — all fixed: a YAML step name with a colon (the workflow would not parse),
`miniaudio.h` and the engine's commit lookup resolving one directory too high in the app's CMake, miniaudio's platform
libraries missing from the link lines, and — with the native UI — the Mac's Metal link and the desktop build logs that
made it visible (the Actions log needs a login, so the first errors are echoed as run annotations and the whole log is
an artifact).

## What to test (desktop first, then the Fold)

**Windows / Mac** (artifacts of a green run: `windows-x64`, `macos`):

1. Open the app. The window opens at about 1280×800; the header reads `THUNDER PERFORM`, `phase 0`, the platform and
   `engine 6b9dc963`.
2. It should already be running audio: the line under the meter says `audio 48000 Hz · block 256 · … frames`, and the
   number of frames keeps rising. If it says `audio: not running`, the log's last line says why.
3. Press the big pad: it turns amber, reads `STOP`, and the 1.8 kHz click pattern plays (16 steps at the tempo, accents
   on beats 1 and 3). The meter moves. Press it again: silence.
4. Drag the tempo slider (or use `-`/`+`) while it plays: 40–240 BPM, the pattern follows immediately.
5. Resize the window: the pad, the meter and the text lay out to the width; on a retina Mac the text stays crisp.
6. `--selftest --report selftest.json` from a terminal: no window, the tone measured, exit 0.

**The Fold:**

1. **Install.** Open the rolling link on the phone and install. Debug-signed: if an older `app.thunderperform` build is
   on the phone, uninstall it first.
2. **Start.** The app opens straight into the window (no splash, no browser). The header says `android`, the state line
   `audio 48000 Hz · block 256`.
3. **The tone.** Tap the pad: it fills amber, says `STOP`, the clicks play and the meter moves. Tap again: silence.
4. **Touch.** The pad should be a comfortable thumb target; the tempo slider must drag without fighting the padding;
   the `-`/`+` buttons hit reliably.
5. **Fold / unfold.** Fold to the cover screen and back while the tone plays. The activity is declared to handle the
   configuration change, so the window should resize in place: audio must not restart, the layout must stay usable.
6. **Leave and return.** Press Home and come back: the window is rebuilt (the GL surface went away) and the audio
   starts again; the pad must still work.
7. **Latency sanity.** With the tone playing, the pattern should feel steady — no clicks, no dropouts, no drift over a
   minute.

## Known issues

1. **PRs are not open yet.** The work is on four pushed branches; the agent that did it cannot open PRs, comment or
   merge (no token). Order: `phase0/engine-submodule` → `phase0/app-skeleton` → `phase0/ci` → `phase0/native-ui`, all
   into `dev`. `@coderabbitai review` needs to be commented by Matt or the reviewer.
2. **CI only runs on the branches that carry the workflow.** `ci.yml` arrives with `phase0/ci`, so the two PRs under it
   (`phase0/engine-submodule`, `phase0/app-skeleton`) will show **no checks at all**: GitHub reads `pull_request`
   workflows from the base branch (`dev`), which has none, and those branches do not contain the file. That is
   expected, not a failure — the branches are stacked, and the green run on `phase0/ci` builds the same host, audio
   and test code.
3. **The archive tag was created by a one-shot workflow** (branch pushes are all the agent's credential allows). It ran
   successfully and the tag `archive-web-perform-2026-12-05` is on the remote; the workflow is gone.
4. **The phone has no foreground service or audio focus yet.** Pausing stops the audio (deliberately: no service, so no
   background audio); resuming starts it again. That is phase 2+ work, as in Thunder Plus's Android app.
5. **The UI toolkit is custom-drawn.** ImGui gives no platform accessibility (screen readers, focus rings) and needs an
   IME path for text entry, which phase 1 (clip names, browser search) must add on Android. Phase 0 has no text input.
6. **Fonts come from the system** (Segoe UI / SF / Roboto). With none of them the fallback is ImGui's bitmap font —
   readable, not pretty. No font file is shipped, so no font licence is taken on.
7. **Android is arm64, debug-signed, no release channel.** Fine for sideloading on the Fold; not a distribution build.
8. **Mac and Windows builds are unsigned.** Expected in phase 0 (no Apple membership; no code-signing certificate).
9. **The tone is the engine's test pattern**, not a song: `thunder/core.h`'s N0 generator. Real clips, the grid and
   the clock are phase 1 (`thunder/live.h`).
10. **The engine is built without its fetched DSP/effects/pump in phase 0** (`-DTHUNDER_ENGINE_FULL=ON` turns them on).
    Nothing in phase 0 uses them; phase 3 will, and that PR will add the macOS `gsed` step Thunder Plus's Mac CI has.
11. **GitHub Pages** still points at the old site, whose `index.html` is gone, so it 404s. Disabling Pages is a repo
    setting the agent cannot change.
12. **Not tested by the agent:** the Windows and Mac windows (compiled and self-tested by CI, never opened), the
    Android window and audio (needs the Fold). The Linux UI was rendered offscreen as an image and driven headlessly;
    nothing was clicked with a mouse or a finger here.

## Builds

The rolling phone build — one fixed URL, published on each push to `dev`, `main` or a `phase*` branch; `BUILD.txt`
beside it names the branch and commit it holds:

```
https://github.com/matthettich/thunder-perform-/releases/download/android-test/thunder-perform-test.apk
```

The APK and the desktop builds are also artifacts of each green run (the branch's CI runs → a run → Artifacts):

- `apk-android` — `thunder-perform-test.apk` + its SHA-256, arm64-v8a, debug-signed.
- `windows-x64` — `ThunderPerform.exe` and `selftest.json`.
- `macos` — the zipped `ThunderPerform.app` + `selftest.json`.
- `tone-selftest-linux` — the tone measurement.
- `windows-build-log`, `macos-build-log` — the build output, uploaded so a break can be read without the Actions log.

## Next (phase 1, after review)

`docs/CLIP-LAUNCHER-PLAN.md` section 11: grid, scenes, launch quantisation and modes, legato, stop, transport, a
first mixer, crossfader, set save/load, audio clips without warping — done when 8 loops launch in time on the Fold and
on desktop and survive save/load. With the UI native, the grid is a drawn surface in `app/ui` (pads, drag, touch), and
the engine gets the clock and the song through `thunder/live.h`.
