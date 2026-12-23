// No MIDI: the Linux build, which is only for tests (midi_in.h).
#include "midi_in.h"

namespace tp {
namespace midi {

std::unique_ptr<Input> openInput(void* platform) {
  (void)platform;
  return nullptr;
}

}  // namespace midi
}  // namespace tp
