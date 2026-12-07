# Architecture

Thunder Perform is a thin native app around one engine. The engine is not a copy: `thunder-plus/` is a git submodule
pinned to a commit on Thunder Plus's `native` branch, and every platform compiles `thunder-plus/native/core`
unchanged. Everything Thunder Perform adds sits either above it (the UI) or beside it (the host).

There is no web view and no page. The interface is C++ (`app/ui`) drawn with Dear ImGui (MIT) by each platform's own
GPU API, and it calls the host in process — see `docs/DECISIONS.md`, item 15.

```
              ┌──────────────────────────────────────────────────────────────┐
              │ app/ui — the window: grid, scenes, mixer, editor (phase 1+)  │
              │ Dear ImGui, one file, all three targets                      │
              └───────────────────────────┬──────────────────────────────────┘
                                          │  direct C++ calls (same thread)
   ┌──────────────────────────────────────┴───────────────────────────────────────┐
   │ app/host — tp::HostCore (C++, the same file on all three platforms)          │
   │   owns the audio output (miniaudio) and the engine (thunder_core)            │
   └───────────────┬───────────────────────────┬──────────────────────────────────┘
                   │                           │
   ┌───────────────┴─────────┐   ┌─────────────┴────────────┐
   │ platform shells         │   │ thunder-plus/native/core │  (submodule, unchanged)
   │ app/platform/win  D3D11 │   │ sequencer · voices · mix ·│
   │ app/platform/mac  Metal │   │ master · fx · render API  │
   │ app/platform/android GL │   └─────────────┬────────────┘
   └─────────────────────────┘                 │
                                     miniaudio → AAudio / WASAPI / CoreAudio
```

## The threads

