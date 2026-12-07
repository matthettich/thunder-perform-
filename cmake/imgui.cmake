# Dear ImGui (MIT), the app's interface toolkit: one native window drawn in C++, on every target, with no web view.
#
# Pinned to the commit of the v1.91.9b release. It is fetched at configure time (like the engine's own pinned
# upstreams), so no copy of it lives in this repository; the commit is the pin, and a bump is one line here.
#
# Targets:
#   tp_imgui  the library itself (imgui.cpp, imgui_draw.cpp, imgui_tables.cpp, imgui_widgets.cpp)
# The platform backends (imgui_impl_win32/dx11, imgui_impl_osx/metal, imgui_impl_android/opengl3) are added by each
# shell, because each needs its own platform sources and libraries.
include_guard(GLOBAL)

set(TP_IMGUI_COMMIT "f5befd2d29e66809cd1110a152e375a7f1981f06" CACHE STRING
    "Dear ImGui commit (the v1.91.9b release)")

include(FetchContent)
FetchContent_Declare(imgui
  GIT_REPOSITORY https://github.com/ocornut/imgui.git
  GIT_TAG ${TP_IMGUI_COMMIT}
  GIT_SHALLOW FALSE
  GIT_PROGRESS FALSE)
FetchContent_MakeAvailable(imgui)

if(NOT imgui_SOURCE_DIR)
  message(FATAL_ERROR "Dear ImGui could not be fetched (needs git + network at configure): ${TP_IMGUI_COMMIT}")
endif()

add_library(tp_imgui STATIC
  "${imgui_SOURCE_DIR}/imgui.cpp"
  "${imgui_SOURCE_DIR}/imgui_draw.cpp"
  "${imgui_SOURCE_DIR}/imgui_tables.cpp"
  "${imgui_SOURCE_DIR}/imgui_widgets.cpp")
target_include_directories(tp_imgui PUBLIC "${imgui_SOURCE_DIR}" "${imgui_SOURCE_DIR}/backends")
target_compile_features(tp_imgui PUBLIC cxx_std_17)
if(MSVC)
  target_compile_options(tp_imgui PRIVATE /W3 /utf-8)
else()
  target_compile_options(tp_imgui PRIVATE -w)   # third-party code: not ours to lint
endif()
