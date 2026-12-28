# Progress

Where the clip launcher stands and what comes next. Updated with every PR. The older log is `PROGRESS-ARCHIVE.md`.

## Now (27 Dec 2026)

**One branch again.** The files, mixer and sound branches are merged into `dev`. A clip plays its own WAV from the exact
frame it was launched on, and the mixer band changes what is heard. **Start from `dev`.**

| Phase | Content | Done | State |
|---|---|---|---|
| 0 | Repo, engine submodule, native UI, CI, test tone | 100% | Built; the Fold test is still Matt's |
| 1 | Grid, scenes, launch rules, mixer, crossfader, audio clips | 95% | Built and reviewed (`REVIEW-PHASE-1.md`); the Fold test is left |
| 2 | Stretch, tempo detection, warp markers, clip editor | 95% | Tempo found on import, clips follow the set by speed or stretched, start / end, warp markers and zoom on the wave; trying real recordings is left |
| 3 | DJ EQ / filter, sends, FX, cue output | 90% | EQ with kills, filter, held beat repeat, delay and reverb on every track, a cue on 3 / 4 or split; trying the cue on a real interface is left |
| 4 | MIDI Learn, controller profiles | 85% | Every control on the grid and the mixer can be learned, kept in the set and as one stored map (decision 47); trying it with a real controller is left, on all three platforms |
| 5 | STEM module (Thunder Plus `beta` + `native`) | 80% | Approved (decision 60). Stages S1 to S8 are in `PHASE-5-PLAN.md`. The engine's pin (`fa4622ae`, thunder-plus #1011) has STEM and silenced renders (S3, S4) and layered pads (S5); S6 to S8 are in the app (decisions 61 and 62), and a song's own STEM groups make its stems on import (decision 63). Left: the "done when" checks of the plan, a STEM song tried on the Fold and with a controller |
| 6 | Rendered Thunder Plus clips, stem faders | 95% | IMPORT takes a `.thunder`, which is rendered in the background and plays as a clip: samples, sliced and synced instruments, moving effect settings, the song's own impulse responses and General MIDI sounds included (decisions 50 to 59). Stems of chosen tracks are rendered and played as one layered pad, faders saved with the clip (decision 61); the STEMS mixer page, the group editor and MIDI for them (decision 62); the STEM effect's own groups, automatic on import (decision 63). Left: trying them on the Fold and with a controller, and MUT / GEN |
| 7 | Live Thunder Plus clips | 0% | |
| 8 | Ableton Link, sample browser, soak tests, alpha | 0% | |

**The window** was redrawn in Thunder Plus's own cells (decision 48, `GUI-AUDIT.md`), and the set the app opens with has sounds.

