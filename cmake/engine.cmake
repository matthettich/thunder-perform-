# The engine: Thunder Plus's `native/core`, from the submodule, with this app's policy and the commit pin the app
# reports. The desktop build (CMakeLists.txt) and the Android build (app/platform/android/app/src/main/cpp/CMakeLists.txt)
# are separate CMake roots, so the policy and the pin lookup live here, once: the two cannot drift apart.
#
# docs/DECISIONS.md (the engine is built from the submodule, unchanged) and docs/IF-SOLD.md (no GPL-3.0-only code).
include_guard(GLOBAL)

# The engine's own options, at Thunder Perform's values. `THUNDER_ENGINE_FULL` is the one knob: it turns on the
# engine's optional fetched DSP, effects and ...pump (needs git + network at configure); phase 0 and 1 build without.
option(THUNDER_ENGINE_FULL "Build the engine's optional fetched DSP, effects and ...pump (needs git + network at configure)" OFF)
set(THUNDER_BUILD_TESTS OFF CACHE BOOL "" FORCE)             # the engine's tests are Thunder Plus's; ours cover the app
set(THUNDER_BUILD_DESKTOP_TESTS OFF CACHE BOOL "" FORCE)     # the desktop host library is Thunder Plus's, not ours
set(THUNDER_WITH_LXR OFF CACHE BOOL "" FORCE)                # GPL-3.0-only: never in this app (docs/IF-SOLD.md)
set(THUNDER_WITH_DSP ${THUNDER_ENGINE_FULL} CACHE BOOL "" FORCE)
set(THUNDER_WITH_PUMP ${THUNDER_ENGINE_FULL} CACHE BOOL "" FORCE)
set(THUNDER_MODFX_MODS ${THUNDER_ENGINE_FULL} CACHE BOOL "" FORCE)

# Adds the engine to the build from the submodule under `repo_root`, built into `binary_dir`. Both roots call this,
# so a missing submodule fails the same way everywhere.
function(tp_add_engine repo_root binary_dir)
  if(NOT EXISTS "${repo_root}/thunder-plus/native/core/CMakeLists.txt")
    message(FATAL_ERROR "The engine submodule is missing. Run: git submodule update --init --recursive")
  endif()
  # A clip is played by the engine's scheduled pad start (docs/PR-ENGINE-PAD-START.md), which is a patch on top of the
  # pin until it lands upstream: a tree that skipped the patch stops here, once, with the command, instead of in
  # app/perform/live_pads.cpp (docs/PROGRESS.md, "Checks on a fresh clone").
  file(STRINGS "${repo_root}/thunder-plus/native/core/include/thunder/live.h" tp_pad_start REGEX "thunder_live_pad_start")
  if(NOT tp_pad_start)
    message(FATAL_ERROR
      "The engine has no scheduled pad start (thunder_live_pad_start), so a clip cannot be heard.\n"
      "Apply the engine patch to the submodule, then configure again:\n"
      "  git -C thunder-plus apply ../docs/patches/0001-live-a-scheduled-pad-start.patch\n"
      "(docs/PROGRESS.md; the patch is the engine PR's one commit)")
  endif()
  add_subdirectory("${repo_root}/thunder-plus/native/core" "${binary_dir}")
endfunction()

# The engine commit this build was made from, short (8 characters), so the app can show it: sets `out_var` to the
# submodule's HEAD, or to `fallback` when it is not a git checkout (a source archive, a CI export).
function(tp_engine_pin repo_root out_var fallback)
  set(pin "${fallback}")
  find_package(Git QUIET)
  if(GIT_FOUND AND EXISTS "${repo_root}/thunder-plus/native/core")
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${repo_root}/thunder-plus" rev-parse --short=8 HEAD
                    OUTPUT_VARIABLE pin OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE rc)
    if(NOT rc EQUAL 0)
      set(pin "${fallback}")
    endif()
  endif()
  set(${out_var} "${pin}" PARENT_SCOPE)
endfunction()
