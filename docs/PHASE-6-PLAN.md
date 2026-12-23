# Phase 6 plan: a Thunder Plus song as a rendered clip

From reading the code at engine pin `6b309ff`. Nothing was built or run. "Unverified" marks what I could not check.

Paths: `W` = `thunder-plus/index.html`, `CORE` = `thunder-plus/native/core`, `SH` = `thunder-plus/native/android/app/src/main/cpp`, `R` = `CORE/include/thunder/render.h`.

## 1. The song file

- Plain JSON text: `{app:'thunder-project', v:1, build, song, kit}` (`W:29944-29955`). No zip, no compression.
- Names: `.thunder`; `.json` also opens (`W:29943`, `W:29957`). I found no `.txt` form (unverified). The `.zip` files are exports (`W:17596`).
- Version: `v:1` and `build`. A newer build still opens, with a warning (`W:30155`). The engine reads `.thunder` text directly (`CORE/src/song/song.cpp:143`).
- The native apps run the same page, so they save the same text (`thunder-plus/thunder-core-client.js:1773-1778`).
- Pad samples: inside, base64 of 16-bit PCM, `b64` left and `b64r` right (`W:17197-17209`, `W:17239`).
- Preset samples and impulse responses: inside `song` (`W:29944`, `W:14268`, `W:30739`).
- Loaded wavetables: inside the voice (`CORE/src/engine/xeng.h:97`). The waves patch is `kit.waves` (`W:17244`).
- Sound fonts (.sf2 / .sf3): **by reference** (`v.sfFont`). User fonts live in the web view's own database (`W:14776`, `SH/pad_filler.h:39`). The General MIDI font is a file in the app (`sounds/FluidR3Mono_GM.sf3`).
- Not in the file but needed to render: `vars` = voice-per-track flag, slot count, effect parameter table (`W:43822-43824`).

## 2. Rendering offline

### Call order (`R:6`)
1. `thunder_render_create(songBytes, opts)` (`R:177`). Set effects, master chain, chains, PDC, seed (`R:112`), `vars_json`.
2. Per pad: `set_pad` (`R:187`), then `set_pad_kit` (`R:190`: choke, synth, release). Then as needed:
3. `set_pad_route` (`R:201`), `add_font` + `set_pad_sf` (`R:247`), `set_pad_live` (`R:276`), `set_pad_chop` / `_hits` (`R:214`), `set_variation` (`R:217`).
4. `thunder_render_read` until 0 (`R:287`), then `free` (`R:327`). Cancel = stop reading and free.

### What the caller supplies, and who makes it today

| Input | Made by today | Usable from here |
|---|---|---|
| Synth and drum pad audio, at the render rate | C++ `renderPads` (`SH/pad_filler.cpp:369`) | Yes, compile it in place, as the engine's desktop build does (`thunder-plus/native/desktop/CMakeLists.txt:35`) |
| Kit entries, live-engine voices, font presets | C++, same file (`SH/pad_filler.h:25-54`) | Yes. Key and scale come from the song itself |
| `vtrk`, slot count | Page; C++ guesses `vtrk` from more than 16 voices (`SH/pad_filler.cpp:293`) | **Always off.** The guess is wrong: it is a setting of one machine (`W:6262`), not in the file, and `ELECTRO` has 40 voices without it. `renderPads` still guesses, so in a kit of more than 16 slots it ignores `kit.held` (which slots are synths): work around it in P3 or fix it in the engine |
| Effect parameter table (for FXS / FXV commands) | JavaScript only (`W:43822`); C++ only reads it (`CORE/src/seq/seq.cpp:170`) | **No** |
| Sample layers (also grains, pwm) | JavaScript. The C++ pad filler never attaches sample data | **No** |
| Chop / slice / synced-stretch data | JavaScript (`W:27216-27238`, `CORE/src/seq/chop.h:2`) | **No**, but small to port; the API to hand it in is public |
| MUT / GEN variations | JavaScript (`SH/pad_filler.h:3`) | **No** |

### Answer: can a C++-only host render a whole song today?

