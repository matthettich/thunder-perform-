# Progress

Where the clip launcher stands and what comes next. Updated with every PR. The older log is `PROGRESS-ARCHIVE.md`.

## Now (22 Dec 2026)

**One branch again.** The files, mixer and sound branches are merged into `dev`. A clip plays its own WAV from the exact
frame it was launched on, and the mixer band changes what is heard. **Start from `dev`.**

| Phase | Content | Done | State |
|---|---|---|---|
| 0 | Repo, engine submodule, native UI, CI, test tone | 100% | Built; the Fold test is still Matt's |
| 1 | Grid, scenes, launch rules, mixer, crossfader, audio clips | 75% | See "Phase 1: what is left" |
| 2 | Stretch, tempo detection, warp markers, clip editor | 0% | |
| 3 | DJ EQ / filter, sends, FX, cue output | 0% | |
| 4 | MIDI Learn, controller profiles | 0% | |
| 5 | STEM module (Thunder Plus `beta` + `native`) | 0% | |
| 6 | Rendered Thunder Plus clips, stem faders | 0% | |
| 7 | Live Thunder Plus clips | 0% | |
| 8 | Ableton Link, sample browser, soak tests, alpha | 0% | |

## Phase 1: what is left

1. Import into an empty cell (today only a cell that already has a clip can take a file), clear a cell, and a set of any
   size: add and remove tracks and scenes.
2. Controls for what the engine side already does: tap tempo, nudge, the set's launch quantize, and per clip its launch
   mode, quantize, legato, loop and gain.
3. The playing clip's progress on its pad.
4. The grid under real fingers on the Fold (two pads at once), and `docs/REVIEW-PHASE-1.md`.

## The engine

`thunder-plus` is the submodule, pinned to a commit on `native`, **unchanged: there is no patch and no engine PR**. A
clip start is `thunder_live_note_on_x`, a stop is `thunder_live_stop_track`, the mixer is `thunder_live_mix_set`
(decisions 19 and 33). To move the pin: check out a newer `native` commit in the submodule, build, run `ctest`, commit.

## Build and test

```
git submodule update --init --depth 1
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build && ctest --test-dir build --output-on-failure    # 11 tests
./build/app/thunder_perform_shot --out /tmp/ui.ppm --playing --seconds 3 --size 1280 800    # the window as a picture
```

The rolling Android build, from the last green push:
`https://github.com/matthettich/thunder-perform-/releases/tag/android-test`

## Things that look like bugs and are not

- A gate's release is a queued change one block later, not on the frame the finger comes up.
- Through a real device a launch lands inside a block; for exact frames in a test use `Perform::anchorClock()`.
- `perform.set()` does not hold the live faders: read `perform.mixer()`, and `mixer().store(&copy)` before any swap.
- Never edit the open set in place (the audio thread reads it): change a copy and adopt it with `setSet`.
- The Android CMake root lists `app/` sources by hand: add new files there too.
- The engine's command ring has one producer, the audio thread. The UI thread never sends the engine a command.

## Needs Matt

- The Fold: install the test build and follow `docs/REVIEW-PHASE-0.md`, then press around the grid.
- GitHub Pages for the old web app can be turned off (repo settings).
