// The platform's MIDI input: every controller that is plugged in, now or later, into one queue (docs/DECISIONS.md, 47).
// midi_mac.mm is CoreMIDI, midi_win.cpp is WinMM, midi_android.cpp is AMidi with a little Java, and midi_none.cpp is for
// the Linux build, which is only for tests.
#ifndef TP_MIDI_IN_H
#define TP_MIDI_IN_H

#include <memory>
#include <string>
#include <vector>

#include "midi.h"

namespace tp {
namespace midi {

class Input {
 public:
  virtual ~Input() = default;   // closes every device; no callback runs after it returns

  // The window's thread, once a frame: notices what was plugged in or taken out where the platform does not say so itself
  // (at most a look a second). Never blocks for long.
  virtual void poll() {}
  // The open devices' names, for the window to show. The window's thread.
  virtual std::vector<std::string> devices() const = 0;
  // Goes up when a device came or went. The window lets go of held pads then.
  virtual unsigned generation() const = 0;

  // The next message, from any device. The window's thread.
  bool read(session::MidiMessage* out) { return queue_.pop(out); }

 protected:
  session::MidiQueue queue_;
};

// Opens all of them. Null where the platform has no MIDI. `platform` is what the platform needs: the android_app* on
// Android, null elsewhere.
std::unique_ptr<Input> openInput(void* platform = nullptr);

}  // namespace midi
}  // namespace tp
#endif
