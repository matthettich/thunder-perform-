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

# One shared library: the NativeActivity entry point, the UI, the host, the engine, and ImGui with its two backends.
# There is no Java in this app (the manifest is hasCode=false) and no page: everything is native.
add_library(thunderperform SHARED
  main_android.cpp
  "${REPO}/app/ui/ui.cpp"
  "${REPO}/app/host/host.cpp"
  "${REPO}/app/host/audio.cpp"
  "${imgui_SOURCE_DIR}/backends/imgui_impl_android.cpp"
  "${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp"
  "${ANDROID_NDK}/sources/android/native_app_glue/android_native_app_glue.c")

# app/session is headers only here: the UI reads the app's one tempo range (tp::session::kMinBpm/kMaxBpm) from
# app/session/transport.h, which on the desktop arrives through tp_ui's link to tp_session. This build compiles no
# session source, so it needs the include path and nothing else (see the note in docs/PROGRESS.md for the day the
# session's own sources join this build).
target_include_directories(thunderperform PRIVATE
  "${REPO}/app/host"
  "${REPO}/app/ui"
  "${REPO}/app/session"
  "${REPO}/thunder-plus/io/vendor/miniaudio"
  "${REPO}/thunder-plus/native/core/include"
  "${ANDROID_NDK}/sources/android/native_app_glue")

target_compile_features(thunderperform PRIVATE cxx_std_17)
target_compile_options(thunderperform PRIVATE -Wall -Wextra)
target_compile_definitions(thunderperform PRIVATE IMGUI_IMPL_OPENGL_ES3)

# The engine commit this build ships (the UI shows it), as the desktop builds do.
tp_engine_pin("${REPO}" TP_ENGINE_PIN "native")
target_compile_definitions(thunderperform PRIVATE TP_ENGINE_PIN="${TP_ENGINE_PIN}")

# The platform the host and the UI report, from the build as the desktop shells get it (this build's system name is
# "Android"). There is no separate app/CMakeLists.txt here: this file is the whole build for the one library.
string(TOLOWER "${CMAKE_SYSTEM_NAME}" TP_APP_PLATFORM_NAME)
target_compile_definitions(thunderperform PRIVATE TP_APP_PLATFORM="${TP_APP_PLATFORM_NAME}")

# native_app_glue's entry point is only reachable from the framework by name: keep it explicitly.
set_target_properties(thunderperform PROPERTIES LINK_FLAGS "-u ANativeActivity_onCreate")

target_link_libraries(thunderperform PRIVATE
  tp_imgui
  thunder_core
  log android EGL GLESv3 dl aaudio)
