// A small song with the STEM effect in it, built as text (decision 63): kick and snare on tracks 1 and 2 (group 1,
// 'DRUMS'), a bass on track 3 (group 2), a lead on track 4 that plays into the bus on track 5 (group 3 there, with a
// compressor after it), a tick on track 6 in no group but for a STEM that is switched off, and a master compressor.
#pragma once

#include <string>

namespace stemsong {

inline std::string phrase(int inst, int key, int offset) {
  std::string out = "[";
  for (int i = 0; i < 16; i++) {
    out += i ? "," : "";
    if (i % 4 == offset)
      out += "[" + std::to_string(key) + ",-1,-1,-1,-1," + std::to_string(inst) + ",-1,-1,-1,-1,-1,-1]";
    else
      out += "[-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1]";
  }
  return out + "]";
}

inline std::string stem(int group, bool on = true) {
  return R"({"type":"stem","on":)" + std::string(on ? "true" : "false") + R"(,"grp":)" + std::to_string(group) +
         R"(,"lvl":204,"lc":0,"hc":255,"link":0})";
}
inline const char* comp() { return R"({"type":"comp","on":true,"thr":-36,"ratio":8,"atk":1,"rel":200})"; }

// The eight slots of each of the first six tracks: `a` on tracks 1 and 2, `b` on 3, `bus` on 5, `spare` on 6.
inline std::string effects(int a = 1, int b = 2, int bus = 3, bool spare = false) {
  const std::string empty = "[]";
  return "[[" + stem(a) + "],[" + stem(a) + "],[" + stem(b) + "]," + empty + ",[" + stem(bus) + "," + comp() + "],[" +
         stem(4, spare) + "]]";
}

// `tfx` as effects() writes it; `names`: the stemNm member's value, "" for none.
inline std::string project(const std::string& tfx = effects(), const std::string& names = R"(["DRUMS","","","","","","",""])") {
  const char* const patch =
      R"({"format":"chains.patch","version":1,"modules":[{"id":"in","type":"trackIn","params":{"track":4,"pre":0}},)"
      R"({"id":"out","type":"chainOut","params":{"track":5,"level":1}}],"cables":[{"from":["in","out"],"to":["out","in"]},)"
      R"({"from":["in","outR"],"to":["out","inR"]}]})";
  std::string song = R"({"v":6,"bpm":120,"lpb":4,"song":[[0,1,2,3,-1,4]],"chains":[[[0,0]],[[1,0]],[[2,0]],[[3,0]],[[4,0]]],)"
                     R"("plen":[16,16,16,16,16],"phrases":[)" +
                     phrase(0, 48, 0) + "," + phrase(1, 60, 2) + "," + phrase(2, 36, 1) + "," + phrase(3, 72, 3) + "," +
                     phrase(4, 84, 0) +
                     R"(],"insts":[{"pad":0},{"pad":1},{"pad":2},{"pad":3},{"pad":4}],)"
                     R"("mix":[{},{},{},{},{"nm":"Synths"},{}],"chainOn":[false,false,false,true,true],"chainPatch":)" +
                     patch + R"(,"tfx":)" + tfx +
                     R"(,"mst":{"on":true,"comp":{"on":true,"thr":-30,"ratio":6,"atk":1,"rel":200}})" +
                     (names.empty() ? std::string() : R"(,"stemNm":)" + names) + "}";
  std::string kit = R"({"voices":[)";
  const char* const voices[5][2] = {{"Kick", "sine"}, {"Snare", "sine"}, {"Bass", "saw"}, {"Lead", "square"}, {"Tick", "sine"}};
  for (int i = 0; i < 5; i++)
    kit += std::string(i ? "," : "") + R"({"name":")" + voices[i][0] + R"(","len":300,"layers":[{"on":true,"type":")" +
           voices[i][1] + R"(","level":0.6,"dec":250}]})";
  return R"({"app":"thunder-project","v":1,"song":)" + song + R"(,"kit":)" + kit + "]}}";
}

}  // namespace stemsong
