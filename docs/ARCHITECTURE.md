# Architecture

Thunder Perform is a thin app around one engine. The engine is not a copy: `thunder-plus/` is a git submodule
pinned to a commit on Thunder Plus's `native` branch, and every platform compiles `thunder-plus/native/core`
unchanged. Everything Thunder Perform adds sits either above it (the page) or beside it (the host).

```
              ┌──────────────────────────────────────────────────────────────┐
              │ app/web — one page: the grid, scenes, mixer, editor (phase 1+)│
              └───────────────────────────┬──────────────────────────────────┘
                                          │  the bridge: line-delimited JSON
                                          │  page → host (commands), host → page (events)
   ┌──────────────────────────────────────┴───────────────────────────────────────┐
   │ app/host — tp::HostCore (C++, the same file on all three platforms)          │
   │   owns the audio output (miniaudio) and the engine (thunder_core)            │
   └───────────────┬───────────────────────────┬──────────────────────────────────┘
                   │                           │
   ┌───────────────┴─────────┐   ┌─────────────┴────────────┐
   │ platform shells         │   │ thunder-plus/native/core │  (submodule, unchanged)
   │ app/platform/win        │   │ sequencer · voices · mix ·│
   │ app/platform/mac        │   │ master · fx · render API  │
   │ app/platform/android    │   └─────────────┬────────────┘
   └─────────────────────────┘                 │
                                     miniaudio → AAudio / WASAPI / CoreAudio
```

## The threads

