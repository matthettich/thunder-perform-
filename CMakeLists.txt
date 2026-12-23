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

# ThreadSanitizer for the session core's thread contract (tests/test_session_threads.cpp). A separate build on purpose:
# the sanitizer and the engine are strangers, and the session compiles without the engine, so
# `cmake -S . -B build-tsan -DTP_TSAN=ON && cmake --build build-tsan --target test_session_threads` instruments only
# what the test runs. GCC and Clang only (MSVC has no TSan).
option(TP_TSAN "Build with ThreadSanitizer (the session threads test; GCC/Clang)" OFF)
if(TP_TSAN)
  if(MSVC)
    message(FATAL_ERROR "TP_TSAN needs GCC or Clang: MSVC has no ThreadSanitizer")
  endif()
  add_compile_options(-fsanitize=thread -fno-omit-frame-pointer -g)
  add_link_options(-fsanitize=thread)
endif()

# ---------------------------------------------------------------------------------------------------------------------
# The engine, from the submodule, with the app's policy: this build and the Android one both take it from
# cmake/engine.cmake (THUNDER_ENGINE_FULL is the one knob), so the two cannot drift apart.
# ---------------------------------------------------------------------------------------------------------------------
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/engine.cmake")
tp_add_engine("${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/engine")

# The engine's three chip cores are shared libraries (LGPL: replaceable, docs/IF-SOLD.md). Windows looks for a DLL beside the
# program, so every program of this build gets them, as in the engine's own build (thunder-plus/native/CMakeLists.txt).
if(WIN32)
  function(add_executable name)
    _add_executable(${ARGV})
    if(NOT ARGV1 STREQUAL "IMPORTED" AND NOT ARGV1 STREQUAL "ALIAS")   # (find_package(Git) adds one)
      add_dependencies(${name} nuked_opl3 nuked_opn2 nuked_opm)
      add_custom_command(TARGET ${name} POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:nuked_opl3> $<TARGET_FILE:nuked_opn2> $<TARGET_FILE:nuked_opm> $<TARGET_FILE_DIR:${name}> VERBATIM)
    endif()
  endfunction()
endif()

add_subdirectory(app)

if(TP_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
