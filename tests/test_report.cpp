// The `--selftest` report the shells print and write (docs/CORE-BRIDGE.md): one line of JSON with the tone's numbers
// and, when something went wrong, the engine's own message. CI parses that file, so the error text has to be escaped
// and a failed write has to be reported (code review findings #4 and #13).
#include <cstdio>
#include <string>

#include "host.h"

namespace {

int failures = 0;

void check(bool ok, const std::string& what) {
  std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
  if (!ok) failures++;
}

}  // namespace

int main() {
  // ---- the error text is escaped, and reads back the same
  {
    tp::HostCore::ToneResult r;
    r.ok = false;
    r.rms = 0.25;
    r.peak = 0.5;
    r.silenceRms = 0.0;
    r.frames = 48000;
    r.sampleRate = 48000;
    r.error = "the engine refused the command: {\"t\":\"play\"} — a \"quoted\" reason\nwith a newline and a \\ slash";

    const std::string json = tp::toneJson(r);
    check(json.find("\"ok\":false") != std::string::npos, "the report carries the result");
    check(json.find("\"rms\":0.250000") != std::string::npos && json.find("\"sr\":48000") != std::string::npos,
          "and the numbers");
    // The engine's text arrives as pure JSON text, so the line parses with the host's own reader.
    check(json.find('\n') == std::string::npos, "a newline in the error cannot break the line");
    check(tp::jsonString(json, "error") == r.error, "the error survives the round trip intact");
    check(json.find("\"sr\":48000") != std::string::npos && json.find("\"frames\":48000") != std::string::npos,
          "the other fields are unchanged by the escaping");
  }
  {
    // The empty error is still a valid (empty) field: the pass path.
    tp::HostCore::ToneResult r;
    r.ok = true;
    const std::string json = tp::toneJson(r);
    check(json.find("\"error\":\"\"") != std::string::npos, "a passing report has an empty error, not junk");
  }

  // ---- the report file: written, or the failure reported
  {
    const std::string path = "test-report-out.json";
    const std::string text = "{\"ok\":true}\n";
    std::remove(path.c_str());
    check(tp::writeReport(path, text), "writeReport writes a file it can open");

    FILE* f = std::fopen(path.c_str(), "rb");
    std::string back;
    if (f) {
      char b[256];
      const size_t n = std::fread(b, 1, sizeof b, f);
      back.assign(b, n);
      std::fclose(f);
    }
    check(back == text, "and the file holds exactly what was asked for");
    std::remove(path.c_str());

    check(!tp::writeReport("no-such-directory/report.json", text), "a path that cannot be opened is a failure, not silence");
    check(tp::writeReport("", text), "no report asked for is not a failure");
  }

  std::printf("\n%s (%d failures)\n", failures ? "FAILED" : "PASS", failures);
  return failures ? 1 : 0;
}
