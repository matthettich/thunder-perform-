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

## The session core across threads

The phase 1 session sits on both of those threads, so its contract is written down here and enforced by a test. It is
the same shape as the engine rings — one producer, one consumer, no locks — because the audio thread may not wait for
anything and may not allocate.

| Call | Thread | What the other side sees |
|---|---|---|
| `Launcher::requestLaunch` / `requestStop` / `requestScene` / `release` | UI — one thread, the first press claims it | A bounded lock-free press queue; the audio thread drains it at the top of the next block |
| `Launcher::advance`, `Launcher::events` | Audio only (the events are valid until the next `advance`) | Nothing: the buffer is the launcher's own |
| `Launcher::playing*` / `queued*` | Any thread | The state `advance()` published, at most one block old; the queue itself is only readable by the pressing thread (see below) |
| `Launcher::setSet` / `reset` / `set` | Control thread, with the audio thread **stopped** | `setSet` copies and therefore allocates; the host stops the device first, as `HostCore::stop` does |
| `Transport::advance` | Audio only | — |
| `Transport::start` / `stop` / `setBpm` / `setNudge` | UI | Stored as requests and committed at the top of the next `advance`, where the beat is re-anchored. A start reports `beat()` 0 at once (that is where the new grid begins) |
| `Transport::tap` / `clearTaps` | UI only (it owns the taps) | — |
| `Transport::frame` / `beat` / `bpm` / `nudge` / `now` / `playing` | Any thread | Atomics published by the audio thread |
| `Transport::init` | Control thread, before the first callback | — |
| Reads of the `Set` | Both | Safe because nobody writes it while the audio thread runs |

**The press queue.** `kQueueCapacity` (256) presses, a fixed array with an atomic head and tail: the UI writes at the
tail and publishes it with a release store, the audio thread copies the entry out and moves the head with a release
store, and the full check is `tail - head >= capacity`. A full queue **refuses** the press (`requestLaunch` returns
-1 with a reason) rather than waiting: the audio thread may never wait for the UI, and the UI may not stall on the
audio thread either. A press is applied at the moment it was pressed, carried in the queue, so the boundary it aims at
is the one the person saw. A block whose clock is behind the newest press (a transport restart, or a seek the UI has
already seen) drops the queued presses with the old grid they were measured against.

**Reading the queue back.** `queued()` answers from the queue before it answers from the published state, so a pad
lights as queued on the press rather than a block later. Only the pressing thread may do that: a slot is recycled for
the next press as soon as the audio thread has taken it, and nothing orders a *third* thread's read against that
reuse. ThreadSanitizer found exactly that when the test's reader thread called `queued()` — the fix is the check you
see in `newestPress`, and the contract above. In the app the pressing thread and the drawing thread are the same one.

**What the audio thread never does** in `app/session`: allocate, lock, wait, log or touch a file. `advance()` drains a
fixed queue into a fixed event buffer, sorts it in place and publishes six atomics per track; `test_launcher` counts
every `operator new` in the process across 800 blocks and requires zero.

**How it is checked.** `tests/test_session_threads` runs the three threads the session will really have — the UI
pressing and changing tempo, the audio thread advancing transport and launcher, a reader drawing the state — and
asserts the events stay in frame order and inside the buffers, then that a press after the storm still lands on the
frame it named. The sanitizer run is a separate build, so it instruments the session and not the engine:

```
cmake -S . -B build-tsan -DTP_TSAN=ON && cmake --build build-tsan --target test_session_threads -j
./build-tsan/tests/test_session_threads          # CI runs this on Linux; add `setarch -R` on a kernel with high ASLR entropy
```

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
  file's frames and rate, and `lengthFrames()` is a rate conversion, not a tempo change. Those frames come from the
  file itself: `app/session/audiofile.{h,cpp}` reads a WAV's RIFF/WAVE header — the chunks' sizes, no samples and no
  decode — and `importClipAudio()` fills a clip's `audio`, `frames` and `rate`, so a clip's length is never a number
  typed by hand (decision 25). The samples wait for the engine's scheduled pad start (decision 19).
- **`Transport`**: the (frame, beat) position the launcher quantizes against. The beat is derived from the frames
  since the last tempo change rather than accumulated per block, so a long set cannot drift; tempo, nudge and tap
  tempo live here. The UI's changes (start, stop, tempo, nudge) are requests committed at the top of the next block,
  so the anchor arithmetic has one writer; the position is published as atomics for the UI to read.
- **`Launcher`**: the launch state machine and the exact frames it fires on. The UI's presses go into a bounded
  lock-free queue and are applied at the moment they were pressed when `advance(blockStart, frames)` drains it at the
  top of the block (a tempo change retimes the queued launches from their beat). `advance` then fills the launcher's
  own buffer with the launches and stops due inside that block — in frame order, each with its frame and, for legato,
  the offset into the new clip — and returns how many there are. That buffer and the per-track state the call
  compares against are sized once, so it allocates nothing, takes no lock and can run in the device's callback; the
  state the grid draws is published from there as atomics (see "The session core across threads"). Modes are trigger, gate, toggle and repeat, and a repeat's re-triggers are `Retrigger` events rather than
  launches of a new clip; scene launches and stop slots are in the same scheduler, and a scene launch holds nothing
  down, so a gate or repeat clip in its row plays once instead of waiting for a release that can never come.

