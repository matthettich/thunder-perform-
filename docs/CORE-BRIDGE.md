# The host's command language (UI ↔ host)

`BRIDGE_V = 0` (phase 0). Phase 1 grows this table with the song, the transport and the meters; the version goes up
with the first breaking change and the app, the harness and the tests move together.

The app's interface is native C++ (`app/ui`) and calls the host in process, so nothing is serialised between the UI and
the engine. This language is still the one way in: the UI sends exactly these commands through `HostCore::handle`, the
headless harness (`thunder_perform_dev`) sends them as text, and the tests assert their answers. The host replies with
a message of its own (`ack`, `audio`, `stats`, `pong`, `hello`) or with `error`, and forwards the engine's own events
untouched. The window's event log shows the same lines, which is how a problem on a phone is read without a debugger.

## UI → host

| Message | Fields | Answer | Meaning |
|---|---|---|---|
| `audio.start` | – | `audio` | Open the device and create the engine for its rate. Idempotent. |
| `audio.stop` | – | `audio` | Close them. |
| `test.play` | `bpm` (optional, 20–400, default 120) | `ack` | Start the engine's test pattern (phase 0's test tone). |
| `test.stop` | – | `ack` | Stop it. |
| `bpm` | `bpm` (20–400; clamped) | `ack` | Set the tempo. |
| `stats` | – | `stats` | Peak and rms since the last call, sample rate, frames rendered, whether the tone is playing. |
| `ping` | – | `pong` | Liveness; reports whether the engine is running. |
| `engine.post` | `json` (a string: one engine command) | `ack` or the engine's refusal | Escape hatch straight to `thunder_post`. |

A command that needs the engine before `audio.start` is answered with `error` naming `audio.start`; an unknown `t`
with `error` naming it; a message with no `t` with `error`. Nothing is ever dropped in silence.

## Host → UI

| Message | Fields | When |
|---|---|---|
| `hello` | `app`, `phase`, `platform`, `sr`, `block`, `engine`, `enginePin` | Once, first line of the first drain. |
| `audio` | `ok`, `sr` | After `audio.start` / `audio.stop`. |
| `ack` | `for` | A command was accepted. |
| `stats` | `sr`, `frames`, `peak`, `rms`, `playing` | Reply to `stats`. `playing` is the engine's test tone (set by `test.play`, cleared by `test.stop`, `audio.stop` and a restart) — not the audio output, which `pong`'s `running` reports. `peak`/`rms` are linear and cover the audio since the previous `stats`. |
| `pong` | `frames`, `running` | Reply to `ping`. |
| `error` | `message` | A refused command. |
| `clock` | the engine's: `f`, `wallNs`, `sr`, `outLat`, `under`, `evtDropped`, `lateCmds` | Ten a second, from `thunder_poll`. |
| `pos` | `f`, `step` | The sequencer's position (the test pattern's step, phase 0). |
| `song` | `rev`, `f` | The audio thread adopted a song snapshot (phase 1). |
| `echo` | `n`, `f` | The engine's timing probe. |

## Transport

In process, on the UI thread: `HostCore::handle` for commands, `HostCore::drain` for events, `HostCore::takePeak` for
the meter. The headless harness and the tests call the same three functions. The host is the same C++ file everywhere
(`app/host/host.cpp`).

## Guarantees

- **One producer / one consumer.** The UI thread is the only producer of commands and the only consumer of events.
  `drain` runs on the same thread. The engine's rings require exactly this.
- **Order.** Commands take effect in the order sent; engine events come out in the order the audio thread produced
  them.
- **No binary.** Small messages only. Waveforms, pads and stem buffers will be handed over as buffers owned by the
  host (or loaded from disk by it) in later phases, never pushed as base64 through this channel.
