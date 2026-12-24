// See songfile.h. The engine's own JSON reader and song loader do the reading, so the app and the render cannot
// disagree about what a file says.
#include "songfile.h"

#include <cmath>
#include <memory>
#include <new>

#include "pad_filler.h"
#include "rt/json.h"
#include "song/song.h"

namespace tp {
namespace {

bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

// The end (one past) of the JSON string that starts at s[i].
size_t stringEnd(std::string_view s, size_t i) {
  for (i++; i < s.size(); i++) {
    if (s[i] == '\\') i++;
    else if (s[i] == '"') return i + 1;
  }
  return s.size();
}

// The end of the object member whose value is being read from s[i]: the next comma or closing brace at this depth.
size_t memberEnd(std::string_view s, size_t i) {
  int depth = 0;
  while (i < s.size()) {
    const char c = s[i];
    if (c == '"') { i = stringEnd(s, i); continue; }
    if (c == '{' || c == '[') depth++;
    else if (c == '}' || c == ']') {
      if (depth == 0) return i;
      depth--;
    } else if (c == ',' && depth == 0) {
      return i;
    }
    i++;
  }
  return s.size();
}

// The song object without its top-level `presets` and `irs`: both hold audio, and with them a song can pass the
// engine's size limit. A render is handed the impulse responses on their own (render.cpp). `obj` must be valid JSON; nested members of the same name are left alone.
std::string withoutSamples(std::string_view obj) {
  std::string out = "{";
  size_t i = 1;
  while (i < obj.size()) {
    while (i < obj.size() && (isSpace(obj[i]) || obj[i] == ',')) i++;
    if (i >= obj.size() || obj[i] != '"') break;
    const size_t keyEnd = stringEnd(obj, i);
    const std::string_view key = obj.substr(i, keyEnd - i);
    const size_t end = memberEnd(obj, keyEnd);
    if (key != "\"presets\"" && key != "\"irs\"") {
      if (out.size() > 1) out += ',';
      out.append(obj.substr(i, end - i));
    }
    i = end;
  }
  out += '}';
  return out;
}

std::string titleOf(thunder::Json root) {
  const std::string_view song = root.obj("song").str("name");
  if (!song.empty()) return std::string(song);
  return std::string(root.str("title", root.str("name")));
}

int buildOf(thunder::Json root) {
  const double b = root.num("build", 0);
  return std::isfinite(b) && b > 0 && b < 1e9 ? static_cast<int>(b) : 0;
}

// Returns the problem, or nullptr when `out` was filled.
const char* parse(std::string_view bytes, SongFile* out) {
  thunder::JsonDoc doc;
  if (!doc.parse(bytes)) return "This file is damaged or is not a song file.";
  const thunder::Json root = doc.root();
  if (root.str("app") != "thunder-project") return "This is not a Thunder Plus project.";
  if (!root.obj("song").isObj()) return "This project has no song in it.";
  out->song = std::string(tpa::extractMember(bytes, "song"));
  if (root.obj("kit").isObj()) out->kit = std::string(tpa::extractMember(bytes, "kit"));
  out->name = titleOf(root);
  out->build = buildOf(root);
  out->renderSong = withoutSamples(out->song);
  auto song = std::make_unique<thunder::Song>();
  if (!song->load(out->renderSong.data(), out->renderSong.size(), nullptr)) return "The song could not be read.";
  out->bpm = song->bpm;
  out->lpb = song->lpb;
  return nullptr;
}

}  // namespace

bool readSong(std::string_view bytes, SongFile* out, std::string* error, size_t maxBytes) {
  *out = SongFile();
  const char* problem = nullptr;
  try {
    if (bytes.substr(0, 3) == "\xEF\xBB\xBF") bytes.remove_prefix(3);
    problem = bytes.size() > maxBytes ? "This file is too big to open." : parse(bytes, out);
  } catch (const std::bad_alloc&) {
    problem = "There is not enough memory to open this file.";
  } catch (...) {
    problem = "This file could not be read.";
  }
  if (!problem) return true;
  *out = SongFile();
  if (error) *error = problem;
  return false;
}

}  // namespace tp
