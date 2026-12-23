# Progress

Where the clip launcher stands and what comes next. Updated with every PR. The older log is `PROGRESS-ARCHIVE.md`.

## Now (22 Dec 2026)

**One branch again.** The files, mixer and sound branches are merged into `dev`. A clip plays its own WAV from the exact
frame it was launched on, and the mixer band changes what is heard. **Start from `dev`.**

| Phase | Content | Done | State |
|---|---|---|---|
| 0 | Repo, engine submodule, native UI, CI, test tone | 100% | Built; the Fold test is still Matt's |
| 1 | Grid, scenes, launch rules, mixer, crossfader, audio clips | 90% | Built; the Fold test and the review doc are left |
| 2 | Stretch, tempo detection, warp markers, clip editor | 75% | Tempo found on import, clips follow the set by speed or stretched, start / end on the wave; warp markers are left |
| 3 | DJ EQ / filter, sends, FX, cue output | 75% | EQ with kills, a filter and a held beat repeat on every track, a cue on 3 / 4 or split; sends are left |
| 4 | MIDI Learn, controller profiles | 0% | |
| 5 | STEM module (Thunder Plus `beta` + `native`) | 0% | |
| 6 | Rendered Thunder Plus clips, stem faders | 0% | |
| 7 | Live Thunder Plus clips | 0% | |
| 8 | Ableton Link, sample browser, soak tests, alpha | 0% | |

## What comes next, in order

1. **Phase 1, last step:** the grid under real fingers on the Fold (two pads at once: only possible since decision 41, untested on a device), and `docs/REVIEW-PHASE-1.md`.
2. **Phase 2, tempo on real loops:** detection has only heard synthesized ones. Import a dozen real loops, note what it
   gets wrong, and correct `tempo.cpp` from that.
3. **Phase 2, warp markers:** for a file whose tempo wanders (a live drummer, an old record). `TempoAnalysis::beatFrames`
   has the beats; `stretchSamples` would take the file piece by piece between markers. Also zoom in the wave.
4. **Phase 3, the cue on a real interface** (outputs 3 / 4 have only been tested as numbers), and the rest: sends (and more held-down effects in the two free slots a track). A send needs a bus: the engine only has buses inside its chains, so read `live.h` "CHAINS"
   first.
5. **The engine pin:** move it when matthettich/thunder-plus#984 is merged (decision 39: the EQ's cost on the phone).

## The engine

`thunder-plus` is the submodule, pinned to a commit on `native`, **unchanged: there is no patch and no engine PR**. A
clip start is `thunder_live_note_on_x`, a stop is `thunder_live_stop_track`, the mixer is `thunder_live_mix_set`
(decisions 19 and 33). To move the pin: check out a newer `native` commit in the submodule, build, run `ctest`, commit.

## Build and test

```
git submodule update --init --depth 1
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build && ctest --test-dir build --output-on-failure    # 14 programs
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
- The Android CMake root lists `app/` sources by hand: add new files there too.
- The engine's command ring has one producer, the audio thread. The UI thread never sends the engine a command.

## Needs Matt

- The Fold: install the test build and follow `docs/REVIEW-PHASE-0.md`, then press around the grid.
- GitHub Pages for the old web app can be turned off (repo settings).
