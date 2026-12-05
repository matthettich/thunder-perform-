# Thunder Perform (new): clip launcher plan

A native clip launcher for **Android (Z Fold first), Mac and Windows**. It borrows from Ableton Live's Session View and runs on the Thunder Plus native engine. It replaces the old browser-based Thunder Perform (`matthettich/thunder-perform-`).

- **Phone:** you can play a whole live set from it.
- **Computer:** the same app and set files, for more deliberate shows.

---

## 0. Instructions for the agent doing this work

**Who reviews:** Matt's Claude (top model) reviews your work when a phase is ready. Matt is not available for questions mid-work. When something is unclear, make the best decision you can, write it in `docs/DECISIONS.md` with your reasoning, and keep going.

**Permissions. You may do these without asking:**
- Create branches, commit, push, open PRs, comment on PRs, and run any git operations in **`matthettich/thunder-perform-`**.
- Merge your own PRs into that repo's **`dev`** branch once CI is green and the CodeRabbit review has run. To trigger a review, comment `@coderabbitai review` on the PR, then wait up to 15 minutes for it.
- Open PRs against **`matthettich/thunder-plus`**, targeting the **`native`** branch (engine changes) or **`beta`** (web-app changes), and push to your own feature branches there.

**Not allowed:**
- Merging anything in `thunder-plus`. The reviewer merges those, because Matt makes music on that app.
- Pushing to `main` in either repo.
- Deleting branches you didn't create.

**Working rules:**
- One item per branch and PR. Keep no more than 3 PRs running CI at once.
- Keep `docs/PROGRESS.md` updated after every PR: what's done, what's next, what's blocked, and a percent-complete estimate for each phase.
- When a phase is done, write `docs/REVIEW-PHASE-N.md` covering what changed, what to test on the Fold, known issues, and the test-build links. Then stop and wait for review before starting the next phase.
- The CI build must produce an **Android test APK** (sideloaded on the Fold) plus Mac and Windows builds. Put the rolling build links in every phase review doc.
- **Licensing:** keep everything sellable. Use only MIT, BSD, Apache or similar licences. No GPL libraries except Ableton Link, which Thunder Plus already uses; note it in `docs/IF-SOLD.md`. Do not use aubio, Rubber Band, Essentia, QM-DSP or BTrack.
- Put tests next to the code they cover: quantization timing, the stretch engine, the set file format, and offline render checks.

---

## 1. Repo setup (Phase 0)

1. In `thunder-perform-`, move the old browser code to an `archive/web-perform` branch and tag it. Start fresh on `main` with an empty README, then create `dev`.
2. Read the `native` branch of `thunder-plus`: its engine core, host and UI framework, build system, and the native port's handover and plan docs. Use **the same UI and host framework, build system and engine code** as the native port. Do not fork the engine.
3. Bring the engine in as a **git submodule pinned to a commit on `thunder-plus/native`**, and bump the pin when needed. Any engine change goes upstream as a PR into `native` (see section 3), never as a local patch.
4. Write `docs/ARCHITECTURE.md` covering:
   - the threads
   - how the audio graph is built
   - how clips, tracks and Thunder Plus engine instances fit together
   - how the engine is shared
5. Set up CI to build the Android APK, Mac and Windows, and run the tests.

**Done when:** an empty app opens on all three platforms and plays a test tone through the shared engine's audio output.

---

## 2. Core concepts

| Concept | Meaning |
|---|---|
| **Set** | One performance file. A grid of tracks × scenes, plus mixer state, MIDI maps and tempo. Saved as JSON (`.tpset`) next to a media folder, or bundled into a `.tpsetz` zip. |
| **Track** | A column in the grid. Plays one clip at a time and has its own mixer channel. |
| **Scene** | A row in the grid. Launches every clip in the row at once. |
| **Clip** | One of the clip types below. |
| **Audio clip** | A sample (wav, aiff, flac, mp3, ogg), warped to the set tempo. |
| **Thunder Plus clip** | A Thunder Plus song file, or a range of song rows, played in one of two modes: rendered (stems) or live. See section 3. |

---

## 3. Thunder Plus songs as clips, and the STEM module

### 3a. The STEM module (new Thunder Plus effect, built in Thunder Plus itself)

STEM is a new effect for the Thunder Plus FX bar. It lets a song expose **layers** that the clip launcher can bring in and out.

**Parameters:**
- **Group:** 1–8, with a name the user can edit (for example "drums" or "pads").
- **Level:** a fader running from −inf to +6 dB. Default 0 dB.
- **Low cut and high cut:** simple 12 dB/oct filters, off by default.
- **Insert:** one slot that holds any Thunder Plus or pump effect, with a **Mix** control.

**How grouping works:**
- Every STEM instance with the same group number in a song is **linked**: changing one changes all of them. This is how a single insert gets spread across several tracks.
- Putting STEM on a **bus** gives the summed behaviour, such as Matt's drum bus. Putting it on separate tracks gives linked, per-track behaviour. Explain this difference in the in-app help.

**Inside Thunder Plus:**
- STEM behaves like any normal effect, so songs sound the same with or without the launcher.
- Its parameters are MIDI-learnable there too, through Thunder Plus's existing Learn.

