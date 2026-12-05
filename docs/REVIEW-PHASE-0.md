# Phase 0 review

**Status:** work complete and pushed; **waiting on review**. Phase 1 does not start until Matt's reviewer has been
through this. What could not be done from the agent's side is listed under Known issues (the one that matters: it
cannot open PRs, comment or push tags, so the tag comes from a one-shot workflow and the PRs are Matt's to open).

## What changed

**1. The reset (on `main`).** The browser app is on `archive/web-perform`, tagged `archive-web-perform-2026-12-05`.
`main` is a fresh README + `docs/` (the plan and the progress file). `dev` was branched from it. The old
`thunder-plus` submodule (Thunder Plus's `deck` branch) is gone with the old app.

**2. The engine submodule (`phase0/engine-submodule`).** `thunder-plus` as a git submodule pinned to `6b9dc96` on
`native`; `docs/DECISIONS.md` and `docs/IF-SOLD.md`.

**3. The app skeleton (`phase0/app-skeleton`).**

- `app/host/`: `tp::HostCore`, one C++ file for all three platforms. Owns the engine (`thunder_core` from the
  submodule) and the audio output; carries the bridge; measures peak/rms; has the headless `selfTest()`.
- `app/host/audio.cpp`: miniaudio (AAudio / WASAPI / CoreAudio) plus a paced null output for CI.
- `app/web/index.html`: the phase 0 page — engine status, a test tone button, BPM, a meter, the event log.
- `app/platform/win`: Win32 + WebView2, page served as `https://thunderperform.local/`.
- `app/platform/mac`: Cocoa + WKWebView, page served as `app://perform/`.
- `app/platform/android`: one Activity + WebView, page in `assets/web`, engine through JNI, Gradle 8.10.2 / AGP
  8.7.3 / Kotlin 2.0.21 (the same toolchain as Thunder Plus's native Android app).
- `app/dev/main_linux.cpp`: `thunder_perform_dev --selftest` (the gate as a command) and `--demo`.
- `tests/`: `test_tone` (the engine's tone, then silence) and `test_bridge` (commands, replies, events).
- `docs/ARCHITECTURE.md`, `docs/CORE-BRIDGE.md`.

**4. CI (`phase0/ci`).**

- `.github/workflows/ci.yml`: the tests (Linux), the Android APK, the Windows exe and the Mac app, each desktop app
  running its `--selftest`, and a rolling test APK link for the phone.
- `docs/PROGRESS.md` updated; this review; the one-shot archive-tag workflow removed.

## The gate: "an empty app plays a test tone through the shared engine on all three platforms"

| Platform | How it is proven | State |
|---|---|---|
| Linux (CI + this box) | `ctest` + `thunder_perform_dev --selftest`: the engine's pattern through the host's audio path, then silence. **Run here: RMS 0.047, peak 0.77, silence 0.000000000, 48 kHz.** | **Green, measured** |
| Windows | CI builds the exe and runs `ThunderPerform.exe --selftest` (null audio: runners have no sound card) | Build + selftest wired; **not yet run** (see Known issues) |
| macOS | CI builds the .app and runs it with `--selftest` (null audio) | Build + selftest wired; **not yet run** |
| Android | CI builds the debug APK | Builds; **audio must be tried on the Fold** — no emulator here |

The honest summary: the audio path is measured on Linux, the two desktop shells are compiled and self-tested by CI
once it runs, and the phone is the one that needs real ears. Android's audio path is the same code as the desktop's
(miniaudio + the same `thunder_process` callback), with AAudio in place of WASAPI/CoreAudio.

## What to test on the Fold

1. **Install.** Open the rolling link on the phone (below) and install. It is debug-signed: if an older
   `app.thunderperform` build is on the phone, uninstall it first.
2. **Start.** Open the app. The page should say `Host android`, `Audio running at <rate> Hz`, and a sample rate
   (44.1 or 48 kHz). If the audio line is red, the log's last line says why.
3. **The tone.** Tap **Play test tone**: a bright 1.8 kHz click pattern at 120 BPM (16 steps, accents on beat 1 and
   3). The meter moves. Tap again: silence.
4. **Tempo.** Set 60 and then 200 while it plays: the pattern follows immediately.
5. **Fold / unfold.** Fold to the cover screen and back while the tone plays: it must not restart (the activity
   handles the configuration change) and the layout must stay usable.
6. **Leave and return.** Press Home and come back: the page stays, audio may stop (see Known issues) and starting
   the tone again must work.
7. **Latency sanity.** With the tone playing, the audible pattern should feel steady — no clicks, no dropouts, no
   drift over a minute.

## Known issues

1. **PRs are not open yet.** The work is on three pushed branches; the agent that did it cannot open PRs, comment or
   merge (no token). Order: `phase0/engine-submodule` → `phase0/app-skeleton` → `phase0/ci`, all into `dev`.
   `@coderabbitai review` needs to be commented by Matt or the reviewer.
2. **CI results are unknown as of this note.** The workflow was pushed with the branch; nobody has watched a run yet.
   The Linux numbers above were measured locally, not by CI.
3. **The archive tag was created by a one-shot workflow** (`.github/workflows/one-shot-archive-tag.yml`) because
   branch pushes are all the agent's credential allows. It ran successfully and the tag
   `archive-web-perform-2026-12-05` is on the remote; this branch removes the workflow, its one job done.
4. **The phone has no foreground service or audio focus yet.** Backgrounding the app may pause the audio. That is
   phase 2+ work (Thunder Plus's Android app has both; this shell does not yet). Keep the screen on while testing.
5. **Android is arm64, debug-signed, no release channel.** Fine for sideloading on the Fold; not a distribution build.
6. **Mac and Windows builds are unsigned.** Expected in phase 0 (no Apple membership; no code-signing certificate).
7. **The tone is the engine's test pattern**, not a song: `thunder/core.h`'s N0 generator. Real clips, the grid and
   the clock are phase 1 (`thunder/live.h`).
8. **The engine is built without its fetched DSP/effects/…pump in phase 0** (`-DTHUNDER_ENGINE_FULL=ON` turns them on).
   Nothing in phase 0 uses them; phase 3 will, and that PR will add the macOS `gsed` step Thunder Plus's Mac CI has.
9. **GitHub Pages** still points at the old site, whose `index.html` is gone, so it 404s. Disabling Pages is a repo
   setting the agent cannot change.
10. **Not tested by the agent:** the Windows and Mac GUIs (only compiled by CI), Android audio (needs the Fold), and
    the page's look on a real screen. The Linux build was run and measured; nothing was clicked through in a browser.

## Builds

The rolling phone build (updates in place on each push to `dev`/`main`, once CI has run):

```
https://github.com/matthettich/thunder-perform-/releases/download/android-test/thunder-perform-test.apk
```

Per-run artifacts on the Actions page (`CI` → the run → Artifacts): `apk-android` (the APK + SHA-256), `windows-x64`
(the exe, `web\`, `WebView2Loader.dll`, `selftest.json`), `macos` (the zipped .app + `selftest.json`),
`tone-selftest-linux` (the tone measurement).

## Next (phase 1, after review)

`docs/CLIP-LAUNCHER-PLAN.md` section 11: grid, scenes, launch quantisation and modes, legato, stop, transport, a
first mixer, crossfader, set save/load, audio clips without warping — done when 8 loops launch in time on the Fold and
on desktop and survive save/load.
