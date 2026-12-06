// The Android input spike's screen: two pads and a text field, on a phone, to answer one question before phase 1's
// grid is built — can Dear ImGui's Android backend carry a two-thumb clip launcher, and can it take text at all?
//
// It is built only when TP_INPUT_SPIKE is set (app/CMakeLists.txt, the Android CMake). The shipping app never
// includes it; docs/SPIKE-INPUT.md says what to do on the Fold and what each answer means.
#ifndef TP_SPIKE_H
#define TP_SPIKE_H

#include <cstdint>

namespace tp {

class HostCore;

namespace spike {

// The Android shell's raw view of a motion event, recorded before ImGui translates it: the action, the pointer index
// the action names, how many fingers the event carried, and their ids. This is what tells a "the pad did not fire"
// apart from "ImGui never saw a second pointer".
void touchEvent(int action, int pointerIndex, int pointerCount, const int64_t* pointerIds);

// How the shell asks Android for the soft keyboard (ANativeActivity_showSoftInput). Optional: without it the screen
// still frames and logs; the button then says there is no probe.
using KeyboardProbe = void (*)();
void setKeyboardProbe(KeyboardProbe probe);

// One frame of the spike, on the app's own ImGui context (tp::ui::init has already run).
void frame(HostCore& host);

}  // namespace spike
}  // namespace tp
#endif
