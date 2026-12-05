cmake_minimum_required(VERSION 3.22)
project(thunder_perform_android LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# cpp -> main -> src -> app(android module) -> android -> platform -> app -> repo root: seven levels up.
get_filename_component(REPO "${CMAKE_CURRENT_LIST_DIR}/../../../../../../.." ABSOLUTE)

# The engine, from the submodule, with Thunder Perform's policy: no GPL module (LXR), and none of the optional
# fetched DSP/effects in phase 0 (docs/DECISIONS.md).
set(THUNDER_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(THUNDER_WITH_LXR OFF CACHE BOOL "" FORCE)
set(THUNDER_WITH_DSP OFF CACHE BOOL "" FORCE)
set(THUNDER_WITH_PUMP OFF CACHE BOOL "" FORCE)
set(THUNDER_MODFX_MODS OFF CACHE BOOL "" FORCE)
add_subdirectory("${REPO}/thunder-plus/native/core" "${CMAKE_BINARY_DIR}/engine")

add_library(thunderperform SHARED jni_bridge.cpp
  "${REPO}/app/host/host.cpp"
  "${REPO}/app/host/audio.cpp")
target_include_directories(thunderperform PRIVATE
  "${REPO}/app/host"
  "${REPO}/thunder-plus/io/vendor/miniaudio"
  "${REPO}/thunder-plus/native/core/include")
target_compile_features(thunderperform PRIVATE cxx_std_17)
target_compile_options(thunderperform PRIVATE -Wall -Wextra)

# The engine commit this build ships (the page shows it), as the desktop builds do.
set(TP_ENGINE_PIN "native")
find_package(Git QUIET)
if(GIT_FOUND)
  execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${REPO}/thunder-plus" rev-parse --short=8 HEAD
                  OUTPUT_VARIABLE TP_ENGINE_PIN OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE TP_GIT_RC)
  if(NOT TP_GIT_RC EQUAL 0)
    set(TP_ENGINE_PIN "native")
  endif()
endif()
target_compile_definitions(thunderperform PRIVATE TP_ENGINE_PIN="${TP_ENGINE_PIN}")

target_link_libraries(thunderperform PRIVATE thunder_core log android dl aaudio)
