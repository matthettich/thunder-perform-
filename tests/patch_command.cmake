# The engine patch step is one command in four places: the CI jobs (five steps), the configure error, the recipe in
# docs/PROGRESS.md and the PR doc. When they differ, a fresh clone and CI stop in different ways, and the steps drift
# apart (docs/PROGRESS.md, "Checks on a fresh clone").
#
# This is the check: read the four files, take every `git -C thunder-plus ...0001-live-a-scheduled-pad-start.patch`
# line out of them, and fail unless all of them are the same. ctest runs it as `test_patch_command` (tests/CMakeLists.txt),
# so the four cannot drift apart again without a red check.

cmake_minimum_required(VERSION 3.16)

if(NOT DEFINED root)
  get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
endif()

set(files
  "${root}/.github/workflows/ci.yml"
  "${root}/cmake/engine.cmake"
  "${root}/docs/PROGRESS.md"
  "${root}/docs/PR-ENGINE-PAD-START.md")

# The command as a person writes it: the submodule, a step, the patch. `am` and `apply` both match on purpose, so a
# file that gives the other one is a mismatch, not "no command here".
set(pattern "git -C thunder-plus (am|apply) \\.\\./docs/patches/0001-live-a-scheduled-pad-start\\.patch")

set(expected "")
set(problems "")
foreach(file IN LISTS files)
  if(NOT EXISTS "${file}")
    list(APPEND problems "${file}: missing")
    continue()
  endif()
  file(READ "${file}" text)
  string(REGEX MATCHALL "${pattern}" found "${text}")
  if(NOT found)
    list(APPEND problems "${file}: no `git -C thunder-plus` line for the engine patch")
    continue()
  endif()
  foreach(command IN LISTS found)
    string(STRIP "${command}" command)
    if(expected STREQUAL "")
      set(expected "${command}")
    elseif(NOT "${command}" STREQUAL "${expected}")
      list(APPEND problems "${file}: `${command}` (not `${expected}`)")
    endif()
  endforeach()
endforeach()

if(problems)
  string(REPLACE ";" "\n  " lines "${problems}")
  message(FATAL_ERROR
    "The engine patch step is not one command (docs/PROGRESS.md, \"Checks on a fresh clone\").\n"
    "  ${lines}\n"
    "Use the same command in all four places: "
    "git -C thunder-plus apply ../docs/patches/0001-live-a-scheduled-pad-start.patch")
endif()

message(STATUS "the engine patch is one command: ${expected}")
