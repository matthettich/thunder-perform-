# Pull requests, phase 1

The agent that does this work can push branches but cannot open pull requests, comment or merge (decision 1). This is
the phase 1 half of that arrangement — the phase 0 half is [PR-PHASE-0.md](PR-PHASE-0.md) — so every branch can be
reviewed and merged without anyone reconstructing it from the log.

**Order.** Phase 0's branches first (engine submodule, app skeleton, CI, native UI, review fixes; see
[PR-PHASE-0.md](PR-PHASE-0.md)). Then:

| # | Branch | Based on | What it is |
|---|---|---|---|
| 1 | `phase1/session-core` | `phase0/review-fixes` | The set model and its `.tpset` file, the transport, the launch scheduler, and the thread contract across all three. Decisions 16–23. |
| 2 | `phase1/session-test-links` | `phase1/session-core` | Review finding 1: the session's tests link `tp_session`, not `tp_host`, so they no longer carry the engine. |
| 3 | `phase1/tap-reset` | `phase1/session-core` | Review finding 2: the tap-reset window is three seconds, written as seconds. |
| 4 | `phase1/tojson-guard` | `phase1/session-core` | Review finding 3: `toJson` refuses a set `valid()` refuses, instead of writing `"bpm":nan`. |
| 5 | `phase1/host-session` | `phase1/session-core` | The grid on the audio clock: `app/perform` (`tp_perform`), the host's `BlockSink`, the `PadOutput` seam for the engine's scheduled pad start, the clip-grid window and `session::starterSet()`. Decision 24. |

2, 3 and 4 are independent of each other and of 5, and merge in any order after 1. 5 touches
`tests/CMakeLists.txt` (adds a target), `app/session/session.{h,cpp}` (adds the starter set) and `app/session/
transport.cpp` does not change at all; 2–4 touch different parts of the same files, so the merges should be clean.
Where they do overlap, both sides are wanted — nothing is superseded.

**What to look at, branch by branch.**

- **1, the session core.** `app/session/launcher.cpp`'s `advance()` (does it allocate? it must not) and the press
  queue's single-producer rule; `app/session/transport.cpp`'s anchor arithmetic (a tempo change keeps the beat);
  `tests/test_session_threads` and the `tsan` CI job; decisions 18 and 23, which are the two places the plan left a
  timing question open.
- **2–4, the review findings.** One commit each; the diff is the whole argument.
- **5, the host wiring.** `app/perform/perform.cpp`'s `advanceBlock()` — the order (`now()`, then
  `transport.advance()`, then `launcher.advance()`) and the fact that the block's frame is the transport's;
  `PadOutput` being the only place an event becomes an engine call; the UI drawing the launcher's published state and
  never its own click; `session::starterSet()` having no audio in it, which is honest and temporary.

**Checks.** Every branch is green on its own base, on Linux with the null output: `ctest` 8/8 for 1–4 and 9/9 for 5
(which adds `tests/test_host_session`). The commands are in the pick-up note at the top of
[PROGRESS.md](PROGRESS.md). CI's three-platform job arrives with `phase0/ci`, so all of these branches have it; the
Android job is the first build of 5's Android CMake change (that file is compiled nowhere in the agent's workspace —
there is no NDK there).

**Not done here.** Nothing is audible yet: a launch is exact and drawn, and it reaches `NullPads`. Making a clip
sound needs the engine's scheduled pad start (decision 19), which is a PR into `thunder-plus/native` that the agent
cannot open or merge either, and clip import needs a file dialog or a path the UI can type into.
