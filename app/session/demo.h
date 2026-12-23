// The sound of the set the app opens with: loops made here, so that a first press is heard (decision 48).
// Twelve of a bar at 120 BPM, and a row for trying things out: 90, 140 and 174 BPM, and a drummer who does not keep time.
#ifndef TP_SESSION_DEMO_H
#define TP_SESSION_DEMO_H

#include <string>

#include "session.h"

namespace tp {
namespace session {

// Is this the starter set as it comes, with no sound on any pad?
bool isSilentStarter(const Set& set);
// Writes the loops into `folder` (made if it is not there; a loop that is there already is left alone) and puts them on the
// starter set's pads. False, with the set as it was, when one cannot be written.
bool addDemoSounds(Set* set, const std::string& folder, std::string* error = nullptr);

}  // namespace session
}  // namespace tp
#endif