**Only some songs.** No JavaScript is needed for the render itself or for synth pads. The engine's own apps already export this way, but their page also sends the pads C++ cannot make. A C++-only host is missing:

1. **Sample layers.** They come out silent with no error (`CORE/src/engine/layer_u23.cpp:21`). The only loader reads a number array, not `b64` (`layer_u23.cpp:52`), and nothing outside tests calls it. Same for sample sources of the pump synths (`CORE/src/engine/xeng_voice.cpp:228`).
2. **Chop data**: sliced or synced instruments play wrong. **MUT / GEN**: those notes are silent.
3. **Effect parameter table**: FXS / FXV commands do nothing.
4. **Song impulse responses**: the render has no input for them; the effect host sets none (`CORE/src/fx/fxsong.cpp:176`). Effect on the sound unverified.
5. **User sound fonts**: not in the file. The host could ask the person for the font.
6. **Optional drum engines** (GPL): never in this app. The demo song `ELECTRO` has two such pads (`thunder-plus/docs/port/N2-PLAN.md:67`).
7. **This repo's own build has the engine's effects library and pump off** (`cmake/engine.cmake:10-17`). Track effects would be left out (`CORE/src/fx/fxsong.cpp:18`) and some layer types would not play. This is fixable here with one flag. The full build in this repo is unverified.

`songFit` (`SH/songfit.cpp:60`) already lists many "cannot play this" reasons. It does **not** catch items 1 to 4, so we need our own checks. With effects off it rejects every song (`songfit.cpp:65`).

## 3. Length, tempo, loop, tails

- `length` is -1 until the end is reached (`R:282`). `length_estimate` and `song_end` give the sequencer's end early (`R:297`, `R:301`).
- That end is the **start of the last step**, so add one step: `60 / (bpm * lpb)` seconds (`R:292`; snap rule unverified).
- The API reports **no tempo and no tempo map**. `bpm` (40 to 300) and `lpb` come from the song (`CORE/src/song/song.cpp:163,181`).
- Tempo changes are the `TPO` command (`CORE/src/seq/seq.cpp:966`). One `bpm` is then wrong for the clip. We can detect it by scanning phrases.
- The render plays once from RENDER FROM, with no wrap (`CORE/src/render/render_api.cpp:50`).
- It ends when voices end. Effect tails need a fixed length (`use_frames`, `R:95`). The app export adds 8 s and trims (`SH/render_job.h:10-12`).
- Cap: `max_frames`, default 1260 s (`R:98`).

## 4. Where the work goes

**In this repo, no engine PR:** full engine build; read the file; check what cannot render; pad filling with `SH` files compiled in place; one stereo render on a worker; cache by hash; the result is a normal audio clip, so launch, stretch (`app/session/stretch.h:18`), sync and save work already. Chop data too.

