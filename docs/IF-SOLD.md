# If sold: licensing

Thunder Perform must stay sellable. The rule is: **MIT, BSD, Apache-2.0 and similar permissive licences only**, with
two permitted exceptions — the LGPL chip cores (below), and Ableton Link, which Thunder Plus already uses and which is GPLv2+ (or Ableton's own
licence, free on application). Nothing GPL is built, linked or shipped here without a line in this file.

Do not use (the plan names them): aubio, Rubber Band, Essentia, QM-DSP, BTrack.

## What phase 0 builds

| Piece | Licence | Built? | Notes |
|---|---|---|---|
| Thunder Plus engine (`thunder-plus/native/core`) | Thunder's own code | yes | The submodule, unchanged. |
| miniaudio (`io/vendor/miniaudio`) | MIT-0 / public domain | yes | The audio device on all three platforms. |
| FluidR3Mono General MIDI SoundFont (`thunder-plus/sounds/FluidR3Mono_GM.sf3`) | MIT | yes, with the notice | The sounds of GM instruments in Thunder Plus songs (decision 58). `FluidR3Mono_License.md` is beside it in every build. |
| stb_vorbis (`native/core/third_party`, fetched at configure) | MIT / public domain | yes | The SoundFont player's decoder; part of the engine. |
| signalsmith-stretch, signalsmith-linear (`app/session/vendor/signalsmith`) | MIT | yes, with the notice | Keeping the pitch of a clip that follows the tempo. |
| dr_flac, dr_mp3 (`app/session/vendor`, from mackron/dr_libs) | Public domain or MIT-0 | yes | Clip import of FLAC and MP3. |
| stb_vorbis, second copy (the engine's prepared file, compiled into `tp_session`) | MIT / public domain | yes | Clip import of Ogg Vorbis. |
| Nuked OPL3, OPN2, OPM (`native/core/third_party/nuked-*`) | **LGPL-2.1-or-later** | yes, as three shared libraries | The FM chip layers. See "The LGPL chip cores" below. |
| ymfm (`native/core/third_party/ymfm`) | BSD-3-Clause | yes, with the notice | The other FM chip layers. |
| Mutable Instruments DSP (eurorack, stmlib), DaisySP, CloudSeedCore, Airwindows | MIT | yes, with the notices | The engine's track effects and some of its layers (phase 6). Fetched at the engine's pins at configure. |
| ...pump | Matt's own code | yes | Fetched without its `plugins/machine` folder (GPL-3.0-only), which is never on disk; its own notices are in its `THIRD_PARTY_NOTICES.md`. |
| fast_float (`native/core/third_party/fast_float`) | Apache-2.0 / MIT / BSL-1.0 | yes | The engine's and the set file's number parser. |
| WebView2 SDK (Windows) + WebView2Loader.dll | Microsoft's BSD-3-Clause-like SDK licence | yes (Windows) | The loader DLL ships next to the exe; the runtime is a system component. |
| WKWebView / WebKit, Cocoa (macOS) | Apple system frameworks | system | Not redistributed. |
| Android WebView | system | system | Not redistributed. |
| JNI, NDK runtime (Android) | Apache-2.0 / permissive | yes | `libthunderperform.so`, `c++_static`. |

## What is deliberately NOT built

| Piece | Licence | Why not |
|---|---|---|
| **LXR drum module** (`native/lxr`) | **GPL-3.0-only** | Thunder Plus builds it for its own use. Thunder Perform sets `THUNDER_WITH_LXR=OFF` in every build (top-level CMake and the Android CMake), so no GPL-3 code is configured, compiled or linked. |
| ASIO SDK | GPLv3 or Steinberg's proprietary licence | Windows uses WASAPI. ASIO stays out unless a proprietary agreement is signed; it would be an optional build flag. |
| JUCE / iPlug2 | AGPLv3 or commercial | Not used: the UI is HTML in the platform's web view. |
| libremidi | BSD-3-Clause | Not linked in phase 0 (no MIDI yet). Free to use in phase 4. |

## The LGPL chip cores

Matt's decision, 23 Dec 2026: keep them. The LGPL lets a closed app use them as long as anyone can put their own build in
their place, so they stay **separate shared libraries**, never linked in: `lib/arm64-v8a/libnuked_*.so` in the APK,
`Contents/Frameworks` in the Mac app, DLLs beside the Windows program. To sell the app: ship the licence text and a link to
the sources used, say in the app that they are there, and do not forbid replacing them (an app store's terms may; check).
Leaving them out needs a switch in the engine, and songs that use those chips would lose the sound.

## The one GPL exception: Ableton Link

- Gravity: **GPLv2+**, or a free proprietary licence from Ableton on application.
- It arrives in phase 8 (`docs/CLIP-LAUNCHER-PLAN.md` section 4). When it does: keep it in its own optional module,
  behind a build flag (`THUNDER_LINK`), with every call guarded — the same shape Thunder Plus uses — and update this
  file with the flag and what a closed build leaves out.
- A closed build ships without it unless Ableton's proprietary licence has been granted.

## Planned, permissive

- **Signalsmith Stretch** (phase 2) — MIT. Behind the stretch interface so another algorithm can replace it.
- **Tempo/onset analysis** (phase 2) — written in-house, no aubio or Essentia, so nothing to licence.
- **Ableton Link** — see above.
- **WinSparkle / Sparkle** (auto-update, if wanted) — MIT.

## Before a commercial release

1. `THUNDER_WITH_LXR=OFF` and no `thunder_lxr` target in any release build (check the link line, not just the flag).
2. No Ableton Link in a closed build without the proprietary licence.
3. Re-read `thunder-plus/THIRD_PARTY_NOTICES.md` at the submodule pin; it is the engine's own inventory and it moves
   with the pin.
4. Keep the WebView2 SDK licence text with the Windows build.
5. Fonts and skins: Thunder Plus's fonts are OFL (checked there). This app bundles JetBrains Mono (Regular and
   Bold, converted from the engine submodule's `fonts/` copies) under `app/fonts/` with its OFL 1.1 licence, and
   embeds it in the binary; OFL fonts may ship with software of any licence and may not be sold by themselves.
   Any further skin asset needs its licence recorded here.