The split is what lets the grid and the engine arrive separately: the grid (touch on the Fold, the mouse on the
desktop) will only turn a press into `requestLaunch()`; the audio side will call `advance()` and hand each event's
frame and offset to the host as the engine command's `at`. `tests/test_session`, `test_transport` and `test_launcher`
cover all three with no device, and `test_launcher` asserts the exact launch frame at 120, 131 and 137 BPM.

## The performance: the session on the host's clock

`app/perform` (`tp_perform`) is the layer between the window and the two libraries under it. It owns the `Set`, the
`Transport` and the `Launcher`, and it is the host's `BlockSink`, so the session has exactly one clock: the device
callback's.

```
app/ui  →  app/perform (set · transport · launcher · pad events)  →  app/host (device, engine)
                                                                ↘  app/session (model, timing)
```

One block, in this order, on the audio thread — and nothing in it allocates, locks, waits, logs or touches a file. The
host calls the sink before it renders the block: the launcher's events name frames of the block being rendered.

1. `now = transport.now()`: the clock the block **starts** at. This reading, not the one after the advance, is what
   the press queue and the launcher's loop-restart check both assume.
2. `transport.advance(frames)`.
3. `launcher.advance(now, frames)`: the presses the UI queued, then everything due inside the block, in frame order.
4. Every event goes to `PadOutput::padEvent` as a `PadEvent` (kind, track, clip, frame, offset), and into a fixed
   512-event ring the UI drains for its log.

The frames are host frames: the count of samples the output has rendered since `start()`, the same timeline the
engine's `at` takes. `Perform::frameMismatches()` counts a block whose `blockStart` and the transport's frame
disagreed; the two must be one number, and `tests/test_host_session` asserts it stays 0. A host that reopened its
device counts from zero again, so a block **behind** the clock re-anchors the transport to the same zero (and catches
it up to the block's frame) instead of scheduling launches into frames the engine has already passed. A block **ahead** of
the clock is a clock that was anchored late — the first play opens the engine after the device started, which takes a
moment — and the transport is caught up to that block's frame, once: without it every launch after a first play would
name a frame the engine has passed. The counter shows that one catch-up and must not grow.

**The pads go to the engine.** `PadOutput` is where the engine's scheduled pad start goes (`docs/DECISIONS.md` item
19), and the app's own is `EnginePads` (`app/perform/live_pads.cpp`): Launch and Retrigger are
`thunder_live_note_on_x(track, clip, frame)` (with the engine's chop shape for a legato offset), Stop is `thunder_live_stop_track(track, frame)`, and the engine is
rendered by the host's callback through `HostCore::setPadRender` on the same frames, mixed with the test core's output.
It is the performance's default pad output (one line in `app/perform/perform.cpp`), opened at the device's rate when the
clock is anchored; a shell or a test can pass another one instead, and a test runs a recorder and asserts the frames
(96000 for a bar line at 120 BPM; 192000 for a 96000-frame loop's restart, reported as a `Retrigger`). A `PadOutput`
that does nothing is a two-line class a caller writes itself; the app has no silent default any more.

**The block sink runs first.** The host calls `BlockSink::onBlock` BEFORE it renders the block, so a launch's pad start
names a frame of the block the engine is about to render and is applied inside it; the sink reads no engine output, so
its order does not matter to anything else. `renderPads` is the engine's audio, called per scratch chunk with the
block's frames, added to the test core's output.

The engine's command ring has one producer, and in this app it is the audio thread: `allPadsStopped` from the UI thread
is a flag the audio thread empties at its next block (or a direct call when the audio is not running). The pads' own
staging and publish are the control side's (the audio side adopts one snapshot at a quantum's top), so a clip's audio
may be published while the engine plays, and that is what the app does.

**A clip's audio is loaded from its file.** `EnginePads::loadPads` reads each clip's samples
(`session::readAudioSamples`: PCM 8/16/24/32 and float 32/64, mono or stereo), hands them to the engine's pad with the
clip's index (`thunder_live_pad_set`, the file's own rate) and publishes the whole set once. It runs when the engine
opens and when a set is adopted, and a clip with no file — or one the set no longer has — has its pad removed, so a
swapped set never plays the previous clip. The engine applies a quantum's commands BEFORE it adopts that quantum's
pads, so after a publish with the audio running the performance waits (at most 10 ms) for the adoption before the grid
starts; otherwise the first launch would find an empty pool. A clip whose file is missing, or that the engine refuses,
leaves the grid running and is reported by `Perform::padError()`; its launch is a silent note the engine counts
(`stats.notes_no_pad`).

