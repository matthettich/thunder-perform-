cmake_minimum_required(VERSION 3.22)
project(thunder_perform_android LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# cpp -> main -> src -> app(android module) -> android -> platform -> app -> repo root: seven levels up.
get_filename_component(REPO "${CMAKE_CURRENT_LIST_DIR}/../../../../../../.." ABSOLUTE)

# The engine, from the submodule, with the app's policy: the same cmake/engine.cmake the desktop build uses, so
# the Android build cannot drift from it (no GPL module, no optional DSP unless THUNDER_ENGINE_FULL is on).
include("${REPO}/cmake/engine.cmake")
tp_add_engine("${REPO}" "${CMAKE_BINARY_DIR}/engine")

# Dear ImGui, the UI toolkit (MIT), pinned in cmake/imgui.cmake.
include("${REPO}/cmake/imgui.cmake")

# The bundled font, embedded at configure time as the desktop build does it (app/CMakeLists.txt): ui.cpp includes the
# two generated headers, so a build that compiles ui.cpp must generate them first, from the same files and the same
# script. One code path on Windows, macOS, Linux and Android, and no font file to find at runtime.
set(TP_FONT_GEN "${CMAKE_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${TP_FONT_GEN}")
add_custom_command(OUTPUT "${TP_FONT_GEN}/tp_font_regular.h"
  COMMAND "${CMAKE_COMMAND}" -DINPUT="${REPO}/app/fonts/JetBrainsMono-Regular.ttf"
          -DSYMBOL=tp_font_jetbrains_mono_regular -DOUT="${TP_FONT_GEN}/tp_font_regular.h"
          -P "${REPO}/cmake/embed_fonts.cmake"
  DEPENDS "${REPO}/app/fonts/JetBrainsMono-Regular.ttf" "${REPO}/cmake/embed_fonts.cmake")
add_custom_command(OUTPUT "${TP_FONT_GEN}/tp_font_bold.h"
  COMMAND "${CMAKE_COMMAND}" -DINPUT="${REPO}/app/fonts/JetBrainsMono-Bold.ttf"
          -DSYMBOL=tp_font_jetbrains_mono_bold -DOUT="${TP_FONT_GEN}/tp_font_bold.h"
          -P "${REPO}/cmake/embed_fonts.cmake"
  DEPENDS "${REPO}/app/fonts/JetBrainsMono-Bold.ttf" "${REPO}/cmake/embed_fonts.cmake")
add_custom_target(tp_fonts DEPENDS "${TP_FONT_GEN}/tp_font_regular.h" "${TP_FONT_GEN}/tp_font_bold.h")

# One shared library: the NativeActivity entry point, the document picker's JNI side, the UI, the performance, the
# host, the session, the engine, and ImGui with its two backends. The app has two small Java classes (ThunderActivity,
# which forwards the picker's activity result, docs/DECISIONS.md 29; and MidiPorts for MIDI devices) and no page: everything else is native. The desktop
# builds these as separate static libraries (app/CMakeLists.txt); here they are the same sources compiled once into the
# one library the APK carries, so an Android-only break cannot be a link line the desktop has and this file does not.
add_library(thunderperform SHARED
  main_android.cpp
  saf.cpp
  "${REPO}/app/midi/midi_android.cpp"
  "${REPO}/app/session/midi.cpp"
  "${REPO}/app/session/demo.cpp"
  "${REPO}/app/ui/ui.cpp"
  "${REPO}/app/ui/history.cpp"
  "${REPO}/app/ui/file_lock.cpp"
  "${REPO}/app/perform/perform.cpp"
  "${REPO}/app/perform/live_pads.cpp"
  "${REPO}/app/perform/cue.cpp"
  "${REPO}/app/session/json.cpp"
  "${REPO}/app/session/session.cpp"
  "${REPO}/app/session/launcher.cpp"
  "${REPO}/app/session/transport.cpp"
  "${REPO}/app/session/audiofile.cpp"
  "${REPO}/app/session/audiodecode.cpp"
  "${REPO}/app/session/vendor/dr_impl.c"
  "${REPO}/app/session/vendor/vorbis_impl.c"
  "${REPO}/app/session/tempo.cpp"
  "${REPO}/app/session/stretch.cpp"
  "${REPO}/app/host/host.cpp"
  "${REPO}/app/host/audio.cpp"
  "${REPO}/app/song/songfile.cpp"
  "${REPO}/app/song/fit.cpp"
  "${REPO}/app/song/usage.cpp"
  "${REPO}/app/song/length.cpp"
  "${REPO}/app/song/chop.cpp"
  "${REPO}/app/song/pads.cpp"
  "${REPO}/app/song/wavfile.cpp"
  "${REPO}/app/song/render.cpp"
  "${REPO}/app/song/stemrender.cpp"
  "${REPO}/app/song/tracks.cpp"
  "${REPO}/app/song/cache.cpp"
  "${REPO}/app/song/clip.cpp"
  "${REPO}/app/song/cache_build.cpp"
  "${REPO}/thunder-plus/native/android/app/src/main/cpp/pad_filler.cpp"
  "${REPO}/thunder-plus/native/android/app/src/main/cpp/songfit.cpp"
  "${imgui_SOURCE_DIR}/backends/imgui_impl_android.cpp"
  "${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp"
  "${ANDROID_NDK}/sources/android/native_app_glue/android_native_app_glue.c")

# The generated font headers are ui.cpp's own include, as on the desktop: tp_ui gets them the same way.
add_dependencies(thunderperform tp_fonts)
target_include_directories(thunderperform PRIVATE
  "${TP_FONT_GEN}"
  "${REPO}/app/host"
  "${REPO}/app/ui"
  "${REPO}/app/midi"
  "${REPO}/app/perform"
  "${REPO}/app/session"
  "${REPO}/app/song"
  "${REPO}/thunder-plus/io/vendor/miniaudio"
  "${REPO}/app/session/vendor/signalsmith"
  "${REPO}/thunder-plus/native/core/include"
  "${ANDROID_NDK}/sources/android/native_app_glue")
# The set file's numbers are read and written with the engine submodule's vendored fast_float (decision 22), the same
# header-only copy and the same reason as app/CMakeLists.txt's tp_session: SYSTEM, because it is not our code.
target_include_directories(thunderperform SYSTEM PRIVATE "${REPO}/thunder-plus/native/core/third_party")

# The engine's prepared stb_vorbis.c, and no warnings for the third-party decoders (as in app/CMakeLists.txt).
target_include_directories(thunderperform SYSTEM PRIVATE
  "$<TARGET_PROPERTY:thunder_stb_vorbis,INTERFACE_INCLUDE_DIRECTORIES>")
set_source_files_properties("${REPO}/app/session/vendor/dr_impl.c" "${REPO}/app/session/vendor/vorbis_impl.c"
  PROPERTIES COMPILE_OPTIONS "-w;-fwrapv")

# The song reader and render (app/CMakeLists.txt's tp_song): only its own files see the engine's private headers, and the
# engine's two files keep their warnings to themselves.
set(TP_ENGINE_SHELL "${REPO}/thunder-plus/native/android/app/src/main/cpp")
set_source_files_properties("${REPO}/app/song/songfile.cpp" "${REPO}/app/song/fit.cpp"
  "${REPO}/app/song/usage.cpp" "${REPO}/app/song/length.cpp" "${REPO}/app/song/pads.cpp"
  "${REPO}/app/song/chop.cpp" "${REPO}/app/song/wavfile.cpp" "${REPO}/app/song/render.cpp"
  "${REPO}/app/song/stemrender.cpp" "${REPO}/app/song/tracks.cpp"
  "${REPO}/app/song/cache_build.cpp"
  "${TP_ENGINE_SHELL}/pad_filler.cpp" "${TP_ENGINE_SHELL}/songfit.cpp"
  PROPERTIES INCLUDE_DIRECTORIES "${TP_ENGINE_SHELL};${REPO}/thunder-plus/native/core/src")
set_source_files_properties("${TP_ENGINE_SHELL}/pad_filler.cpp" "${TP_ENGINE_SHELL}/songfit.cpp"
  PROPERTIES COMPILE_OPTIONS "-w")

target_compile_features(thunderperform PRIVATE cxx_std_17)
target_compile_options(thunderperform PRIVATE -Wall -Wextra)
target_compile_definitions(thunderperform PRIVATE IMGUI_IMPL_OPENGL_ES3)

# The engine commit this build ships (the UI shows it), as the desktop builds do.
tp_engine_pin("${REPO}" TP_ENGINE_PIN "native")
target_compile_definitions(thunderperform PRIVATE TP_ENGINE_PIN="${TP_ENGINE_PIN}")

# The app's own build, for SET's small print: CI's run number (build.gradle.kts passes it) and the commit.
execute_process(COMMAND git -C "${REPO}" rev-parse --short=8 HEAD OUTPUT_VARIABLE TP_APP_SHA
  OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
target_compile_definitions(thunderperform PRIVATE TP_APP_BUILD="${TP_BUILD_NUMBER} ${TP_APP_SHA}")

# The platform the host and the UI report, from the build as the desktop shells get it (this build's system name is
# "Android"). There is no separate app/CMakeLists.txt here: this file is the whole build for the one library.
string(TOLOWER "${CMAKE_SYSTEM_NAME}" TP_APP_PLATFORM_NAME)
target_compile_definitions(thunderperform PRIVATE TP_APP_PLATFORM="${TP_APP_PLATFORM_NAME}")

# native_app_glue's entry point is only reachable from the framework by name: keep it explicitly.
set_target_properties(thunderperform PROPERTIES LINK_FLAGS "-u ANativeActivity_onCreate")

target_link_libraries(thunderperform PRIVATE
  tp_imgui
  thunder_core
  log android EGL GLESv3 dl aaudio amidi)
