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
tp_test(test_ui)       # the native window, built headlessly and driven like a finger would
target_link_libraries(test_ui PRIVATE tp_ui)   # only the UI test needs Dear ImGui
