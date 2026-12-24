// MIDI in without a controller: bytes to messages, the queue, what a message is learned as, how a mapped knob and button
// behave, and the map in the set's file (docs/DECISIONS.md, 47).
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include "json.h"
#include "midi.h"
#include "session.h"

using namespace tp::session;

namespace {

int failures = 0;
void check(bool ok, const std::string& what) {
  std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
  if (!ok) failures++;
}
bool close(double a, double b, double by = 0.005) { return std::abs(a - b) <= by; }

std::vector<MidiMessage> parse(MidiParser& p, const std::vector<int>& bytes) {
  std::vector<MidiMessage> out;
  MidiMessage m;
  for (int b : bytes)
    if (p.feed((uint8_t)b, &m)) out.push_back(m);
  return out;
}

MidiMessage msg(int status, int a, int b) { return MidiMessage{(uint8_t)status, (uint8_t)a, (uint8_t)b}; }

// One mapped control and the fader or button behind it.
struct Rig {
  MidiMapper mapper;
  double fader = 0.5;
  std::vector<MidiAction> last;
  explicit Rig(const MidiBinding& b) { mapper.follow({b}); }
  void send(const MidiMessage& m) {
    last.clear();
    mapper.handle(m, [this](const MidiBinding&) { return fader; }, &last);
    for (const MidiAction& a : last)
      if (a.kind == MidiAction::Kind::Value) fader = a.value;
  }
  void knob(int v) { send(msg(0xb0, 21, v)); }
};

MidiBinding knobOn(MidiTarget t, MidiMode mode = MidiMode::Pickup) {
  MidiBinding b;
  check(midiLearn(msg(0xb0, 21, 3), t, 0, 0, &b), std::string("a controller is learned for ") + midiTargetName(t));
  b.mode = mode;
  return b;
}

}  // namespace