**Where to build it:** add it in **both** the web app (`beta`) and the native engine (`native`), because song files move between the two. Older builds must ignore STEM safely (effect bypassed). The file format change must not break songs that don't use it.

**Done when:** a song with STEM on the drum bus and on two pad tracks round-trips between the web and native apps, sounds identical with STEM at 0 dB, and the linked parameters move together.

### 3b. Rendered mode (the default)

When a Thunder Plus clip loads, the engine renders it offline. The render gives **one stereo stem per STEM group**, plus a remainder stem for everything not in a group. If the song has no STEM modules, the render is a single stereo file.

- In the launcher, a rendered clip shows **a mini fader per stem group** with level, low cut and high cut. The insert is applied live on the stem using the same effect.
- Stem faders are MIDI-mappable.
- The render is cached by song-file hash and re-rendered when the file changes. Show render progress, and keep the clip launchable when it isn't ready by falling back to the previous cache.
- Clip length options are: the whole song, a range of song rows, or a loop of N bars.
- The render runs at the song's own BPM, and the clip then warps to the set tempo. Use repitch-free stretch by default, with repitch available as an option.

### 3c. Live mode (hybrid: 1–2 slots)

The user marks a Thunder Plus clip as **Live**. It then runs on a real Thunder Plus engine instance, synced to the set clock.

- Synth parameters, STEM groups and track mutes all become MIDI-mappable.
- **Slot limits:** Live slots are capped at 1 by default on the phone, with a setting to allow 2. The desktop default is 4.
- If an engine instance overruns its CPU budget, show a warning and offer to switch that clip to rendered mode. Never drop out silently.
- Live clips follow the set tempo natively; they are re-sequenced, not stretched.

**Engine work this needs (PRs into `thunder-plus/native`):**
- several engine instances in one process
- an external clock or tempo input
- an offline render API that outputs per-group stems
- parameter access by ID, for MIDI mapping

Keep each one a small PR that's easy to review.

**Later:** port the old Thunder Perform transitions to Live clips: tempo ramp, sequence morph/crossfade between patterns, hard cut, and a transition length per clip.

---

## 4. Clip launching (needed for v1)

- **Launch quantization:**
  - a global setting with these values: none, 1/16, 1/8, 1/4, 1/2, 1 bar, 2 bars, 4 bars, 8 bars
  - a per-clip override
- **Launch modes:** trigger, gate, toggle, and repeat (retrigger at the quantize rate while held).
- **Legato:** the new clip takes over the play position of the clip it replaces.
- **Stopping:** a stop button on every track, a stop-all button, and stop slots in the grid (empty cells that stop the track when launched).
- **Scenes:** launch a whole row. Each scene has a name and a colour.
- **Clip state shown on the grid:** queued (blinking), playing (with a progress ring), stopped, and recording if added later.
- **Transport:**
  - play/stop
  - BPM
  - **tap tempo**
  - **nudge** (temporary speed up / slow down)
  - **Ableton Link** on Android, Mac and Windows
- **Metronome**, sent to the cue output only.
- **Timing:** sample-accurate. Launches land exactly on the quantize boundary, with the same rules for live play and rendering. Write tests for this.

---

## 5. Warping, time stretch and tempo detection

- **Stretch engine:** Signalsmith Stretch (MIT). Wrap it behind an interface so other algorithms can be added later.
- **Clip warp modes:** Stretch (default) and Repitch, which changes speed and pitch like a turntable. More modes go on the roadmap.
- **Automatic analysis when a sample loads.** Write it in-house to keep licensing clean:
  - spectral-flux onset detection
  - tempo estimate from onset autocorrelation or a comb filterbank, with octave-error handling (offer ×2 / ÷2 buttons)
  - downbeat guess from the strongest onset near the start
  - a confidence value
- Store the analysis results in the set file so they aren't recomputed.
- **Manual warp markers** are always available as the fallback.
- **Done when:** steady loops at 70–180 BPM are detected correctly ≥90% of the time on a test set, which you should assemble from free or CC0 loops and commit (or script the download for), and a detected loop stays in sync with the metronome for 5 minutes.

---

## 6. Clip editor (simpler than Ableton's)

- Waveform view with zoom and scroll, for both touch and mouse.
- Start, end, and loop start / loop length. Show lengths as **bars + lines**, the way Matt thinks in Thunder Plus.
- Gain, transpose (semitones and cents), warp mode, original BPM (editable, with ×2 / ÷2) and downbeat.
- Warp markers: add, move and delete; with snap to grid on or off.
- Launch settings: quantize override, launch mode, legato, clip colour and clip name.
- For Thunder Plus clips: the source range, Rendered or Live, and the stem list.

---

## 7. Mixer

- **Per track:**
  - volume, pan, mute and solo
  - a **cue** button for pre-listening in headphones
  - **crossfader assign** to A, B or off
  - two sends
  - 3 FX slots using Thunder Plus and pump effects
