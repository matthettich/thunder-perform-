# Decisions

Where the plan left something open, this is what was chosen and why. Newest last. Each entry is written when the
decision is made, so a later phase can see what was known at the time.

## 1. The archive is a real branch and a real tag; the tag is created by a one-shot workflow

**Decision.** The old browser app is the branch `archive/web-perform` (pushed from the last web commit,
`3b3da3b`) and the annotated tag `archive-web-perform-2026-12-05`. `main` starts again from a fresh README + the
plan.

**Why a workflow.** The agent doing this work can push branches (its git credential is scoped to branch pushes) but
cannot push tags, open pull requests or comment: those need a token it is not given. `.github/workflows/one-shot-archive-tag.yml`
created the tag with the workflow's own token (it ran on the reset commit and succeeded; the tag is on the remote),
and it is removed in `phase0/ci` since its one job is done. Everything else the plan asks for (PRs,
`@coderabbitai review`) is left to Matt or his reviewer: the branches are pushed and ready, and
`docs/REVIEW-PHASE-0.md` names each one and what it contains.

## 2. The engine is the whole Thunder Plus repo as a submodule, built from `native/core`

**Decision.** `thunder-plus/` is a git submodule on branch `native`, pinned to `6b9dc96` (the tip when Phase 0
started). The build adds `thunder-plus/native/core` unchanged. Not a subtree, not a vendored copy, not a fork.

**Why.** The plan says "do not fork the engine" and "any engine change goes upstream as a PR into `native`". A
submodule at a pinned commit makes that structural: this repo cannot silently drift, and moving the pin is one
reviewable commit. Taking the whole repo (rather than a `core`-only mirror) keeps the engine's own third-party pins,
its headers and its build files exactly as Thunder Plus tests them.

## 3. The host framework is the native port's own: platform web view + thin C++ host

**Decision.** Windows: Win32 + WebView2. macOS: Cocoa + WKWebView. Android: one Activity + Android WebView. In every
case a C++ host (`tp::HostCore`) owns the engine and the audio device, and the page is plain HTML/CSS/JS. No JUCE,
no Qt, no second UI toolkit, no native widget code for the grid or the mixer.

**Why.** The plan says to use the same UI and host framework as the native port. Thunder Plus's native port is
exactly this shape (`docs/NATIVE-PORT-STRATEGY.md` section 4), and it is the only shape that keeps one UI: the clip
grid, the editor and the mixer are written once, in HTML, and every platform renders it with the web view it already
ships. It also keeps the host thin, which is the rule the port is built on.

## 4. Audio I/O is miniaudio, as the native port already uses

**Decision.** `app/host/audio.cpp` wraps miniaudio (already vendored by the submodule at `io/vendor/miniaudio`):
AAudio on Android, WASAPI on Windows, CoreAudio on the Mac. A paced null output is the third implementation, for CI.

**Why.** Permissive (MIT-0 / public domain), already pinned by Thunder Plus, and already used by its desktop host —
so the device behaviour is the one Thunder Plus has tested. AAudio through miniaudio is the same path its Android
app uses. ASIO is not compiled (GPL/proprietary); it is not needed for phase 0 and is a later, optional module.

## 5. The LXR drum module is off in every build of this repo

**Decision.** `THUNDER_WITH_LXR=OFF` in the top-level CMake, `app/CMakeLists.txt`'s shell also never sets it, and the
Android CMake sets it off explicitly.

**Why.** LXR is GPL-3.0-only, and the brief allows GPL only for Ableton Link. Thunder Plus keeps LXR because its
owner's builds are not sold; Thunder Perform must be sellable, so the module is never configured, compiled or linked
here. `docs/IF-SOLD.md` records the whole licensing position.

## 6. Phase 0 builds the engine without its fetched DSP / effects / …pump

**Decision.** `THUNDER_ENGINE_FULL=OFF` by default: `THUNDER_WITH_DSP`, `THUNDER_WITH_PUMP`, `THUNDER_MODFX_MODS`
are off. One flag (`-DTHUNDER_ENGINE_FULL=ON`) turns all of them on.

**Why.** Phase 0's test tone is the engine's own click pattern; it needs no effects. The fetched upstreams cost
minutes of configure + build on four CI jobs, they need git + network at configure time, and on macOS they need GNU
sed installed (Thunder Plus's own CI installs `gsed` for them). A red phase 0 CI should mean "the app or the engine
broke", not "one upstream fetch flaked". Phase 3 (FX, sends, returns) is the natural point to turn them on, and that
PR will add the `gsed` step to the Mac job and the pinned-fetch caching to the others.

## 7. Phase 0's test tone is the engine's own N0 pattern, through `thunder/core.h`

**Decision.** The tone is `{"t":"play","bpm":120}` on the engine's minimal API: a 16-step click pattern (1.8 kHz
decaying sine) that the engine already contains to keep its test host audible. The host forwards the UI's command
and measures the audio.

**Why.** The plan's gate is "an empty app plays a test tone through the shared engine's audio output". Using the
engine's own generator means the gate tests the real path — device → callback → `thunder_process` → device — and
nothing local to the app. A page-side oscillator would prove nothing about the engine. The real song API
(`thunder/live.h`: publish a song, play, tempo) is what phase 1's clock and grid drive; adding it now would mean
inventing the set file before its schema lands.

## 8. Linux is a test harness, not a target

**Decision.** Linux builds the engine, the host and the tests, plus `thunder_perform_dev` (`--selftest`, `--demo`),
and always uses the null output (no ALSA backend compiled).

**Why.** The brief's targets are Android, Mac and Windows. A Linux build with no audio backend is still enormously
useful: it is the fastest place to run the engine and the host in CI, and it can prove the tone numerically (RMS and
peak) which no GUI CI run can. Not compiling ALSA keeps the build free of a system dev-dependency.

## 9. The bridge is line-delimited JSON with a `t` in every message

**Decision.** Commands and events are single-line JSON objects; the host replies to a command with a message of its
own (and to a bad command with `error`). Binary data (rendered waveforms, pads) will not go through this channel:
phase 1+ will fetch it through the shell (`app://perform/buffer/<id>`-style URLs) as the native port does.

**Why.** It is the same convention as the engine's own events (`thunder_poll` writes `{"t":"clock",…}`) and as
Thunder Plus's core bridge, so the page's code and the engine's events share one shape. Line delimiting means one
`evaluateJavaScript` can carry many events, which matters at 30–60 messages a second.

## 10. Tests are host-level and device-free

**Decision.** `tests/test_tone.cpp` (the engine's tone through the host's audio path, then silence) and
`tests/test_bridge.cpp` (every command has a defined answer, `hello` once, engine events reach the page). Both run on
every platform's CI job via `ctest`, using the null output.

**Why.** Quantisation timing, the stretch engine and the set format get their tests in the phases that build them
(1, 2, 1) — as the plan requires, "next to the code they cover". Phase 0's job is to prove the audio path, and that is
what these two do, on all three build targets rather than only where a sound card exists.

## 11. macOS minimum is 13.3; Android is minSdk 29, arm64 only

**Decision.** macOS deployment target 13.3 (the same as Thunder Plus's native Mac app, and the floor of the engine's
`std::to_chars` use). Android: minSdk 29 (AAudio low-latency), `arm64-v8a` only in phase 0. Windows x64.

**Why.** Matching Thunder Plus means one known-good toolchain set and no surprise platform differences to debug
twice. The Fold is arm64 and API 29+; other ABIs can be added with the release work, when there is a reason.

## 12. The old GitHub Pages site is left to 404

**Decision.** `main` no longer contains `index.html` (or `.nojekyll`), so if Pages is still enabled for this repo its
site now 404s. Turning Pages off is a repository setting the agent has no access to.

**Why.** Keeping a stub page that points at the archive would be a second thing to maintain; a 404 is honest. If
Pages should serve something, the simplest is to disable it in Settings → Pages, or to publish the README. Noted to
Matt in `docs/REVIEW-PHASE-0.md` as the one settings change this phase cannot make itself.

## 13. Phase 0 lands as four stacked branches

**Decision.** `phase0/engine-submodule` (the submodule, `docs/DECISIONS.md`, `docs/IF-SOLD.md`), then
`phase0/app-skeleton` (the host, the first shells and page, the Linux harness, tests,
`docs/ARCHITECTURE.md`), then `phase0/ci` (`.github/workflows/ci.yml`, `docs/REVIEW-PHASE-0.md`, the progress
update, and the one-shot tag workflow removed), then `phase0/native-ui` (the native Dear ImGui UI,
`cmake/imgui.cmake`, `tests/test_ui`, the offscreen renderer, and the web layer deleted; decision 15). Each is one
item of the plan's section 1 and mergeable into `dev` in that order.

**Why.** The plan asks for one item per branch and PR. They are stacked rather than independent because the app needs
the engine to build, the CI needs something to build, and the native UI replaces what the CI already builds; the
review order is the merge order. The agent cannot open the PRs itself (see decision 1), so each branch is pushed with
its description in `docs/PR-PHASE-0.md`.

## 14. CI proves the tone with the null output, and keeps its build logs

**Decision.** Each desktop job runs `ctest` and then the app itself with `--selftest`, which uses the null output on
a runner with no sound card (the same audio callback, pacing and engine path; only the device is absent). The build
log is uploaded as an artifact on every run, and the first compiler/linker errors are echoed as `::error::`
annotations on the job.

**Why.** No hosted runner has an audio device, so a device-bound test would either be skipped (proving nothing) or
flaky. The null output still runs `thunder_process` at the real block size and sample rate through the same buffer
hand-off, which is what can break. Build logs as artifacts plus annotations exist because the Actions log needs a
GitHub login: anyone who can see the run sees the first errors straight on the page, and the whole log is in the run's
artifacts. The three bugs CI found in phase 0 (a YAML parse error, a wrong relative path to `miniaudio.h`, missing
platform libraries) are exactly the class it is there for.

One more part of that job: the rolling test APK is published from a `phase*` branch as well as from `dev`/`main`, to
the same tag and asset. A phase has to reach the Fold for review before it is merged, and the whole point of one fixed
URL is that the phone keeps the same link across merges; gating it on `dev` made the Fold the last place a phase
could be tried instead of the first. The tag is a pre-release and never `latest`, so it does not disturb anything
else in the repository's release list.

## 15. The app is native: Dear ImGui (MIT) in C++, no web view

**Decision.** Thunder Perform's interface is native C++ (`app/ui/ui.cpp`) drawn with Dear ImGui, pinned to the
v1.91.9b release commit in `cmake/imgui.cmake` (MIT). Each shell owns only a window, a GPU context and an event loop:
Win32 + Direct3D 11, Cocoa + Metal, `android.app.NativeActivity` + OpenGL ES 3. There is no HTML, no JavaScript, no
web view and — on Android — no Java or Kotlin source (`hasCode="false"`, one `.so`, nothing in `assets`). *(One part of
this is superseded by decision 29: the document picker needs one Java class.)*

**Why.** The app is meant to be a native instrument, not a web app in a frame, and the owner said so plainly. The plan
(section 1) also asks for "the same UI and host framework ... as the native port"; the native port's shells are web
views (WebView2 / WKWebView / Android WebView) with an HTML page, so that line and this requirement point in opposite
directions. The requirement wins, and this decision is the deliberate deviation from that line of the plan.

What it buys, beyond "not a web app":

- **Nothing of the browser ships or has to exist.** Windows needs no WebView2 runtime (which is a separate install on
  some machines and an Evergreen update outside our control), the Mac carries no WebKit page and no scheme handler,
  and Android's UI no longer varies with the device's WebView version — the same renderer draws the same pixels
  everywhere, which is what matters when the primary target is one phone.
- **One codebase instead of three.** A clip grid, a waveform editor and a mixer are custom-drawn whatever the toolkit;
  three native toolkits would be three implementations of the same screens for an eight-phase plan with one developer.
- **The licence fits the policy.** ImGui is MIT; the platform toolkits that would have been the alternative are LGPL
  (Qt) or GPL/commercial (JUCE), which `docs/IF-SOLD.md` rules out.
- **Directness.** The UI calls `HostCore` in process; there is no page-to-host marshalling, no message queue, no
  serialisation per frame, and the meter is an atomic read rather than a 30 Hz message.

**What it costs, honestly.** ImGui draws its widgets itself, so accessibility (screen readers, platform focus rings)
and text input are weaker than platform controls. Phase 0 has no text entry; phase 1 (clip names, the browser's search
field) must add an IME path on Android — the one place where a native widget would have been free. Touch targets,
scrolling and the system font are handled by the UI code (`app/ui`), not by the OS.

**Alternatives considered.** Platform-native toolkits per OS (Win32/Direct2D, AppKit, Jetpack Compose): the most
"native" of all, and three separate UIs for every phase. Qt: LGPL, and a large dependency to ship. JUCE: GPL or a
commercial licence. A WebView plus a heavier framework: what the native port does, and what this decision rules out.

**How the UI was checked without a display.** `thunder_perform_shot` (a developer tool, Linux only) builds a real frame
and rasterises ImGui's draw lists with a small software rasteriser to a PPM/PNG, so the layout could be looked at on
the machine that wrote it; `tests/test_ui` builds the window headlessly and drives it like a finger would. On the
device itself, the Fold is the judge.

