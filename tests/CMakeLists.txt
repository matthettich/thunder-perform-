# The app's own tests, next to the code they cover (plan section 0). Each is a small program; ctest runs them.
find_package(Threads REQUIRED)

function(tp_test name)
  add_executable(${name} ${name}.cpp)
  target_link_libraries(${name} PRIVATE tp_host Threads::Threads)   # TP_ENGINE_PIN comes from tp_host
  add_test(NAME ${name} COMMAND ${name})
endfunction()

tp_test(test_tone)        # the phase 0 gate: the engine's tone through the host's audio path, then silence
tp_test(test_bridge)      # the host's commands, replies and events
tp_test(test_report)      # the --selftest JSON: escaped errors, and a report that could not be written
tp_test(test_ui)          # the native window, built headlessly and driven like a finger would
target_link_libraries(test_ui PRIVATE tp_ui)   # only the UI test needs Dear ImGui

# Phase 1: the session, with no host, device or window at all.
tp_test(test_session)
tp_test(test_transport)
tp_test(test_launcher)
tp_test(test_clip_import)   # the clip's length read from a real WAV header, written by the test
target_link_libraries(test_session PRIVATE tp_session)
target_link_libraries(test_transport PRIVATE tp_session)
target_link_libraries(test_launcher PRIVATE tp_session)
target_link_libraries(test_clip_import PRIVATE tp_session)

# The session on the host's clock: the wires from the device callback to the transport, the launcher and the pads the
# engine is told about, checked on the exact frames (offline) and through a real null-video device.
tp_test(test_host_session)
target_link_libraries(test_host_session PRIVATE tp_perform)

# The app's pad output on the engine (decision 19): a launch is a pad start on its frame, a stop is stop_track, and the
# engine's audio comes back through the host's callback.
tp_test(test_engine_pads)
target_link_libraries(test_engine_pads PRIVATE tp_perform)

# The session core's thread contract: the UI thread presses while the audio thread advances. It links the session only
# (no engine, no device), so the ThreadSanitizer build can run it on its own: -DTP_TSAN=ON, then this target.
add_executable(test_session_threads test_session_threads.cpp)
target_link_libraries(test_session_threads PRIVATE tp_session Threads::Threads)
add_test(NAME test_session_threads COMMAND test_session_threads)

# The engine patch step is one command: CI (five steps), the configure error, the recipe in docs/PROGRESS.md and the PR
# doc. This is a text check (no build, no compiler): the four files must give the same command, or the check is red.
add_test(NAME test_patch_command
         COMMAND ${CMAKE_COMMAND} "-Droot=${PROJECT_SOURCE_DIR}" -P "${CMAKE_CURRENT_SOURCE_DIR}/patch_command.cmake")
