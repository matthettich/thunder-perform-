# Two engine problems: what they are, and what I propose

**Built, 24 Dec 2026** (Matt's OK for all four): part 1 is `thunder-plus` PR #1000, part 2 is PR #999. See decision 59. What follows is the proposal as it was.

23 Dec 2026, read at engine `208d70a0`. Nothing here is built. Each has a step that cannot change Thunder Plus, and a step that
fixes Thunder Plus too and so needs Matt's OK. This app works around both today.

## 1. Held live notes stop one step early at the song's end

**What is heard.** A long bass, voice or acid note that should ring to the end of the song is let go one step before it
(a 16th at 4 lines a beat). In a looping clip that is a small dip just before the loop starts again.

**Why.** `native/core/src/render/render.cpp:162` lets go of the live voices at `seq_->time()` once the song is over. The
sequencer's time stops at the **start** of the last step, not its end. The page knows this: `walkSong` (index.html) counts the
end as the last step's start **plus its line**. The live host does the same thing as the render (`live_host.cpp`, `songEnded`).

**Who has it.** This app's rendered songs; Thunder Plus's native WAV export; and Thunder Plus's native apps when a song plays
once to its end.

**Proposal.**
- **1a, cannot change Thunder Plus.** A new field at the end of `thunder_render_opts`: `live_release_frame`. 0, or an older
  host, is today's behaviour. Otherwise held live voices are let go at that frame. This app passes the loop length it already
  measures, which is also right for swung and odd-length last steps. About 15 lines and a test.
- **1b, needs your OK.** The export and the live host let go at the end of the last step by themselves (its start plus its
  line). It changes the last 16th of songs that end on a held live note, towards what is written.

**I recommend 1a now, and 1b with the next batch of Thunder Plus native work.**

## 2. A kit with more than 16 voices is taken for "a kit slot per track"

**What is heard.** In a kit of more than 16 slots, a slot changed from One-shot to Held, or back, is treated as if it had not
been: a one-shot is cut when its note ends, or a held sound plays on.

**Why.** `native/android/app/src/main/cpp/pad_filler.cpp:94` and `:293` guess the "A kit slot per track" setting from the number
of voices, and with that setting on, which slots are held goes by position only (slot 08 and up). It is a setting of one
machine and not of the song, and kits of 17 to 128 slots are ordinary now (`ELECTRO` has 40).

**Who has it.** Thunder Plus's native desktop and Android apps: the pads they fill themselves, and the choke / held / release
of every pad the page sends them (`live_host.cpp`, `padTake`; `live_jni.cpp`, `nativePadTake`). Neither bundled song shows it,
because neither changes a slot's kind. This app avoids it by handing the filler one voice at a time.

**Proposal.**
- **2a, cannot change Thunder Plus.** `renderPads`, `renderOnePad` and `kitEntryOf` take the setting as an argument: *guess* (the
  default, as today), *on* or *off*. This app passes *off* and could drop its workaround.
- **2b, needs your OK.** The two shells stop guessing. They already receive the real setting with every song
  (`vars.vtrk`, read by `liveVarsVtrk`), so they keep the last one, pass it on, and fill the kit again when it changes. Before the
  first song arrives it counts as off, which is the page's default.

**I recommend 2a and 2b together,** since 2a alone fixes nothing anyone hears. It needs one test: a 20-slot kit with slot 09 set
to One-shot and slot 02 to Held, with the setting on and off.
