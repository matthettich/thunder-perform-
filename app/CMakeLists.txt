# The app: a shared host library (engine + audio), the phase 1 session (set model, transport, launcher), the shared
# native UI, and per platform a thin shell that owns a window and a GPU context and draws that UI. No web view
# anywhere: the interface is C++ (app/ui), compiled into every shell. The session is input- and engine-free; the grid
# and the engine's song publication are layered on top of it in later phase 1 slices.
# The app's version, typed once: app/VERSION. The Android build reads the same file
# (app/platform/android/app/build.gradle.kts); here it becomes the desktop targets' TP_APP_VERSION and the Mac
# bundle's version strings.
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" TP_APP_VERSION_STRING LIMIT_COUNT 1)

# Warnings for the app's own code, in one place: every target built here gets them the same way (third-party code
# sets `-w` for itself in cmake/imgui.cmake).
function(tp_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /EHsc /utf-8)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra)
  endif()
endfunction()

add_library(tp_host STATIC host/host.cpp host/audio.cpp)
target_include_directories(tp_host PUBLIC host)
target_link_libraries(tp_host PUBLIC thunder_core)
target_compile_features(tp_host PUBLIC cxx_std_17)
tp_warnings(tp_host)
if(MSVC)
  target_compile_definitions(tp_host PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
endif()
# miniaudio's header, vendored by the engine submodule (the same copy Thunder Plus's native hosts use).
target_include_directories(tp_host PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../thunder-plus/io/vendor/miniaudio")
find_package(Threads REQUIRED)
target_link_libraries(tp_host PUBLIC Threads::Threads)
# miniaudio's CoreAudio and WASAPI backends need their platform libraries; PUBLIC so the shells and the tests (which
# link the host) get them too.
if(APPLE)
  target_link_libraries(tp_host PUBLIC "-framework CoreFoundation" "-framework CoreAudio" "-framework AudioToolbox")
elseif(WIN32)
  target_link_libraries(tp_host PUBLIC winmm avrt ole32 oleaut32 uuid)
endif()

# The engine commit the host reports (the UI shows it, docs/ARCHITECTURE.md). The lookup and the engine policy live
# in cmake/engine.cmake, which the top-level build includes before this file; including it here too keeps this file
# honest when read on its own (its include guard means it runs once).
include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/engine.cmake")
tp_engine_pin("${CMAKE_CURRENT_SOURCE_DIR}/.." TP_ENGINE_PIN "unknown")
target_compile_definitions(tp_host PUBLIC TP_ENGINE_PIN="${TP_ENGINE_PIN}")

# The platform the host and the UI report, from the build rather than a string in each shell: CMake's system name in
# lower case, with macOS's "Darwin" spelled the way the app's strings are. PUBLIC from tp_host, so the shells, the
# Linux harness and the shot tool all read the one value.
string(TOLOWER "${CMAKE_SYSTEM_NAME}" TP_APP_PLATFORM_NAME)
if(TP_APP_PLATFORM_NAME STREQUAL "darwin")
  set(TP_APP_PLATFORM_NAME "mac")
endif()
target_compile_definitions(tp_host PUBLIC TP_APP_PLATFORM="${TP_APP_PLATFORM_NAME}")

# ---- The phase 1 session: the set file, the transport and the launch scheduler ----------------------------------
# No engine and no UI: it is the part the grid and the host both drive, and tests/test_session, test_transport and
# test_launcher exercise it with no audio device at all.
add_library(tp_session STATIC
  session/json.cpp
  session/session.cpp
  session/transport.cpp
  session/launcher.cpp
  session/audiofile.cpp
  session/audiodecode.cpp
  session/vendor/dr_impl.c
  session/vendor/vorbis_impl.c
  session/tempo.cpp
  session/stretch.cpp
  session/demo.cpp
  session/midi.cpp)
target_include_directories(tp_session PUBLIC session)
# stb_vorbis.c is the engine's prepared copy: its folder only, no link to the engine (session/vendor/vorbis_config.h).
target_include_directories(tp_session SYSTEM PRIVATE
  "$<TARGET_PROPERTY:thunder_stb_vorbis,INTERFACE_INCLUDE_DIRECTORIES>")
# Third-party code (dr_flac, dr_mp3, stb_vorbis): no warnings of ours.
if(MSVC)
  set_source_files_properties(session/vendor/dr_impl.c session/vendor/vorbis_impl.c PROPERTIES COMPILE_OPTIONS "/w")
else()
  set_source_files_properties(session/vendor/dr_impl.c session/vendor/vorbis_impl.c PROPERTIES COMPILE_OPTIONS "-w;-fwrapv")   # -fwrapv: damaged FLAC overflows
  target_link_libraries(tp_session PRIVATE m)   # the decoders' maths
endif()
# The set file's numbers are rounded by the engine submodule's vendored fast_float (MIT/Apache-2.0/BSL-1.0); the same
# header-only copy thunder-plus's own JSON uses, so the two read a number the same way. SYSTEM: it is not our code.
target_include_directories(tp_session SYSTEM PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/../thunder-plus/native/core/third_party")
target_compile_features(tp_session PUBLIC cxx_std_17)
# signalsmith-stretch and its FFT (MIT), headers only; SYSTEM: no warnings of ours.
target_include_directories(tp_session SYSTEM PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/session/vendor/signalsmith")
if(WIN32)   # the shell includes <windows.h>, whose min / max macros break std::min in any header after it (mixer.h)
  target_compile_definitions(tp_session PUBLIC NOMINMAX)
endif()
tp_warnings(tp_session)

# ---- The render cache and its worker: no engine, so the ThreadSanitizer build can run its queue test ----------
add_library(tp_song_cache STATIC song/cache.cpp song/clip.cpp)
target_include_directories(tp_song_cache PUBLIC song)
target_link_libraries(tp_song_cache PUBLIC tp_session Threads::Threads)
target_compile_features(tp_song_cache PUBLIC cxx_std_17)
target_compile_definitions(tp_song_cache PRIVATE TP_ENGINE_PIN="${TP_ENGINE_PIN}")   # a new engine, a new render
tp_warnings(tp_song_cache)
if(MSVC)
  target_compile_definitions(tp_song_cache PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
endif()

# ---- The song reader and render: a Thunder Plus project, what a render of it misses, and the render (phase 6) -----
# The engine's pad filler and fit check are compiled in place from its Android shell, as its desktop build does
# (thunder-plus/native/desktop/CMakeLists.txt), and use the core's private headers. Neither leaves this library.
set(TP_ENGINE_SHELL "${CMAKE_CURRENT_SOURCE_DIR}/../thunder-plus/native/android/app/src/main/cpp")
set(TP_ENGINE_SHELL_SOURCES "${TP_ENGINE_SHELL}/pad_filler.cpp" "${TP_ENGINE_SHELL}/songfit.cpp")
add_library(tp_song STATIC song/songfile.cpp song/fit.cpp song/usage.cpp song/length.cpp song/chop.cpp
  song/pads.cpp song/wavfile.cpp song/render.cpp song/stemrender.cpp song/tracks.cpp song/cache_build.cpp ${TP_ENGINE_SHELL_SOURCES})
target_include_directories(tp_song PUBLIC song)
target_include_directories(tp_song SYSTEM PRIVATE
  "${TP_ENGINE_SHELL}" "${CMAKE_CURRENT_SOURCE_DIR}/../thunder-plus/native/core/src")
target_link_libraries(tp_song PUBLIC tp_song_cache PRIVATE thunder_core)
target_compile_features(tp_song PUBLIC cxx_std_17)
tp_warnings(tp_song)
if(MSVC)   # the engine's files use clock_gettime: the same forced include as its desktop build. No warnings of ours.
  set_source_files_properties(${TP_ENGINE_SHELL_SOURCES} PROPERTIES COMPILE_OPTIONS
    "/FI${CMAKE_CURRENT_SOURCE_DIR}/../thunder-plus/native/desktop/shared/posix_shim.h;/w")
  target_compile_definitions(tp_song PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
else()
  set_source_files_properties(${TP_ENGINE_SHELL_SOURCES} PROPERTIES COMPILE_OPTIONS "-w")
endif()

# ---- The performance: the session on the host's clock ------------------------------------------------------------
# The layer the grid presses. It owns the transport and the launcher, is the host's BlockSink (one session block per
# audio callback) and hands each event to a PadOutput, which is the engine's scheduled pad start (docs/DECISIONS.md
# item 19): perform/live_pads.cpp is that output over the engine's live host, which the same callback renders. It links
# the host (the device and the block) and the session (the model and the timing); the UI links this and nothing lower.
add_library(tp_perform STATIC perform/perform.cpp perform/live_pads.cpp perform/cue.cpp)
target_include_directories(tp_perform PUBLIC perform)
target_link_libraries(tp_perform PUBLIC tp_host tp_session)
target_compile_features(tp_perform PUBLIC cxx_std_17)
tp_warnings(tp_perform)

# ---- MIDI in: the platform's controllers into one queue (midi/midi_in.h) -----------------------------------------
if(APPLE)
  enable_language(OBJCXX)
  add_library(tp_midi STATIC midi/midi_mac.mm)
  target_compile_options(tp_midi PRIVATE -fobjc-arc)
  set_target_properties(tp_midi PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED ON)
  target_link_libraries(tp_midi PRIVATE "-framework CoreMIDI" "-framework CoreFoundation" "-framework Foundation")
elseif(WIN32)
  add_library(tp_midi STATIC midi/midi_win.cpp)
  target_compile_definitions(tp_midi PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(tp_midi PRIVATE winmm)
else()
  add_library(tp_midi STATIC midi/midi_none.cpp)   # Linux: the tests
endif()
target_include_directories(tp_midi PUBLIC midi)
target_link_libraries(tp_midi PUBLIC tp_session)
target_compile_features(tp_midi PUBLIC cxx_std_17)
tp_warnings(tp_midi)

# ---- The bundled font (IDM Pink & Green is set in JetBrains Mono; OFL, see fonts/README.md) ----------------------
# Embedded at configure time, so no platform needs a font file at runtime: one code path on Windows, macOS, Linux and
# Android. The generated header is picked up by tp_ui only.
set(TP_FONT_GEN "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${TP_FONT_GEN}")
add_custom_command(OUTPUT "${TP_FONT_GEN}/tp_font_regular.h"
  COMMAND "${CMAKE_COMMAND}" -DINPUT="${CMAKE_CURRENT_SOURCE_DIR}/fonts/JetBrainsMono-Regular.ttf"
          -DSYMBOL=tp_font_jetbrains_mono_regular -DOUT="${TP_FONT_GEN}/tp_font_regular.h"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/../cmake/embed_fonts.cmake"
  DEPENDS fonts/JetBrainsMono-Regular.ttf "${CMAKE_CURRENT_SOURCE_DIR}/../cmake/embed_fonts.cmake")
add_custom_command(OUTPUT "${TP_FONT_GEN}/tp_font_bold.h"
  COMMAND "${CMAKE_COMMAND}" -DINPUT="${CMAKE_CURRENT_SOURCE_DIR}/fonts/JetBrainsMono-Bold.ttf"
          -DSYMBOL=tp_font_jetbrains_mono_bold -DOUT="${TP_FONT_GEN}/tp_font_bold.h"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/../cmake/embed_fonts.cmake"
  DEPENDS fonts/JetBrainsMono-Bold.ttf "${CMAKE_CURRENT_SOURCE_DIR}/../cmake/embed_fonts.cmake")
add_custom_target(tp_fonts DEPENDS "${TP_FONT_GEN}/tp_font_regular.h" "${TP_FONT_GEN}/tp_font_bold.h")

# ---- The interface: Dear ImGui (MIT) and one UI file for all three targets ---------------------------------------
include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/imgui.cmake")

add_library(tp_ui STATIC ui/ui.cpp ui/history.cpp ui/file_lock.cpp)
add_dependencies(tp_ui tp_fonts)
target_include_directories(tp_ui PUBLIC ui PRIVATE ${TP_FONT_GEN})
target_link_libraries(tp_ui PUBLIC tp_perform tp_imgui tp_midi tp_song)
target_compile_features(tp_ui PUBLIC cxx_std_17)
tp_warnings(tp_ui)

# The General MIDI SoundFont that Thunder Plus songs play, and the MIT notice that travels with it: from the engine
# submodule into the Mac bundle and beside the Windows program (Android: app/platform/android/app/build.gradle.kts).
get_filename_component(TP_ENGINE_SOUNDS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../thunder-plus/sounds" ABSOLUTE)
set(TP_GM_FILES "${TP_ENGINE_SOUNDS_DIR}/FluidR3Mono_GM.sf3" "${TP_ENGINE_SOUNDS_DIR}/FluidR3Mono_License.md")

# ---- Linux: the headless harness (CI's test tone, a console demo, and the UI's offscreen renderer) --------------
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_executable(thunder_perform_dev dev/main_linux.cpp)
  target_link_libraries(thunder_perform_dev PRIVATE tp_host tp_perform)
  target_compile_definitions(thunder_perform_dev PRIVATE TP_APP_VERSION="${TP_APP_VERSION_STRING}")

  # A developer tool: renders the window to a PPM with a tiny software rasteriser, so the UI can be looked at on a
  # machine with no display (docs/DECISIONS.md, "the app is native"). It reports the platform it was built for and
  # the engine commit from tp_host, like every shell, not from strings in the tool.
  add_executable(thunder_perform_shot dev/render_ui.cpp)
  target_link_libraries(thunder_perform_shot PRIVATE tp_ui)

  # A developer tool: the mixer's CPU cost with eight tracks playing, offline (the figures in docs/DECISIONS.md).
  add_executable(thunder_perform_bench dev/bench_mixer.cpp)
  target_link_libraries(thunder_perform_bench PRIVATE tp_perform)

  # A developer tool: renders a Thunder Plus project to a WAV (app/song/render.h).
  add_executable(thunder_perform_song dev/render_song.cpp)
  target_link_libraries(thunder_perform_song PRIVATE tp_song tp_session)
  target_compile_definitions(thunder_perform_song PRIVATE TP_ENGINE_SOUNDS="${TP_ENGINE_SOUNDS_DIR}")
endif()

# ---- Windows: Win32 + Direct3D 11 ------------------------------------------------------------------------------
if(WIN32 AND THUNDER_BUILD_SHELLS)
  add_executable(ThunderPerform WIN32
    platform/win/main_win.cpp
    platform/win/icon.rc
    platform/win/utf8.manifest   # CMake merges it into the program
    "${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp"
    "${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp")
  # comdlg32: GetOpenFileNameW/GetSaveFileNameW, the shell's file dialogs (decision 28).
  target_link_libraries(ThunderPerform PRIVATE tp_ui d3d11 dxgi user32 shell32 ole32 oleaut32 comdlg32)
  target_compile_definitions(ThunderPerform PRIVATE UNICODE _UNICODE)
  target_compile_options(ThunderPerform PRIVATE /EHsc /utf-8 /W3)
  add_custom_command(TARGET ThunderPerform POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${TP_GM_FILES} "$<TARGET_FILE_DIR:ThunderPerform>"
    VERBATIM)
endif()

# ---- macOS: Cocoa + Metal ---------------------------------------------------------------------------------------
if(APPLE AND THUNDER_BUILD_SHELLS)
  enable_language(OBJCXX)
  add_executable(ThunderPerform MACOSX_BUNDLE
    platform/mac/main_mac.mm
    icons/icon.icns
    ${TP_GM_FILES}
    "${imgui_SOURCE_DIR}/backends/imgui_impl_osx.mm"
    "${imgui_SOURCE_DIR}/backends/imgui_impl_metal.mm")
  # GameController: imgui_impl_osx lights up gamepad navigation through GCController.
  target_link_libraries(ThunderPerform PRIVATE tp_ui
    "-framework Cocoa" "-framework Metal" "-framework MetalKit" "-framework QuartzCore" "-framework GameController")
  target_compile_options(ThunderPerform PRIVATE -fobjc-arc -Wno-deprecated-declarations)
  set_source_files_properties(icons/icon.icns ${TP_GM_FILES} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  set_target_properties(ThunderPerform PROPERTIES
    MACOSX_BUNDLE_ICON_FILE icon.icns
    OUTPUT_NAME "Thunder Perform"
    MACOSX_BUNDLE_BUNDLE_NAME "Thunder Perform"
    MACOSX_BUNDLE_GUI_IDENTIFIER "com.matthettich.thunderperform"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${TP_APP_VERSION_STRING}"
    MACOSX_BUNDLE_BUNDLE_VERSION "${TP_APP_VERSION_STRING}"
    MACOSX_BUNDLE_INFO_STRING "Thunder Perform (phase 0 shell, unsigned)"
    BUILD_WITH_INSTALL_RPATH ON
    INSTALL_RPATH "@executable_path/../Frameworks")
  # The engine's chip cores travel inside the app (Contents/Frameworks), and the app looks nowhere else for them: a bundle
  # that only starts on the machine that built it fails here too.
  add_custom_command(TARGET ThunderPerform POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_CONTENT_DIR:ThunderPerform>/Frameworks"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:nuked_opl3> $<TARGET_FILE:nuked_opn2> $<TARGET_FILE:nuked_opm>
            "$<TARGET_BUNDLE_CONTENT_DIR:ThunderPerform>/Frameworks"
    VERBATIM)
endif()

