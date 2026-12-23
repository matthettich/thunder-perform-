// The phase 1 set model: defaults, the grid, the .tpset round trip, the errors that must be refused, and the
// crossfader laws. No device, no window (plan section 0: tests next to the code they cover).
#include <clocale>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <string>

#include "json.h"
#include "session.h"

namespace {

int failures = 0;

void check(bool ok, const std::string& what) {
  std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
  if (!ok) failures++;
}

bool near(double a, double b, double eps = 1e-9) { return std::fabs(a - b) <= eps; }

// Where two strings first differ, for a test that says they must not be equal: the JSON is long, and the byte is the
// useful part of a failure.
std::string firstDifference(const std::string& a, const std::string& b) {
  size_t i = 0;
  while (i < a.size() && i < b.size() && a[i] == b[i]) i++;
  if (i == a.size() && i == b.size()) return std::string();
  const size_t from = i > 24 ? i - 24 : 0;
  return " (byte " + std::to_string(i) + ": \"" + a.substr(from, 48) + "\" vs \"" + b.substr(from, 48) + "\")";
}

}  // namespace

int main() {
  using namespace tp::session;
  namespace json = tp::json;   // the parser is the set file's, and the tests below read it directly

  // ---- defaults
  {
    Set s;
    s.reset();
    check(s.trackCount() == 8 && s.sceneCount() == 8, "a new set is the plan's 8 x 8");
    check((int)s.cells.size() == 64, "the grid has one cell per track and scene");
    check(s.tracks[0].name == "Track 1" && s.scenes[7].name == "Scene 8", "tracks and scenes are named");
    check(s.quantize == Quantize::Bar1, "the default launch quantization is one bar");
    check(near(s.bpm, 120.0), "the default tempo is 120");
    std::string why;
    check(s.valid(&why), "a new set is valid" + (why.empty() ? std::string() : ": " + why));
  }

  // ---- clips, stop slots and per-clip settings
  Set set;
  set.reset();
  set.bpm = 131.0;
  set.quantize = Quantize::Bar2;
  set.name = "A \"quoted\" name\nwith a second line \\ and a tab\t";
  Clip a;
  a.name = "Loop A";
  a.audio = "media/loop a.wav";
  a.frames = 96000;
  a.rate = 48000;
  a.quantize = Quantize::Quarter;
  a.mode = LaunchMode::Toggle;
  a.legato = true;
  const int ca = set.addClip(2, 3, a);
  check(ca == 0, "addClip returns the clip's index");
  check(set.clipAt(2, 3) == 0 && set.cell(2, 3).kind == CellKind::Clip, "the clip is in its slot");
  set.setStopCell(4, 5);
  check(set.cell(4, 5).kind == CellKind::Stop, "a stop slot is a stop slot");

  {
    Clip b = a;
    b.name = "Loop B";
    b.quantize = Quantize::Inherit;
    b.legato = false;
    b.loop = false;
    check(set.addClip(7, 7, b) == 1, "a second clip");
  }

  check(set.effectiveQuantize(0) == Quantize::Quarter, "a clip's own quantize wins");
  check(set.effectiveQuantize(1) == Quantize::Bar2, "an inheriting clip uses the set's");
  check(set.effectiveQuantize(99) == Quantize::Bar2, "a missing clip falls back to the set");
  check(set.clip(0)->lengthFrames(48000) == 96000, "a 48 kHz clip at 48 kHz keeps its frames");
  check(set.clip(0)->lengthFrames(44100) == 88200, "a rate conversion scales the length");

  // ---- the .tpset round trip
  const std::string text = toJson(set);
  check(text.find("thunder-perform-set") != std::string::npos, "the file names its format");
  Set back;
  std::string error;
  check(fromJson(text, &back, &error), "the set reads back" + (error.empty() ? std::string() : ": " + error));
  check(back.name == set.name, "the name survives (quotes, backslash, newline, tab)");
  check(near(back.bpm, 131.0), "the tempo survives");
  check(back.quantize == Quantize::Bar2, "the quantize survives");
  check(back.clips.size() == 2, "both clips survive");
  check(back.clips[0].audio == "media/loop a.wav", "the clip's file survives");
  check(back.clips[0].frames == 96000 && back.clips[0].rate == 48000, "the clip's length and rate survive");
  check(back.clips[0].quantize == Quantize::Quarter && back.clips[0].mode == LaunchMode::Toggle &&
            back.clips[0].legato,
        "the clip's launch settings survive");
  check(back.clips[1].quantize == Quantize::Inherit, "an inheriting clip stays inheriting");
  check(back.clipAt(2, 3) == 0, "the clip is back in its slot");
  check(back.cell(4, 5).kind == CellKind::Stop, "the stop slot survives");
  check(back.cell(0, 0).kind == CellKind::Empty, "an empty slot stays empty");
  check(back.clips[0].loop && !back.clips[1].loop,
        "a clip's loop flag survives both ways (on by default, off when set)");

  // ---- a clip made from a Thunder Plus song
  {
    for (const char* key : {"\"song\"", "\"songKey\"", "\"songNotes\""})
      check(toJson(set).find(key) == std::string::npos, std::string("an audio clip writes no ") + key);
    Set s = set;
    s.clips[0].song = "media/tune.thunder";
    s.clips[0].songKey = "0123456789abcdef0123456789abcdef";
    s.clips[0].songNotes = {"Pad 01 is silent.", "A \"quoted\" note."};
    Set r;
    check(fromJson(toJson(s), &r, &error), "a song clip reads back " + error);
    check(r.clips[0].fromSong() && !r.clips[1].fromSong(), "only the song clip is from a song");
    check(r.clips[0].song == s.clips[0].song && r.clips[0].songKey == s.clips[0].songKey &&
              r.clips[0].songNotes == s.clips[0].songNotes,
          "the song, its key and its notes survive");
    check(toJson(r) == toJson(s), "and are written back the same");

    std::string wide(399, 'a');
    for (int i = 0; i < 5; i++) wide += "\xc3\xa9";   // the 400th byte is the first of a two-byte letter
    s.clips[0].songNotes.assign(300, wide);
    check(fromJson(toJson(s), &r, &error), "long notes read " + error);
    check(r.clips[0].songNotes.size() == 256, "at most 256 notes are kept");
    check(r.clips[0].songNotes[0] == std::string(399, 'a'), "each cut to 400 bytes, on a whole character");
  }

  // ---- a set written before the loop flag existed loads as a loop (decision 23: no migration needed)
  {
    Set old;
    check(fromJson(R"({"tracks":[{}],"scenes":[{}],"clips":[{"frames":48000}],"cells":[[0]]})", &old, &error),
          "a set with no loop field loads" + (error.empty() ? std::string() : ": " + error));
    check(old.clips.size() == 1 && old.clips[0].loop, "and its clip loops: the field's default is on");
  }

  // ---- a file on disk, as the app will write it
  const std::string path = "test-session.tpset";
  check(saveSet(set, path, &error), "saveSet writes a file" + (error.empty() ? std::string() : ": " + error));
  Set fromFile;
  check(loadSet(path, &fromFile, &error), "loadSet reads it" + (error.empty() ? std::string() : ": " + error));
  check(fromFile.cell(4, 5).kind == CellKind::Stop, "the file round trip keeps the grid");
  std::remove(path.c_str());

  // ---- load -> save is byte for byte what was written. A number the reader rounds a little differently is written
  // back as a different number, and the set drifts a digit on every load. The crossfader and the gain below are
  // deliberate: a person would set them, and where a `long double` is no wider than a double (MSVC) they are among
  // the values a digits-then-std::pow reader rounded to the neighbouring double — 0.03 came back as
  // 0.030000000000000002 and -59.9 as -59.900000000000006 — so this is what catches a return to that. Here, on a
  // machine with an 80-bit long double, every one of these already round-tripped, which is why the test is not the
  // only evidence (docs/DECISIONS.md 22).
  {
    Set s = set;
    s.bpm = 133.7;
    s.crossfader = 0.03;
    s.clips[0].gainDb = -59.9;
    s.clips[1].gainDb = 1.0 / 3.0;
    const std::string first = toJson(s);
    Set loaded;
    check(fromJson(first, &loaded, &error), "a set with awkward decimals loads" +
                                                 (error.empty() ? std::string() : ": " + error));
    const std::string second = toJson(loaded);
    check(second == first, "toJson after a load is byte for byte the toJson before it" + firstDifference(first, second));

    const std::string driftPath = "test-session-drift.tpset";
    Set fromDisk;
    const bool saved = saveSet(s, driftPath, &error);
    const bool read = saved && loadSet(driftPath, &fromDisk, &error);
    const std::string third = read ? toJson(fromDisk) : std::string();
    check(read && third == first,
          "and saveSet -> loadSet gives back the same bytes" +
              (read ? firstDifference(first, third) : ": " + error));
    std::remove(driftPath.c_str());
  }

  // ---- a set with nan or inf is never written: the file could not be read back
  {
    Set s = set;
    s.bpm = std::nan("");
    const std::string nanPath = "test-session-nan.tpset";
    std::remove(nanPath.c_str());
    check(!saveSet(s, nanPath, &error), "a set with a nan tempo is not written");
    check(error.find("tempo") != std::string::npos, "and the save says why: " + error);
    std::FILE* f = std::fopen(nanPath.c_str(), "rb");
    check(f == nullptr, "and no file is left behind");
    if (f) std::fclose(f);
  }
  {
    Set s = set;
    s.clips[0].gainDb = std::numeric_limits<double>::infinity();
    check(!saveSet(s, "test-session-nonfinite.tpset", &error), "a set with an infinite clip gain is not written");
    s.clips[0].gainDb = 0.0;
    s.crossfader = std::nan("");
    check(!saveSet(s, "test-session-nonfinite.tpset", &error), "a set with a nan crossfader is not written");
    s.crossfader = 0.0;
    check(saveSet(s, "test-session-nonfinite.tpset", &error), "the same set saves once its values are finite");
    std::remove("test-session-nonfinite.tpset");
  }
  // ---- and what it does write always reads back
  {
    Set s = set;
    const std::string finite = toJson(s);
    check(!finite.empty() && finite.find("nan") == std::string::npos && finite.find("inf") == std::string::npos,
          "a valid set's JSON holds no nan or inf");
  }
  // The writer refuses a set on its own, not only because saveSet checked first: toJson is callable by itself, and a
  // document no reader can parse is worse than no document (the session core's review, finding 3).
  {
    Set s = set;
    s.bpm = std::nan("");
    check(toJson(s).empty(), "toJson of a set with a nan tempo is empty, not \"bpm\":nan");
    s.bpm = 120.0;
    s.clips[0].gainDb = std::numeric_limits<double>::infinity();
    check(toJson(s).empty(), "toJson of a set with an infinite gain is empty too");
    s.clips[0].gainDb = 0.0;
    check(!toJson(s).empty(), "and the same set writes once its values are finite");
  }

  // ---- what must be refused
  {
    Set s;
    check(!fromJson("not json", &s, &error), "invalid JSON is refused");
    check(!fromJson("[]", &s, &error), "a non-object is refused");
    check(!fromJson("{\"format\":\"other\",\"version\":1}", &s, &error), "another app's file is refused");
    check(!fromJson("{\"format\":\"thunder-perform-set\",\"version\":2}", &s, &error),
          "a newer major version is refused");
    check(!fromJson("{\"tracks\":[],\"scenes\":[]}", &s, &error), "a set with no tracks is refused");
    check(!fromJson("{\"format\":\"thunder-perform-set\",\"version\":1,\"tracks\":[{}],\"scenes\":[{}],"
                    "\"cells\":[[3]]}",
                    &s, &error),
          "a grid cell that names a missing clip is refused, not silently emptied");
  }
  {
    Set s = set;
    s.setCell(6, 6, s.cell(2, 3));   // the same clip in two slots
    check(!s.valid(&error), "a clip in two slots is refused");
  }
  {
    Set s = set;
    s.clips[0].rate = 0;
    check(!s.valid(&error), "a clip with no rate is refused");
  }
  {
    Set s = set;
    s.quantize = Quantize::Inherit;
    check(!s.valid(&error), "a set that inherits its own quantize is refused");
  }
  {
    Set s = set;
    s.bpm = 0.0;
    check(!s.valid(&error), "a zero tempo is refused");
  }

  // ---- unknown fields are carried past, not refused
  {
    std::string withExtra = text;
    const size_t at = withExtra.find('{');
    withExtra.insert(at + 1, "\"fromTheFuture\":{\"x\":1},");
    Set s;
    check(fromJson(withExtra, &s, &error), "an unknown field does not stop the load");
  }

  // ---- a UTF-8 BOM: what a Windows editor writes, and no reason to refuse a person's set
  {
    const std::string withBom = std::string("\xEF\xBB\xBF") + text;
    Set s;
    check(fromJson(withBom, &s, &error),
          "a set with a UTF-8 BOM loads" + (error.empty() ? std::string() : ": " + error));
    check(s.cell(4, 5).kind == CellKind::Stop && near(s.bpm, 131.0), "and its grid and numbers survive");
    json::Value v;
    check(!json::parse(std::string("\xEF\xBB\xBF"), &v, &error),
          "a BOM with nothing after it is still a parse error");
  }

  // ---- the JSON layer is locale-independent: the decimal point is '.', whatever LC_NUMERIC says
  {
    json::Value v;
    const bool ok = json::parse("{\"n\":131.5}", &v, &error);
    check(ok && v.find("n") && near(v.find("n")->num(0.0), 131.5), "a decimal point parses as 131.5 in the C locale");

    // The same bytes with the process locale's decimal point a comma. strtod read that locale, so the number stopped
    // at the '.' and the set did not load; printf wrote '131,5', which nothing could read back.
    const char* comma = nullptr;
    for (const char* name : {"de_DE.UTF-8", "de_DE.utf8", "de_DE", "fr_FR.UTF-8", "fr_FR.utf8", "nl_NL.UTF-8",
                             "it_IT.UTF-8", "es_ES.UTF-8"}) {
      if (std::setlocale(LC_NUMERIC, name)) {
        comma = name;
        break;
      }
    }
    if (!comma) {
      check(true, "skipped the comma-locale half: no comma-decimal locale is installed on this machine");
    } else {
      const std::string where = std::string(" (LC_NUMERIC=") + comma + ")";
      json::Value w;
      const bool okInComma = json::parse("{\"n\":131.5}", &w, &error);
      check(okInComma && w.find("n") && near(w.find("n")->num(0.0), 131.5),
            "the same number is still 131.5 in a comma locale" + where +
                (error.empty() ? std::string() : ": " + error));
      Set s = set;
      s.bpm = 131.5;
      s.clips[0].gainDb = -3.5;
      const std::string written = toJson(s);
      check(written.find("131,5") == std::string::npos && written.find("-3,5") == std::string::npos,
            "the writer never puts a comma decimal point in the file" + where);
      Set back2;
      check(fromJson(written, &back2, &error) && near(back2.bpm, 131.5) && near(back2.clips[0].gainDb, -3.5),
            "a set written in a comma locale reads back" + where +
                (error.empty() ? std::string() : ": " + error));
      std::setlocale(LC_NUMERIC, "C");
    }
  }

  // ---- the number grammar the file uses, read off the bytes
  {
    json::Value v;
    check(json::parse("[1,-2.5e3,0.125,1e-3]", &v, &error) && v.array.size() == 4 &&
              near(v.array[0].num(0.0), 1.0) && near(v.array[1].num(0.0), -2500.0) &&
              near(v.array[2].num(0.0), 0.125) && near(v.array[3].num(0.0), 0.001),
          "integers, negatives, fractions and exponents all read");
    check(!json::parse("01", &v, &error), "a leading zero is refused");
    check(!json::parse("1.", &v, &error), "a point with no digits after it is refused");
    check(!json::parse("1e", &v, &error), "an exponent with no digits is refused");
    check(!json::parse("1e400", &v, &error), "a number that overflows a double is refused");
  }

  // ---- quantize names, as written
  {
    const Quantize all[] = {Quantize::None,  Quantize::Sixteenth, Quantize::Eighth, Quantize::Quarter,
                            Quantize::Half,  Quantize::Bar1,      Quantize::Bar2,  Quantize::Bar4,
                            Quantize::Bar8,  Quantize::Inherit};
    bool ok = true;
    for (Quantize q : all) {
      Quantize r = Quantize::Bar1;
      ok = ok && parseQuantize(quantizeName(q), &r) && r == q;
    }
    check(ok, "every quantize name parses back to itself");
    check(near(quantizeBeats(Quantize::Sixteenth), 0.25) && near(quantizeBeats(Quantize::Bar4), 16.0),
          "quantize is in quarter notes");
  }

  // ---- the crossfader laws
  {
    double a = 0.0, b = 0.0;
    crossfaderGains(0.0, CrossfaderCurve::ConstantPower, &a, &b);
    check(near(a, 1.0) && near(b, 0.0), "constant power: fully A at 0");
    crossfaderGains(1.0, CrossfaderCurve::ConstantPower, &a, &b);
    check(near(a, 0.0, 1e-12) && near(b, 1.0), "constant power: fully B at 1");
    crossfaderGains(0.5, CrossfaderCurve::ConstantPower, &a, &b);
    check(near(a, std::sqrt(0.5), 1e-9) && near(b, std::sqrt(0.5), 1e-9), "constant power: -3 dB in the middle");
    check(near(a * a + b * b, 1.0), "constant power: the squares sum to one");
    crossfaderGains(0.49, CrossfaderCurve::Sharp, &a, &b);
    check(near(a, 1.0) && near(b, 0.0), "sharp: A below the centre");
    crossfaderGains(0.5, CrossfaderCurve::Sharp, &a, &b);
    check(near(a, 0.0) && near(b, 1.0), "sharp: a hard cut at the centre");
    crossfaderGains(0.25, CrossfaderCurve::Smooth, &a, &b);
    check(a > b && near(a + b, 1.0), "smooth: an even blend");
  }

#if defined(__linux__)
  {   // a full disk: the save says so, and the set that was there still opens
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "tp_full_disk";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const std::string path = (dir / "a.tpset").string();
    std::string why;
    tp::session::Set set;
    set.reset(1, 1);
    set.name = "before";
    check(tp::session::saveSet(set, path, &why), "a set saves " + why);
    fs::create_symlink("/dev/full", path + ".saving");
    set.name = "after";
    check(!tp::session::saveSet(set, path, &why) && !why.empty(), "a save that does not fit says so: " + why);
    tp::session::Set back;
    check(tp::session::loadSet(path, &back, &why) && back.name == "before", "and the set that was there is still whole");
  }
#endif

  std::printf("\n%s (%d failures)\n", failures ? "FAILED" : "PASS", failures);
  return failures ? 1 : 0;
}