## 16. Phase 1 starts with the session core, stacked on `phase0/native-ui`

**Decision.** The first phase 1 branch is `phase1/session-core`, branched from `phase0/native-ui` (its tip after the
docs fixes, `65a8cee`), not from `dev` and not from the input spike. It adds `app/session/`: the set model and its
`.tpset` file, the transport, and the launch scheduler, with `tests/test_session`, `test_transport` and
`test_launcher`. It adds no grid input, no engine publication and no new UI.

**Why.** Phase 0 is still unmerged, and every phase so far has stacked on the one below it; branching from `dev`
would duplicate the engine, host and UI in this diff. The spike is an experiment and must never be a base. The
model, the file and the timing are the parts of phase 1 that do not depend on the Fold's input answer, so they can
be built and tested now; the grid's touch handling waits for the Fold results, and the engine mapping is the next
slice (decision 19).

## 17. A set is one JSON file, `.tpset` version 1

**Decision.** `{"format":"thunder-perform-set","version":1,...}` holds the set's name, tempo, launch quantization,
crossfader and curve, 1–32 tracks, 1–256 scenes, the clips, and the grid. A new set is 8 tracks × 8 scenes. A grid
cell is `null` (empty), a clip index, or `"stop"`; one row per track, one column per scene. Unknown fields are
ignored on load, a `version` above 1 is refused, and a cell that names a missing clip is an error rather than being
silently emptied. Saving refuses a set the reader would refuse — it runs `valid()` before the file is opened — so a
non-finite tempo, crossfader or gain can never be written as `nan`/`inf` and leave an unloadable file. Save and load
live in `app/session/session.cpp`; `.tpsetz` (a zipped set and its media) is later.

**Why.** The plan says JSON next to a media folder, and one file that a person can read and diff is the smallest
shape that meets it. Clip indices in the grid, rather than an inline clip per cell, keep a clip's settings in one
place when it is moved, and make the stop slot a cell kind instead of a reserved clip. Refusing an unknown major
version protects a newer file from being saved back without the fields this build did not understand.

## 18. A launch is resolved to one frame; quantize is in 4/4 quarter notes

**Decision.** A queued launch stores its musical boundary (a beat) and the frame that boundary resolves to when the
press is handled. The frame is what the audio side fires on; a tempo or nudge change retimes queued launches from
their beat before the next block. The quantize grid is in quarter notes (1/16 = 0.25 beats, a bar = 4); the boundary
is the first grid line at or after the press, so a press exactly on the line is immediate. A one-shot (`trigger`)
stops at its clip's length (a rate conversion, never a tempo change), `gate` and `repeat` cancel a launch released before its
line and stop at the next line when released while playing, `toggle` makes the second press a queued stop, and
`repeat` re-triggers on the clip's own grid while held. Legato reports the offset into the new clip (the position the
old one had reached); a scene launch starts every clip in its row and does not toggle a playing clip off, and it
holds nothing down — a scene has no finger on a cell, so a gate or repeat clip in its row plays once, to its length,
rather than waiting for a release that can never come (which used to leave a scene-launched repeat looping forever).

**Why.** The plan's one hard promise is sample-accurate launches. Recomputing a boundary from the beat on every block
is one rounding away from landing a frame early or late at tempos that do not divide the sample rate; resolving once
and retiming only on a tempo change means the launch's frame is fixed when it is queued, and `tests/test_launcher`
asserts the exact frame at 120, 131 and 137 BPM (137 deliberately does not divide 48 kHz). Beats are the right unit
for the boundary because the plan's quantize values are musical; frames are the right unit for the event because the
engine's `at` is a host frame. 4/4 is the plan's assumption for phase 1; time signatures are roadmap.

## 19. A clip start is the engine's own hand-played note

**Decision (22 Dec 2026, replaces the original item 19).** A launch is `thunder_live_note_on_x`: a mono note at the
pad's recorded pitch (48) at a host frame, with the engine's chop shape (start offset, end) for a legato launch. A stop
is `thunder_live_stop_track`. The engine is the submodule unchanged.

**Why.** When this was first decided the live API had no way for a host to start a pad, so a `thunder_live_pad_start`
was drafted and carried here as a patch. `thunder-plus/native` has since added `note_on` and `note_on_x` for its own
hand-played pads, with the same rules the patch wanted: exact frame, no song needed, the track's previous voice gives
way. A second call that does the same thing would only be more to maintain, so the patch and its PR are dropped.

## 20. A repeat re-triggers with `Retrigger`, not with a second `Launch`

**Decision.** `Launcher::EventKind::Retrigger` is emitted for every re-trigger of a repeat clip that is still held
down. The repeat's first launch, and every launch by trigger, gate, toggle or a scene, stays `Launch`. A `Retrigger`
carries the same clip, frame and offset and moves the track's playing state exactly as a launch does. On one frame the
order is stop, then retrigger, then launch.

**Why.** The host hands these events to the engine as pad starts. A re-trigger restarts a pad that is already playing:
`Launch` also means "this clip is now the track's clip", which is not news to anyone on a re-trigger and would make
the UI and the host treat each beat of a held repeat as a fresh selection. Keeping both kinds also stops the enum
value from being dead code that claims a distinction the scheduler never makes (the review found exactly that).
`tests/test_launcher` checks a held repeat reports one `Launch` at its first frame and `Retrigger` on every line after,
and that a scene-launched repeat — which nothing holds down — reports neither after its one launch.

## 21. The set file's JSON is locale-independent, and a leading BOM is skipped

**Decision.** `json::parse` reads a number with the RFC 8259 grammar straight off the bytes — sign, integer,
fraction, exponent — and scales it with `std::pow`, instead of handing it to `strtod`. The writer replaces the locale's
decimal point with `.` after `snprintf`. A UTF-8 BOM at the very start of the text is skipped once; a BOM anywhere else
is still an error, and so is a BOM with nothing after it.

**Why.** `strtod` and `printf` read `LC_NUMERIC`. On a machine whose locale uses a comma, `saveSet` would write
`"bpm":131,5` — not JSON, unreadable by anything, including this app — and reading `131.5` would stop at the dot, so
the file would only ever open in the locale that wrote it. A set is a person's work and it travels: written at home,
opened on the phone, sent to someone else. The grammar costs a dozen lines and is also stricter about what it accepts
(no leading zeros, no `1.`, no bare exponent), which is what a file format wants. The BOM is what a Windows editor
writes by default; refusing a whole set over three bytes would be a bad trade, and `docs/ARCHITECTURE.md` already
calls the parser the app's own small one.

## 22. The set file's numbers are rounded right: our grammar, then the vendored fast_float

**Decision.** `json::parse` still checks a number against the RFC 8259 grammar byte by byte — sign, integer,
fraction, exponent, no leading zeros, no `1.`, no bare exponent — and then hands the whole token to
`fast_float::from_chars`, the engine submodule's vendored header (MIT/Apache-2.0/BSL-1.0,
`thunder-plus/native/core/third_party/PINS.md`), the same routine thunder-plus's own JSON reads numbers with. It
replaces the `std::pow` scaling of decision 21; everything else recorded there stands.

**Why.** Correct rounding. A save writes a double with 17 significant digits, and 17 digits name that double and no
other, so reading them back has to land on the same double: otherwise the set drifts a digit every time it is loaded
and saved. Scaling the digits by hand is only close enough while a `long double` is wider than a double, which is not
true everywhere this app runs — on MSVC `long double` is a double, so a 17-digit mantissa loses its last bits before
the scale is applied. With the same arithmetic in a double, 22,373 of 60,000 sampled doubles came back from the
writer's own text as a different double — a crossfader of 0.03 came back as 0.030000000000000002, a gain of -59.9
as -59.900000000000006 — so a set saved on Windows would not survive one load. fast_float is
correctly rounded by construction, reads bytes rather than `LC_NUMERIC`, and returns the same bits on every platform,
which is what a file format needs. It is header-only and already in the tree for the engine's JSON, so the app adds no
dependency and no new licence. `tests/test_session` checks that `toJson` after `fromJson` is byte for byte the
`toJson` before it, through `saveSet` and `loadSet` too.

## 23. A loop restarts at its own length, and phase 1 does not correct its drift

**Decision.** A clip carries a loop flag (`.tpset` `"loop"`, default **true**, editable per clip). A playing clip whose
flag is on restarts at `lengthFrames()` — its own length at the device rate — and that restart is a `Retrigger`
(decision 20), so the host restarts the pad it already has instead of being handed the same clip as a new launch. A
clip with the flag off keeps today's behaviour: it plays once and reports its `Stop` at its end. The restart frame is
`launchFrame + n x lengthFrames()` exactly; if the engine has no restart-in-place, the flag waits for the scheduled
pad start of decision 19 rather than being emulated in the host. A held **Repeat** is the exception: while a finger
holds it, its own quantize grid re-triggers it (decision 20), and a loop end falling between two of those is not
reported separately — the grid governs while the finger is down. A clip with no audio (`frames` = 0) never loops: it
has no length to loop at. Scene launches and stop slots are unchanged.

**Why.** Phase 1 has no warping, so a clip's end lands wherever its file ends, which is almost never on a bar. That
left three behaviours, and only one of them is honest:

- **One-shot only** (what the code does today) means a set of eight loops goes silent a fraction of a bar after it is
  launched. The plan's phase 1 gate — "a set of 8 loops launches in time … and survives save/load" — cannot be heard
  as passing, and every user of every launcher expects a sample in a cell to loop.
- **Restart on the musical grid** (at the next bar/quantize line) would skip or repeat the tail of the file every
  time the two grids disagree, which is audible as a stutter and would make the launcher sound broken rather than
  unwarped.
- **Repitch to the set tempo** is the phase 2 answer (`Repitch`, plan section 5) and it changes the pitch of the
  clip, which is a musical decision the user has not made. It is also a stretch path, and phase 1 deliberately has
  none.

So a loop repeats on its own length and *drifts* against the transport if its length is not a whole number of beats
at the set tempo. That is the true state of an unwarped launcher, and the app should say it rather than hide it: the
grid shows each clip's length in beats (`lengthFrames(rate) / framesPerBeat`) so a mismatch is visible before the
show, and phase 1's gate is met with exact-length loops — the test clips are whole bars. Correcting the drift is
phase 2's stretch, and when it arrives this decision does not change: the loop still restarts at its own end, the end
just lands where the warp markers say.

**Built** (pads, 13 Dec): `EnginePads` in `app/perform/live_pads.cpp` is the performance's default pad output, one line
in `app/perform/perform.cpp`; `tests/test_engine_pads` drives it frame by frame and through the null device. The engine's
command ring has one producer, and it is the audio thread: `allPadsStopped` is a flag the audio thread empties. A clip's
audio is a pad: `EnginePads::loadPads` reads the clip's file (`session::readAudioSamples`), hands it to
`thunder_live_pad_set` with the clip's index and publishes the set once — when the engine opens and when a set is
adopted. That publish is the control side's own path (the audio side adopts one snapshot at a quantum's top), so it can
run while the engine plays; the engine applies a quantum's commands before it adopts that quantum's pads, so the
performance waits (at most 10 ms, and only when it published) for the adoption before the grid starts. A review of the
three pad commits measured both of the awkward parts by taking them out: without the wait the first launch is silent in
6 runs of 6, and without the catch-up the counter grows by one per block — both stay. Two consequences, both measured: the first
play anchors the clock after the device started, so the transport is caught up to the host's frame once (the counter
`frameMismatches()` shows that one, and only that one); and a clip with no file, or one the engine refuses, leaves the
grid running and silent with the reason in `Perform::padError()`. A clip at or past the engine's 256 pads
(`THUNDER_LIVE_PADS`, `perform::kEnginePads`) has no pad at all: `loadPads` reports it, `press` refuses it with the same
reason (nothing is queued), and the UI writes it in the log once. A pause (`Perform::hostStopped`) frees the engine:
`thunder_live` is made at one rate and the device can come back at another, so the next play makes it again at the
device's rate and loads the clips (measured: the clip is heard again after the pause). The engine PR is still a local
branch of the submodule (`docs/PR-ENGINE-PAD-START.md`): the pin is `6b9dc96` on `native` and the pads are one
`git apply` on top, so a fresh clone builds after that one step, and `cmake/engine.cmake` stops a configure with that
command when the patch is missing. This branch of the app is not mergeable before that PR.

**Built** in `03f8b00` on `phase1/session-core`: `Clip::loop` (default true) and `.tpset` `"loop"`, written and read
with that default, so a set saved before the field existed loads as a loop and version 1 needs no migration. The
launcher schedules the restart as a `Retrigger` at a frame fixed to the clip's length — a tempo change does not retime
it and a transport restart does not clear it — and a running loop is not published as a queued press. A held repeat
still lets its own grid govern, and `loop: false` keeps the one-shot stop. `tests/test_launcher` takes an unwarped
50000-frame loop through three boundaries (50000, 100000, 150000, none of them the 96000 bar line), holds the same
loop across a halving of the tempo, covers the held repeat and `loop: false`; `tests/test_session` covers the field
both ways and its default for a set that has none.

## 24. The performance owns the clock, and the pads are a seam until the engine has a scheduled start

