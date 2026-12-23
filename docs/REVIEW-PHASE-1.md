# Phase 1 review

22 December 2026. The code of the launcher, the performance layer, the host, touch and the set file, read by a reviewer who
had not written it, with a program to prove each finding. All eleven were real; all are fixed. Every one that can run on a
desktop has a test that failed before (`test_launcher`, `test_ui`, `test_session`).

| # | What a person would have met | Fix |
|---|---|---|
| 1 | The first pad pressed after STOP did nothing; one queued while stopped was dropped by PLAY | The old grid's queue is cleared before new presses are taken, and what waited for PLAY is its first beat |
| 2 | On the phone, IMPORT and OPEN would have hung the app | The picker's answer is taken on a later frame (decision 29) |
| 3 | On the phone, leaving the app lost everything since the last SAVE | The performance outlives the window, and a pause autosaves (decision 44) |
| 4 | After a new set's first SAVE, imports were silent | The engine's folder moves with the set (`Perform::moveTo`) |
| 5 | A new set's first SAVE stopped the music | It is an edit now, not a new set |
| 6 | A gate pad tapped twice quickly stuck on | A stop that a press replaced is still owed when that press is called off |
| 7 | A pad held while CUE or EDIT was switched on stuck on | The lift belongs to the finger, not to the grid's mode |
| 8 | Two pads held on one track: lifting the first took the second's launch away | A release names its clip |
| 9 | A save on a full disk said it had worked, and had destroyed the set | Written beside, checked, then renamed (decision 45) |
| 10 | A one-shot shorter than an audio block showed as playing for ever | Ends inside the block it began in are looked for |
| 11 | A data race: the audio thread read the window's copy of the set | It reads the published view only |

A twelfth, small: two edits within one audio block could leak a copy of the set. There is room for both now.

**Still to be done by a person:** the grid under real fingers on the Fold, IMPORT and OPEN there (2 and 3 compile but have
only been reasoned through), and the cue on a real interface.
