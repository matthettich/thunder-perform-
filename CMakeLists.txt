cmake_minimum_required(VERSION 3.22)
# Thunder Perform: a native clip launcher for Android, Mac and Windows.
#
# One engine, no fork: `thunder-plus/` is a git submodule pinned to a commit on Thunder Plus's `native`
# branch, and this build compiles that engine's `native/core` library unchanged (see docs/ARCHITECTURE.md).

# The oldest macOS the Mac app runs on. It must be set before project(): the toolchain reads it when it loads.
# 13.3, like Thunder Plus's native Mac app (the engine's jsmath.cpp uses std::to_chars for doubles, macOS 13.3).
if(APPLE)
  set(CMAKE_OSX_DEPLOYMENT_TARGET "13.3" CACHE STRING "Minimum macOS version")
endif()

project(thunder_perform LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(TP_BUILD_TESTS "Build the app's tests (ctest)" ON)
option(THUNDER_BUILD_SHELLS "Build the GUI shells (Win32/D3D11, Cocoa/Metal)" OFF)
option(THUNDER_ENGINE_FULL "Build the engine's optional fetched DSP, effects and …pump (needs git + network at configure)" OFF)

# ---------------------------------------------------------------------------------------------------------------------
# The engine, from the submodule. These are the engine's own options; the values below are Thunder Perform's policy.
# ---------------------------------------------------------------------------------------------------------------------
set(THUNDER_BUILD_TESTS OFF CACHE BOOL "" FORCE)             # the engine's tests are Thunder Plus's; our tests cover the app
set(THUNDER_WITH_LXR OFF CACHE BOOL "" FORCE)                # GPL-3.0-only: never in this app (docs/IF-SOLD.md)
set(THUNDER_BUILD_DESKTOP_TESTS OFF CACHE BOOL "" FORCE)     # the desktop host library is Thunder Plus's, not ours
option(THUNDER_WITH_DSP "Build the fetched DSP upstreams (tfx, Plaits/Elements, mods)" ${THUNDER_ENGINE_FULL})
option(THUNDER_WITH_PUMP "Build the fetched …pump effects and synths" ${THUNDER_ENGINE_FULL})
option(THUNDER_MODFX_MODS "Register the Marbles / Tides MODFX modules" ${THUNDER_ENGINE_FULL})

if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/thunder-plus/native/core/CMakeLists.txt")
  message(FATAL_ERROR "The engine submodule is missing. Run: git submodule update --init --recursive")
endif()
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/thunder-plus/native/core" "${CMAKE_BINARY_DIR}/engine")

add_subdirectory(app)

if(TP_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