**Needs a `thunder-plus` PR (owner's OK):** sample layers; MUT / GEN; effect table in C++; impulse responses; STEM effect and one stem per group. The API has per-track stems only (`R:324`).

## 5. Risks

- **Memory, 4 minutes at 48 kHz:** 11.5 M frames, about 92 MB as stereo float. The engine holds one copy as a pad; loading and stretching hold two or three more for a moment. The render handle adds about 94 MB plus pads for `ELECTRO` with effects and master (`R:39`).
- The phone pad budget is 768 MiB (`app/perform/live_pads.cpp:32`): about eight such clips. More songs need a smaller format or streaming.
- Font presets can be large: a whole piano is 191 MB (`R:219` section). Kit JSON with samples is parsed in memory.
- The song text limit is 16 MiB (`R:67`). Pass `song` only, without preset samples and impulse responses.
- **CPU:** render time on a phone is **unverified**. Use one low-priority worker, one render at a time. Do not promise "faster than real time".
- **Globals:** render handles are independent (`R:8`). The pump effects are process-wide; a render holds their gate (`CORE/src/fx/fxpump.cpp:168`, `render_api.cpp:135`), so `R`'s note that renders never reach them looks out of date. Our clip player uses no pump slots, so no effect on it is expected (unverified).
- **Sound match:** C++ pads and the web app may differ slightly (unverified by ear).
- **Licences:** the engine already links **LGPL** chip emulators, as shared libraries, into our build (`CORE/CMakeLists.txt:37`). `docs/IF-SOLD.md` does not list them. The full build fetches permissive code and the owner's pump code, and needs network at configure.

## 6. Stages (small PRs; all tests run on Linux with no device)

**P1. Full engine on (M).** `cmake/engine.cmake`, CI workflow, `docs/IF-SOLD.md`, a decision entry. Test: engine capability bits show effects and pump; a test song with a track effect renders differently with effects on. Check all three builds in CI. Fixes item 7.

**P2. Song reader and fit check (M).** `app/song/songfile.{h,cpp}`, `app/song/fit.{h,cpp}`, CMake lines (core private headers; a forced include on the desktop compiler, `desktop/CMakeLists.txt:103`). Reads `song` / `kit`, bpm, lpb; runs `songFit`; adds reasons for sample layers, chop, MUT / GEN, FXV, impulse responses, TPO. Tests: one tiny fixture per reason; truncated and huge files.

**P3. Song to WAV (M).** `app/song/render.{h,cpp}`: `renderPads`, set pads, fixed seed, block reads to a float WAV via a temp file, cancel, progress, tail, musical length, render stats returned as warnings. Tests: same input twice gives the same bytes; cancel leaves no file; length of a 2-bar song; not silent; `ELECTRO` smoke run.

**P4. Cache and worker (M).** `app/song/cache.{h,cpp}`: key = file bytes + rate + engine pin + renderer version + font presence; atomic write; low-priority thread; keep the old result until the new one is ready. Tests: hit, miss, changed file, failed render keeps the old one.

**P5. Clip on a pad (L; split into model, then UI).** `app/session/session.*` (source path, hash; old readers ignore new fields), `app/perform/*`, `app/ui/ui.cpp`, picker filters. BPM from the song, not detected; sync on; loop region = musical length. Tests: set round trip; `beats()` is whole; launch in time offline; missing source file keeps the cached audio.

**P6. Chop data (S/M).** Port loop length and hit finding into `app/song/`. Test: sliced fixture against numbers taken from the web code.

**Engine PRs, after the owner's OK:**
- **E1 (M)** decode sample layers in the pad filler, mono and stereo. It also fixes the native apps' own pad filling. Test: sample pad is not silent.
- **E2 (S)** effect table available in C++. **E3 (S/M)** impulse responses in the offline render.
- **E4 (L)** MUT / GEN in C++. **E5 (M, optional)** move the pad filler into the core with a public header, so we stop using private headers.
- **E6 (L, phases 5 and 6)** STEM effect and group stems; then stem faders here.

Later in this repo: a range of song rows, loop of N bars, stem faders.

## 7. Decisions for the owner

1. **Turn the full engine on?** Recommend **yes**. Without it songs lose effects.
2. **Allow engine PRs?** Recommend **yes to E1 first**, then E2 and E3. Leave E4 until a real song needs it.
3. **A song we cannot render exactly:** refuse, or render with a warning? Recommend **render and list what is missing on the clip**; refuse only if it cannot load. Never silent about it.
4. **GPL drum pads:** recommend **keep out**. Bounce those pads to samples in Thunder Plus (needs E1), or import a WAV of the song.
5. **LGPL chip emulators:** keep as shared libraries and list them, or ask for a switch to leave them out? The plan allows only permissive licences, so this needs your yes. Recommend **keep, listed**.
6. **Tails on a looping clip:** fold into the loop start, cut, or play once? Recommend **fold**.
7. **Songs with tempo changes:** recommend **play at their own speed**, sync off, with a note.
8. **Where the source song lives:** recommend **copy it into the set's media folder**; keep renders as a rebuildable cache.
9. **First version:** recommend **one stereo file of the whole song**. Stems, row ranges and N bars later.

**Matt's answers, 23 Dec 2026.** 1: yes. 2: yes; a PR that cannot change what Thunder Plus does may be merged without him, any
other waits for his OK. 5: keep, listed. 3, 4 and 6 to 9: as recommended.
