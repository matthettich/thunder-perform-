# Phase 5 and stem faders: the plan

24 Dec 2026. **Approved by Matt, 24 Dec 2026** (decision 60). Read from `thunder-plus` `beta` 0dfeb810 and `native` bfc9f46e. "Unverified" marks what was
not checked.

**Where it stands (28 Dec):** the pinned engine (`native` fa4622ae, thunder-plus #1011) has S3, S4 and S5; S6 to S8 are in this
repo (decisions 61 to 63). The "done when" checks below have not all been run.

## 1. In short

- **STEM is a small effect:** GROUP, LEVEL, LOW CUT, HIGH CUT and a LINK switch. Its insert is **the next effect slot**, not an effect inside an effect.
- **A song is rendered once as it is, then once more per group with that group silent.** A stem is the difference. The stems always add up to the song.
- **A clip stays one pad and one voice.** The engine learns to play a pad made of layers, each with its own level and cuts.
- **Thunder Plus learns first to keep effects it does not know.** Today it deletes them when a song is opened and saved.

## 2. The STEM effect

| Control | Range |
|---|---|
| GROUP | 1 to 8. The name belongs to the song ("drums"), so it is typed once |
| LEVEL | off, then up to +6 dB. At 0 dB with both cuts off, the sound passes bit for bit |
| LOW CUT, HIGH CUT | 12 dB per octave, off by default |
| LINK | the next slot is this group's insert |

**Where it goes.** In any of a track's eight slots, before the track's volume. A bus is an ordinary track in Thunder Plus, so STEM on a bus works the same
way. Not on the master.

**Linked groups.** Turning a control of one STEM turns it on every STEM of its group: on the screen, by MIDI Learn and from a preset. With LINK on, the slot
after each of them follows too: choose an effect in one, and all of them have it. Each track still has its own copy of the sound process.

**Why the next slot, and not an effect inside STEM** (which is what the first plan said):

- An effect inside an effect needs a new slot format, a new host in the web app and in the engine, and its own latency and tails.
- FXS / FXV, LFOs, macros and scenes address a slot and a control. They could not reach a nested one. They reach the next slot today.
- Nearly every effect already has its own MIX, so STEM needs none.
- The cost: an insert takes one of the eight slots, and STEM in slot 8 cannot have one.

**Commands in a pattern stay on their own track.** An FXV or LFO on one STEM moves that one, not the group. For "the whole group", automate a STEM on a bus.

## 3. Older versions

- **An effect a build does not know is dropped as the song opens, and the next save loses it** (`normTfx`). The native engine skips it and passes the sound.
- So **stage 1 changes Thunder Plus to keep such a slot** as it is, switched off, shown as "from a newer version". Song fields are already kept this way
  (build 860), so group names are safe.
- A build older than stage 1 still loses STEM on saving. With the next-slot insert it keeps the insert itself.
- Songs without STEM are saved byte for byte as before.

## 4. Rendering stems

**Method.** With groups 1 to G in a song: pass 0 is the song. Pass n silences groups 1 to n where they leave their STEM. Then

- stem n = pass (n - 1) minus pass n
- REST = the last pass (everything outside a group)

The stems plus REST are pass 0, whatever the song does on its buses and master. The other way, soloing each group, does not add up as soon as two groups share a compressor.

**Measured** on 60 s of `ELECTRO`, with tracks 1 to 4 standing in for a group, using today's renderer and track mutes:

| | Master chain on | Master chain off |
|---|---|---|
| The song | -15.6 dB RMS | -18.6 dB |
| Error of the sum, this method | **0** | **0** |
| Error of the sum, soloing instead | -29.9 dB | -42.0 dB |
| Two renders of the same song differ by | 0 | 0 |

**What it means to hear.** With the drum fader down you hear the song as if the drums had been silent, no longer ducked by them. A stem on its own
has a faint trace of what the shared compressor did to the others: in `ELECTRO`, about 13 dB below the drums. In between, a fader is an approximation.

- **A STEM inside another group's bus:** the lower group number is taken out first, so number the inner one lower. The app says so when it finds one.
- **Sidechains go on hearing a silenced group,** because the tap is before the effects.
- **Time:** one song render per group more. Pads take under 1 s of `ELECTRO`'s 25 s, so each pass costs nearly a full render: 4 groups are 5 renders.
  The first pass goes on the pad as soon as it is done, and the faders appear when the rest is in. **The Fold's time is still not known.**
- **The insert is in the stem** as the song has it. Changing it live waits for live clips (phase 7).

## 5. Playing stems

**One pad, several layers.** Today a track plays at most 4 voices at once, and there are 32 tracks and 256 pads. Nine pads a clip does not fit, and each hidden track
would need its own EQ, delay and reverb. So the engine gets:

- a pad of up to 9 stereo layers, read by one voice, so they cannot drift apart
- a call that sets one layer's level, low cut and high cut, with a short ramp

Launching, legato, beat repeat, the track's EQ, sends and crossfader then need no change. Thunder Plus never makes such a pad, so it cannot change.

**Memory.** A 4-minute song at 48 kHz:

| | 32-bit, as now | 16-bit layers |
|---|---|---|
| The song as one file | 92 MB | 46 MB |
| 4 groups and REST | 461 MB | 230 MB |
| 8 groups and REST | 829 MB | 415 MB |

The Fold's budget is 768 MB for the whole set. So **layers are 16-bit**, and a clip with no STEM stays as it is. The sum is then exact to about -90 dB. A clip that
does not fit plays as one file, and says so.

**Stretch and warp.** All layers go through one stretcher together. Its phase choices are shared by all channels (read in the vendored code), so the layers stay locked. It
takes about as many times longer as there are layers. Warp is plain resampling and is safe.

**The cue** plays the layers summed, with the clip's faders.

## 6. The faders

- **A fourth mixer page, STEMS**, beside MIX, EQ and FX. It shows the clip that plays on the picked track: one fader a group with its name, and REST. Nine fit on the Fold's
  outer screen at about 34 px each. Pick one for its two cuts.
- **Saved with the clip.** Double click resets, as everywhere.
- **MIDI:** "track 3, group 1, level", and the same for the cuts. It moves whatever stem clip plays on track 3, so one controller map works for every song. PICKUP applies when
  the clip changes. REST can be learned too.
- An older build of this app drops the stem settings when it saves a set.

## 7. Stages

| | What | Where | Size | Changes Thunder Plus |
|---|---|---|---|---|
| S1 | Keep unknown effects | page: `beta`, then `native` | S | Yes, only for songs from newer builds |
| S2 | STEM in the web app: effect, linking, names, help, tests | `beta` | L | Yes, a new effect |
| S3 | STEM in the engine, equal to the web's | `native` | M | Yes, as S2 |
| S4 | Render with groups silent | `native` | S | No |
| S5 | Pads with layers | `native` | M | No |
| S6 | Stem renders and their cache | here | M | |
| S7 | Layered clips: load, stretch, cue, save | here | L | |
| S8 | STEMS page and MIDI | here | M | |

S5, S7 and S8 do not need STEM and can run beside S1 to S3. S2, S3 and S5 are audio-thread code: each is reviewed by a separate Opus or Fable session.

**Done when**

1. A song with STEM on the drum bus and on two pad tracks goes web, native, web and is the same file.
2. It sounds identical with STEM at 0 dB and without it, bit for bit, in both.
3. In this app its drum stem fades in and out by MIDI, and with all faders at 0 dB it is the song to within -90 dB.
4. A 4-group, 4-minute song plays on the Fold with no dropouts for ten minutes.

## 8. Risks

- **The Fold's render time.** If one pass takes minutes, 5 passes are too slow to wait for, and passes should be split over cores. The pump effects allow one render at a time.
- **Disk:** the same sizes as in the memory table, for each song. The cache's limit on the phone is 2 GB.
- **"Stems" already means something in Thunder Plus:** RENDER STEMS writes one file per track. The help has to tell them apart.
- **Web and engine must match.** The filters are written once in the page and ported, with golden files, as the other effects are.

## 9. For Matt to decide

**Yes to all five, 24 Dec 2026.**

1. **The insert is the next slot,** not an effect inside STEM. Recommended: yes.
2. **Stage 1 in Thunder Plus** (keep effects from newer versions), released before STEM. Recommended: yes, soon, since every build without it can lose them.
3. **Pattern commands move one STEM, not the group.** Recommended: yes.
4. **Stems keep the song's master chain,** so a clip sounds like the song. Recommended: yes. Without it, stems are cleaner on their own but the clip is quieter and less glued.
5. **Songs without STEM:** let the launcher make groups from tracks you pick, so older songs get faders too? It uses S4 with little extra. Recommended: yes, after S8.
