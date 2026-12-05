# The core bridge (page ↔ host)

`BRIDGE_V = 0` (phase 0). Phase 1 grows this table with the song, the transport and the meters; the version goes up
with the first breaking change and both hosts move together.

Every message is one JSON object per line, with a `t` naming it. The page sends commands through its platform's
channel; the host answers with a message of its own (`ack`, `audio`, `stats`, `pong`, `hello`) or with `error`, and
forwards the engine's own events untouched.

## Page → host

| Message | Fields | Answer | Meaning |
|---|---|---|---|
| `audio.start` | – | `audio` | Open the device and create the engine for its rate. Idempotent. |
| `audio.stop` | – | `audio` | Close them. |
| `test.play` | `bpm` (optional, 20–400, default 120) | `ack` | Start the engine's test pattern (phase 0's test tone). |
| `test.stop` | – | `ack` | Stop it. |
| `bpm` | `bpm` (20–400; clamped) | `ack` | Set the tempo. |
| `stats` | – | `stats` | Peak and rms since the last call, sample rate, frames rendered. |
| `ping` | – | `pong` | Liveness; reports whether the engine is running. |
| `engine.post` | `json` (a string: one engine command) | `ack` or the engine's refusal | Escape hatch straight to `thunder_post`. |

A command that needs the engine before `audio.start` is answered with `error` naming `audio.start`; an unknown `t`
with `error` naming it; a message with no `t` with `error`. Nothing is ever dropped in silence.

## Host → page

| Message | Fields | When |
|---|---|---|
| `hello` | `app`, `phase`, `platform`, `sr`, `block`, `engine`, `enginePin` | Once, first line of the first drain. |
| `audio` | `ok`, `sr` | After `audio.start` / `audio.stop`. |
| `ack` | `for` | A command was accepted. |
| `stats` | `sr`, `frames`, `peak`, `rms`, `playing` | Reply to `stats`. `peak`/`rms` are linear and cover the audio since the previous `stats`. |
| `pong` | `frames`, `running` | Reply to `ping`. |
| `error` | `message` | A refused command. |
| `clock` | the engine's: `f`, `wallNs`, `sr`, `outLat`, `under`, `evtDropped`, `lateCmds` | Ten a second, from `thunder_poll`. |
| `pos` | `f`, `step` | The sequencer's position (the test pattern's step, phase 0). |
| `song` | `rev`, `f` | The audio thread adopted a song snapshot (phase 1). |
| `echo` | `n`, `f` | The engine's timing probe. |

## Transport per platform

| | Page → host | Host → page |
|---|---|---|
| Windows (WebView2) | `window.chrome.webview.postMessage(text)` | `PostWebMessageAsString`, which the page reads as a `message` event |
| macOS (WKWebView) | `window.webkit.messageHandlers.tp.postMessage(text)` | `window.__tpReceive("<line>")` per line |
| Android (WebView) | `window.TP.postMessage(text)` (`addJavascriptInterface`) | `window.__tpReceive("<line>")` per line, from the 50 ms UI-thread timer |

The page's `app/web/index.html` detects which of the three it is inside and does the right thing; the host is the
same C++ file everywhere (`app/host/host.cpp`).

## Guarantees

- **One producer / one consumer.** The page posts commands from whatever thread its channel uses (Android's is the
  web view's JavaScript thread); the host's `handle` is serialised there. `drain` runs on one thread (the UI timer).
  The engine's rings require exactly this.
- **Order.** Commands take effect in the order sent; engine events come out in the order the audio thread produced
  them.
- **No binary.** Small messages only. Waveforms, pads and stem buffers will be fetched by URL through the shell in
  later phases, never pushed as base64 through this channel.
