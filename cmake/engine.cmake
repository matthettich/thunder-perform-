# The engine: Thunder Plus's `native/core`, from the submodule, with this app's policy and the commit pin the app
# reports. The desktop build (CMakeLists.txt) and the Android build (app/platform/android/app/src/main/cpp/CMakeLists.txt)
# are separate CMake roots, so the policy and the pin lookup live here, once: the two cannot drift apart.
#
# docs/DECISIONS.md (the engine is built from the submodule, unchanged) and docs/IF-SOLD.md (no GPL-3.0-only code).
include_guard(GLOBAL)

# The engine's own options, at Thunder Perform's values. `THUNDER_ENGINE_FULL` is the one knob: the engine's fetched DSP,
# effects and ...pump, which a Thunder Plus song needs to sound like itself (decision 50; needs git + network at configure).
option(THUNDER_ENGINE_FULL "Build the engine's fetched DSP, effects and ...pump (needs git + network at configure)" ON)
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
  add_subdirectory("${repo_root}/thunder-plus/native/core" "${binary_dir}")
  # The engine leaves these out by itself, with a line in the log, where the compiler cannot build them (cl.exe). An app
  # that plays songs without their effects must be somebody's choice, so say it here.
  if(THUNDER_ENGINE_FULL AND NOT (TARGET thunder_dsp_tfx AND TARGET thunder_dsp_pe AND TARGET thunder_pump))
    message(FATAL_ERROR "The engine was configured without its effects or ...pump. With cl.exe, build them with clang-cl "
      "first and pass THUNDER_DSP_PREBUILT_DIR and THUNDER_PUMP_PREBUILT_DIR (README.md, 'Windows'), or choose a build "
      "without them: -DTHUNDER_ENGINE_FULL=OFF")
  endif()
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