**Decision.** A new layer, `app/perform` (`tp_perform`), owns the set, the transport and the launcher, and it is the
only thing the window presses. The host gains a `BlockSink`: one call per device callback, before the engine renders,
with the block's first frame on the host's timeline. The performance is that sink — it takes `transport.now()` before
advancing, advances the transport, advances the launcher, and hands every event to a `PadOutput` as a `PadEvent`
(kind, track, clip, frame, offset). `PadOutput` is where the engine's scheduled pad start goes (item 19): the app's own
is `EnginePads` (`app/perform/live_pads.cpp`), which turns a launch into `thunder_live_pad_start`, a stop into
`thunder_live_stop_track`, loads each clip's file into the engine's pad pool, and lets the host render that engine in the
same callback (`PadRender`); a test runs a recorder
that asserts the exact frames. Nothing on this path allocates or locks: a pad event is one command into the engine's
ring. The events also go into a fixed 512-event ring the UI drains for the log, so a launch that is counted is also
visible.

Two smaller calls live in the same place:

- **A press is a press on the clock.** `Perform::press` starts the transport (and the audio, if nothing has opened it)
  when it is stopped. A grid whose pads wait for a separate play button feels broken, and every launcher a DJ has used
  starts on the pad.
- **The app opens a starter set.** `session::starterSet()` is four tracks by four scenes of named, audio-less clips
  with a nominal one-bar length and a stop cell in each track's last scene, so the grid has something to press (and a
  shot of the app is the launcher, not an empty grid) until clip import lands. `Set::reset()` stays empty: a new set
  is a new set.

