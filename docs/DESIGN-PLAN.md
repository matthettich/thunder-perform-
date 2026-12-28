# The design plan: what is built, and how to go on

From the design review of 25 Dec 2026, approved by Matt. Mockups, now beside new: https://claude.ai/artifact/9qWdiGtHESiyJnpt1fHBGV

**Steps 1 to 9 are built, 28 Dec 2026.** Matt's answer for step 9: the level is after the fader.

| Step | State |
|---|---|
| 1 Bar | Merged, PR #26, decision 64 |
| 2 Pads and marks | Merged, PR #27, decision 65 |
| 3 STOP ALL | Merged, PR #28, decision 66 |
| 4 Undo and unsaved work | Merged, PR #29, decision 67 |
| 5 Phone, playing | Merged, PR #30, decision 68. **Tell Matt when its build is ready for the Fold** |
| 6 EDIT and STEMS keep the crossfader | PR #31, decision 69, with the Fold's fixes (decision 70) |
| 7 Desktop mixer on one page | PR #32, decision 71 |
| 8 Stem groups by name; words and type | PR #33, decision 72 |
| 9 Level per track | PR #34, decision 73: after the fader, no engine change, with SPEED TEST in SET to measure it on the phone |

## Before going on

- **Left:** `phase5/stem-groups` (merge it into step 8's `groupsEditor`), step 9's speed on the Fold, and
  the cut CUE button on the cover, whose cause is not known (decision 70).

- **`phase5/stem-groups`** is parked, not dead: it has about 90 lines in `ui.cpp` (a song's own STEM groups) and waits for Matt's
  "go on STEM". It uses decision 63, so this plan's decisions start at 64. Whichever lands second has a small merge to do, mostly
  in `groupsEditor` (step 8). Ask which goes first if it is still open.
- Left as they are for a later step: a one-shot near its own end is not marked as ending (its end is not
  published).
- The test build is published by pushes to `dev` only, so let the run on `dev` finish after a merge.

## How the steps were built

One cheap agent builds a step from its notes below, the lead checks tests and pictures, and an Opus or Fable agent reviews the diff.
That review found a real fault in each of the first steps, so keep it. What it found, to avoid:

- A control may not promise what the engine does not do (MASTER above 0 dB did nothing).
- Boxes are cleared at the top of `frame()`: anything that reads one before its control is drawn (the right-click menu did) finds none.
- Test the real mouse, a second finger and MIDI, also with no audio block between the touches: a lifted finger hid a queued launch.

`tools/design/shots.sh OUTDIR` makes the pictures of every state at the three sizes (Linux; `BUILD` is the build folder). The
mockups' html is in the artifact above; its boxes have exact positions and colours.

## Rules
- Repo `matthettich/thunder-perform-`. One branch and one PR per step, into `dev`. Never into `main`. No changes in `thunder-plus` except step 9.
- Keep the skin, square faders, hatching and JetBrains Mono. No new features beyond the steps.
- The BPM - and + buttons stay on every layout. Dragging BPM keeps its 0.1 steps; double-click still types.
- Almost all of it is `app/ui/ui.cpp` and `ui.h`, so do the steps in order, one at a time, not in parallel.
- Every control keeps its box (`mixBox`, `cellBox`, `stopBox`...), its MIDI target, its right-click menu and its second-finger touch (`Ui::finger`). A control that is not drawn has an invalid box.
- Each step: tests in `tests/test_ui.cpp`, full `ctest`, then pictures from `thunder_perform_shot` at 1280x800, 843x543 and 475x694, with 4x4 and 8x8 sets, compared with the mockup. Nothing may overlap or leave the window.
- Record decisions in `docs/DECISIONS.md` (see below) and progress in `docs/PROGRESS.md`.

## Steps
| # | Build | Fixes |
|---|---|---|
| 1 | **Bar.** OUT gets its own cell; on phones EDIT moves into the bar. All cells share the row's width: BAR, BPM -, BPM, BPM +, TAP, NUDGE, LAUNCH, OUT, CUE, MIDI. Desktop adds MASTER (`masterVolume` is stored but has no control) and SET | F1, F16 part |
| 2 | **Pads and marks.** Playing keeps its colour band; queued and ending pads show beats left (`launcher.h` has `queuedFrame`; it shifts with a tempo change); silent pads stay hatched; the running scene is marked; MIDI tags go in the top corner; a stem that is OFF is hatched | F7, F8, F9, F10 part, F17 |
| 3 | **STOP ALL** under the scenes: every track stops at its launch line and the clock runs on. Not the transport's stop | F10 |
| 4 | **Undo and unsaved work.** UNDO / REDO around `Ui::edit`; UNSAVED mark; a question before OPEN and before quitting on Windows and Mac; autosave there as on Android | F3, F4 |
| 5 | **Phone, playing.** The clip panel shows only with EDIT on. Bigger faders; PAN on the EQ page; page tabs in one place; folded shows 4 tracks, two-line names | F2, F6 part, F11, F12, F13 |
| 6 | **EDIT and STEMS keep the crossfader** on every size. The clip panel is grouped PLAY / TEMPO / FILE; QUANTIZE says AS SET | F5, F13, F14 |
| 7 | **Desktop mixer on one page:** volume, EQ, filter and pan, delay and reverb, M / S / side. REPEAT and STEMS open in its place. In a short window it falls back to pages. Green marks on tabs and track heads when an EQ, filter or send is not at rest | F6 |
| 8 | **Stem groups by name; words and type.** The group button opens the eight names; the news line says what changed; labels 10 or more | F15, F18, F19 |
| 9 | **Level per track.** Needs the engine: write the proposal in `docs/ENGINE-PROPOSALS.md` first. Until it exists, draw no meter in the faders | F16 |

## Watch for
- **Undo while playing:** a clip's index is its identity (`Perform::freeClip`). Undo must not bring back a clip into an index something else now plays from. Live faders are not in `perform.set()`, so an undo must not jump them. Test undo with clips playing and queued.
- **Undo history** goes when another set opens.
- **Quit question on the Mac:** `applicationShouldTerminate`; on Windows `WM_CLOSE`. These compile only in CI.
- **IN / OUT step buttons, wave left / right and ALL** are missing from the EDIT mockup. Keep what they do: step by tapping IN or OUT and using the arrows, scroll by dragging the wave, ALL by a double-tap on it. If one of these is awkward, keep the old button and say so.
- **Mockup sizes** are the Fold's sizes from earlier Thunder Plus work, not measured on this native app.

## Needs Matt
- After step 5 and again at the end: play it on the real Fold, folded and unfolded.
- SPEED TEST on the Fold (step 9), in SET with a set playing: the two lines it leaves.

## The findings the steps refer to

P1 = fix before playing a set. P2 = fix next. P3 = polish.

| ID | P | Where | What is wrong | Fix |
|---|---|---|---|---|
| F1 | 1 | Bar, unfolded | OUT meter is drawn over the LAUNCH cell (`topBar`: meter at a fixed 150 left of CUE, cells do not shrink) | Give OUT its own cell in the row |
| F2 | 1 | Phone, playing | The clip panel is always there, greyed out until a pad is picked. Unfolded shows 3 of 8 scenes | Show the panel only with EDIT on: 5 scenes unfolded |
| F3 | 1 | Everywhere | No undo. CLEAR acts at once and sits beside FIND | UNDO / REDO on set edits (`Ui::edit` already swaps whole sets) |
| F4 | 1 | SET, closing | OPEN replaces an unsaved set without asking; no unsaved mark. Windows and Mac have no autosave (Android has) | UNSAVED mark, a question before OPEN and quit, autosave on desktop |
| F5 | 1 | EDIT, STEMS | Both replace the mixer, crossfader included, while the set plays | The crossfader keeps its place on every page |
| F6 | 1 | MIX / EQ / FX pages | A killed EQ or an open delay is invisible from the other pages | A green mark on the tab, EQ / FX on the track's head. Desktop: no pages at all |
| F7 | 2 | Pads | A queued pad blinks but does not say when; an ending clip looks like any playing one | Beats left, on the pad |
| F8 | 2 | Colour | Pink means playing, but also stem OFF, MAKE and MIDI learn | OFF is hatched; pink is for playing and queued |
| F9 | 2 | Pads | A playing pad loses its clip colour; a silent clip plays in full pink | Keep the band; a silent pad stays hatched |
| F10 | 2 | Scenes, stops | The running scene is not marked; no STOP ALL that leaves the clock running | Mark it; STOP ALL under the scenes |
| F11 | 2 | Folded, 8 tracks | Six tracks cut names to "Rolli..." and "Chord..." | Four tracks, two-line names, page button |
| F12 | 2 | Touch | On phones, stops are 26 high, M / S / A 24 to 28, crossfader 26 to 32 (Android's guide is 48) | 44 for faders and crossfader, 32 to 40 for the rest |
| F13 | 2 | STEMS | The page tabs move to the top right or the bottom | Same place on every page |
| F14 | 2 | Clip panel | Twelve equal cells; two called TEMPO, two BEATS; SET is a value and a tab | Groups: PLAY, TEMPO, FILE. AS SET for the value |
| F15 | 2 | Stem groups | A track's group is a number; the names are at the bottom | Name on the button, picked from a list |
| F16 | 2 | Mixer | No level per track (known), and no master volume although the set stores one | Meter in the fader; MASTER in the bar or SET |
| F17 | 2 | MIDI on | The tags cover the pad's name | Tag in the top corner |
| F18 | 3 | News line | "grid: running at 48000 Hz" is for a developer | Say what changed, or nothing |
| F19 | 3 | Type | Labels are 8 to 9 px at arm's length | 10 at least, names 12 |

## Notes for the steps that are left

Written before steps 1 to 3 were built; the code is right where they differ.

### Step 4: Undo and unsaved work (decision 67, branch `design/4-undo`)

 The hard step: think before you write.
A. UNDO / REDO around Ui::edit.
- Keep the set as it was before each successful edit (session::Set copies are small: audio is by path; cap the history at 50). Coalesce a drag: edits with the same `what` on the same clip within about a second, or while the same mouse button is held, are one step. Background edits the app makes by itself (tempo found, a song's render put on a clip, stems made, MIDI map if it goes through edit) are not steps of their own: fold their result into the history so that undoing a person's edit does not lose or resurrect them wrongly (e.g. an import then the found tempo: one UNDO takes back the import, REDO brings the clip back with its tempo or finds it again). Say in the decision what you chose.
- Undo adopts the old set with Perform::editSet, never setSet: the audio goes on. An edit may not renumber clips. Danger: the old set has clip A at index 5, since cleared; the pad was freed and freeClip gave 5 to a new clip B which now plays or is queued. Undo must not make B's playing track sound or show A. Handle it: a clip that comes back into an index that a playing or queued track holds with other content must be given a free index (remap the cells of the restored set, and the MIDI/clip references by index) — or that track's playing clip is stopped at its line; choose the first if possible. Read Perform::editSet, freeClip and Launcher::updateSet/adopt to see what is really unsafe.
- Live values are not in the history: the mixer's faders, crossfader, master, stem faders, tempo stay where they are now. Ui::edit starts from perform_.liveSet(); an undo must put the present live values into the set it restores (stem faders for clips that exist in both). A new track that comes back takes its own from the set.
- History is emptied by loadSet, restore, openSet, a new set. Undo with nothing to undo: button dimmed.
- UNDO and REDO buttons: mockups have them in the panel's title line (Desk: right end; FlatEdit: UNDO REDO CLIP SET; Fold: UNDO and the other tab). Put them in the panel's title line now where the panel shows; keep the CLIP / SET tabs. Ctrl/Cmd+Z, Ctrl/Cmd+Shift+Z and Ctrl+Y on the desk, not while a text field is active. The news line says "undid: <what>" in plain words.
B. Unsaved work.
- Ui::unsaved(): something SAVE would write differs from the file: edits, undo/redo back to the saved point counts as saved, moved faders count as changed (compare the serialised set, not every frame: at most about once a second, or by a revision counter plus fader values). The starter set untouched is not unsaved.
- Mark: pink UNSAVED chip beside the set's name in the panel's SET title (FoldSet.png).
- OPEN with unsaved work asks first, inside the window in the panel's place, as FoldSet.png: 'Save "NAME" before opening another?', "N changes are not saved. The music stops when a set opens.", SAVE, THEN OPEN / OPEN WITHOUT SAVING / CANCEL. SAVE that fails or is cancelled does not open. On Android OPEN and SAVE dialogs answer later (filePicked): the save-then-open chain must work there too.
- Quit on Windows and Mac: the same question with SAVE AND QUIT / QUIT WITHOUT SAVING / CANCEL, drawn by the shared UI. Shell API: Ui::askQuit() returns true when it may close at once, else shows the question; Ui::quitAnswered() (or a callback) tells the shell to close. Windows WM_CLOSE (and WM_QUERYENDSESSION: autosave, do not block a shutdown); Mac applicationShouldTerminate returning NSTerminateLater + replyToApplicationShouldTerminate, or cancel now and terminate later: pick the one that keeps the run loop drawing (NSTerminateLater runs a modal run loop mode in which a timer in the default mode does not fire: read main_mac.mm for how frames are driven). Closing the window with the red button must go the same way.
- Autosave on Windows and Mac as Android does it (read app/platform/android's shell for when and where: the autosave file, restore at start, when it is removed). On the desk: every 30 s while unsaved, and on quit without a clean save after a crash the next start restores it. After a clean SAVE or QUIT WITHOUT SAVING the autosave must not come back at the next start. Write to a temp file and rename.
- CLEAR stays immediate (undo covers it); the news line says "cleared NAME: UNDO brings it back".
Tests: undo/redo of import, clear, colour/loop, grid resize, stem groups; undo with the clip playing; undo with ANOTHER clip playing in the reused index; undo while queued; faders do not jump; history cleared on open; unsaved after edit, not after undo to the saved point, after a fader move, not after save; the open question's three answers, with a chooser that answers at once and one that answers later; askQuit's three answers; autosave written and restored.

### Step 5: Phone, playing (decision 68, branch `design/5-phone`)

 Mockups Main.png and FlatEq.png (843x543), Fold.png (475x694). This is the step Matt tries on his real Fold: get it exact.
"Phone layout" = the window is not wider than the desk limit of the bar (1060); do not key it on the platform.
- The clip panel (and its title line) shows only with EDIT, CUE or MIDI on, or while a question (OPEN/quit, step 4) is open. Playing, that room goes to the grid and the mixer: 5 scenes unfolded at 843x543, 6 folded at 475x694 for an 8-scene set (a 4-scene set fills the room with taller pads, up to the present limit). The news line: the mockup has none while playing; an ERROR must still be seen: show it over the bottom edge (or in the OUT cell's place) for as long as error() is set, without moving the layout. UNSAVED must be findable: the SET tab has it.
- Mixer band: page tabs in ONE place on every page. Unfolded: a 2x2 block in the scene column beside the two mixer rows (MIX EQ / FX STEMS). Folded: a row of four across the full width above the faders. The crossfader row has CURVE at its left (scene column) and the crossfader takes the rest. Left labels as mocked (folded: VOL).
- Sizes: faders and crossfader 44 high, page tabs and M / S / side 36 to 40, stops 32 to 36, track heads 30 to 36; pads get the rest and never less than 40.
- MIX page: volume, then M S side. PAN moves to the EQ page on phones: EQ columns, then FILTER and PAN side by side under them (drag cells / faders with name over value, as mocked "FILT OFF" "PAN C"). Pan keeps its MIDI target and box: on the page it is drawn on only. MIDI pick of a control on another page keeps working as today. On the desk nothing of the mixer moves in this step.
- FX pages keep their two pages (repeat; delay and reverb with TIME) in the same two rows. Green marks: step 7 does them for the desk AND the phones: leave them.
- STEMS page on phones: only make sure the tabs are in the same place and everything fits; step 6 rebuilds it.
- Folded (width <= 700): 4 tracks at a time (never more; fewer tracks: all of them, wider). Unfolded shows up to 8.
- Pad names on two lines when one line is too short (twoLines exists in ui.cpp for the stems strips; use it, broken at a space), body size kept; the second line (beats) is dropped when the name takes two lines or the pad is low. Beside a beats-left block the name has less width: still no overlap.
- Scene names in the folded column: the triangle above the name (Fold.png), cut to fit.
- STOP ALL reads "ALL" when the column is narrow.
- Small landscape (height under 480, e.g. 694x475 and 800x380) must still work: nothing overlaps or leaves the window.
Tests: scenes and tracks shown at both sizes; the panel is absent when playing and there with EDIT; touch sizes (assert the minimum heights); PAN box invalid on MIX and valid on EQ on the phone, works by mouse, finger, menu, MIDI; tabs' boxes equal on all pages; error visible; two-line names do not leave the pad.

### Step 6: EDIT and STEMS keep the crossfader (decision 69, branch `design/6-edit`)

 Mockups FlatEdit, FlatStems, FoldEdit, FoldSet, Desk.
- The crossfader row (CURVE + crossfader) keeps its exact place on every page and with EDIT, STEMS, CUE, MIDI and SET, at every size: same box, same MIDI/finger. Only the group editor (whole window) is excepted.
- EDIT on phones: the grid gives up scenes (3 shown), then title line (name, seconds, beats | UNDO REDO CLIP SET; folded: UNDO and the other tab), the wave, the clip panel, the crossfader.
- The clip panel is three groups with a label at the left: PLAY (MODE, QUANTIZE, LEGATO, LOOP, GAIN), TEMPO (FREE SPEED STRETCH as one choice of three, FILE BPM, /2, x2, FIND, WARP), FILE (REPLACE or IMPORT, TRIM, CLEAR), and ZOOM - + with the wave unfolded. Desk: one row (Desk.png); WAVE there opens the wave in the mixer's place. Look at what the present panel offers and lose NOTHING: every control of today's clipPanel must still be reachable (SONG notes, STEMS / group buttons, tempo by hand, typed import path on builds with no file dialog). List old -> new in your report. If something has no place in the mockup, give it one in the right group.
- FREE / SPEED / STRETCH replaces the SYNC button's cycle; syncBox() users in tests move to the three boxes.
- QUANTIZE says AS SET (not SET) when the clip follows the set.
- Wave: tapping IN or OUT picks that edge and the arrow keys step it (and two small step buttons appear next to the picked edge if there is room; on a phone there are no arrow keys, so there the step buttons are NEEDED: plan.md says to keep the old button where the new way is awkward: do so and say it). Drag on the wave scrolls when zoomed in (not on an edge or a marker), double-tap shows ALL. On touch a drag starting within about 22 px of an edge takes the edge.
- STEMS page: tabs in their place, strips with names on top (two lines), tall faders, GROUPS button at the left under the tabs, the cuts row, then the crossfader; it takes scenes from the grid as FlatStems.png (3 scenes). A stem that is OFF is hatched (step 2). MIDI targets and fingers as before.
Tests: the crossfader's box is the same on all pages and with EDIT/CUE/MIDI/SET at the three sizes, and it moves by mouse and by second finger in each; every old control reachable; the three-way tempo choice; arrows, drag-scroll, double-tap; nothing overlaps.

### Step 7: Desktop mixer on one page (decision 71, branch `design/7-desk`)

 Mockup Desk.png; marks also Main/FlatEq/Fold.
- Desk (wider than 1060) with enough height: no mixer pages. Rows with labels in the scene column: VOLUME (one fader), EQ (three columns), FILTER / PAN (two), DELAY / REVERB (two), then REPEAT and STEMS buttons in the scene column beside M S side, then the crossfader row. REPEAT opens the beat repeat pads in place of these rows, STEMS the stems page there; pressed again they close. The delay's TIME must stay reachable: it has no place in the mockup; put it where it is natural (e.g. right-click menu is not enough on its own; a small cell with the DELAY fader, or on the REPEAT view) and say so.
- When the window is too short for all rows with at least 4 scenes (or all, if fewer) of 34 px pads, it falls back to pages, as the phone's.
- setMixPage and the MIDI pick of a control must do the right thing with no pages: everything drawn is pickable at once. Page boxes invalid when there are no tabs.
- 8 tracks at 1280 is the reference; 16 and 32 tracks page as now.
- Green marks, all sizes: a small green square on the EQ tab when any track's EQ, filter (or pan, where it is on that page) is not at rest, on the FX tab when any send or repeat is; on a track's head "EQ" and/or "FX" in green at the right, for that track. Rest = EQ full up, filter 0, pan centre, sends 0, no repeat held. The head's name gives way to the marks. Muted / soloed heads keep their look; the green text must be readable on a green solo head (use inverse there).
- Clip panel on the desk: one row under the title line as Desk.png, with WAVE opening the wave in the mixer rows' place while the crossfader stays (if step 6 has not done all of it).
- EDIT on the desk: in Desk.png a right click or a press picks the pad, and there is no EDIT button. Keep EDIT in the bar.
Tests: every control's box valid at once on 1280x800 with 8 tracks, no overlap, nothing outside; fallback at 1280x600; marks appear and go; second finger, menu, MIDI on each control; REPEAT and STEMS open and close.

### Step 8: Stem groups by name; words and type (decision 72, branch `design/8-words`)

 Mockup States.png lower left.
- Group editor: a track's group button shows "4 PERCUSSION v" and opens a list of the eight groups by name plus REST; a press picks. The list stays in the window, closes on outside press / Escape / second press. The old drag over rows to give several tracks a group: keep it if it does not fight the list; else say what replaced it. Names are still edited (the names' fields stay, or in the list). NOTE: another branch (phase5/stem-groups) will add SONG'S STEMS / PICK TRACKS to this screen later: keep groupsEditor's structure so that it merges easily; do not build that.
- News line (F18): it says what changed, in plain words, or nothing. Go through every note(...) and every host message that reaches lastNews(): developer text such as "grid: running at 48000 Hz" stays in the log (SET panel) but not in the news line. Errors stay and are plain. Examples: "Drums muted", "opened First Set", "imported Pad Swell: 4 beats at 120 BPM". No prefix codes ("mix:", "grid:").
- Type (F19): no text under 10 px (at scale 1), names 12 or more where the box allows. tiny() and its users; check that nothing is cut worse than before at the three sizes, folded above all.
Tests: list opens, picks by mouse, stays inside at the three sizes; news line for ten common actions; a test that the smallest font size used in a frame is >= 10 (walk what draws text, or make tiny() the one floor and test it).