| Thread | What runs on it | Rules |
|---|---|---|
| **Audio** (the device's own callback thread) | `HostCore::onAudio` → `thunder_process`, the meters | No allocation, no locks, no I/O, no logging. The engine's contract, unchanged from Thunder Plus. |
| **UI** (the platform's main thread) | The ImGui frame, `HostCore::handle` (commands) and `HostCore::drain` (events) | One producer for commands, one consumer for events: the engine's two ring buffers require exactly that. Nothing here blocks on the audio thread. |
| **Control / one-shot** | `HostCore::start` / `stop`, file and render work as it arrives (phase 6) | Never touches the engine's audio state while a callback can run: `stop()` closes the device first, then destroys the engine. |

The meters are atomics written on the audio thread and read on the UI thread (`peak_`, `sumSquares_`, `frames_`).
Everything else that crosses a thread goes through the engine's own single-producer / single-consumer rings
(`thunder_post` / `thunder_poll`): that is the whole reason the engine is used rather than a fresh audio graph.

## The audio graph (phase 0)

```
thunder_process(core, L, R, frames)  →  interleave  →  device buffer
```

`thunder_create(sampleRate, blockFrames)` is made for the rate the device reports, once, when the UI starts the audio.
`thunder_process` is the only engine call on the audio thread; it fills a stereo pair, and the host interleaves it into
the device's buffer (miniaudio asks for interleaved f32 stereo). Blocks larger than the host's scratch are rendered in
pieces of up to 4096 frames, so no callback shape can make the audio thread allocate.

Phase 1 replaces the test pattern with the real song: the mixer, buses, master chain and effects all already exist
in the engine (`native/core/src/mix`, `master`, `fx`); the host will give it a song snapshot and the clock, and the
graph becomes per-track → mix → master, entirely inside the engine. No per-track audio code belongs in the app:
the UI drives the engine, it does not process audio.

## The session (phase 1)

`app/session` is the app's own model, in its own library (`tp_session`) above the host and with no engine, device or
window in it:

- **`Set`** (`session.h`): the performance — tempo, launch quantization, tracks and their mixer values, scenes,
  clips, and the grid that binds them. A `.tpset` is this object as JSON, written and read by the app's small parser
  (`app/session/json.cpp`): it checks a number against JSON's grammar itself and converts it with the engine
  submodule's vendored fast_float, so a set loads back to the very doubles it was saved from and a save -> load ->
  save is byte for byte the same file. The writer forces `.` as the decimal point, so neither side depends on the
  process locale, and a leading UTF-8 BOM is skipped. Phase 1 clips are audio without warping: a clip keeps its
  file's frames and rate, and `lengthFrames()` is a rate conversion, not a tempo change.
- **`Transport`**: the (frame, beat) position the launcher quantizes against. The beat is derived from the frames
  since the last tempo change rather than accumulated per block, so a long set cannot drift; tempo, nudge and tap
  tempo live here.
- **`Launcher`**: the launch state machine and the exact frames it fires on. A press is resolved to one device frame
  the moment it is queued (a tempo change retimes the queued launches from their beat), and `advance(blockStart,
  frames)` fills the launcher's own buffer with the launches and stops due inside one audio block — in frame order,
  each with its frame and, for legato, the offset into the new clip — and returns how many there are. That buffer and
  the per-track state the call compares against are sized once, so it allocates nothing and can run in the device's
  callback. Modes are trigger, gate, toggle and repeat, and a repeat's re-triggers are `Retrigger` events rather than
  launches of a new clip; scene launches and stop slots are in the same scheduler, and a scene launch holds nothing
  down, so a gate or repeat clip in its row plays once instead of waiting for a release that can never come.

The split is what lets the grid and the engine arrive separately: the grid (touch on the Fold, the mouse on the
desktop) will only turn a press into `requestLaunch()`; the audio side will call `advance()` and hand each event's
frame and offset to the host as the engine command's `at`. `tests/test_session`, `test_transport` and `test_launcher`
cover all three with no device, and `test_launcher` asserts the exact launch frame at 120, 131 and 137 BPM.

## Clips, tracks and engine instances

The plan's concepts (section 2) map onto the engine like this:

| Concept | Where it lives |
|---|---|
| **Set** (`.tpset`) | The UI's model (phase 1), saved as JSON; a playable snapshot of its audio-side parts goes to the engine as `live.song_publish` does in Thunder Plus. |
| **Track** | A column in the grid; the engine's own track (mixer channel, sends, effects) once the song is published. |
| **Scene** | A row: a launch of every clip in it, one clock event. |
| **Clip** | The UI's model. An audio clip becomes a pad (a buffer) in the engine's pad pool. A Thunder Plus clip becomes either a rendered stem set (phase 6) or a Live engine instance (phase 7). |
| **Live engine instance** | One `thunder_live` host per Live clip (phase 7), created and owned by the host, clocked from the same sample timeline. The plan caps these (1 on the phone by default, 4 on desktop). |

The engine has two APIs today:

- `thunder/core.h` — the minimal one (`create` / `process` / `post` / `poll`): a test core that plays a click
  pattern. It is what phase 0 uses, and it is how the audio path on all three platforms is proven.
- `thunder/live.h` — the real one: publish a song, play, tempo, mute/solo, effects, pads, meters, MIDI. This is what
  Thunder Plus's own Android and desktop shells drive, and what phase 1's clock and grid will drive.

## The interface

- **One UI, native.** `app/ui/ui.cpp` builds the whole window; each shell only owns a window, a GPU context and the
  event loop, and draws nothing itself. Widgets are drawn by ImGui into vertex buffers — the app looks the same on all
  three targets, and a pad or a waveform editor is drawn, not composed from platform controls.
- **Typography and scale.** The UI loads the platform's own UI font (Segoe UI, SF, Roboto) from its system path, at the
  display's pixel density, so text is crisp on a retina Mac and a 430 dpi phone; with no system font it falls back to
  ImGui's built-in bitmap font. No font file is shipped (and no font licence is taken on).
- **Touch first, pointer too.** The pad is a full-width target tall enough for a thumb; `ImGuiConfigFlags_IsTouchScreen`
  is set on Android. The same code is driven by a mouse on the Mac and Windows.
- **No state files.** `io.IniFilename` is null: the layout is fixed in code and the app writes nothing unless the user
  saves a set (phase 1).
- **The log in the window** shows the last eight commands and events with their JSON, which is what makes a bug on a
  phone diagnosable without a debugger.

## The host's command language

The UI calls `HostCore::handle` with the same one-line JSON commands the headless harness sends, and reads events from
`HostCore::drain` — one path into the engine, used by the app, `thunder_perform_dev`, and the tests alike. Phase 0's
subset (full table and versioning in `docs/CORE-BRIDGE.md`):

| Direction | Message | Meaning |
|---|---|---|
| UI → host | `{"t":"audio.start"}` | Open the output and create the engine; the reply is `audio`. |
| UI → host | `{"t":"audio.stop"}` | Close them. |
| UI → host | `{"t":"test.play","bpm":120}` | Start the engine's test pattern (phase 0's test tone). |
| UI → host | `{"t":"test.stop"}` | Stop it. |
| UI → host | `{"t":"bpm","bpm":140}` | Set the tempo. |
| UI → host | `{"t":"stats"}` | The meters, once: `stats`. |
| UI → host | `{"t":"ping"}` | `pong`. |
| UI → host | `{"t":"engine.post","json":"…"}` | Pass one command straight to the engine (used as the app grows). |
| host → UI | `{"t":"hello",…}` | Once, on the first drain: platform, sample rate, block, engine pin. |
| host → UI | `{"t":"audio","ok":true,"sr":48000}` | The output's state. |
| host → UI | `{"t":"ack","for":"test.play"}` | A command was accepted. |
| host → UI | `{"t":"stats",…}` | Sample rate, frames, peak, rms. |
| host → UI | `{"t":"error","message":"…"}` | Refused, with a reason (never silence). |
| host → UI | `clock`, `pos`, `song` | The engine's own events, forwarded untouched (the core writes them). |

## What each platform's shell does

| | Windows | macOS | Android |
|---|---|---|---|
| Window | Win32 `WS_OVERLAPPEDWINDOW`, DPI-aware | Cocoa `NSWindow` + `MTKView` | `android.app.NativeActivity` (no Java, no Kotlin) |
| Renderer | Direct3D 11 (WARP if no GPU driver) | Metal | OpenGL ES 3 over EGL |
| Input | Win32 messages (`imgui_impl_win32`) | Cocoa events (`imgui_impl_osx`) | `AInputEvent` (`imgui_impl_android`), touch |
| Scale | `GetDpiForWindow` | `backingScaleFactor` (fonts rasterised at 2×, drawn in points) | display density (`AConfiguration_getDensity`) |
| Audio | miniaudio → WASAPI | miniaudio → CoreAudio | miniaudio → AAudio |
| Lifecycle | The window is the app | The window is the app; quitting closes it | The surface can go away (`TERM_WINDOW`): GL and the ImGui context are rebuilt, the host and the engine are not. Pausing stops the audio (no foreground service yet). |
| `--selftest` | The engine's test tone, no window, exit 0/1 | Same | n/a (APK only) |

`libthunderperform.so` on Android is the whole app: entry point, UI, host, engine, ImGui and its two backends. There
is no Java or Kotlin source and no assets directory; the manifest is `android:hasCode="false"`. The whole APK is the
library, the manifest, a 568-byte resource table and a 1 KB `classes.dex` holding only the generated `R` class.

## Linux

Not a shipping target. The Linux build exists so the shared host, the UI and the engine run in CI and on any Linux box
with no graphics and no sound card:

- `thunder_perform_dev --selftest` — the phase 0 gate: the engine's tone through the host's audio path, then silence.
- `ctest` — the same thing, the host's command language, and `test_ui` (the window built headlessly and driven like a
  finger would: the pad starts the tone, the tempo moves, the log fills).
- `thunder_perform_shot --out ui.ppm` — a developer tool: builds a real frame and rasterises ImGui's draw lists to an
  image with a small software rasteriser, so the layout can be looked at without a display (`docs/images/`).

No ALSA backend is compiled, so the Linux build always uses the paced null output.