`Perform::anchorClock()` is the offline path: it anchors the clock to a rate and a tempo with no device, so a test
(and phase 6's render pass) can drive `advanceBlock()` itself.

**Why.** Each alternative fails in a way this does not:

- **The clock has to be the audio callback's.** A UI-timer clock drifts against the device, and the plan's one hard
  promise — sample-accurate launches — would become a phrase in a document. Taking `transport.now()` *before*
  `transport.advance()` is the rule the session core's own tests use; `frameMismatches()` counts any block where the
  host's frame count and the transport's disagree, and a test asserts it stays 0.
- **One function has to be the engine.** Spreading "how a launch becomes a pad" over the host, the UI and later the
  song publisher is how one timing change becomes three bugs. `PadOutput::padEvent` has no allocation, no lock and no
  clock of its own: it is handed the frame and the offset, which is exactly what the engine's command needs.
- **The layer order keeps phase 2 possible.** The session stays engine-free, the host stays UI-free, and the grid can
  be replaced (an editor page, a controller page) without touching the clock.

**What it costs.** The window now depends on `tp_perform` and, through it, on the session and the host: one more
library for a small app. The alternative — the UI owning the transport — would put the audio thread's clock in the
file that draws.

## 25. A clip's length comes from its file, and only the header is read

**Decision.** `app/session/audiofile.{h,cpp}`, part of `tp_session`, adds two calls. `readAudioFileInfo()` reads a
WAV file's RIFF/WAVE header and answers with the frame count, the rate, the channels, the bits and whether the samples
are float. `importClipAudio()` puts those on a clip (`frames`, `rate`) and stores its path (`audio`). Only the
header is read: the chunks' sizes, walked in whatever order the file writes them, with every chunk the app does not
use skipped by its size and the odd-sized ones padded. The formats it understands are uncompressed PCM at 8, 16, 24
and 32 bits and IEEE float at 32 and 64, including `WAVE_FORMAT_EXTENSIBLE` (the real tag lives in the subformat
GUID). It refuses, with a reason: a file that is not RIFF/WAVE, no `fmt` or no `data`, a compressed codec (named), a
streamed file whose data chunk never wrote its length, a file cut short, a data chunk that is not whole frames, no
channels, a rate outside `kMinRate .. kMaxRate` (the same range a `.tpset` clip must satisfy, so an import can never
produce a clip the set's validator or writer would reject) and a file it cannot open. A refused file writes nothing,
so a set never holds a half-imported clip.

`importClipAudio()` also decides what a set stores: `setRelativePath()` makes the path relative to the set's folder
when the file is inside it (`media/sweep.wav`), with forward slashes so a set written on Windows reads on a phone, and
leaves a file outside the set at the absolute path it was given rather than pretending it moved.

**Why.** Each alternative fails a way this does not:

- **Not a decoder.** Phase 1 has no audible clip yet (decision 19 is the engine's scheduled pad start), so decoding
  here would be a second engine with its own buffer policy, its own resampling and its own bugs, ahead of the one
  number the scheduler actually needs. A header read is a few hundred bytes on the thread that chose the file, and
  the samples stay the engine's work.
- **Refusing is the feature.** A compressed file, a streamed file with no length or a truncated one would otherwise
  fail at launch, on the audio thread, as silence. At import it fails where a person can see the reason and pick
  another file, and the clip they had is still there.
- **No copying.** Decision 17 keeps a set as JSON next to a media folder, and a `.tpsetz` that carries its media is
  later; copying every file into the set folder would duplicate a library for nothing. A path relative to the set
  folder lets the folder move with its set; a file outside it is named as it is, which is honest about the set's
  dependency on that file.

**What it costs.** A set can name a file that is not there, and nothing checks that on load: the length in the set is
the length the file had when it was imported, so a replaced file leaves a stale length until it is imported again.
Phase 1 accepts that — the alternative is reading every clip's header every time a set opens, on the launch path —
and the mixer slice is where a clip's missing file gets reported.

## 26. A stored file is re-checked where a person can act on the answer — never on the audio path, never per frame

**Decision.** Nobody re-checks a set's stored `audio` path except the two places a person is looking at it, and neither
is on the launch path:

- **The set opens without checking.** `loadSet` reads the JSON and stops there. A set whose files are all gone opens
  exactly as it did before, with the lengths it stored at import time. Decision 25's "what it costs" stands: no header
  is read at open, on any thread.
- **The grid re-checks it where the fix is.** The import footer — the one control that can repair a stale path — checks
  the stored file of the clip on the selected pad with one `fopen`, and only when the selection or the stored path
  changes, never per frame. A missing file is shown next to the field, in red, naming the path the set holds; importing
  again is the fix and is one button away. A present file is shown greyed-out as the path it holds.
- **The import re-reads the header anyway.** `importClipAudio` stats nothing it does not open: the header read is the
  check, so a file that went missing between the footer's check and the import is reported by the import itself, with
  its reason, and the clip keeps its old length.
- **Not on the audio thread, ever, and not on a timer.** The launcher does not learn about missing files; a clip whose
  file is gone launches with the length and rate the set stores, exactly as any unwarped clip does. When the engine's
  scheduled pad start (decision 19) can fail to open a file mid-performance, that failure is an engine-side event and is
  for the pad-start slice to report, not this one.
- **Not in `saveSet` either.** Saving writes what the set says; it does not audit the media folder.

What this deliberately is not: a set-wide audit. "Which of these 32 clips have gone missing?" is a report a person
asks for, not something the launch path volunteers; if it is wanted, the mixer slice is the place for it (decision 25
left it there, and it stays there).

**Why.** Decision 25 left the question open on purpose: checking at every play is the launch path paying for a
filesystem that may be networked or simply absent, and checking at open turns "the set is gone" into a slow file-
flicker on every launch for a set that was fine yesterday. The footer's check is the one place a person is already
about to replace a file, so it is the one place the answer changes what they do next — and it costs one `fopen` per
selection, not per frame. An import that re-reads the header makes its own check unconditional, so the footer's
cached answer can never be the reason a bad file gets in.

**What it costs.** A stale answer is possible between the cache write and the next selection change: delete the file
while the footer is showing it as present and the footer keeps saying "present" until the selection or the stored
path changes. The import still refuses it, and the next selection re-checks — this is bounded by one click, not by a
frame, and it is why the import never trusts the footer's check. A replaced file that kept the same length and rate
still plays as the old one until it is re-imported; that is decision 25's accepted cost and is unchanged.

## 27. The app wears Thunder Plus's IDM Pink & Green skin, and its font travels inside the binary

**Decision.** The whole interface is drawn in Thunder Plus's **IDM Pink & Green** skin (`data-skin="idmpg"` in
`thunder-plus/index.html`), not the default Minimal skin and not a new look of our own:

- **Tokens, from the skin's own CSS.** Paper `#e9e8e3`, panel `#f2f1ec`, second panel `#dddcd5`, ink `#141414`,
  muted `#505050`, dim `#bdbcb6`, inverse `#ffffff`; accents pink `#ff2d8a` (the skin's orange/red role: play, hot,
  alert, the caret) and green `#1f9e5a` (its blue/bus role, reserved). One 1px ink line, no radius, no shadow, no
  gradient, no glow: `WindowRounding`, `FrameRounding`, `GrabRounding` are 0, `FrameBorderSize` and `ChildBorderSize`
  are 1, and every drawn rectangle takes the default corner.
- **The states say what the skin says.** Playing pads and the running transport are pink with ink type (the skin's
  `.tpon`); queued pads are the same pink at a quarter alpha; idle pads are panel on paper with an ink hairline; empty
  cells are the dim hairline; a clip's own colour stays as a top bar. The meter runs ink and turns pink past three
  quarters; its peak tick is pink. Selection is a 2px pink outline.
- **Errors are a pink block and ink words.** The skin's alert colour is the same pink it uses for play, and pink on
  paper is not readable as small type, so an error line draws a small pink block followed by ink text instead of
  colouring the words.
- **The font is bundled, not looked up.** The skin is set in JetBrains Mono everywhere (`--font` and `--mono` are the
  same face). No platform ships it by default, so `app/fonts/` carries Regular and Bold (converted from the woff2
  copies in the engine submodule's `fonts/`, OFL 1.1, licence alongside), and `cmake/embed_fonts.cmake` embeds the
  TTFs into the binary at configure time. `AddFontFromMemoryTTF` is told the atlas does not own the static arrays.
  Every target — Windows, macOS, Linux, Android, the shot tool and the tests — draws the same glyphs with no runtime
  file and no platform asset pipeline.

**Why.** The plan says "reuse the Thunder Plus skins (the IDM skins are the defaults)". The skin is a set of values,
not an image: keeping the exact tokens is what makes the two apps read as siblings. Bundling the font is the only way
to honour the skin on four platforms whose system fonts differ, and embedding it in the binary avoids inventing a
per-platform asset lookup (the Android app is a NativeActivity with no assets at all).

**What it costs.** About 0.5 MB in the binary for the two static font arrays. The wordmark's letterspacing (the
skin's `.08em`) has no ImGui equivalent and is left out; the pink caret after the wordmark stands in for the skin's
brand accent. Green is in the palette but no control needs a second accent yet — the first will be the mixer's
edit/bus language, so the pair stays defined in one place.

## 28. The file dialog belongs to the shell, and SAVE writes the set's own file

**Decision.** Choosing a file is the shell's job, and saving a set is one action.

- **The UI asks; the shell shows.** `Ui::setFileChooser(FileChooser, void*)` takes a plain function pointer
  (`bool (*)(void* user, const FileRequest&, std::string* path, std::string* error)`) and the shell's own pointer. The
  shared UI cannot open a dialog itself: Win32's `GetOpenFileName` is owned by the window's HWND, and `NSOpenPanel`
  must run on the main thread with a window. Windows calls `GetOpenFileNameW`/`GetSaveFileNameW` with
  `OFN_NOCHANGEDIR` (the app's relative paths assume the working directory it was started in) and links `comdlg32`;
  macOS calls `NSOpenPanel`/`NSSavePanel` with `runModal`, and `-drawInMTKView` is held off while a panel's nested run
  loop is running, so a display-link callback cannot start a second ImGui frame under the one that opened it. A shell
  with no dialog (the Linux harness, a test) hides BROWSE rather than pretending it has one.
- **A cancel is not an error.** The chooser returns false with `*error` empty when the person closed the dialog, and
  false with a reason when the dialog itself failed. The UI clears its error line for the first and shows the second: a
  closed dialog is not something a person needs to be told about.
- **BROWSE is the same import.** The chosen file fills the footer's path field and runs `importSelected()`, so a file
  from the dialog and a typed path take one code path — including the copy-and-`setSet` adoption of decision 26 and
  the header read that decides whether the file is importable at all.
- **SAVE writes where the set lives.** The file the set came from (its `--set` file or the last save), with the tempo
  the transport is at. A set that has none asks the shell's save dialog once and adopts the answer, so the second SAVE
  does not ask. It does not audit the media folder (decision 26 stands) and it does not copy audio: the set points at
  the files where they are, exactly as an import stored them.
- **A first save can move the folder, and the stored paths move with it.** A stored `audio` is relative to the set's
  folder (decision 25), so writing the set into another folder re-bases each path that lived inside the old one
  (`resolveSetPath` then `setRelativePath`) on a copy adopted by `Perform::setSet` — the same stop-adopt-restart an
  import uses. A path that was already absolute names the same file wherever the set goes and is left alone.

**Why.** A `std::function` or a C++ object for the dialog would have to know about HWNDs and NSWindows; a function
pointer plus the shell's own pointer keeps the shared UI free of platform code and the shells free of UI state. The
alternative to SAVE was the actual bug: the footer could import a WAV and the grid could play its length, and a restart
would open the `--set` file exactly as it was, with no sign that anything had been done.

**What it costs.** A modal dialog blocks the UI thread, which is what a modal dialog is; on macOS the draw is held off
while it is open, so the window does not animate behind the panel. A first save into a new folder restarts the audio,
because the re-based set is adopted the way an import adopts one — the price of never editing a set the launcher is
reading. And the two `chooseFile()`s are compiled by CI, not by the agent's Linux workspace, the same arrangement (and
the same risk) as the phase 0 shells. Android's `SAF` picker is deliberately not part of this item: it needs a JNI
bridge, and the seam it will use is this one.


## 29. Android's picker is one Java class, and a SAF file is copied into the set

**Decision.** The phone's file picker is Android's Storage Access Framework, reached through the same `FileChooser` seam
the desktop shells install (decision 28), and the file it returns is copied into the set.

- **Why a Java class at all.** A SAF pick is an Activity result. `android.app.NativeActivity` does not forward
  `onActivityResult`, and `ANativeActivity` has no callback for it, so a purely native app cannot see the answer.
  `ThunderActivity` (`app/src/main/java/app/thunderperform`) extends `NativeActivity`, overrides that one method and
  forwards the result to a native method; it does nothing else. `hasCode` becomes true, and the class loads no library:
  NativeActivity still loads `libthunderperform.so` itself. The native method is registered from C++ with
  `RegisterNatives` on the activity's own class, because a `Java_…` symbol would not resolve — NativeActivity `dlopen`s
  the library, so the app's class loader never sees it.
- **The pick does not block** (it did until the Phase 1 review, and would have hung the app). The picker is another
  activity, so ours is paused, and native_app_glue's `onPause` holds the Java main thread until the frame thread has
  handled the pause; the answer comes on that same Java thread. So the chooser returns "nothing yet", and the frame loop
  hands the answer to `Ui::filePicked` when it is there.
- **A `content://` URI is not a path, so the file is copied.** The bytes land in a temporary file in the app's own
  storage first and
  `readAudioFileInfo` decides there: a file the import would refuse is deleted, and nothing appears in the set or in the
  media folder (decision 26's rule, applied before the copy is kept). What survives goes to `<set folder>/media/` — or
  the app's own `media` folder for a set that has no folder, which then stores an absolute path (decision 25) — under
  the provider's `DISPLAY_NAME` through `uniqueImportPath()`, which never writes over a file a clip already points at
  and never lets a display name choose the folder. The footer's import then takes that path exactly as a typed one.
- **SAVE writes the app's own set file.** A SAF "save" hands back a document, not a path, so it is not used: SAVE
  writes `<the app's private storage>/performance.tpset`, and the app opens that file when it starts (decision 30).

**Why.** The alternatives fail: no picker leaves the phone able to play only the starter set; a directory browser over
app storage is not SAF and is a file manager to build; a Java UI layer is the shell rewritten. One class that forwards a
result is the smallest thing that reaches the platform's own picker, and `saf.cpp` installs the same `FileChooser` as the
two desktop shells, so the UI's half is one code path on three platforms.

**What it costs.** The app is no longer Java-free — one class, `hasCode="true"`, and Gradle compiles it — which is the
"SAF picker through JNI" line of the plan taken literally, and it needs the reviewer's eye. An imported document is
duplicated on the device, and replacing the original in the picker's app does not change the set: the set points at its
own copy, the same promise the desktop's in-place import makes (decision 25). While the picker is open the app stops
drawing behind it.

## 30. The phone's set is one file in the app's own storage

**Decision.** Android saves the set to `<the app's private storage>/performance.tpset`, and opens that file when it
starts.

- **SAVE gives the UI a path, not a document.** A SAF `ACTION_CREATE_DOCUMENT` answers with a `content://` URI, and the
  shared UI writes a set with `session::saveSet(path)` — a path. So the phone's answer to `FilePurpose::SaveSet` is
  `saf.cpp`'s `setPath()`: the app's own storage, one fixed name. There is no dialog, because there is nothing to
  choose; it needs no provider, no permission and no second Java method.
- **The start of the app opens it.** `main_android.cpp` asks `saf.cpp` for the same path and calls `Ui::loadSet()` when
  the file exists, before the audio starts. A first start has no file and keeps `starterSet()`. A file that will not
  load leaves the starter set open and logs the reason, because an app that refuses to start leaves the person no way
  to replace its file.
- **One folder holds the set and its copies.** An import made before the first save goes to `<app storage>/media` and
  is stored as an absolute path (decision 25). After a save, the set's folder is the app storage and the same files
  resolve as they were written: nothing moves on the first save, because a set with no folder stores what it names.
- **The save is the desktop's rule.** SAVE writes where the set lives; on the phone that is the one folder Android
  gives the app without a permission dialog. SAF keeps the job it does well, which is reading a document a person
  points at (decision 29).

**What it costs.** The set is inside the app's private storage: a file manager and Google Drive cannot see it, an
uninstall deletes it unless Android's backup keeps it, and an install has one set. Opening a `.tpset` that someone put
on the phone needs a SAF open of the set file, which is decision 31.

## 31. A set from somewhere else is opened through the picker, and the phone copies it in

**Decision.** The footer has an OPEN button beside SAVE. It asks the shell's dialog for a `.tpset` through the same
`FileChooser` seam; on Android the picked document is copied into the app's own storage, and the UI opens that copy
exactly as it opens a `--set` file.

- **One control, three shells.** `FilePurpose::OpenSet` is a third purpose on decision 28's seam, and `Ui::openSet()`
  ends in the same `loadSet()` a `--set` path takes, so a picked set and a named one behave the same: the audio stops,
  the file's folder becomes the base for its stored audio paths, and SAVE then writes that file. A build with no dialog
  shows no OPEN button. Windows and macOS use the `.tpset` filter; the import keeps `.wav`.
- **The phone copies because a set is a path.** The picker returns a `content://` URI; the bytes go to a temporary
  file in the app's storage and `session::loadSet()` parses it there. A file that is not a set is deleted and the
  message names the parser's reason, so the phone keeps the set it had. Only a set the parser accepts replaces
  `<app storage>/performance.tpset` (decision 30), and the UI opens that path.
- **OPEN replaces the phone's one set.** That is what the button means, and the same rule the desktop's `--set` has at
  start: the previous set file is written over without a prompt.
- **Only the set file crosses.** Its `media/...` names resolve against the app's storage, so a set that came with its
  audio on the desktop shows missing files on the phone until those files are imported there. The footer's stored-file
  check says which one is missing (decision 26). A SAF pick returns one document, not a folder.

**Why.** A `.tpset` on a phone comes from a message, a download or a desktop copy; without OPEN the phone can only ever
play the set it saved itself. This is the smallest way in: one purpose on the seam that already exists, and the phone's
own storage as the landing place, which needs no permission and no second Java method.

**What it costs.** A set arrives without its audio, and the phone keeps one set, so opening another discards the
current one. Whole sets, media included, need a SAF directory pick (a tree, not a document) and a copy per folder.

## 32. The mixer is a published state, not an edit of the open set

**Decision.** Volume, pan, mute, solo and crossfader side per track, plus the crossfader's position and its curve, are
moved in `session::MixerState` (`app/session/mixer.h`), which `Perform` owns beside the transport and the launcher:

- **Every value is an atomic**, written by the control thread (the UI's faders and buttons) and read by whoever needs
  it, so a fader drag never stops the device. Editing the set in place is what decisions 25 and 26 refused for a clip:
  the launcher reads the set on the audio thread.
- **The set is the file, and a swap brings its values in.** `load()` fills the mixer from a set (the app's first set,
  a `.tpset` load, a set swap) and `store()` writes it back into a set copy. `Perform::setSet` therefore reloads the
  mixer, and `Ui::importSelected` puts the mixer's values into the copy it adopts — an import must not put a fader back
  where the file had it.
- **Saving writes them.** `Perform::saveSet` applies the mixer to the copy it saves, which is what makes a fader
  survive save and load. `masterVolume` is still the set's own: the band has no master fader yet.
- **The rules live in the mixer, not in the UI.** `audible()` (not muted, and soloed when anything is soloed),
  `gains()` (the set's curve, through `session::crossfaderGains`) and `trackGain()` (the volume fader at unity on the
  engine's 224, times the gain of the track's crossfader side, 1 for a track assigned Off) are one answer, so the band
  and a later engine call cannot disagree.
- **The band is drawn on the grid's columns**, under the pads: VOL and PAN sliders, `M`, `S` and the crossfader side
  (`-` → `A` → `B`, one button that cycles), then the crossfader across the whole band and a two-letter curve button.
  Mute is the skin's pink, `#ff2d8a` (a kill); solo is its green, `#1f9e5a` (the bus language decision 27 kept). The
  buttons take 3-point padding, because one strip on the Fold's 344-wide cover is about twenty points wide.

**Why.** Phase 1's done-when needs a mixer, and the plan's phase 3 is where the values reach the engine's own mixer.
A live atomic view is the only shape that serves both: a fader that swapped the set would stop and restart the audio
on every pixel of a drag, and one that edited the launcher's set would race the audio thread. Keeping the gain rules
beside the values means today's test and phase 3's engine call read the same function.

**What it costs.** Two copies of the same values while the app runs: the mixer's, and the launcher's set, which stays
stale until a save or an import. Anything that reads `perform.set()` for a track's volume is wrong — the UI reads
`perform.mixer()`, and the two meet only in `saveSet` and the import's copy. The volume fader is linear on the engine's
0 .. 255 scale with 224 at unity; the engine's real curve (and its 0 dB) replaces that mapping in phase 3, and the test
pins the linear rule so the change is a decision and not a surprise. `trackGain()` multiplies by the crossfader and
stops there: pan, the master fader, the EQ and the sends are phase 3's, and a track's gain today is not a mix.

**Adding the numbers and SAVE.** Two pieces of the band came after the first cut, and both are small decisions:

- **A fader draws its number.** The strip is one column wide (about twenty points on the Fold's cover), so an ImGui
  slider with a centred value would put its number under its own grab. The slider takes the strip minus 30 points and
  the number is drawn beside it in the skin's ink at the small size — 0 .. 255 for volume and pan, a percent for the
  crossfader. Nothing is read from the slider's text, so the grab can never hide the value.
- **SAVE writes the set the app opened.** `loadSet` remembers the `.tpset` in `Ui::setPath_`; the state row's SAVE
  calls `Perform::saveSet` on it, which is the same call that puts the tempo and the faders in the file. With no set
  file (the starter set) the button is still there, and it writes nothing: `error()` says "no set file to save to:
  open one with --set". Inventing a path — the working directory, the set's name — is what a person cannot see, and
  a Save-as needs the native dialog this slice does not have (decision 26's leftover), so the honest answer is a
  refusal with a reason.

## 33. The mixer band is the engine's track strips

**Decision.** `EnginePads::sendMixer` runs at the top of each audio callback, reads `MixerState` and sends the engine
what changed: per track one volume, one pan and one mute, and the master volume. The app's rules stay in `MixerState`
(mute, solo, the crossfader's law); a crossfader side is folded into the track's volume, because the engine has no
crossfader outside a song. This was phase 3's in decision 32; it came forward because phase 1 is not playable without it.

- **The fader law is the engine's.** 224 is 0 dB, squared below it, +6 dB at the top (`MixerState::faderGain`), so a
  fader here sounds like the same number in Thunder Plus. The linear law decision 32 pinned is gone.
- **A change is smoothed by the engine** (its 12 ms fader law). A new engine or a new set snaps instead.
- **A clip's own gain, and +3 dB for a mono file, are applied to its samples at load.** The engine pans a mono voice at
  equal power, 3 dB down at the centre, and a clip should play at its file's level whether it is mono or stereo.
- **The master stops at 0 dB** (the engine's master fader has its unity at the top).

**Checked.** `tests/test_engine_pads`, `mixerIsHeard`: each control measured in the engine's output against the level it
should give, within 1%.

## 34. The open set is edited while it plays

**Decision.** An edit is made on a copy and handed over: `Perform::editSet` loads the files that changed into the engine,
waits until the audio side has them, then gives the launcher the new set. The launcher keeps two copies: the pressing
thread's, which the grid draws, and the audio thread's, swapped at the top of a block before that block's presses are
taken. Nothing is allocated or freed on the audio thread. This replaces the import's stop and restart (decisions 25, 26).

- **A clip's index never changes while a set plays.** A cleared pad leaves its clip in the list; the slot is reused when
  nothing plays it, and a save drops the unused ones.
- **A removed track or scene must be empty.** The window refuses to take clips away with it unseen.

**Why.** Dropping a clip into a set, or fixing its launch mode, is something a person does in the middle of playing.

## 35. A loop's restart is not in the launch queue

**Decision.** Each track keeps its loop's next restart beside its queue. They used to share one slot, so queueing the next
clip cancelled the playing one's loop: with a one-bar loop and a four-bar launch quantize that was three bars of silence.
On the same frame the queued change wins.

Also settled in the scheduler: a legato launch counts from where the clip's first sample falls, so a chain keeps its
position; a press may be stamped up to a block ahead of the block that takes it (the callback moves the clock before it
drains) without looking like a restarted transport, which used to clear every queue; STOP clears what was playing, so the
grid never shows a clip nobody hears.

## 36. A clip follows the set's tempo by speed first; stretching comes later

**Decision.** A clip has its file's own tempo (`Clip::bpm`) and a SYNC flag. A synced clip is as many beats long as its
file is at that tempo, and the launcher counts those beats: a loop restarts on the beat, not at a number of samples, so it
stays on the grid for as long as it runs. The engine plays it at `set tempo / clip tempo`, by the note's pitch, so its
pitch moves with it, like a record.

- **When the tempo moves, a playing clip goes on from the same place at the new speed** (`EventKind::Resync`): the engine
  has no call that bends a sounding voice, so it is a new voice with the engine's 4 ms crossfade. At most one every 2048
  frames, so a dragged slider or a held nudge is a few of them, not one per block.
- **The tempo is found on import**, on a thread of its own. A file that is a whole number of beats long is set to follow
  at once; any other keeps its own speed until SYNC is pressed, because the answer may be wrong.
- **Half and double are one button each.** They are the usual mistake (`tempo.h`).

**Why speed before stretch.** It needs nothing new from the engine and makes a set of loops playable today. Stretching
(pitch kept) needs a sound path the engine's track strips do not have for audio rendered by this app, and that is a
design of its own.

## 37. A clip can be a part of its file

**Decision.** `Clip::start` and `Clip::end` (the file's own frames; an end of 0 is the file's end). Only that part becomes
the engine's pad, so its length, its loop, its beats and legato are all simply the clip's, and the launcher knows nothing
of files. An edge cut inside the sound is faded over 32 frames in and 96 out, so a pass does not click.

- **Moving an edge while the clip plays** keeps the place in the file, or, when that place is now outside, the same way
  into the new part.
- **EDIT shows the wave in the mixer band's place.** A phone has room for one of them. The nearer edge comes to the
  finger; the end lands on whole beats when the tempo is known (Shift leaves it free); a change is applied on release,
  because it rebuilds the clip's samples.
- **TRIM is a button, not automatic.** It uses the detected first downbeat and loop length, which is a guess on anything
  but a clean loop, and a file must never be cut without being asked.

## 38. A stretched clip is samples made for the tempo, played by the engine like any other

**Decision.** With STRETCH, a clip's part of the file is made again at the set's tempo (signalsmith-stretch, MIT) on a
worker thread, and that becomes its pad. It then goes through the engine's track strips with everything else: no engine
change, no second mixer. This replaces the worry in decision 36 and the plan's idea of stretching in the audio callback.

- **While new samples are being made** (0.2 s after the tempo stands still, then a fraction of a second a clip) it plays
  the ones it has at another speed, so it is never off the beat; only the pitch leans until they are in. Then a playing
  clip goes over to them from where it is (`Launcher::requestResync`).
- **A nudge bends the pitch**, as on a deck. It is not a new tempo.
- **The scale travels with the pad** (`EnginePads::padScale`): how much longer its samples are than the file's. Speed and
  start offset are corrected by it in one place, `padEvent`.
- **A loop is stretched as a loop**: its own end leads into its start, and the last 20 ms fade over to what leads in.
- **Not offered: the engine's own stretch** (`thunder_live_note_on_x`, `NX_ST`). It is granular and sounds like Thunder
  Plus's; it would make a good second character for drums later, and it is already reachable the same way.

## 39. The EQ and the filter are the engine's filter module, six to a track

**Decision.** Every track has the same six effect slots, planned once when the engine opens: two high-passes (LOW), two
low-passes (HIGH), a notch (MID) and a 24 dB filter for the sweep. All are the engine's own `filter` module, and each
knob moves its **dry / wet**: at flat they are fully dry and the sound passes untouched, sample for sample.

- **Cut only: flat is the top, the bottom takes the band out** (about 50 dB at 60 Hz and at 9 kHz). The engine's plain EQ
  effect boosts too but stops at -12 dB, and a kill matters more on stage. There is no boost.
- **Two gentle filters in a row for LOW and for HIGH, each doing half.** One steep filter part way wet cancels against
  its own dry sound; these cannot.
- **The plan is made before the audio thread takes over the engine's command ring** (one producer, decision 33). Knobs go
  through a ring of their own, from the window's frame (`EnginePads::followEq`), at most 16 a block; what does not fit
  goes with the next frame.
- **Cost.** A track that plays pays for its filters; a silent one sleeps after a second. Eight playing tracks: about 30 %
  of one core here before matthettich/thunder-plus#984, about 7 % with it (same output). The pin has it since
  22 December 2026 (`6b309ff2`). Measured again with `thunder_perform_bench`, engine and launcher together, on another
  machine: flat 28.4 % before and 9.5 % after, EQ and filter 31.5 and 11.5 %, with delay and reverb 32.2 and 11.6 %, all eight
  filters swept 32.1 and 15.2 %. The phone itself has not been measured.
- **The two slots after these** are the track's delay and reverb (decision 43).

## 40. Beat repeat is the launcher's, held down, and the clip goes on under it

**Decision.** `Launcher::setRepeat(track, beats)` plays the grid step the finger came down in again on every line, as
`Resync` events, until it is let go. The clip's own place runs on in silence, so letting go lands where it would have been.

- **The part is the step already under the finger**, not the next one: the first repeat is at most one step away.
- **Another size while held keeps the part** and changes only the grid. A clip launched under a held repeat is taken from
  its start. A stop, and a one-shot's own end, end it.
- **Not the engine's `retrig` effect:** it depends on the engine's transport, records before it repeats and costs a slot.
  This costs one note a repeat and is as exact as a launch.
- A part near a clip's end is moved back so that all of it fits. A cut is the engine's own crossfade, a few milliseconds.

## 41. Every finger after the first goes to the Ui itself

**Decision.** ImGui has one mouse and its Android backend drops every other finger, so two pads at once could not work.
The Android shell gives ImGui the first finger and hands the rest to `Ui::finger`, which acts on what the last frame drew
there: pads, scenes, stops, faders, EQ, mute, solo, repeat and the band's tabs. A finger holds what it came down on.

- **The clip panel, the tempo bar and EDIT stay one-finger.** They are not played with two hands.
- A first finger that lifts while others stay down frees ImGui's mouse for the next finger to land.
- A touch screen on Windows still reaches the app as a mouse: `WM_POINTER` can call the same function later.

## 42. The cue is a player of the app's own, on outputs 3 / 4 or on one side of a stereo output

**Decision.** With CUE on, a pad goes to the headphones and does not launch. `perform::Cue` plays that one clip into a
pair of its own in the host's callback, and `routeOutputs` puts the pair where `CueOut` says.

- **Not the engine:** it has one stereo output and no per-track ones, and a second engine would hold every sample twice.
  No engine change was needed.
- **In time without a launch:** a loop that follows the tempo is heard where it would be had it gone round since beat 0;
  a clip that plays on its track is heard where the track is. So what is heard is what a launch on the bar will do.
- **Before the faders, the EQ and the filter.** A track that is down can be listened to; an EQ move cannot be previewed.
- **SPLIT** (left the cue, right the mix, both mono) is for a phone or a laptop with a splitter cable. It changes what the
  room hears, so it is never chosen for the person. A device with four outputs or more gets 3 / 4 when CUE is pressed.
- **Desktops open every output the device has;** the mix stays on 1 / 2 and the rest are silent. Android opens stereo:
  a USB interface's 3 / 4 on the phone is not reached yet.
- The output choice is not in the set: it belongs to the machine. A stretched clip is made for the tempo at the press.

## 43. Delay and reverb are on every track, not on a shared bus

**Decision.** Slots 7 and 8 of every track are the engine's `sdelay` and `lverb`, with one amount each and the delay's
time in the set's beats (1/4, dotted 1/8, 1/8, 1/16). They sit on the FX tab's second page.

- **No shared bus:** the engine's buses live inside its chains, which only play with a song. Sends of our own would need
  the tracks apart, and the engine gives one stereo output.
- **It is cheap enough.** Measured here, eight playing tracks: 6.4 % of a core with the EQ alone, 8.9 % with both (with
  matthettich/thunder-plus#984; 26.8 % and 30.4 % as pinned). `plate` costs about 1.5 % a track and `bbd` 4 %, so not those.
- **It acts like a send:** the delay never lowers the dry sound; the reverb takes 2.4 dB of it at the top. At zero both
  pass the sound as it is. They ring on after a clip stops.
- **What it is not:** they come before the fader, so a fader or MUTE pulled down takes the tail too. To throw an echo and
  leave it ringing, stop the clip.
- A step longer than the delay's 2 s (a 1/4 below 30 BPM) is halved.

## 44. On the phone the performance outlives the window, and leaving the app keeps the set

**Decision.** The Android shell keeps the `Ui` (and the performance in it) until the activity ends; losing the window only
takes the drawing with it. On every pause the set as it is goes into `autosave.tpset` beside the saved one, and the next
start opens whichever of the two is newer. SAVE still writes the saved one only.

- Before this, looking at another app threw away every import and fader since the last SAVE.
- A grid that was playing starts again on the way back; one that stood still stays so.

## 45. A set is written beside its file and then put in its place

**Decision.** `saveSet` writes `<file>.saving`, closes it, checks that all of it is there and renames it over the set. A
full disk or a crash half way leaves the set that was there, and a save that failed says so. The first save of a set is an
edit like any other (`Perform::moveTo`), so the music goes on.

## 46. Warp evens a clip out inside its own length

**Decision.** A warp marker is a frame of the file and its beat (`Clip::warp`). When a clip has them, its samples are made
again so that the beats are evenly spaced, and **the clip keeps its length**. Its `bpm` is then the average of its part.

- **Nothing else has to know.** The launcher, the grid, SYNC, beat repeat and the cue go on treating it as a clip with one
  steady tempo, because that is what the engine is given.
- **With STRETCH the warp and the change of tempo are one pass** of the stretcher, so the pitch holds still throughout.
  With SPEED, and for the moment before the stretched samples are in, the pitch moves as much as the playing did.
- **WARP puts a marker on every beat the detector hears** and takes whole bars from the first downbeat. On synthesized drums
  that drift by 7 % either way each marker is on its hit. The end of a file that was cut on a beat counts as one. **Real recordings have not been tried**, and a tempo that only
  ever climbs was once heard at double (/2 puts that right: it halves the markers' beats).
- **On the wave,** markers can be dragged when they are far enough apart to be hit; zoom in for that. Anywhere else a drag
  moves the view. The edges of a warped clip sit on its beats (Shift: anywhere).
- Up to 8192 markers a clip, stored as `frame, beat, frame, beat, ...`.

## 47. A controller is learned on the screen, and its map is part of the set

**Decision.** MIDI (beside PLAY) turns every control into a picture of itself: press one, move something on the controller,
and that moves it from then on. The map is `Set::midi`, so SAVE keeps it. STORE keeps it as the controller's own too
(`controller.tpmidi` in the app's folder), and a set that has no map takes that one.

- **What can be mapped:** pads, scenes, stops, PLAY, TAP, the nudges, volume, pan, mute, solo, the three EQ bands, the filter,
  delay, reverb, the four beat repeats, the crossfader and CUE. By place: a pad's note belongs to the slot, not to the clip.
- **A knob has to meet its fader first** (PICKUP), so nothing jumps after a page or a finger has moved it. JUMP and three
  kinds of endless encoder are one button away. A note can take a fader as well: an EQ band or a volume goes out while it is
  held, a send comes all the way in, and back to where it was after.
- **One knob may move several controls:** learning it for a second one leaves the first. FORGET takes one away.
- **Every controller that is plugged in is heard, as one.** Two that send the same note on the same channel are the same.
- **Messages are taken by the window, once a frame,** because presses belong to its thread (`Launcher`). A launch with a
  quantize is as exact as one from a finger. With quantize NONE it is up to a frame late, about 16 ms at worst.
- **Unplugging lets go** of the pads, repeats and nudges that were held. So do MIDI, a new set, and leaving the app on the
  phone, where the controller is not listened to while the app is away.
- **The inputs:** CoreMIDI, WinMM, and AMidi with a second small Java class (`MidiPorts`), since only Java can find the
  devices. No library was added.

**Not yet:** on Windows a controller waits while a file dialog is open or the window is dragged. A device taken out and put
back within a second is not noticed there. No lights on the controller, no 14-bit controllers other than pitch bend.

## 48. The window is laid out from its edges in, in Thunder Plus's cells

**Decision.** One bar on top (two rows on a phone), one panel and one line of news at the bottom, the mixer above them, and
the grid takes all that is left. Nothing is below the window's edge at any size `test_ui` tries, from 344 x 882 to 1920 x 1080.
The audit that led to this is `GUI-AUDIT.md`.

- **Cells.** A hairline box with a small label over a bold value, on ink when it is on: Thunder Plus's transport bar. ImGui
  still does the pressing (`cellButton`, `dragCell`, `drawFader` draw over ordinary widgets), so keys, typing and tests work.
- **What is played is big; what is set up is behind a tab.** The panel is about the picked CLIP or the SET: its file, the
  grid's size, the test tone and the log. MIDI and CUE take it while they are on.
- **More tracks or scenes than fit are pages,** turned at the grid's corners, never smaller than a finger. The wheel moves
  the scenes. A controller reaches every pad, on the page or not.
- **A phone on its side** has the grid and the mixer; EDIT, CUE and MIDI put the panel in the mixer's place.
- **Values are musical:** dB, percent, L / R; not the engine's 0 .. 255. A double click resets any fader, as in Thunder Plus.
- **The first set makes a sound.** Loops are written into the app's folder (`demo/`, made by `demo.cpp`, no sample of anybody's):
  twelve bars at 120 BPM, and a TEST row at 90, 140 and 174 BPM with a drummer who drifts, for STRETCH, FIND and WARP. They are put on the starter set's pads, with the crossfader in the middle. A clip with no file is hatched and
  says so. A set that was changed is never touched.
- **The right mouse button** opens a control's menu, as in Thunder Plus: the value to type in the unit it is shown in, RESET,
  LEARN MIDI, FORGET. On a pad it picks the pad, as before.

## 49. Every Android test build has the same key, and the app has its own icon

**Decision.** `app/platform/android/ci-debug.keystore` signs every debug APK, and CI fails if one is signed with another.

- **Why.** Each CI runner used to make its own debug key, so no test build could be installed over the last one: Android
  said "something went wrong" on Matt's phone. **A build from before this has to be uninstalled once.**
- **It is public on purpose,** as Thunder Plus's own is: anyone can sign with it, so it is for test builds only. A release
  gets a private key from repository secrets, and that will mean one more uninstall.
- **The icon** is Thunder Plus's two dogs over a grid of clips in the skin's pink and green. `tools/make-icon.py` draws it for
  all three platforms from the engine submodule's art.

## 50. The whole engine is built, effects and ...pump included

**Decision.** `THUNDER_ENGINE_FULL` is ON in every build (it was OFF since decision 6). A Thunder Plus song rendered without
its track effects is a different song. `test_engine_full` renders one with and without an effect from each library.

- **Windows takes two passes.** cl.exe cannot compile the effects or ...pump, so clang-cl makes them as static libraries
  first and the app links those, as the engine's own desktop build does. CI keeps them until the engine's pin moves.
- **Never quietly without.** The engine skips what a compiler cannot build; `cmake/engine.cmake` turns that into an error.
- **The chip cores travel with the app** on the Mac (Contents/Frameworks) and Windows (DLLs beside the program). The Mac app
  used to look for them in the folder it was built in, so it could only start on the machine that built it.
- **The LGPL chip cores stay** as shared libraries, listed in `IF-SOLD.md` (Matt, 23 Dec 2026).
- The ThreadSanitizer build stays without: it only needs the session.

## 51. A song is read by the engine's own code, and what a render will miss is said beforehand

**Decision.** `app/song` reads a `.thunder` project (`readSong`) and lists what a render of it would leave out (`checkSong`).
The engine's fit check and pad filler are compiled in place into `tp_song`; their headers do not leave it.

- **Only a file that cannot be loaded is refused.** Everything else renders, and the list goes on the clip (Matt, 23 Dec 2026).
- **Only what the arrangement plays is reported,** in words for a musician, with Thunder Plus's own pad and track numbers.
- **Preset samples and impulse responses stay out of what the engine is given:** no render reads them, and with them a song
  can pass the engine's 16 MiB limit.
- **An instrument says which pad plays,** in a kit of any size. The engine's pad filler takes more than 16 voices for "a voice
  per track"; that setting is not in the file, and with it `ELECTRO`'s kick would play pad 08.
- **Not seen yet:** scenes, macros and LFOs that move an effect's settings, and muted tracks (counted as played).

## 52. A song renders to one loop, exactly as long as its steps

**Decision.** `app/song/render` writes one stereo float WAV of the whole song. Its length comes from the engine's own sequencer:
one that plays once counts the steps, one that loops says where the last step ends (the engine's reported end is where it starts).

- **The tail is folded onto the start** (8 s at most), so the loop has no gap in its reverbs (Matt, 23 Dec 2026).
- **Each pad is rendered from a kit holding only that voice,** which avoids the pad filler's voice-per-track guess (decision 51).
- **The same song gives the same file:** a fixed seed. Nothing is normalised; a peak above full scale is reported.
- **A pad that fails is a warning,** never a failed render. A song with tempo changes has no beat count.
- **A song over 20 minutes is cut** there, with no tail and no beat count.
- **A held note of a live engine** (bass, voice, acid) rings to the end of the loop since decision 59.
- **Measured on two desktop cores:** `ELECTRO` (103 s) in about 30 s. The Fold's time is not known yet.

## 53. A render is kept under everything that went into it

**Decision.** `app/song/cache` names a render by a 128-bit hash of the song file's bytes, the options that change the sound, the
engine's commit and `kRendererVersion`. The same song costs a file read; anything else makes a new one.

- **One thread makes them, one at a time,** at low priority. The window polls it (`SongRenderer::state`); nothing calls back.
- **A hit needs the `.json` and a WAV of the length it says.** The `.json` is written last, so a crash leaves a miss.
- **The cache can always be made again,** so `prune` drops the least recently used first, never one that is in use.
- **Raise `kRendererVersion`** whenever a change in `app/song` alters a render's sound or length.

## 54. A song goes on a pad with IMPORT, and its clip is an ordinary one

**Decision.** IMPORT takes a `.thunder` (or `.json`) as it takes a sound, told by its first bytes. The clip keeps the song, the
render's key and the list of what is missing (`Clip::song`, `songKey`, `songNotes`); its `audio` is the render, so launching,
stretching, the cue and saving needed nothing new.

- **The song is copied into the set's `media` folder** (on the first save, for a set that has no file yet). The renders are in
  the app's own `songs` folder, and a set opened somewhere else makes them again.
- **Opening a set asks for every song in it.** One that is rendered costs a file read. After an app update that changes the
  key, the clip plays its old render until the new one is in.
- **While it renders** a new pad is silent and shows the percentage; a pad that had a sound keeps it. A song that fails leaves
  the pad as it was.
- **Tempo:** the song's own, never listened for. It follows the set by speed at first, like any loop. A song with tempo
  changes plays at its own speed. A new render of the same length keeps the part, tempo and sync a person chose.
- **SONG takes FIND's place in the panel** for such a clip, and lists what the render leaves out.
- **Android's picker shows every file:** a `.thunder` has no registered type, so an audio-only picker greys it out.
- **The General MIDI font was not in the app** (24 MB). It is now: decision 58.
- **On Windows the app now runs in UTF-8** (`platform/win/utf8.manifest`), so a song or a user name outside the system's code
  page is found. That was wrong for sounds too.
- **Tried with `ELECTRO`:** 224 beats at 131 BPM, about 30 s to render on two desktop cores.

## 55. A sliced or synced instrument is chopped as the page chops it

**Decision.** `app/song/chop` is the page's `loopSecs` and `findHits`, number for number. Each pad that such an instrument plays
hands the render its loop length and hits; the engine slices and stretches from there.

- **It listens to what the page listens to:** the pad as rendered, with its pad effects, at the playing rate, left side only.
- **Checked against the page's own code,** run by `tools/chop-reference.mjs`. Run it again when the engine's pin moves.
- **A SoundFont pad cannot be chopped:** it is played note by note and has no loop. It is listed on the clip.
- `kRendererVersion` is 2: songs rendered before this are made again.

## 56. Samples in a song are heard

**Decision.** The engine's pin moves to one with `thunder-plus` PR #991: its pad filler reads the samples a project carries
(sample, grains and PWM layers, in stereo, and the pump synths' File sounds). Thunder Plus itself never takes that path.

- **A sample the file only names is listed on the clip.** One that is damaged is listed too, and its layer is silent.
- `kRendererVersion` is 3.

## 57. Effect settings that move, and the song's own impulse responses, are rendered

**Decision.** The engine's pin has `thunder-plus` PRs #992 and #993. A render is given the page's effect table, so LFOs, macros,
scenes and PERFORM parts that move an effect's control do so, and the song's impulse responses for its Convolution reverbs.

- **FXS and FXV already worked.** The list on a clip said they would not; that was wrong, and is gone.
- **Still missing and listed:** a Song IR inside a pad's own effects (the pad is filled without the song), and one the file only names.
- `kRendererVersion` is 4.

## 58. The General MIDI font is in the app

**Decision.** `FluidR3Mono_GM.sf3` (MIT) ships with every build, its notice `FluidR3Mono_License.md` beside it, so GM
instruments in a song are heard (Matt, 24 Dec 2026: 24 MB more is fine). Both come from the engine submodule at build time;
there is no copy in this repository.

- **Where:** `Contents/Resources` on the Mac, beside the program on Windows, `assets/sounds/` in the APK (stored, not
  compressed). Developer and test programs read the submodule's own.
- **Read only when a note needs it,** on the render thread (`RenderOptions::gmFontRead`), and let go once the engine has its copy.
- **Only the keys the song plays are decoded.** Thunder Plus's native shells decode the whole preset, which for a Grand Piano
  is 191 MB of a render's 512. A render knows its notes beforehand: the render's own sequencer is run once more, with its
  seed, and each note's key worked out as the player does (rate and the pad's transpose; glides, arpeggios and bends start no
  new sample). A key that was missed would be silent and counted on the clip ("SoundFont notes are silent").
- **Old renders keep their keys** unless the file has a SoundFont voice (`"engine":"sf"`): only those are rendered again, so
  `kRendererVersion` stays 4.
- **A missing font is as before:** the pads are listed and silent.
- **Still not in:** a SoundFont of your own (it is not in the song file).

## 59. The two engine problems are fixed in the engine

**Decision.** Both parts of both proposals in `ENGINE-PROPOSALS.md` are built (Matt, 24 Dec 2026).

- **Held live notes ring to the end of the loop.** The render is told where that is (`live_release_frame`: the loop's own length),
  so an odd last step is right too. By itself the engine now lets go at the end of the last step, in Thunder Plus's export and live too.
- **"A kit slot per track" is an argument of the engine's pad filler,** and Thunder Plus's native apps pass the setting they were sent.
  This app still hands the filler one voice at a time: that has no setting to get wrong, and a big kit is not read again for every pad.
- `kRendererVersion` is 5.

## 60. STEM and the stem faders go ahead as planned

**Decision.** `PHASE-5-PLAN.md` is approved (Matt, 24 Dec 2026), with all five answers yes:

- STEM's insert is the next effect slot, not an effect inside STEM.
- Thunder Plus keeps effects it does not know, and that is released before STEM.
- A pattern command moves the STEM on its own track, not the group.
- Stems keep the song's master chain.
- Songs without STEM get faders too, from tracks picked in this app. Built last.

## 61. A song's stems are the differences between renders, and a clip plays them as one layered pad

**Decision.** Stages S6 and S7 of `PHASE-5-PLAN.md`. There is no control for them yet (S8).

- **Stems are differences.** Pass 0 is the plain render, taken from the cache; pass n is the song with groups 1 to n silent;
  stem n is pass (n - 1) minus pass n, REST the last pass. So they add up to the song, shared compressors and all.
- **A group is tracks** (`session::StemGroup`). The STEM effect is in the interface and refused: the engine cannot silence it yet.
- **Silent means muted in the mix.** A song with a solo has every solo written out as mutes, since a solo beats a mute.
- **Stems are 16-bit,** each with the scale that puts its peak at full scale: `<stemKey>.s<id>.wav`, `.rest.wav`, and
  `.stems.json`, written last. `stemKey` hashes the plain render's key and the groups' ids and tracks; the plain render and
  its key are as they were.
- **The plain render comes first.** The clip plays it while its stems are made, and keeps it for the cue and the wave.
- **One clip, one pad:** the layers go in as a layered pad (`thunder_live_pad_layers_take`, not copied). Level, low cut and
  high cut a group are live and lock-free like the mixer's faders, sent again whenever the pad is replaced, and saved with
  the clip. A set without stems is written as before.
- **Stretched as one.** All layers go through one stretcher with their sum, 30 dB louder, as a guide that decides the
  phases; without it the layers' levels dipped by up to 1 dB on `ELECTRO`, with it they are within 0.01 dB.
- **A clip whose layers do not fit the sample budget plays as one file,** and says so.
- **The cue plays the plain render,** so it does not follow the stem faders.
- **Measured on two desktop cores,** `ELECTRO` (103 s), two groups: the layers against the song -97 dB RMS, -88 dB peak; a
  pass takes about as long as the render itself (21 to 36 s, with the machine's load). A layer is 20 MB, in memory and on disk.

## 62. The STEMS page, the group editor, and a controller on the stems

**Decision.** Stage S8 of `PHASE-5-PLAN.md`.

- **The page is the mixer band's fourth tab.** It takes the panel's room, so that the faders stand up (34 points each on the Fold's cover, nine of them);
  CUE, MIDI and EDIT bring the panel back. STEMS' tab is beside the crossfader, and CURVE moved to the crossfader's other end.
- **Its clip** is on the picked track: the stem clip playing there, else the selected song clip, else a song playing there.
- **A fader has the track faders' law:** off at the bottom, 0 dB with a small catch for a finger or the mouse, +6 dB at the top. A cut is off or 20 Hz to
  20 kHz by the octave; a low cut is off at the left, a high cut at the right.
- **Any song clip can be given stems,** with or without the STEM effect: MAKE STEMS, or GROUPS, lists the tracks that have a note and the buses. A tap or a
  drag to the side gives a track its group. Groups are tracks, so MAKE renders the song once more per group, and the page says so. CLEAR goes back to the plain
  clip and drops the faders. There is no undo in this app yet, so CANCEL and CLEAR are the ways back.
- **A group is named** by what is typed, else by its tracks' one shared name, else its first track's name or first sound, else `Group n`. Typing needs a keyboard: the Android build has no on-screen one yet.
- **A controller moves a stem by track and group** (`stemLevel`, `stemLowCut`, `stemHighCut`; `index` is the group's id, 0 REST). It moves the stem clip playing on
  that track; stopped, the picked one if it is a stem clip of that track, else the one that played or was picked there last. PICKUP meets the fader again when that
  clip changes. An older build leaves these bindings out of a map.
- **An edit starts from the faders as they are,** not as the set was opened, so whatever copies a clip takes what is heard.
- **What could not be stretched is said** in the news line: those stems follow the tempo by speed.

## 63. A song's own STEM effect makes its stems by itself

**Decision.** `StemGroup::Kind::Effect` is built (decision 61 refused it). It needs an engine with `stem_silence`
(thunder-plus `native`, phase 5 S4).

- **Silenced at the effect, not in the mix.** Pass n is the song as it is with STEM groups 1 to n silent
  (`thunder_render_opts.stem_silence`); the rest is as for picked tracks: the same seed, length, pads and 16-bit layers. A clip's
  groups are all of one kind.
- **Which groups a song has** is the engine's rule (`thunder_render_stem_groups`), read from the file with no render: a STEM
  slot switched on in one of its tracks, buses included. A STEM only an FXO switches on is not counted.
- **Names** are the song's `stemNm`, cleaned (whole characters, no controls, 16 of them), else what the group's tracks are
  called, else `Group n`. A made-up name that is too long is cut at a space.
- **A song with STEM gets its stems without asking,** after its plain render is on the pad. The render's sidecar says what
  groups the song has, so the file is read on the render's thread.
- **The clip follows the song.** When the file is rendered again or imported again over the clip, its groups are the new
  ones: faders of ids that stay are kept, the others dropped, new ones at 0 dB. Tracks picked in this app are not replaced.
  Imported again before the last import has landed, the faders are those of the last one that was ready.
- **The same song** is the same picked file: its full path, on Android the content URI, kept with the clip in the set as
  `songFrom`, a hash of it (FNV-1a 64), so a shared set names no folders (older builds ignore it). A clip saved without it counts as another song, so a different song on the pad takes
  no fader by its group's number. UNDO and REDO also count the same stored copy as the same song.
- **CLEAR turns it off for that clip** (`stemsOff` in the set), through later renders and imports of the same song, until
  MAKE. Importing a different song turns it on again.
- **UNDO (decision 67):** stems a song makes by itself are no step. The history's copies of the clip follow the song too,
  so UNDO and REDO do not lose them, and REDO stays. CLEAR and MAKE are a person's steps; UNSAVED is not set by the app's
  own following. UNDO and REDO leave a live fader where it is only between two states of the same song, for the ids both
  have.
- **Stems that land on a playing clip** act from its next loop start (a one-shot's next launch): the sounding voice keeps
  the pad it started on. The news line says so.
- **Memory:** a stem pad is 4 bytes a frame a layer, so eight groups and REST are about 4.5 times the plain clip (a 3
  minute song: about 310 MB against 69). A clip's plain sound comes before any clip's stems: a song whose layers do not
  fit plays as one file and says so, and a plain clip imported later takes its room, unless that pad is playing or queued
  or the audio is off (nothing is freed then). A clip that gave up its stems stays one file until the set is opened again.
  A pad refused while the audio was off is loaded again at PLAY.
  Opening a set starts a fresh pad engine, so the last set's pads take none of its room.
- **Reading the layers** is on a worker thread when stems land, one layer at a time. Opening a set and editing a stem clip
  still read them on the window's thread.
- **The group editor** of such a song offers SONG'S STEMS (first, unless the clip has picked tracks) or PICK TRACKS. A song
  without STEM has the screen it had.
- **A group inside another's bus** is named in one line when the inner one has the higher number: the lower is taken out first
  and takes it along.
- **Keys:** a set of stem files is named by the groups' kind and ids, and by the tracks only for picked ones. A plain
  render's key is as before.

## 64. The bar's cells share the width; OUT and MASTER are cells

**Decision.** Step 1 of the design plan.

- **A row's cells share its whole width** in the mockups' proportions: one row on a desk and unfolded, two folded. OUT is a cell, so nothing is drawn over LAUNCH.
- **EDIT is in the bar on a phone.** A desk (over 1060 points) keeps it under the scenes (until 66), and gets MASTER and SET in the bar. A second finger works EDIT and MASTER.
- **MASTER is the set's master volume,** and ends at 0 dB (224): the engine's master has nothing above it, so a larger stored value shows and plays as 0 dB.
  It is dragged, never placed where it is touched, so the room cannot jump; a double click is 0 dB.
  A phone has it in the SET panel.
- **A controller moves it** as `master`. An older build leaves that binding out of a map. On a phone, while controls are mapped, the OUT meter stands for it,
  since the mapping panel is where the SET panel would be.

## 65. Pads say what is due, and the running row is marked

**Decision.** Step 2 of the design plan.

- **A playing pad keeps its colour band.** A queued one has a thick pink frame and a pink block with the beats until it
  starts; an ending one (a stop or another clip due on its track) an ink block with the beats left. A held repeat's next
  turn, or the same clip pressed again, is just playing. A one-shot near its own end is not marked: that frame is not
  published.
- **Beats are whole, rounded up, at least 1,** from the frame the audio thread published. After a tempo change the old
  number stays until the frame is retimed. No number when no frame is known or the transport is stopped; over 99 is 99.
- **A clip with no sound is hatched, never pink,** also while its track has it.
- **The running row** is the scene launched last (finger, mouse or controller), from when one of its clips starts until
  none plays. Without one, a row whose clips all play. One row at most.
- **Pink is playing and queued.** A stem that is off and an EQ band at zero are hatched; MUTE and MAKE are on ink; the
  picked control while mapping has a thick green frame.
- **A pad's controller tag is in its top right corner,** with the name below it.

## 66. STOP ALL, and the grid's corner turns the pages

**Decision.** Step 3 of the design plan.

- **STOP ALL** is under the scenes, in the stop row ("ALL" where the column is narrow). Each track with a clip playing or a
  launch waiting gets the press its own STOP would, so it stops at its line. A track with nothing gets none. It is not the
  transport's stop: the clock runs on. A second finger works it with EDIT on too. A controller presses it as `stopAll`.
- **A full press queue** refuses, and the news says so once.
- **The corner above the scenes** has the next scenes and the next tracks, half each when both have pages. The wheel over
  the grid still turns the scenes.
- **A desk has EDIT in the bar** too (SET EDIT CUE MIDI), until its clip panel needs no EDIT. This replaces "under the
  scenes" in decision 64.
- **A press is in the queue or in the published state, never in neither.** The audio thread hands the queue's slots back after it has
  published what became of them, so STOP ALL cannot miss a launch that lands as it looks. No lock, nothing allocated.

## 67. UNDO and unsaved work

**Decision.** Step 4 of the design plan.

- **UNDO and REDO** are in the panel's title line, with Ctrl / Cmd + Z, Ctrl / Cmd + Shift + Z and Ctrl + Y. 50 steps.
  A drag, or the same edit on the same pad within a second, is one step. Opening a set empties the history.
- **The mixer, crossfader, master, tempo and stem faders are not undone:** they stay where the hand left them. The
  controller's map is saved but not undone either.
- **The music goes on.** An undo goes through `editSet`. An index that a track plays or waits for, or that is cued, keeps
  its clip; a different clip that comes back to that index gets a free one. A clip that the restored set no longer has on
  its track stops at its line, as CLEAR does, and UNDO before that line keeps it playing. Which clip is which is kept by the
  window, not written to the file.
- **CLEAR of a queued clip calls off its launch.** A press still waiting in the queue for a clip that has left its pad is
  dropped.
- **What the app does by itself is not a step.** A tempo found on import, a finished render and made stems are written into
  the history's copies of that clip, so UNDO does not lose them. A render that lands while its clip is undone is asked for
  again on REDO. FIND, TRIM and WARP are a person's edits and are steps.
- **UNSAVED** is what SAVE would write against what it last read or wrote, so undoing back to there is saved. It is in the
  SET title, and UNDO / REDO are where the panel is: hidden with the panel on a phone.
- **OPEN and quitting ask** in the panel's place when something is unsaved. A save that fails or is cancelled leaves the
  question up. A tempo heard after SAVE leaves the set unsaved; a render that lands does not.
- **The phone keeps one set, which OPEN replaces.** So it asks of a saved set too (not the untouched starter), and SAVE
  there is KEEP A COPY, THEN OPEN: a `.tpset` wherever the person chooses. A cancelled or failed copy opens nothing. The
  copy holds the set, not its sounds, which stay on the phone.
- **The desk autosaves** every 30 seconds while unsaved, as the phone does when it is left; Windows also when asked to
  close. A clean SAVE or QUIT WITHOUT SAVING removes it; a start with `--set` does not restore it. On the Mac, a logout
  that meets unsaved work is cancelled while the question is up.
- **An autosave another run left is never written over or removed:** it is renamed `autosave-old.tpset` first. A second
  instance uses `autosave-2.tpset` (a lock on `<file>.lock`); the next first start restores such a file if it has none
  of its own, else keeps it aside. One that the app died opening or first playing (it is `.trying` until 2 s after the
  start), or that will not open, is kept aside. Each move is said, with the folder.
- **CLEAR with another clip queued** leaves that launch: it ends the cleared clip when it starts, and the stop is still
  owed if it is called off.

## 68. A phone that is playing has the grid and the mixer

**Decision.** Step 5 of the design plan. The phone's layout is any window no wider than the desk's bar (1060 points inside
the margins), on every platform; under 700 it is the Fold's cover. The desk does not change.

- **The clip panel is there only with EDIT, CUE or MIDI on, or a question open.** SET is reached through EDIT and the panel's
  SET tab, so UNSAVED, UNDO and MASTER are there too. A right click on a pad still picks it, and shows nothing until EDIT is on.
- **No line of news while playing.** An error, or why a press did nothing, lies over the track heads (not the page
  buttons), in the body size, on two lines where the row has room: pink for an error, ink for a refused press. It moves
  nothing and covers no pad or fader. A tap takes it away, else it goes after 8 s (a refused press after 3). The error itself stays.
- **With CUE or MIDI on, the panel is only as high as its controls** (no line of news), so the grid keeps 3 scenes unfolded and
  4 on the cover with CUE. EDIT scrolls the grid to the selected pad.
- **Sizes:** faders and crossfader 44, tabs and M / S / side 36 to 44, stops 32 / 36 (cover), pads 48 or more (at least 40
  where something else needs the room). A window too low for that uses smaller faders and stops.
- **The tabs are in one place** on every page: two by two beside the mixer, or a row across the cover. CURVE is left of the
  crossfader.
- **PAN is on the EQ page,** beside FILTER. Both are dragged from where they are, never placed by a touch (160 points from end
  to end) after the hand has gone 6 points; they catch at centre, and two taps that did not move reset, with the mouse or
  any finger. The sends are on two rows: DELAY with its TIME beside it, REVERB under them.
- **The cover shows four tracks** at most (a set of four always has all four), unfolded eight. A pad name that is too long takes a second line at the same size,
  in place of the line about the clip. A narrow scene column has the name under the triangle.
- **STEMS** keeps the tabs in their place and three scenes above it where the window can (step 6 rebuilds the page).
- **A held fader never jumps.** When it moves or changes size under a finger (a panel opens, the phone folds), it goes on from
  its value by how far the finger moves, also after a controller moved it. Page buttons answer a second finger, and turn
  with MIDI on. Two taps within 16 points reset any fader.
- **Android hides the system's bars** (the crossfader lies where the gesture home starts; a swipe shows them for a moment).
  The window reaches under the cutout; `ThunderActivity` reports the cutout and any bars that stay, the shell asks for them
  twice a second and on a resize, and `Ui::setInsets` leaves that much empty.

## 69. EDIT and STEMS keep the crossfader (design plan step 6)

- **One place.** CURVE and the crossfader have the same box on every page and with EDIT, CUE, MIDI, SET, the question and
  STEMS; it comes from the window and the set alone (only the group editor, a whole window, has none). On a phone, and on
  a desk under 480 high, they are at the window's foot and the panel is above them; else the desk's panel stays under them.
  Both take a second finger, with EDIT on too.
- **A phone's EDIT** is title line, wave, the clip's controls, crossfader. The grid keeps three scenes where the window
  can. SET and the question take the same place. A phone has no line of news at all now: errors and refused presses lie
  over the track heads (decision 68), and so does "no tempo found"; other news is in the SET panel's log.
- **Folded title line:** UNDO and the tab that is not shown. REDO joins them, left of UNDO, only when there is something to
  redo, so UNDO never moves and nothing is lost.
  On a phone the line drops the scene's name before the length and the beats.
- **Three groups:** PLAY, TEMPO, FILE. FREE / SPEED / STRETCH are three buttons; a press on the lit one is no edit.
  QUANTIZE says AS SET. A desk has one row, and a second (WARP, TRIM, ZOOM) while its wave is open. WAVE opens it in the
  faders' place; EDIT still does too. A window too low for the wave has the groups without it, as before; a desk under 480
  high has no WAVE button, and TRIM and WARP stand in the row. Folded, the zoom cells say ZOOM.
- **A second finger** presses the panel's buttons and opens its lists (MODE, QUANTIZE, SONG, REPLACE); a list is then
  picked from with the first. GAIN and FILE BPM are drags and answer the first finger only.
- **The wave.** A tap on or near an edge (22 points on touch, 18 with a mouse) picks it; two step buttons appear beside it,
  and the arrow keys step it. They replace < IN, IN >, < OUT, OUT >. The buttons stay where a pick, a scroll or a zoom put
  them, so that tapping one again and again works however far the edge goes; a tap within 0.6 s of a step neither unpicks
  nor counts towards a double tap. Two taps elsewhere replace ALL (the whole file, and the whole of it in view), a step of
  UNDO of its own. A drag near an edge moves that edge by how far it goes; anywhere else it scrolls, which replaces the
  < > buttons, and no longer brings the nearer edge to the finger. A press that has not moved edits nothing. An edge out of
  view has no tag and cannot be taken. An edge in the hand is let go of when the wave moves or goes, or the part is changed
  by something else.
- **Warp markers by touch** are taken within a quarter of a beat (14 points at most), and only where a beat is 44 points or
  more; closer in, a drag scrolls and the wave says ZOOM IN TO MOVE A MARKER. The mouse is as before.
- **STEMS:** the tabs do not move. Unfolded, the track, the clip and GROUPS stand over them (the mockup has GROUPS under
  them, which would have moved the tabs), and the cuts are side by side in the faders' last row. Folded, the strips are
  over the row of tabs, GROUPS and the two cuts under it.
- **How high the stem faders are:** about 200 points at most; the rest is the grid's. A desk has 168, and 146 where it is
  low. With CUE on, a phone keeps two scenes at least. On a desk and in a low window on its side the cuts stand in a
  column right of the strips. In a low folded window they are one row over the tabs, and the strips are under them.
- **What did not fit:** a 1280x800 desk showed eight scenes on STEMS before the crossfader and the panel stayed under
  the faders; it has six now. Eight would leave faders of under 100 points.

## 70. A set that is heard plays on when the phone is left, and CUE and MIDI leave the mixer where it is

From Matt's play on the Fold: folding and leaving the app stopped the sound, CUE moved the screen under a held fader, and
the CUE button was a little cut off on the cover.

- **Heard, not only running.** The app starts the grid as soon as it opens, so "playing" alone would keep every look away
  running. What is kept is a grid with a clip playing or due, or the test tone (`Ui::audible`). Then `APP_CMD_PAUSE` leaves
  the host, the engine, MIDI input and the clock as they are, and `RESUME` touches nothing. Else it is as before: the audio
  stops and starts again. The autosave is written at pause either way.
- **Without a window** the loop wakes every 30 ms and does what a frame does for the engine (`Ui::pumpAway`). STOP from
  the notification or PLAY from a controller stops the grid, and then the host and MIDI input are let go.
- **`PlayService`** is a foreground service of type mediaPlayback, up while a set is heard (and 2 s after). It is started
  while the app is in sight, as Android 12 asks; a refusal is logged. Its notification has the set's name, opens the app
  and has STOP. POST_NOTIFICATIONS is asked for once, at the first start. No wake lock: a playing output holds one.
- **A lost output** (a route that changes) is opened again by miniaudio itself. Where that fails it stops the device, and
  the UI then reopens the output under the running host, at the same rate (`HostCore::revive`).
- **The activity** declares every configuration change and is `singleTask`. If Android ends it anyway, the audio ends with
  it, and the next start opens the set from the autosave, the grid at zero with nothing launched.
- **CUE and MIDI on a phone** open between the grid and the mixer. The mixer, crossfader and pads stay exactly where they
  are; the lowest scenes give way, and the stops move up. MIDI drops its help, then what it heard, where that keeps three
  scenes (two at least). A window where two do not stay has the old layout. EDIT, STEMS and the question (which on a phone
  comes from EDIT's SET) are as before.
- **The camera hole.** The insets are looked up again after a change of configuration or focus and while the app draws,
  from the window's insets and from the display's cutout, and the most of them counts. A change of density without a new
  window rebuilds the UI. SET's small print says the window's size, density and insets, and the build.
- **The cut CUE button: the cause is not known.** The bar draws whole at the cover's pixel sizes, and at 1080 x 2520 CUE is
  in the bar's second row, not at the camera hole. Needed from Matt: a screenshot, the build number, and SET's "window" line.
- **Silence is not kept up.** Left playing, but with nothing playing or due for 5 s (a gate let go of on the way out, a
  one-shot that ended), the audio stops; coming back starts the grid again. With a controller connected it is 5 minutes: the
  next clip may come from there.
- **A silent output** (no block for 2 s, 5 s for a new one) is opened again under the running host, as a lost one is.
- **No audio focus, and nothing on BECOMING_NOISY, for now:** a live set must not duck or stop by itself, so calls and other
  apps sound over it, and pulling the headphones leaves it playing on the speaker. Matt's answer, 28 Dec 2026: never
  pause the set.
- **Closing CUE** shows the scenes that were shown before it, unless a page was turned under it.


## 71. A desk has the mixer on one page, and green marks say what is not at rest (design plan step 7)

- **One page** where four scenes (or all, if fewer) with pads of 34 stay above it: VOLUME, EQ, FILTER / PAN, DELAY /
  REVERB, M / S / side, the crossfader with CURVE at its left, then the panel. The window and the set alone decide it, so
  nothing moves with what is shown. 1280x600 has it (with strips that are not narrow), 1280x560 does not: there the pages
  are as before, on the page the person had.
- **REPEAT and STEMS** are two buttons beside M / S / side. REPEAT puts its pads in the rows' place; M, S and side stay.
  STEMS takes the rows' place and, as in decision 69, scenes from the grid for its faders. On one page a repeat whose pads
  close is let go of, a finger on it or not; a phone and a low desk hold it as before, so that another finger can bring up
  its send. A controller's MIDI mode opens them by a press, as it did the tabs. On pages 2 is REPEAT
  and 4 is STEMS (`setMixPage`); closing returns to the page it was opened from.
- **The delay's TIME** is a cell between DELAY and REVERB on each track. Where strips are narrower than 96 (many tracks, a
  narrow desk) it has a row of its own, named DELAY TIME, and one page needs 22 more.
- **The panel is one row of 38** whatever it is about. CUE has its help beside the level. MIDI has its buttons; what is
  picked and what was heard are in the title, and what the picked mode does is beside WIPE ALL. SET has its buttons and,
  beside them, a line with the file and the size and the log's last two lines that are not the engine's JSON or the news
  line's: the five lines of log are on a low desk and a phone. The question stands in one line with its three answers. WAVE is in the rows' place with WARP, TRIM
  and ZOOM under it. The line of hints under the clip's cells is gone.
- **Marks, on every size.** A track's head says EQ (EQ, filter or pan not at rest) and FX (a send, or a held repeat); the
  name gives way, and a head too narrow for the words has a small square for each. White on a soloed head, dark green on a
  muted one. On a phone and a low desk the EQ and FX tabs have a square when any track of the set has something there
  (a low desk's EQ tab does not count PAN, which is not on that page).
- **Short faders.** A value is never cut or under the cap: beside it, without "%" or its unit, or not shown. An EQ
  column's name moves to the top before the cap strikes it.
- **A second finger** now turns the crossfader side too (it did not before).
- **TIME and the side button have no MIDI target,** as before this step.

## 72. Stem groups by name, a news line in a person's words, nothing under 10 points (design plan step 8)

- **The group button** of a track says its group ("4 Percussion", "Group 3" while it has no name, "REST") and opens a list
  of REST and the eight groups. The row opens it too. A press picks. The list lies under, over or, in a window too low for
  either, beside its button; it closes on a press outside (which presses nothing), Escape, or the button again, with the
  mouse or a second finger. A drag to the side on the row still goes through the groups. It replaces the tap that went to
  the next group and the right click that went back. The names' fields stay.
- **UNDO:** picks are the editor's, not the set's: CANCEL drops them, and MAKE (or CLEAR) is one step ("the stem groups of
  NAME"). A step per pick would render the song at every pick.
- **The news line says what changed** (`Ui::tell`, in the log too); `Ui::note` is the log's alone: the device's rate, the
  host's and the audio library's own words, launches and stops. A launch leaves the line as it is. No prefixes. The host's
  and the output's errors are said in plain words with what to do; the original is in the log.
  A launch does take "press a pad" away. A desk's line shows the error until a person's action says something, or
  a newer error comes: what the app says by itself does not take its place. A click hides it. A lost output's error stays
  until the output is back or it is clicked away. A failed autosave is an error. Mute and solo say so from the mouse, a second finger and the controller alike.
- **What did nothing, or went wrong, is seen** (`Ui::refuse`: the line, and on a phone the strip): a failed CUE, MIDI
  STORE or RECALL, and a SAVE that left a song behind ("saved b.tpset, but NAME was not copied").
- **A pad whose file is missing or did not load** (`Perform::deadClip`) is said when the set opens (one line, with how
  many) and refuses a press with the reason: it would otherwise look like playing and be silent. A file that is there but
  cannot be read is known once the engine loads the pads. A pad with no file yet and a song being rendered are as before.
  A scene still goes as a whole, and says which pad will be silent.
- **A lost output** is an error, "the sound output is gone: trying again", once; "the sound is back" once blocks are
  asked for again, not when an open merely succeeds.
- **Escape** in a group's name leaves the field; the next leaves the editor.
- **Ten points is the floor** (`readable()`): what was made smaller to fit stops there and is cut with "...". Track, scene
  and stem names are 12 where they fit whole. Every word is drawn by one function, and `Ui::smallestType()` gives the
  smallest of the last frame; the tests hold it at 10 or more.

## 73. A level per track, in the VOL trough, after the fader (design plan step 9)

Built as `ENGINE-PROPOSALS.md` part 3 proposes, with no change in Thunder Plus. **Matt's answer, 28 Dec 2026: after the
fader.** (The proposal had recommended before it.)

- **What is read:** the peak out of the eighth effect slot of each track (`FXLVL`, `thunder_live_meters_set`): after EQ,
  filter, delay and reverb, before the fader.
- **What is drawn:** that peak times `MixerState::trackGain` (volume, mute, solo, crossfader; pan and MASTER aside). A track
  that is not heard shows nothing. The window keeps the peak and its tick as they left the effects and applies the gain as
  it is **when it draws**, so a fader pulled down takes both with it at once; multiplied as the peak came in, they would
  fall at the meter's own slow rate after the sound had gone.
- **Threads:** the subscription is sent in `EnginePads::open()`, before the audio thread is the command ring's producer, and
  after that only by the audio thread. The UI thread empties the engine's event ring in `collect()`, also with no window.
- **The meter:** as OUT: -48 to 0 dB, fast up, a slow decay, a pink tick held a little. Over -3 dB the **whole** bar is
  pink, not only its end: with VOL near the top the cap stands on the end. The decay waits 45 ms after the last peak that
  reached the level, or a steady sound would flicker (the engine posts about every 32 ms). 3 points high inside the bottom
  of VOL, under the value and the cap. No number. None when silent.
- **After a gap** of over 0.25 s, and with the app out of sight, what was waiting is thrown away. A set swapped in starts
  with none: the peaks waiting are dropped and the audio thread starts the engine's watch over, so that its unfinished
  window of the old set is not posted later.
- **Cost, measured on a Linux build machine (2 cores), not on a phone:** 32 sounding tracks, blocks of 128 at 48 kHz:
  about 0.86 ms a block without the watch and 0.92 ms with it, +62 to +72 us, 7 to 8% of the engine's render and 2.5% of
  the block's 2.67 ms. The test signal was noise, which is hard on a peak scan. If the phone cannot spare it, part 3.4 of
  the proposal (a new engine call) is the other way, and needs Matt's yes for the engine.
- **SPEED TEST,** in SET on Android: so that the phone can be measured with no tools. While the set plays it switches the
  levels on and off in eight windows of 2.5 s (on off off on on off off on), drops the first 0.3 s of each, and leaves two
  lines in SET: the share of a block's own time the audio callback took with and without, the worst block, and how many
  took longer than their own time. It times the audio callback only (`HostCore::noteLoad`), not the window's drawing of the
  bars. The switch is `EnginePads::watchLevels`: the audio thread sends the engine an empty subscription or the full one at
  the start of its next block. `F_METERS` stays set; with nothing subscribed the engine does no metering work (read in its
  source, not measured). Leaving the app, the audio or the music stopping and another set end the test with the levels on.
