#include "midi.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

#include "json.h"
#include "session.h"

namespace tp {
namespace session {

namespace {

constexpr int kNoteOff = 0x80, kNoteOn = 0x90, kControl = 0xb0, kBend = 0xe0;
constexpr int kChannelMode = 120;   // controllers from here on are "all notes off" and the like
constexpr double kMeet = 0.02;      // a knob this near a fader has met it: a little over two of its 127 steps
constexpr double kKeep = 0.035;     // a fader this near to where its knob left it was not moved by anything else (it may
                                    // have settled in a notch: the filter's off is 0.03 to either side)

const char* const kTargetNames[(int)MidiTarget::Count] = {
    "pad", "scene", "stop", "volume", "pan", "mute", "solo", "low", "mid", "high", "filter", "delay", "reverb", "repeat",
    "crossfader", "play", "tap", "nudgeDown", "nudgeUp", "cue",
    "stemLevel", "stemLowCut", "stemHighCut", "master", "stopAll"};
const char* const kSourceNames[3] = {"note", "cc", "bend"};
const char* const kModeNames[7] = {"pickup", "jump", "rel1", "rel2", "rel3", "hold", "toggle"};

bool isButtonMode(MidiMode m) { return m == MidiMode::Hold || m == MidiMode::Toggle; }
bool isRelative(MidiMode m) { return m == MidiMode::Rel1 || m == MidiMode::Rel2 || m == MidiMode::Rel3; }

// The buttons that stay on by themselves, so that both ways of pressing them make sense.
bool latches(MidiTarget t) {
  return t == MidiTarget::Mute || t == MidiTarget::Solo || t == MidiTarget::Repeat || t == MidiTarget::Cue;
}

// Where a button takes a fader: an EQ band and a volume go out, everything else comes all the way in.
double buttonValue(const MidiBinding& b) {
  const bool cut = b.target == MidiTarget::Low || b.target == MidiTarget::Mid || b.target == MidiTarget::High ||
                   b.target == MidiTarget::Volume || b.target == MidiTarget::Master || b.target == MidiTarget::StemLevel || b.target == MidiTarget::StemHighCut;
  return cut ? b.low : b.high;
}

int relativeSteps(MidiMode mode, int v) {
  switch (mode) {
    case MidiMode::Rel1: return v < 64 ? v : v - 128;
    case MidiMode::Rel2: return v - 64;
    case MidiMode::Rel3: return v < 64 ? v : 64 - v;
    default: return 0;
  }
}

double clamp01(double v) { return v < 0.0 ? 0.0 : v > 1.0 ? 1.0 : v; }

template <typename E>
bool named(const std::string& text, const char* const* names, int count, E* out) {
  for (int i = 0; i < count; i++)
    if (text == names[i]) {
      *out = (E)i;
      return true;
    }
  return false;
}

}  // namespace

bool MidiParser::feed(uint8_t byte, MidiMessage* out) {
  if (byte >= 0xf8) return false;   // clock and the like may come in the middle of a message
  if (byte >= 0x80) {
    status_ = byte < 0xf0 ? byte : 0;
    have_ = 0;
    return false;
  }
  if (!status_) return false;
  const int kind = status_ & 0xf0;
  const bool two = kind != 0xc0 && kind != 0xd0;
  if (two && have_ == 0) {
    first_ = byte;
    have_ = 1;
    return false;
  }
  have_ = 0;
  *out = two ? MidiMessage{status_, first_, byte} : MidiMessage{status_, byte, 0};
  return true;
}

void MidiQueue::push(const MidiMessage& m) {
  const std::lock_guard<std::mutex> hold(lock_);
  const bool button = m.kind() == kNoteOn || m.kind() == kNoteOff;
  if (count_ >= (button ? kSize : kSize - 256)) return;
  ring_[(head_ + count_) % kSize] = m;
  count_++;
}

bool MidiQueue::pop(MidiMessage* out) {
  const std::lock_guard<std::mutex> hold(lock_);
  if (!count_) return false;
  *out = ring_[head_];
  head_ = (head_ + 1) % kSize;
  count_--;
  return true;
}

void MidiQueue::clear() {
  const std::lock_guard<std::mutex> hold(lock_);
  count_ = 0;
}

const char* midiTargetName(MidiTarget t) { return (int)t >= 0 && t < MidiTarget::Count ? kTargetNames[(int)t] : "?"; }
const char* midiModeName(MidiMode m) { return kModeNames[(int)m]; }

bool midiTargetIsFader(MidiTarget t) {
  switch (t) {
    case MidiTarget::Volume: case MidiTarget::Pan: case MidiTarget::Low: case MidiTarget::Mid: case MidiTarget::High:
    case MidiTarget::Filter: case MidiTarget::Delay: case MidiTarget::Reverb: case MidiTarget::Crossfader:
    case MidiTarget::StemLevel: case MidiTarget::StemLowCut: case MidiTarget::StemHighCut: case MidiTarget::Master: return true;
    default: return false;
  }
}

bool midiTargetHasTrack(MidiTarget t) {
  switch (t) {
    case MidiTarget::Scene: case MidiTarget::Crossfader: case MidiTarget::Play: case MidiTarget::Tap:
    case MidiTarget::NudgeDown: case MidiTarget::NudgeUp: case MidiTarget::Cue: case MidiTarget::Master:
    case MidiTarget::StopAll: return false;
    default: return true;
  }
}

namespace {
bool isStemTarget(MidiTarget t) { return t == MidiTarget::StemLevel || t == MidiTarget::StemLowCut || t == MidiTarget::StemHighCut; }
}  // namespace

bool midiTargetHasIndex(MidiTarget t) {
  return t == MidiTarget::Pad || t == MidiTarget::Scene || t == MidiTarget::Repeat || isStemTarget(t);
}

bool MidiBinding::valid() const {
  if ((int)target < 0 || target >= MidiTarget::Count || channel < 0 || channel > 15 || number < 0 || number > 127) return false;
  if (track < 0 || track >= kMaxTracks || (!midiTargetHasTrack(target) && track != 0)) return false;
  const int indexes = target == MidiTarget::Repeat ? 4 : isStemTarget(target) ? kStemIds
                      : midiTargetHasIndex(target)   ? kMaxScenes
                                                     : 1;
  if (index < 0 || index >= indexes) return false;
  if (!(low >= 0.0 && low <= 1.0 && high >= 0.0 && high <= 1.0)) return false;   // a NaN is not
  if (source == MidiSource::Control && number >= kChannelMode) return false;
  if (!midiTargetIsFader(target)) return source != MidiSource::Bend && isButtonMode(mode) && (mode == MidiMode::Hold || latches(target));
  if (source == MidiSource::Note) return isButtonMode(mode);
  if (source == MidiSource::Bend) return mode == MidiMode::Pickup || mode == MidiMode::Jump;
  return true;
}

bool midiLearn(const MidiMessage& m, MidiTarget target, int track, int index, MidiBinding* out) {
  MidiBinding b;
  b.target = target;
  b.track = midiTargetHasTrack(target) ? track : 0;
  b.index = midiTargetHasIndex(target) ? index : 0;
  b.channel = m.channel();
  b.number = m.data1;
  const bool fader = midiTargetIsFader(target);
  if (m.kind() == kNoteOn && m.data2 > 0) {
    b.source = MidiSource::Note;
    b.mode = MidiMode::Hold;
  } else if (m.kind() == kControl && (fader || m.data2 >= 64)) {
    b.source = MidiSource::Control;
    b.mode = fader ? MidiMode::Pickup : MidiMode::Hold;
  } else if (m.kind() == kBend && fader) {
    b.source = MidiSource::Bend;
    b.number = 0;
    b.mode = MidiMode::Pickup;
  } else {
    return false;
  }
  if (target == MidiTarget::Mute || target == MidiTarget::Solo || target == MidiTarget::Cue) b.mode = MidiMode::Toggle;
  if (!b.valid()) return false;
  *out = b;
  return true;
}

MidiMode midiNextMode(const MidiBinding& b) {
  MidiBinding next = b;
  for (int i = 1; i <= 7; i++) {
    next.mode = (MidiMode)(((int)b.mode + i) % 7);
    if (next.valid()) return next.mode;
  }
  return b.mode;
}

std::string midiSourceText(const MidiBinding& b) {
  static const char* const kNotes[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
  char text[48];
  if (b.source == MidiSource::Note)
    std::snprintf(text, sizeof text, "%s%d ch %d", kNotes[b.number % 12], b.number / 12 - 2, b.channel + 1);
  else if (b.source == MidiSource::Control)
    std::snprintf(text, sizeof text, "CC %d ch %d", b.number, b.channel + 1);
  else
    std::snprintf(text, sizeof text, "BEND ch %d", b.channel + 1);
  return text;
}

void MidiMapper::follow(const std::vector<MidiBinding>& map) {
  if (map == map_) return;
  // What stays in the map keeps what it remembers: learning one knob must not make the others meet their faders again, and
  // a fader that a button holds can still be let go after its mode or range was changed.
  std::vector<State> state(map.size());
  for (size_t i = 0; i < map.size(); i++)
    for (size_t j = 0; j < map_.size(); j++)
      if (map[i].sameTarget(map_[j]) && map[i].source == map_[j].source && map[i].channel == map_[j].channel &&
          map[i].number == map_[j].number) {
        state[i] = state_[j];
        if (map[i] != map_[j]) state[i].knob = state[i].left = -1.0;   // the same knob is another place now
        break;
      }
  map_ = map;
  state_ = std::move(state);
}

void MidiMapper::forgetKnobs() {
  for (State& s : state_) s.knob = s.left = -1.0;
}

void MidiMapper::letGo(std::vector<MidiAction>* out) {
  for (size_t i = 0; i < map_.size(); i++) {
    State& s = state_[i];
    if (!s.down) continue;
    s.down = false;
    const MidiBinding& b = map_[i];
    if (!midiTargetIsFader(b.target)) {
      out->push_back({MidiAction::Kind::Up, b, 0.0});
    } else if (b.mode == MidiMode::Hold && s.before >= 0.0) {
      out->push_back({MidiAction::Kind::Value, b, s.before});
      s.before = -1.0;
    }
  }
}

void MidiMapper::handle(const MidiMessage& m, const Now& now, std::vector<MidiAction>* out) {
  const int kind = m.kind();
  if (kind != kNoteOn && kind != kNoteOff && kind != kControl && kind != kBend) return;
  const MidiSource source = kind == kControl ? MidiSource::Control : kind == kBend ? MidiSource::Bend : MidiSource::Note;
  for (size_t i = 0; i < map_.size(); i++) {
    const MidiBinding& b = map_[i];
    if (b.source != source || b.channel != m.channel() || (source != MidiSource::Bend && b.number != m.data1)) continue;
    State& s = state_[i];
    const bool fader = midiTargetIsFader(b.target);

    if (isButtonMode(b.mode)) {
      const bool down = source == MidiSource::Note ? kind == kNoteOn && m.data2 > 0 : m.data2 >= 64;
      if (!down && !s.down) continue;                             // a lift of what was not down
      if (down && s.down && source == MidiSource::Control) continue;   // a pedal on its way, not another press
      if (!fader) {
        if (down && s.down) out->push_back({MidiAction::Kind::Up, b, 0.0});   // its lift was lost
        s.down = down;
        out->push_back({down ? MidiAction::Kind::Down : MidiAction::Kind::Up, b, 0.0});
        continue;
      }
      const bool again = down && s.down;
      s.down = down;
      if (again && b.mode == MidiMode::Hold) continue;   // there already
      if (!down && b.mode == MidiMode::Toggle) continue;
      const double at = now(b);
      if (at < 0.0) continue;
      if (std::abs(at - s.put) > kKeep) s.before = -1.0;   // something else has moved it since: it is not held any more
      if (s.before >= 0.0) {   // back to where it was
        out->push_back({MidiAction::Kind::Value, b, s.before});
        s.before = -1.0;
      } else if (down) {
        s.before = at;
        s.put = buttonValue(b);
        out->push_back({MidiAction::Kind::Value, b, s.put});
      }
      continue;
    }

    const double at = now(b);
    if (at < 0.0) continue;
    const double bottom = std::min(b.low, b.high), top = std::max(b.low, b.high);
    if (isRelative(b.mode)) {
      const double way = b.high < b.low ? -1.0 : 1.0;
      // A fader outside the range comes in step by step, not at a jump.
      const double to = std::min(std::max(top, at), std::max(std::min(bottom, at), at + way * (double)relativeSteps(b.mode, m.data2) / 127.0));
      out->push_back({MidiAction::Kind::Value, b, to});
      continue;
    }
    const double knob = source == MidiSource::Bend ? (double)((m.data2 << 7) | m.data1) / 16383.0 : (double)m.data2 / 127.0;
    const double to = clamp01(b.low + knob * (b.high - b.low));
    bool has = b.mode == MidiMode::Jump || (s.left >= 0.0 && std::abs(at - s.left) <= kKeep);
    if (!has) {
      // A fader outside the knob's part of its way is met at that part's end.
      const double meet = std::min(top, std::max(bottom, at));
      const double from = s.knob < 0.0 ? to : b.low + s.knob * (b.high - b.low);
      has = std::abs(to - meet) <= kMeet || (from - meet) * (to - meet) < 0.0;
    }
    s.knob = knob;
    s.left = has ? to : -1.0;
    if (has) out->push_back({MidiAction::Kind::Value, b, to});
  }
}

json::Value midiToJson(const std::vector<MidiBinding>& map) {
  json::Value list = json::Value::arrayOf();
  for (const MidiBinding& b : map) {
    json::Value o = json::Value::objectOf();
    o.set("target", json::Value::of(std::string(midiTargetName(b.target))));
    if (midiTargetHasTrack(b.target)) o.set("track", json::Value::of(b.track));
    if (midiTargetHasIndex(b.target)) o.set("index", json::Value::of(b.index));
    o.set("source", json::Value::of(std::string(kSourceNames[(int)b.source])));
    o.set("channel", json::Value::of(b.channel + 1));   // as people count them
    if (b.source != MidiSource::Bend) o.set("number", json::Value::of(b.number));
    o.set("mode", json::Value::of(std::string(midiModeName(b.mode))));
    if (b.low != 0.0) o.set("low", json::Value::of(b.low));
    if (b.high != 1.0) o.set("high", json::Value::of(b.high));
    list.array.push_back(std::move(o));
  }
  return list;
}

std::vector<MidiBinding> midiFromJson(const json::Value& value) {
  std::vector<MidiBinding> map;
  if (!value.isArray()) return map;
  const auto whole = [](const json::Value* v, int fallback) {   // -1, which no field takes, for what is not a small number
    const double n = v ? v->num(-1.0) : (double)fallback;
    return n >= 0.0 && n <= 1e6 ? (int)n : -1;
  };
  for (const json::Value& o : value.array) {
    if (map.size() >= kMaxMidiBindings) break;
    if (!o.isObject()) continue;
    const auto text = [&o](const char* key) { const json::Value* v = o.find(key); return v ? v->text("") : std::string(); };
    MidiBinding b;
    if (!named(text("target"), kTargetNames, (int)MidiTarget::Count, &b.target)) continue;
    if (!named(text("source"), kSourceNames, 3, &b.source) || !named(text("mode"), kModeNames, 7, &b.mode)) continue;
    b.track = whole(o.find("track"), 0);
    b.index = whole(o.find("index"), 0);
    b.channel = whole(o.find("channel"), 1) - 1;
    b.number = whole(o.find("number"), 0);
    if (const json::Value* v = o.find("low")) b.low = v->num(0.0);
    if (const json::Value* v = o.find("high")) b.high = v->num(1.0);
    if (!b.valid()) continue;
    if (std::none_of(map.begin(), map.end(), [&](const MidiBinding& x) { return x.sameTarget(b); })) map.push_back(b);
  }
  return map;
}

bool saveMidiMap(const std::vector<MidiBinding>& map, const std::string& path, std::string* error) {
  json::Value root = json::Value::objectOf();
  root.set("format", json::Value::of(std::string("tpmidi")));
  root.set("version", json::Value::of(1));
  root.set("midi", midiToJson(map));
  return writeFileWhole(path, json::write(root, 1), error);
}

bool loadMidiMap(const std::string& path, std::vector<MidiBinding>* out, std::string* error) {
  const auto bad = [error](const std::string& why) {
    if (error) *error = why;
    return false;
  };
  std::ifstream in(path, std::ios::binary);
  if (!in) return bad("could not open " + path);
  std::stringstream text;
  text << in.rdbuf();
  json::Value root;
  std::string why;
  if (!json::parse(text.str(), &root, &why)) return bad(why);
  const json::Value* format = root.find("format");
  const json::Value* midi = root.find("midi");
  if (!format || format->text("") != "tpmidi" || !midi) return bad("not a controller map");
  *out = midiFromJson(*midi);
  return true;
}

}  // namespace session
}  // namespace tp