int main() {
  {
    MidiParser p;
    auto m = parse(p, {0x90, 60, 100, 62, 0, 0xb3, 7});
    check(m.size() == 2 && m[1].status == 0x90 && m[1].data1 == 62 && m[1].data2 == 0, "running status");
    m = parse(p, {0xf8, 99});
    check(m.size() == 1 && m[0].status == 0xb3 && m[0].data1 == 7 && m[0].data2 == 99, "a message split in two, with a clock tick inside");
    m = parse(p, {0xf0, 1, 2, 3, 0xf7, 5, 6, 0xc1, 9, 0x80, 60, 0});
    check(m.size() == 2 && m[0].status == 0xc1 && m[1].status == 0x80, "system exclusive is skipped, and what follows it is not");
  }
  {
    MidiQueue q;
    for (int i = 0; i < 5000; i++) q.push(msg(0xb0, 1, i & 127));
    q.push(msg(0x80, 60, 0));
    MidiMessage m, end;
    int n = 0;
    while (q.pop(&m)) end = m, n++;
    check(n < 1100 && end.status == 0x80, "a queue full of knob movements still has room for a lift");
  }
  {
    MidiBinding b;
    check(!midiLearn(msg(0x80, 60, 64), MidiTarget::Pad, 0, 0, &b) && !midiLearn(msg(0x90, 60, 0), MidiTarget::Pad, 0, 0, &b), "a lift is not learned");
    check(!midiLearn(msg(0xb0, 20, 0), MidiTarget::Pad, 0, 0, &b), "nor a controller at rest, for a button");
    check(!midiLearn(msg(0xb0, 123, 0), MidiTarget::Volume, 0, 0, &b), "nor \"all notes off\"");
    check(!midiLearn(msg(0xe0, 0, 64), MidiTarget::Pad, 0, 0, &b), "nor a bend for a pad");
    check(midiLearn(msg(0x99, 36, 90), MidiTarget::Pad, 2, 3, &b) && b.track == 2 && b.index == 3 && midiSourceText(b) == "C1 ch 10", "a note is learned for a pad: " + midiSourceText(b));
    check(midiNextMode(b) == MidiMode::Hold, "which has one way of being pressed");
    check(midiLearn(msg(0x90, 1, 1), MidiTarget::Mute, 1, 5, &b) && b.mode == MidiMode::Toggle && b.index == 0 && midiNextMode(b) == MidiMode::Hold, "a mute toggles, or holds");
    int seen = 0;
    b = knobOn(MidiTarget::Volume);
    for (int i = 0; i < 7; i++) b.mode = midiNextMode(b), seen |= 1 << (int)b.mode;
    check(seen == 127, "a controller on a fader can have every mode");
    check(midiLearn(msg(0x90, 1, 1), MidiTarget::Low, 1, 0, &b) && midiNextMode(b) == MidiMode::Toggle, "a note on a fader is a button");
  }
  {
    Rig r(knobOn(MidiTarget::Volume));
    r.fader = 0.8;
    r.knob(0);
    r.knob(40);
    check(r.fader == 0.8, "pickup: a knob that has not met the fader does not move it");
    r.knob(110);   // past it in one step
    check(close(r.fader, 110 / 127.0), "and once it has gone past it does");
    r.knob(10);
    check(close(r.fader, 10 / 127.0), "however fast it goes from there");
    r.fader = 0.5;   // a finger moved it
    r.knob(12);
    check(r.fader == 0.5, "a fader that was moved by something else has to be met again");
    r.knob(63);
    check(close(r.fader, 63 / 127.0), "from the first message near it");
    r.fader = 0.5 + 0.02;   // it settled in a notch
    r.knob(70);
    check(close(r.fader, 70 / 127.0), "a notch does not lose the knob");
  }
  {
    MidiBinding b = knobOn(MidiTarget::Filter);
    b.low = 0.8;
    b.high = 0.2;
    Rig r(b);
    r.fader = 1.0;
    r.knob(0);
    check(close(r.fader, 0.8), "a range: a fader outside it is met at its end, " + std::to_string(r.fader));
    r.knob(127);
    check(close(r.fader, 0.2), "and a range the other way round turns the knob round");
  }
  {
    Rig j(knobOn(MidiTarget::Pan, MidiMode::Jump));
    j.knob(127);
    check(j.fader == 1.0, "jump goes there at once");
    const int up[3] = {1, 65, 1}, down[3] = {127, 63, 65};
    for (int i = 0; i < 3; i++) {
      Rig r(knobOn(MidiTarget::Pan, (MidiMode)((int)MidiMode::Rel1 + i)));
      r.knob(up[i]);
      check(close(r.fader, 0.5 + 1 / 127.0, 1e-9), "an encoder's step up");
      r.knob(down[i]);
      r.knob(down[i]);
      check(close(r.fader, 0.5 - 1 / 127.0, 1e-9), "and two down");
    }
  }
  {
    MidiBinding b;
    midiLearn(msg(0x90, 40, 100), MidiTarget::Low, 0, 0, &b);
    Rig r(b);
    r.fader = 0.9;
    r.send(msg(0x90, 40, 1));
    check(r.fader == 0.0, "a note on an EQ band takes it out while it is held");
    r.send(msg(0x90, 40, 0));
    check(r.fader == 0.9, "and puts it back where it was");
    r.send(msg(0x90, 40, 1));
    r.last.clear();
    r.mapper.letGo(&r.last);
    check(r.last.size() == 1 && r.last[0].value == 0.9, "also when the controller goes away");
    b.target = MidiTarget::Reverb;
    b.mode = MidiMode::Toggle;
    Rig t(b);
    t.fader = 0.2;
    t.send(msg(0x90, 40, 1));
    t.send(msg(0x80, 40, 0));
    check(t.fader == 1.0, "a toggle on a send throws it all in");
    t.send(msg(0x90, 40, 1));
    check(t.fader == 0.2, "until the next press");
  }
  {
    Rig r(knobOn(MidiTarget::Volume));
    r.fader = 0.5;
    r.knob(64);
    r.mapper.forgetKnobs();
    r.knob(126);
    check(close(r.fader, 64 / 127.0), "a knob that was turned unseen does not take its fader along");
  }
  {
    MidiBinding b;
    midiLearn(msg(0x90, 40, 100), MidiTarget::Volume, 0, 0, &b);
    b.mode = MidiMode::Toggle;
    Rig r(b);
    r.fader = 0.88;
    r.send(msg(0x90, 40, 1));
    r.fader = 0.4;   // a finger brings it back
    r.send(msg(0x90, 40, 1));
    check(r.fader == 0.0, "a toggle whose fader was moved cuts it again, and does not jump to the old place");
    b.low = 0.1;
    r.mapper.follow({b});
    r.send(msg(0x90, 40, 1));
    check(r.fader == 0.4, "and brings it back also when its range was changed meanwhile");
    MidiBinding e = knobOn(MidiTarget::Volume, MidiMode::Rel1);
    e.high = 0.5;
    Rig out(e);
    out.fader = 0.9;
    out.knob(1);
    check(out.fader == 0.9, "an encoder does not pull in a fader that is outside its range");
    out.knob(127);
    check(close(out.fader, 0.9 - 1 / 127.0, 1e-9), "but brings it in step by step");
  }
  {
    MidiBinding b;
    midiLearn(msg(0xb0, 21, 127), MidiTarget::Stop, 0, 0, &b);
    Rig r(b);
    r.knob(20);
    check(r.last.empty(), "a controller on a button: nothing below half");
    r.knob(80);
    check(r.last.size() == 1 && r.last[0].kind == MidiAction::Kind::Down, "down once it is past it");
    r.knob(127);
    check(r.last.empty(), "and only once");
    r.knob(0);
    check(r.last.size() == 1 && r.last[0].kind == MidiAction::Kind::Up, "and up again");
    r.send(msg(0xb1, 21, 127));
    check(r.last.empty(), "another channel is another control");
  }
  {
    // Learning a second knob does not make the first meet its fader again.
    const MidiBinding a = knobOn(MidiTarget::Volume);
    Rig r(a);
    r.fader = 0.5;
    r.knob(64);
    MidiBinding b;
    midiLearn(msg(0xb0, 22, 1), MidiTarget::Pan, 0, 0, &b);
    r.mapper.follow({a, b});
    r.knob(100);
    check(close(r.fader, 100 / 127.0), "a knob keeps its fader when the map grows");
  }
  {
    Set set = starterSet();
    MidiBinding b;
    midiLearn(msg(0x99, 36, 90), MidiTarget::Pad, 1, 2, &b);
    set.midi.push_back(b);
    midiLearn(msg(0xe3, 0, 64), MidiTarget::Crossfader, 0, 0, &b);
    b.low = 1.0;
    b.high = 0.25;
    set.midi.push_back(b);
    midiLearn(msg(0xb0, 9, 64), MidiTarget::Repeat, 3, 2, &b);
    set.midi.push_back(b);
    Set back;
    std::string why;
    const std::string text = toJson(set);
    check(fromJson(text, &back, &why) && back.midi == set.midi, "the map goes through the set's file: " + why);

    tp::json::Value v = midiToJson(set.midi);
    v.array.push_back(v.array[0]);                                                // the same control twice
    v.array.push_back(v.array[1]);
    v.array.back().set("target", tp::json::Value::of(std::string("teleport")));   // from a newer version
    v.array.push_back(v.array[2]);
    v.array.back().set("track", tp::json::Value::of(900));
    v.array.push_back(tp::json::Value::of(4));
    check(midiFromJson(v) == set.midi, "what cannot be understood is left out, and the rest is kept");

    set.midi[0].number = 200;
    check(!set.valid(&why), "a set with a binding that is none is refused");

    std::error_code ec;
    const std::string path = (std::filesystem::temp_directory_path(ec) / "tp-test-map.tpmidi").string();
    std::vector<MidiBinding> map;
    check(saveMidiMap(back.midi, path, &why) && loadMidiMap(path, &map, &why) && map == back.midi, "a controller's own file: " + why);
    check(writeFileWhole(path, text, &why) && !loadMidiMap(path, &map, &why), "a set is not a controller map: " + why);
    std::filesystem::remove(path, ec);
  }
  // ---- the stem faders (decision 62): by track and group id
  {
    std::vector<MidiBinding> map;
    int number = 20;
    for (MidiTarget t : {MidiTarget::StemLevel, MidiTarget::StemLowCut, MidiTarget::StemHighCut}) {
      MidiBinding b;
      check(midiLearn(msg(0xb0, number++, 64), t, 2, 8, &b) && b.track == 2 && b.index == 8 && b.mode == MidiMode::Pickup,
            std::string("a knob learns ") + midiTargetName(t));
      map.push_back(b);
    }
    check(midiFromJson(midiToJson(map)) == map, "and is written and read back");
    MidiBinding rest;
    check(midiLearn(msg(0xb0, 30, 64), MidiTarget::StemLevel, 0, 0, &rest), "REST too");
    MidiBinding none = rest;
    none.index = 9;
    check(!none.valid(), "there is no group 9");
    tp::json::Value v = midiToJson(map);
    v.array[1].set("target", tp::json::Value::of(std::string("stemFormant")));
    check(midiFromJson(v).size() == 2, "a target from a newer version is left out");
    MidiBinding key;
    check(midiLearn(msg(0x90, 40, 100), MidiTarget::StemLevel, 0, 1, &key) && key.mode == MidiMode::Hold, "a key cuts a stem");
    Rig r(key);
    r.fader = 0.8;
    r.send(msg(0x90, 40, 100));
    check(r.fader == 0.0, "to off");
  }
  std::printf("%s\n", failures == 0 ? "PASS" : "FAIL");
  return failures == 0 ? 0 : 1;
}