- **DJ EQ per track:** a 3-band isolator with kill switches (full cut at minimum), plus a one-knob **DJ filter** (low-pass to the left, high-pass to the right, flat in the middle).
- **Returns A and B**, each with an FX chain. Defaults: A is reverb, B is a tempo-synced delay.
- **Master:**
  - volume
  - FX chain, ending in pump's limiter
  - meters
- **Crossfader** with selectable curves: smooth, constant power and sharp/cut.
- **Momentary FX:** hold a button to engage an effect, then release it. One set per crossfader side, carried over from the old Thunder Perform.
- **Cue / pre-listen output:**
  - On desktop, pick separate output pairs for master and cue (for example 1/2 and 3/4 on a multichannel interface).
  - On Android, use multichannel USB audio through AAudio where the device supports it.
  - Fallback everywhere: **split mono**, with master in the left ear and cue in the right.
  - A cue/master mix knob, plus a cue volume.

---

## 8. MIDI

- **MIDI Learn on every control:**
  - clip and scene launch
  - stop
  - mixer controls
  - EQ and filter
  - crossfader
  - sends
  - FX parameters
  - STEM group faders
  - Live-clip synth parameters
  - transport, tap and nudge
- **Mapping options:** note or CC; momentary or toggle; absolute or relative (endless encoders); takeover (pickup) for faders; and min/max range.
- MIDI maps are saved in the set. Global controller profiles can be reused across sets.
- MIDI input over USB on Android and over the OS MIDI API on desktop.
- **Later:** LED feedback for grid controllers (Launchpad, APC40/mini) showing clip states, and MIDI clock out.

---

## 9. UI (Fold first)

- **Folded (cover screen):** a performance-only view. A 4-track grid (swipe for more), scene launch buttons, the crossfader, stop-all, BPM/tap, and a per-track fader strip that slides up.
- **Unfolded:** an 8×8 grid next to the mixer. Tapping a clip opens the editor in the right-hand pane.
- **Desktop:** the same layout, resizable, with full keyboard and mouse. Follow the Thunder Plus mouse rules: double-click resets a control, right-click opens Reset / Type / Learn, Shift gives fine control, and the wheel changes a value only after the pointer rests on it.
- **Look:** reuse the Thunder Plus skins (the IDM skins are the defaults). Large touch targets.
- Keep the screen on while playing. Audio keeps running in the background and with the screen off, like the Thunder Plus native Android app.
- **Sample browser:** a folder tree remembered between sessions, with a tempo-synced preview through the cue output. Drag samples onto the grid, or tap a slot and then tap a file.

---

## 10. Performance budgets

- **Galaxy Z Fold 6:** 8 tracks of audio clips + 1 Live Thunder Plus clip + returns + master FX, at a 256-frame buffer, with total audio CPU under 60% and no dropouts in a 30-minute soak test.
- Rendering stems must not disturb playback: run it on a low-priority thread and pause it under load.
- Show a CPU meter with a breakdown by track, engine instance and stretch.

---

## 11. Phases

| Phase | Content | Done when |
|---|---|---|
| **0** | Repo reset, submodule, architecture doc, CI (section 1) | Test tone plays on all 3 platforms |
| **1** | Grid, scenes, launch quantize and modes, legato, stop, transport, tap/nudge, mixer (volume/pan/mute/solo), crossfader, set save/load. Audio clips without warping. | A set of 8 loops launches in time on the Fold and desktop and survives save/load |
| **2** | Stretch, tempo/downbeat detection, warp markers, clip editor, Repitch | Section 5 criteria met; editor usable on folded and unfolded screens |
| **3** | DJ EQ and filter, sends/returns, track and master FX from the shared engine, momentary FX, cue output with split-mono fallback | A full DJ-style transition can be done with cue on headphones |
| **4** | MIDI Learn for everything, controller profiles | A cheap MIDI controller runs a whole set |
| **5** | STEM module in Thunder Plus, web and native (section 3a; PRs into `beta` and `native`) | Round-trip test passes |
| **6** | Rendered Thunder Plus clips with stem faders (3b); engine render API PR | A Thunder Plus song plays as a clip whose drum stem can be faded in and out over MIDI |
| **7** | Live Thunder Plus clips (3c); multi-instance and clock PRs; CPU guard | 1 Live clip on the Fold within budget; synth params MIDI-mapped |
| **8** | Ableton Link, sample browser with preview, soak tests, polish, first alpha | 30-minute set on the Fold without problems |

Phases 5 and 6 can run in parallel with phases 2–4 if that helps.

---

## 12. Roadmap (after the alpha)

- Follow actions: next, previous, random, any, or a specific clip, after N bars, with probabilities.
- Scene tempo and time signature (launching a scene changes the BPM).
- Clip envelopes: per-clip automation of volume, filter, sends and FX.
- More warp modes: beats (transient-preserving), tones and complex.
- Set recording: the master audio, plus the performance as a log of launch events that can be replayed.
- Key detection and key display; key-compatible hints.
- LED feedback for grid controllers, and MIDI clock out.
- Live-clip transitions from the old Thunder Perform: tempo ramp, pattern morph, transition length.
- Recording into empty clip slots, synced to the bar.
- More sends, and more FX slots per track.