**The design plan** (25 Dec) is being built: step 1, the bar (decision 64), step 2, pads and marks (decision 65), and step 3,
STOP ALL (decision 66), step 4, UNDO and unsaved work (decision 67, PR #29), step 5, the phone while it plays
(decision 68, PR #30), step 6, EDIT and STEMS keeping the crossfader, with the Fold's fixes (decisions 69 and 70, PR #31), and step 7,
the desk's mixer on one page and the green marks (decision 71, PR #32), and step 8, stem groups by name, plain
news and larger type (decision 72, PR #33), are done: the plan is built, and steps 5 to 8 wait to be tried. Step 9 (a level
on every track, after its fader, as Matt chose; decision 73, PR #34) is built, with SPEED TEST in SET to measure its cost
on the phone. `DESIGN-PLAN.md` has the plan and what the reviews found. After it, Matt's "go on STEM": `phase5/stem-groups` is
merged with it (decision 63). The Windows, Mac and Android shell changes of step 4 are only compiled by CI, and none has been tried by hand.

**From the Fold (27 Dec, decision 70):** a set that is heard plays on when the phone is folded, locked or left; CUE and
MIDI no longer move the mixer or the pads; the insets are looked for harder. **To try on the Fold:** fold and unfold while
it plays, screen off for some minutes, another app, STOP in the notification, headphones pulled out, and CUE on the cover
(else read out the "window ..." line in SET).

## What comes next, in order

0. **The design plan is built** (`DESIGN-PLAN.md`): steps 5 to 9 are to be tried with the device tests below. Left: the cut
   CUE button on the cover, for a screenshot (decision 70).
1. **Phase 1, last step:** the grid under real fingers on the Fold (two pads at once: only possible since decision 41, untested on a device), IMPORT and OPEN included.
2. **Phase 2, tempo on real loops:** detection has only heard synthesized ones. Import a dozen real loops, note what it
   gets wrong, and correct `tempo.cpp` from that.
3. **Phase 2, WARP on real recordings:** the same, with a live drummer and an old record.
4. **Phase 3, the cue on a real interface** (outputs 3 / 4 have only been tested as numbers).
5. **Phase 4, a real controller** on the Mac, Windows and the Fold (USB): plug in, unplug while a pad is held, plug back in.

## The engine

`thunder-plus` is the submodule, pinned to a commit on `native`, never patched here. Phase 6 needed five small engine PRs,
all merged there: #991 samples, #992 the effect table, #993 impulse responses, and #999 and #1000 (decision 59), which also fix Thunder Plus's native apps. A
clip start is `thunder_live_note_on_x`, a stop is `thunder_live_stop_track`, the mixer is `thunder_live_mix_set`
(decisions 19 and 33). To move the pin: check out a newer `native` commit in the submodule, build, run `ctest`, commit.

## Build and test

```
git submodule update --init --depth 1
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build && ctest --test-dir build --output-on-failure    # 24 programs
./build/app/thunder_perform_shot --out /tmp/ui.ppm --playing --seconds 3 --size 1280 800    # the window as a picture
```

The rolling Android build, from the last green push:
`https://github.com/matthettich/thunder-perform-/releases/tag/android-test`

## Things that look like bugs and are not

- A gate's release is a queued change one block later, not on the frame the finger comes up.
- Through a real device a launch lands inside a block; for exact frames in a test use `Perform::anchorClock()`.
- `perform.set()` does not hold the live faders: read `perform.mixer()`, and `mixer().store(&copy)` before any swap.
- Never edit the open set in place: change a copy and give it to `Perform::editSet` (it goes on playing) or `setSet` (a
  new set: the audio restarts). In the window, everything goes through `Ui::edit`.
- A clip's index is its identity while the set plays: an edit never renumbers clips (`Perform::freeClip` picks one).
- The grid shows as many tracks and scenes as fit; the corner cells turn the page. A box (`Ui::cellBox`, `mixBox`) of a track that is not on the page is not valid.
- With MIDI on, no control acts: a press picks it. A mapped knob does nothing until it has met its fader (PICKUP).
- The Android CMake root lists `app/` sources by hand: add new files there too.
- The engine's command ring has one producer, the audio thread. The UI thread never sends the engine a command.

## Needs Matt

- **What the levels cost on the Fold:** play a full row, SET, SPEED TEST (20 s, hands off), and read out its two lines; two or
  three times. The averages count; "worst" and "late" jump about, and late is not a dropout.
- **A song with STEM on the Fold** (made in Thunder Plus, build 900 or later): IMPORT it; do its stems arrive by themselves, how long
  does it take, and do the STEMS faders take out what they say? With a long song of many groups: how much memory does the app
  take, and how long does the window stand still when the stems land (and when that set is opened)?
- **A song on the Fold:** EDIT, press an empty pad, IMPORT, pick a `.thunder`. How long does it take to reach 100%, and does it loop cleanly?
- The Fold: **uninstall the old test build once** (its key changed with every build, decision 49), then install the new one and follow `docs/REVIEW-PHASE-0.md`, then press around the grid.
- GitHub Pages for the old web app can be turned off (repo settings).