**What the grid draws** is the launcher's published state, at most one block old: a pad reads queued from the press
queue (on the pressing thread, the same thread that draws) and playing from the atomics `advance()` publishes. The
window never infers a launch from its own click. `Ui::cellBox()` returns where a pad was drawn in the last frame, so
the thing that did the layout is the thing that answers where a cell is: `tests/test_ui` aims a real mouse press at
it, and a controller's pointer will ask the same question.

`Perform::anchorClock()` is the offline path — the same block loop with no device — for tests and, later, phase 6's
render pass. A set is swapped with the audio stopped (`setSet`, `loadSet`), because `Launcher::setSet` copies the set
and clears the queue; every start re-anchors the transport to the device's rate, so frame 0 of the transport is frame
0 of the host.

## Clips, tracks and engine instances

The plan's concepts (section 2) map onto the engine like this:

| Concept | Where it lives |
|---|---|
| **Set** (`.tpset`) | The UI's model (phase 1), saved as JSON; a playable snapshot of its audio-side parts goes to the engine as `live.song_publish` does in Thunder Plus. |
| **Track** | A column in the grid; the engine's own track (mixer channel, sends, effects) once the song is published. |
| **Scene** | A row: a launch of every clip in it, one clock event. |
| **Clip** | The UI's model. An audio clip becomes a pad (a buffer) in the engine's pad pool. A Thunder Plus clip becomes either a render, with stems as layers of the same pad (phase 6), or a Live engine instance (phase 7). |
| **Live engine instance** | One `thunder_live` host per Live clip (phase 7), created and owned by the host, clocked from the same sample timeline. The plan caps these (1 on the phone by default, 4 on desktop). |

The engine has two APIs today:

- `thunder/core.h` — the minimal one (`create` / `process` / `post` / `poll`): a test core that plays a click
  pattern. It is what phase 0 uses, and it is how the audio path on all three platforms is proven.
- `thunder/live.h` — the real one: publish a song, play, tempo, mute/solo, effects, pads, meters, MIDI. This is what
  Thunder Plus's own Android and desktop shells drive, and what phase 1's clock and grid will drive.

**A song clip with stems is one layered pad** (decision 61). `app/song/stemrender.h` makes the layers, `SongRenderer::
requestStemsFile` caches them beside the plain render, `Clip` keeps the groups, layers and faders, and `loadPads` hands the
engine 16-bit layers (`thunder_live_pad_layers_take`) or, when they do not fit or a file is gone, the plain render.
`Perform::setStemFader` is lock-free from any thread; `collect()` passes it to `thunder_live_pad_layer`.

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
| Window | Win32 `WS_OVERLAPPEDWINDOW`, DPI-aware | Cocoa `NSWindow` + `MTKView` | `app.thunderperform.ThunderActivity` (a `NativeActivity`; two small Java classes, for the picker and for MIDI devices, decisions 29 and 47) |
| Renderer | Direct3D 11 (WARP if no GPU driver) | Metal | OpenGL ES 3 over EGL |
| Input | Win32 messages (`imgui_impl_win32`) | Cocoa events (`imgui_impl_osx`) | `AInputEvent` (`imgui_impl_android`), touch |
| Scale | `GetDpiForWindow` | `backingScaleFactor` (fonts rasterised at 2×, drawn in points) | display density (`AConfiguration_getDensity`) |
| Audio | miniaudio → WASAPI | miniaudio → CoreAudio | miniaudio → AAudio |
| Lifecycle | The window is the app | The window is the app; quitting closes it | The surface can go away (`TERM_WINDOW`): GL and the ImGui context are rebuilt, the host and the engine are not. Pausing stops the audio, unless a set is being heard: then everything runs on under a foreground service (decision 70). |
| `--selftest` | The engine's test tone, no window, exit 0/1 | Same | n/a (APK only) |

`libthunderperform.so` on Android is the whole app: entry point, the document picker's JNI side, UI, host, engine,
ImGui and its two backends. There is no Kotlin and no assets directory. The only Java is `ThunderActivity`
(decision 29): Android hands activity results — the Storage Access Framework's picker — to Java, and `NativeActivity`
does not forward them, so one class does. `hasCode` is true for it; the rest of the APK is the library, the manifest,
the resource table and the generated `R` class.

## Linux

Not a shipping target. The Linux build exists so the shared host, the UI and the engine run in CI and on any Linux box
with no graphics and no sound card:

- `thunder_perform_dev --selftest` — the phase 0 gate: the engine's tone through the host's audio path, then silence.
- `ctest` — the same thing, the host's command language, and `test_ui` (the window built headlessly and driven like a
  finger would: the pad starts the tone, the tempo moves, the log fills).
- `thunder_perform_shot --out ui.ppm` — a developer tool: builds a real frame and rasterises ImGui's draw lists to an
  image with a small software rasteriser, so the layout can be looked at without a display (`docs/images/`).

No ALSA backend is compiled, so the Linux build always uses the paced null output.
