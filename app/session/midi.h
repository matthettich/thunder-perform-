// MIDI in, and what it moves: the bytes of a controller into messages, the messages into the queue the window reads, and
// the map from a controller's notes and knobs to the app's controls (docs/DECISIONS.md, 47). No device and no window: the
// platform's input is app/midi/midi_in.h, and the window (app/ui) does what a MidiAction says.
#ifndef TP_SESSION_MIDI_H
#define TP_SESSION_MIDI_H

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "stems.h"

namespace tp {
namespace json {
struct Value;
}
namespace session {

// One channel message, complete: status with its channel, and its data bytes (the second is 0 where there is none).
struct MidiMessage {
  uint8_t status = 0;
  uint8_t data1 = 0;
  uint8_t data2 = 0;
  int kind() const { return status & 0xf0; }
  int channel() const { return status & 0x0f; }
};

// A MIDI byte stream into messages: running status, messages split over packets, real-time bytes in the middle of one,
// and system exclusive skipped. One parser per device.
class MidiParser {
 public:
  bool feed(uint8_t byte, MidiMessage* out);   // true when `byte` finished a channel message
  void reset() { status_ = 0; have_ = 0; }

 private:
  uint8_t status_ = 0;   // the running status; 0: skip data until the next one
  uint8_t first_ = 0;
  int have_ = 0;
};

// From the platform's MIDI threads (any number) to the window's. Never the audio thread, so a lock is fine. A full queue
// drops the newest knob movement but always has room for a button, so a lift is not lost.
class MidiQueue {
 public:
  void push(const MidiMessage& m);
  bool pop(MidiMessage* out);
  void clear();

 private:
  static constexpr int kSize = 1024;
  std::mutex lock_;
  MidiMessage ring_[kSize];
  int head_ = 0, count_ = 0;
};

// What a controller can move. Track and Index say which one (Index: a pad's scene, a scene, a repeat's step).
enum class MidiTarget {
  Pad, Scene, Stop, Volume, Pan, Mute, Solo, Low, Mid, High, Filter, Delay, Reverb, Repeat, Crossfader,
  Play, Tap, NudgeDown, NudgeUp, Cue,
  // A stem group of the stem clip on a track (decision 62): `index` is the group's id, 0 REST.
  StemLevel, StemLowCut, StemHighCut,
  Master,   // the set's output (decision 64). An older build leaves its bindings out of a map.
  StopAll,  // every track's STOP at once (decision 66). Left out of a map by an older build too.
  Count
};
const char* midiTargetName(MidiTarget t);   // as in the file
bool midiTargetIsFader(MidiTarget t);       // a place between two ends, not a button
bool midiTargetHasTrack(MidiTarget t);
bool midiTargetHasIndex(MidiTarget t);

enum class MidiSource { Note, Control, Bend };

// How a control follows what it is given.
//   a knob on a fader:   Pickup  moves only once the knob has met the fader, so nothing jumps
//                        Jump    goes where the knob is
//                        Rel1..3 an endless encoder: down is 127 / 63 / 65 and up is 1 / 65 / 1
//   a button:            Hold    on while it is down        Toggle  on, and off with the next press
enum class MidiMode { Pickup, Jump, Rel1, Rel2, Rel3, Hold, Toggle };
const char* midiModeName(MidiMode m);

struct MidiBinding {
  MidiTarget target = MidiTarget::Pad;
  int track = 0;
  int index = 0;
  MidiSource source = MidiSource::Note;
  int channel = 0;   // 0 .. 15
  int number = 0;    // the note or the controller; 0 for a bend
  MidiMode mode = MidiMode::Hold;
  double low = 0.0, high = 1.0;   // the part of the fader's way that the knob covers; low above high turns it round

  bool sameTarget(const MidiBinding& o) const { return target == o.target && track == o.track && index == o.index; }
  bool operator==(const MidiBinding& o) const {
    return sameTarget(o) && source == o.source && channel == o.channel && number == o.number && mode == o.mode &&
           low == o.low && high == o.high;
  }
  bool operator!=(const MidiBinding& o) const { return !(*this == o); }
  bool valid() const;
};
constexpr size_t kMaxMidiBindings = 4096;

// The binding a message makes for a target, with the mode that is usually wanted. False when the message cannot be learned:
// a lift, a controller at rest given to a button, a channel mode message.
bool midiLearn(const MidiMessage& m, MidiTarget target, int track, int index, MidiBinding* out);
// The mode after `b.mode` among those that make sense for it.
MidiMode midiNextMode(const MidiBinding& b);
std::string midiSourceText(const MidiBinding& b);   // "CC 21 ch 1", "C3 ch 10"

// What to do about a message: a button went down or up, or a fader is to be at `value` (0 .. 1 of its way).
struct MidiAction {
  enum class Kind { Down, Up, Value };
  Kind kind = Kind::Value;
  MidiBinding binding;
  double value = 0.0;
};

// The map in use: which bindings a message belongs to, and what each remembers (is its button down, has its knob met the
// fader). The window's thread.
class MidiMapper {
 public:
  // Where a fader is now, 0 .. 1. A fader that is not there (its track is gone) answers below 0 and is left alone.
  using Now = std::function<double(const MidiBinding&)>;

  void follow(const std::vector<MidiBinding>& map);   // does nothing for the map it has
  void handle(const MidiMessage& m, const Now& now, std::vector<MidiAction>* out);
  // The knobs may have been turned unseen (the controller was not listened to): each has to meet its fader again.
  void forgetKnobs();
  void letGo(std::vector<MidiAction>* out);   // every button that is down comes up (the controller went away)

 private:
  struct State {
    bool down = false;
    double knob = -1.0;      // where the knob was, 0 .. 1; -1 not known
    double left = -1.0;      // where the fader was left by this knob; -1: it has not met it
    double before = -1.0;    // where the fader was when a button took it; -1: it has not got it
    double put = -1.0;       // and where the button put it
  };
  std::vector<MidiBinding> map_;
  std::vector<State> state_;
};

// The map as JSON, for the set and for a controller's own file.
json::Value midiToJson(const std::vector<MidiBinding>& map);
// What cannot be understood is left out: a map from a newer version still opens with the rest.
std::vector<MidiBinding> midiFromJson(const json::Value& value);
bool saveMidiMap(const std::vector<MidiBinding>& map, const std::string& path, std::string* error = nullptr);
bool loadMidiMap(const std::string& path, std::vector<MidiBinding>* out, std::string* error = nullptr);

}  // namespace session
}  // namespace tp
#endif