| Thread | What runs on it | Rules |
|---|---|---|
| **Audio** (the device's own callback thread) | `HostCore::onAudio` → `thunder_process`, the meters | No allocation, no locks, no I/O, no logging. The engine's contract, unchanged from Thunder Plus. |
| **UI** (the platform's main thread) | The web view; `HostCore::handle` (commands) and `HostCore::drain` (events) on its timer | One producer for commands, one consumer for events: the engine's two ring buffers require exactly that. |
| **Control / one-shot** | `HostCore::start` / `stop`, file and render work as it arrives (phase 6) | Never touches the engine's audio state while a callback can run: `stop()` closes the device first, then destroys the engine. |
| **Web view's script thread** | The page's JavaScript, and on Android `Engine.post` through JNI | Posts commands only; it never renders audio. |

The meters are atomics written on the audio thread and read on the UI thread (`peak_`, `sumSquares_`, `frames_`).
Everything else that crosses a thread goes through the engine's own single-producer / single-consumer rings
(`thunder_post` / `thunder_poll`): that is the whole reason the engine is used rather than a fresh audio graph.

## The audio graph (phase 0)

```
thunder_process(core, L, R, frames)  →  interleave  →  device buffer
```

`thunder_create(sampleRate, blockFrames)` is made for the rate the device reports, once, when the page sends
`audio.start`. `thunder_process` is the only engine call on the audio thread; it fills a stereo pair, and the host
interleaves it into the device's buffer (miniaudio asks for interleaved f32 stereo). Blocks larger than the host's
scratch are rendered in pieces of up to 4096 frames, so no callback shape can make the audio thread allocate.

Phase 1 replaces the test pattern with the real song: the mixer, buses, master chain and effects all already exist
in the engine (`native/core/src/mix`, `master`, `fx`); the host will give it a song snapshot and the clock, and the
graph becomes per-track → mix → master, entirely inside the engine. No per-track audio code belongs in the app:
the UI drives the engine, it does not process audio.

## Clips, tracks and engine instances

The plan's concepts (section 2) map onto the engine like this:

| Concept | Where it lives |
|---|---|
| **Set** (`.tpset`) | The page's model (phase 1), saved as JSON; a playable snapshot of its audio-side parts goes to the engine as `live.song_publish` does in Thunder Plus. |
| **Track** | A column in the grid; the engine's own track (mixer channel, sends, effects) once the song is published. |
| **Scene** | A row: a launch of every clip in it, one clock event. |
| **Clip** | The page's model. An audio clip becomes a pad (a buffer) in the engine's pad pool. A Thunder Plus clip becomes either a rendered stem set (phase 6) or a Live engine instance (phase 7). |
| **Live engine instance** | One `thunder_live` host per Live clip (phase 7), created and owned by the host, clocked from the same sample timeline. The plan caps these (1 on the phone by default, 4 on desktop). |

The engine has two APIs today:

- `thunder/core.h` — the minimal one (`create` / `process` / `post` / `poll`): a test core that plays a click
  pattern. It is what phase 0 uses, and it is how the audio path on all three platforms is proven.
- `thunder/live.h` — the real one: publish a song, play, tempo, mute/solo, effects, pads, meters, MIDI. This is what
  Thunder Plus's own Android and desktop shells drive, and what phase 1's clock and grid will drive.

## How the engine is shared

- **One copy, one pin.** `git submodule` at a commit on `thunder-plus/native` (`git -C thunder-plus log -1`). The
  submodule is the whole Thunder Plus repo so the engine's own third-party fetches, headers and tests come with it;
  only `native/core` (and its `io/vendor/miniaudio`) is built here.
- **No fork, no local patch.** A change the engine needs is a PR into `thunder-plus:native`, merged by Matt's
  reviewer, then the pin moves in one commit here (`git -C thunder-plus fetch && git -C thunder-plus checkout <sha>`,
  then commit `thunder-plus`). The engine's own CI and parity goldens run on that PR, not here.
- **The same build system.** CMake, as in Thunder Plus, with the engine's options set to Thunder Perform's policy:
  `THUNDER_WITH_LXR=OFF` (GPL-3.0-only, never shipped here), and the fetched DSP/effects/pump off in phase 0 (see
  `docs/DECISIONS.md`).
- **Same UI framework as the native port.** The native port's rule is *one UI, thin hosts*: the page is HTML in each
  platform's own web view (WebView2 on Windows, WKWebView on the Mac, Android's WebView on the phone), and the host
  only opens the window, the sound card and the files. Thunder Perform follows it exactly; there is no second UI
  toolkit and no native widget code.

## The bridge (page ↔ host)

One JSON object per line, in both directions, with a `t` naming the message. Phase 0's subset:

| Direction | Message | Meaning |
|---|---|---|
| page → host | `{"t":"audio.start"}` | Open the output and create the engine; the reply is `audio`. |
| page → host | `{"t":"audio.stop"}` | Close them. |
| page → host | `{"t":"test.play","bpm":120}` | Start the engine's test pattern (phase 0's test tone). |
| page → host | `{"t":"test.stop"}` | Stop it. |
| page → host | `{"t":"bpm","bpm":140}` | Set the tempo. |
| page → host | `{"t":"stats"}` | The meters, once: `stats`. |
| page → host | `{"t":"ping"}` | `pong`. |
| page → host | `{"t":"engine.post","json":"…"}` | Pass one command straight to the engine (used as the app grows). |
| host → page | `{"t":"hello",…}` | Once, on the first drain: platform, sample rate, block, engine pin. |
| host → page | `{"t":"audio","ok":true,"sr":48000}` | The output's state. |
| host → page | `{"t":"ack","for":"test.play"}` | A command was accepted. |
| host → page | `{"t":"stats",…}` | Sample rate, frames, peak, rms. |
| host → page | `{"t":"error","message":"…"}` | Refused, with a reason (never silence). |
| host → page | `clock`, `pos`, `song` | The engine's own events, forwarded untouched (the core writes them). |

Full table, versioning (`BRIDGE_V`) and the song/patch messages arrive in phase 1 with `docs/CORE-BRIDGE.md`.

## What each platform's shell does

| | Windows | macOS | Android |
|---|---|---|---|
| Page served from | `https://thunderperform.local/` (WebView2 virtual host → `web\` next to the exe) | `app://perform/` (WKURLSchemeHandler → `Resources/web`) | `file:///android_asset/web/` (Gradle copies `app/web`) |
| Page → host | `chrome.webview.postMessage` | `webkit.messageHandlers.tp.postMessage` | `window.TP.postMessage` (addJavascriptInterface) |
| Host → page | `PostWebMessageAsString` on a 50 ms timer | `evaluateJavaScript("window.__tpReceive(…)")` on a 50 ms timer | `evaluateJavascript` on a 50 ms `Handler` loop |
| Audio | miniaudio → WASAPI | miniaudio → CoreAudio | miniaudio → AAudio |
| `--selftest` | The engine's test tone, no window, exit 0/1 | Same | n/a (APK only; the JVM/device check is phase 1) |

## Linux

Not a shipping target. The Linux build exists so the shared host and the engine run in CI and on any Linux box with
no graphics and no sound card: `thunder_perform_dev --selftest` is the phase 0 gate, and `ctest` runs the same thing
plus the bridge tests. No ALSA backend is compiled, so the Linux build always uses the paced null output.
