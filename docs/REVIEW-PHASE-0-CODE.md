# Thunder Perform — Native Phase 0 Code Review

**Scope:** `origin/phase0/native-ui` @ `65a8cee` (the current head of the phase 0 branches; contains `app-skeleton`, `ci`, `engine-submodule` as ancestors). Reviewed: `app/host` (host.cpp/.h, audio.cpp/.h), `app/ui`, `app/dev`, `app/platform/{win,mac,android}`, `tests/`, CMake. The `thunder-plus` engine submodule was not initialized and was not reviewed.
**Date:** 2026-12-07

Phase 0 is small (~2,400 lines) and the structure is sound: clean host/UI/shell split, no locks or allocation on the audio thread, atomics for meters, tests that exercise the real audio path. The findings below are ordered by severity.

---

## Bugs

### 1. Double-scaled fonts on Windows and Android — `app/ui/ui.cpp:130-138`
`density = max(1, d)`; on Windows/Android `unitsArePixels` is true so `gUnits = d`. Then `loadFont(S(15) * density)` = `15 * d * d`. On a 280 dpi phone (d≈3) the UI asks for a **45×d = 135 px** font where 45 px is intended; `FontGlobalScale` stays 1.0, so text renders ~`d`× too large. macOS is correct only because `unitsArePixels == false` makes `S()` a no-op there.
**Fix:** `loadFont(15.0f * density)` / `loadFont(27.0f * density)` regardless of the units mode (or `S(15)` alone with `FontGlobalScale = 1`, and `loadFont(15*d)` on mac with `FontGlobalScale = 1/d`, as now — just don't multiply twice).

### 2. `stats` RMS is wrong — `app/host/host.cpp:223-230`
`sumSquares_` is exchanged (zeroed) on each `stats` call, but `frames_` is a monotonic total that is never reset. `rms = sqrt(ss / (rendered * 2))` therefore divides "energy since last stats call" by "all frames since start", so the reported RMS decays toward zero the longer the app runs. Fix: snapshot and zero a frame counter alongside `sumSquares_`, or compute RMS from the same window as the sum-of-squares.

### 3. Self-test's silence check is diluted — `host.cpp:305-309`
After `test.stop`, `resetMeters()` zeroes `sumSquares_` but **not** `frames_`. `silenceRms = sqrt(silenceSs / (silenceFrames * 2))` uses the total frames since start as the denominator, so `silenceRms` is understated roughly by `silence_frames / total_frames`. A non-silent tail could pass the `< 1e-6` gate. Fix: store `frames_.store(0)` in `resetMeters()` (and make the `stats` fix in #2 consistent with that), or snapshot `frames_` before the silence window and subtract.

### 4. `toneJson` writes an unescaped error string into JSON — `host.cpp:318-325`
`r.error` is interpolated with `"%s"` with no escaping. `selfTest` sets `r.error` from the `ack` returned by `test.play`, which can embed arbitrary engine text (via `enginePost`'s "engine refused the command: <json>" path). One `"` in that text makes the `--report` file invalid JSON — and CI parses this file. Fix: run `r.error` through `jsonEscape`.

### 5. Missing `<cstdlib>` for `std::strtod` — `host.cpp:61`
`strtod` is used but `<cstdlib>` is never included; it currently compiles via transitive includes (e.g. `<cstdio>` on some standard libraries). Add the include. (Same class of issue: `ui.cpp` uses `std::lround`, which it gets from `<cmath>` — fine.)

### 6. Android: UI "playing" state desyncs from the engine across pause/resume — `app/platform/android/.../main_android.cpp:141-148`
`APP_CMD_PAUSE` calls `gHost->stop()` (engine destroyed); `APP_CMD_RESUME` calls `gUi->start()` which creates a **fresh** engine. But `Ui::playing_` stays `true`, so the pad still shows STOP and the next tap sends `test.stop` instead of `test.play`. The engine is silent while the UI says it is playing. Fix: on resume, either re-issue `test.play` if `playing_` was set, or clear `playing_` (add a `Ui::onHostStopped()`), or have `Ui::start()` reset `playing_ = false` when the host was actually restarted.

### 7. `pending_` is dead code — `host.h:99`, `host.cpp:259-263`
`pending_` is declared, drained and cleared, but **nothing ever pushes into it**. Either the intended producer was dropped, or it is vestigial. As-is, `drain()`'s loop is dead and the field is a small permanent memory footprint per host. Remove it (or wire it up).

---

## Data races / thread-safety

### 8. `core_` is read on the audio thread without synchronization — `host.cpp:152-161`, `132-144`
`onAudio` (audio thread) reads `core_` while `stop()` (UI thread) writes it, and `start()` publishes it without a fence that the audio thread is guaranteed to see. `stop()` closes the output first (which joins/stops the callback), so in practice no callback runs after `thunder_destroy` — but the *first* unlocked read of `core_` in `onAudio` races with `start()`'s store on some architectures, and the pattern relies entirely on the backend's stop semantics rather than on the type system. Make `core_` a `std::atomic<thunder_core*>` (load acquire in `onAudio`, store release in `start`/`stop`) so the guarantee doesn't rest on miniaudio internals.

### 9. Meter peak CAS loop can spin — `host.cpp:173-175`
`while (pk > seen && !peak_.compare_exchange_weak(seen, pk, ...)) {}` — correct, but if the audio thread is the only writer and the UI is the only reader via `exchange`, a plain `fetch_max`-style loop is clearer; more importantly `compare_exchange_weak` failing spuriously in a tight loop on some ARM cores is fine here (rare), but the bigger note: `pk` is never re-read, which is correct only because the UI resets to 0. Acceptable today; consider `std::atomic<float>::fetch_max` (C++26) or a small spinlock-free max via `exchange` if contention shows up. Low priority.

### 10. `drain()` takes `mu_` but `enginePost`/`handle` do not
`start`/`stop`/`drain` lock `mu_`; the engine-touching parts of `handle` (`thunder_post`, `thunder_poll` consumers) do not. Two UI threads calling `handle("engine.post", ...)` concurrently would interleave `thunder_post` calls unsequenced. The UI is single-threaded today, but the class is not safe for the "UI thread + drain thread" split the header documents. Either document "call from one thread only" on `handle`, or hold `mu_` for the engine calls too.

---

## Robustness / leaks

### 11. Android EGL failure paths leak and retry dirty — `main_android.cpp:51-115`
If `eglChooseConfig` / `eglCreateContext` / `eglCreateWindowSurface` / `eglMakeCurrent` fail, `initGraphics` returns with `gInitialized == false` but leaks the display/context/surface created so far, and the next `APP_CMD_INIT_WINDOW` re-runs `eglInitialize` on a live display. Tear down whatever was acquired before returning on each failure path. (The `nullptr`-check ordering at `main_mac.mm:67-70` — `_queue = [_device newCommandQueue]` before checking `_device` — is benign in ObjC since messaging `nil` returns `nil`, but the ordering should be flipped for clarity.)

### 12. Windows: `g_target` can be null when consumed — `main_win.cpp:195-216`
If `GetBuffer`/`CreateRenderTargetView` fails after `ResizeBuffers`, `g_target` stays null and the frame still calls `OMSetRenderTargets(1, &g_target, nullptr)` and `ClearRenderTargetView(g_target, …)` with null. Guard the render block on `g_target != nullptr`. Also `DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH` is pointless for a windowed app and blocks some fullscreen-optimized paths; and `--null-audio` is accepted and ignored for windowed runs (misleading help text).

### 13. `toneJson`/`writeReport` — report file errors are swallowed — `host.cpp:327-333`
`fopen`/`fwrite` failures are silently ignored; CI could consume a stale or missing report and not know why. Return/log a bool.

### 14. `findKey`/`fieldNumber` accept trailing garbage — `host.cpp:57-65`, `21-31`
`"bpm":120abc` parses as 120, and `findKey` will match a key inside a string *value* if its bytes happen to spell `"key"` (e.g. inside a nested `engine.post` JSON payload — currently saved only because inner quotes are escaped). Given the format is fixed and flat this is tolerable, but a nested payload containing `\"bpm\":` unescaped would corrupt parsing. Consider a comment stating the flat-object invariant is load-bearing, or scan with string-awareness.

### 15. `NullAudioOut::open` failure doesn't report why — `audio.cpp:42`
Second `open()` returns `false` with no message, so `host.start` reports "this build has no audio backend…", which is wrong and confusing. Set `*error`. Also `loop()` ignores `cb_ == nullptr` silently (harmless) and, on overrun (sleep_until in the past), catches up with zero sleep — expected for a null clock, fine, but worth noting it will spin at 100% CPU if the host is descheduled for a long time and then tries to "catch up" thousands of blocks in a burst. Consider capping catch-up (drop frames) or re-anchoring `start`.

### 16. `HostCore::stop()` doesn't reset `sampleRate_` or `frames_`
After `stop()`, `ping`/`stats` still report the old `frames` count and rate, and `helloPending_` is not re-armed until the next `start()`. Minor, but `stats` after `audio.stop` prints a nonzero `frames`, which reads as "frames are still being counted". (Test `test_bridge.cpp` only checks `playing:false`.)

---

## Smaller items

- `ui.cpp:202` clamps BPM to 40–240 while the host accepts 20–400 — inconsistent ranges; room for a single constant.
- `ui.cpp:219-227` `pump()` parses `drain()` output every frame — fine at current rates, but `Ui::handleLine` logs `clock`/`pos` filtering exists, good; note `stats` replies are never filtered and would spam the log if anything ever polls `stats` from the UI.
- `render_ui.cpp` software rasterizer: `triangle()` doesn't check `cmd.ElemCount` against vertex count (`i + 2 < cmd.ElemCount` ok) — `IdxBuffer` bounds are trusted; fine for a dev tool, not for production.
- `render_ui.cpp:170` `io.Fonts->Build()` then `SetTexID(1)` — fine headless.
- Android: no `APP_CMD_LOW_MEMORY` / `APP_CMD_WINDOW_RESIZED` handling (resize is fine via surface recreation); `APP_CMD_PAUSE` fires on fold transitions? No — only on pause. OK.
- `main_mac.mm`: `windowWillClose` stops the host and shuts down ImGui, but if the app is quit via Cmd+Q without the window closing first, `applicationShouldTerminateAfterLastWindowClosed` → window closes → fine. No `applicationWillTerminate` handler means a force-quit path skips `host.stop()` — audio thread dies with the process anyway, but `thunder_destroy` is skipped; acceptable, worth a comment.
- `host.cpp:266` `thunder_poll` capped at 256 events per `drain()` — events beyond 256 per drain are silently deferred to the next drain; fine, but unbounded queue growth inside the engine is possible if the UI stalls (engine-side `pending_` analog). Note only.
- `enginePost` embeds the raw command JSON into the error string via `jsonEscape` — good — but `handle()`'s `audio.start` error path embeds `err` raw into JSON via `jsonEscape(err)` too (good); `toneJson` is the one place that forgot (#4).

---

## What is solid

- Audio thread is genuinely allocation-free and lock-free; meters are atomics with a sane peak/RMS design.
- `kScratch` sizing and the chunked `thunder_process` loop are correct.
- `stop()` order (close output → join audio thread → destroy engine) is correct.
- Shells are thin and consistent; tests exercise the real path headlessly; CMake keeps third-party warnings separate.
- `SelfTest` gating silence vs tone is the right shape — it just needs #3 fixed to be fully sound.

## Suggested priority

1. #2, #3 (incorrect measurements — CI gate integrity), #4 (broken report JSON), #1 (fonts wrong on the two primary targets).
2. #6 (user-visible state desync on Android), #8 (thread-safety hygiene), #5 (portability).
3. #7, #10–#16 — cleanup and robustness.
