# The Android input spike (what to do on the Fold)

**Branch:** `phase0/android-input-spike` (throwaway — not for merge). **Build:** the rolling test APK, same fixed URL:

```
https://github.com/matthettich/thunder-perform-/releases/download/android-test/thunder-perform-test.apk
```

`BUILD.txt` beside it names the branch and commit it holds, so check it says `phase0/android-input-spike` before
installing. The header of the app reads `INPUT SPIKE`.

![The spike screen, rendered offscreen on Linux](images/spike-input.png)

*Rendered by `thunder_perform_shot` with `TP_INPUT_SPIKE=ON`; on the Fold the platform line reads `android` and the raw
log fills in as fingers land.*

## Why

Phase 1's grid is a two-thumb instrument on a phone, and it will need clip names. Dear ImGui's Android backend
(`backends/imgui_impl_android.cpp`, v1.91.9b) does two things that decide whether the planned grid can exist:

- **It folds every touch into one mouse pointer.** Each motion event becomes `io.AddMousePosEvent` plus
  `io.AddMouseButtonEvent(0, …)`, using only the pointer index the event's *action* names. There is no multi-touch.
- **It has no IME path.** Only raw key events are forwarded; nothing calls `showSoftInput` or consumes an
  `InputConnection`, so there is no way for the system keyboard to type into an `InputText`.

The spike measures the practical consequences rather than the source.

## What to do

1. **Two thumbs at once.** Put a thumb on PAD A and, without lifting it, a second on PAD B. Watch:
   - both pads amber ("HELD") at the same time, or only one?
   - `PAD A/B presses` counts, and the raw log: does Android report `POINTER_DOWN pointers=2 id=…`?
   - the line `motion events with more than one pointer` — that is the raw count, before ImGui.
2. **Hold and drag.** Keep a thumb on one pad and slide with the other across the fader. Does the fader move while the
   pad stays held? Lift the pad: does the fader keep moving (a stuck drag) or snap back?
3. **Tap the fader directly, with one finger.** It should drag normally; this is the baseline.
4. **Type.** Tap the text field, then type on the on-screen keyboard if one appears. If none appears, press
   **ask Android for the soft keyboard** and try again. Note `io.WantTextInput` and the character count.
5. **Repeat 1 and 4 folded and unfolded**, and after pressing Home and coming back.

## How to read the result

| Result | What it means for phase 1 |
|---|---|
| Two pads both HELD, two pointer ids in the raw log, both press counters moving | ImGui's single-pointer view is enough for two simultaneous *presses* (each action re-points the pointer). The grid can use it, with care about drags. |
| Only one pad at a time, or a second finger cancels the first | The grid needs its own input layer before phase 1: parse `AMotionEvent` ourselves and feed ImGui's `io.AddMousePosEvent`/`AddMouseButtonEvent` with the pointer we choose, or draw the grid outside ImGui's widget system. |
| Fader drags while a pad is held, and stops cleanly on release | Drives can overlap: acceptable for launch-plus-fader. |
| A drag sticks after the pad is released, or the fader jumps when the second finger lands | ImGui's one-pointer model must be shimmed (a pointer arbiter) before any drag-based control, which is most of phase 1. |
| Keyboard appears and text arrives | Text entry is possible; find out what produced it (it would mean the backend changed or the ROM supplies something). |
| No keyboard on tap, the request button logs `spike: asking for the soft keyboard`, and nothing appears | No IME without Java: phase 1 either ships without naming/search on the phone, adds a minimal Kotlin activity for text and the file picker, or defers both. |

## Reporting it

A photo or screenshot of the screen while two thumbs are down, plus the raw log lines, is enough — the raw log is the
part that says whether Android or ImGui dropped the second finger. Then update `docs/DECISIONS.md` with the answer and
delete this branch.

## Build note

The screen is behind `TP_INPUT_SPIKE` (`app/CMakeLists.txt`, and forced on in the Android CMake on this branch). The
desktop build ignores it, except that `thunder_perform_shot` renders it when the option is on.
