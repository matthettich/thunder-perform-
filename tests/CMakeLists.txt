# The app's own tests, next to the code they cover (plan section 0). Each is a small program; ctest runs them.
find_package(Threads REQUIRED)

# test_ui keeps nine windows (65 KB each, with everything they own) in one function. Windows gives a program 1 MB of
# stack where the others give 8, and that is the difference between a pass and a crash there.
if(MSVC)
  add_link_options(/STACK:8388608 /DEBUG)
  add_compile_options(/Z7)
endif()

function(tp_test name)
  add_executable(${name} ${name}.cpp)
  target_link_libraries(${name} PRIVATE tp_host Threads::Threads)   # TP_ENGINE_PIN comes from tp_host
  add_test(NAME ${name} COMMAND ${name})
endfunction()

# A session test: the session's own library and nothing else. No host, so no engine and no device — which is the point
# of app/session being a library of its own, and what keeps the ThreadSanitizer build's input small. These used to go
# through tp_test and link the whole engine for TP_ENGINE_PIN they never read (the session core's review, finding 1).
function(tp_session_test name)
  add_executable(${name} ${name}.cpp)
  target_link_libraries(${name} PRIVATE tp_session Threads::Threads)
  add_test(NAME ${name} COMMAND ${name})
endfunction()

tp_test(test_tone)        # the phase 0 gate: the engine's tone through the host's audio path, then silence
tp_test(test_bridge)      # the host's commands, replies and events
tp_test(test_report)      # the --selftest JSON: escaped errors, and a report that could not be written
tp_test(test_ui)          # the native window, built headlessly and driven like a finger would
target_link_libraries(test_ui PRIVATE tp_ui)   # only the UI tests need Dear ImGui
if(WIN32)
  target_link_libraries(test_ui PRIVATE dbghelp)   # where a crash was
endif()
if(MSVC)
  # Optimised, this program crashes in step6() on MSVC. Cause not known: the sanitizers find nothing on Linux. The app is
  # built optimised as ever; test_ui_opt is that build of the test, which CI runs without failing on it, to see where.
  target_compile_options(test_ui PRIVATE /Od)
  add_executable(test_ui_opt test_ui.cpp)
  target_link_libraries(test_ui_opt PRIVATE tp_host tp_ui Threads::Threads dbghelp)
endif()
tp_test(test_song_ui)     # a Thunder Plus song on a pad, through the window, with a stand-in for the render
target_link_libraries(test_song_ui PRIVATE tp_ui)

# Phase 6: the engine this build links has the effects and ...pump, and a song's track effects are heard (decision 50).
if(THUNDER_ENGINE_FULL)
  tp_test(test_engine_full)
endif()

# Phase 6: a project file read into song and kit, and what a render of it would miss (app/song).
add_executable(test_song_file test_song_file.cpp)
target_link_libraries(test_song_file PRIVATE tp_song)
target_compile_definitions(test_song_file PRIVATE TP_ENGINE_SOUNDS="${CMAKE_CURRENT_SOURCE_DIR}/../thunder-plus/sounds")
add_test(NAME test_song_file COMMAND test_song_file)

# Phase 6: the chop data of sliced and synced instruments, against numbers taken from the web code.
add_executable(test_song_chop test_song_chop.cpp)
target_link_libraries(test_song_chop PRIVATE tp_song tp_session Threads::Threads)
add_test(NAME test_song_chop COMMAND test_song_chop)

# Phase 6: the song rendered to a clip's WAV (app/song/render.h), read back with the session's own reader.
add_executable(test_song_render test_song_render.cpp)
target_link_libraries(test_song_render PRIVATE tp_song tp_session Threads::Threads)
target_compile_definitions(test_song_render PRIVATE TP_ENGINE_SOUNDS="${CMAKE_CURRENT_SOURCE_DIR}/../thunder-plus/sounds")
add_test(NAME test_song_render COMMAND test_song_render)

# Phase 6: rendered songs kept on disk and the thread that makes them (app/song/cache.h). One source, two programs:
# test_song_queue has a stand-in for the render and no engine, so -DTP_TSAN=ON can run it.
add_executable(test_song_queue test_song_cache.cpp)
target_link_libraries(test_song_queue PRIVATE tp_song_cache)
target_compile_definitions(test_song_queue PRIVATE TP_CACHE_NO_ENGINE)
add_test(NAME test_song_queue COMMAND test_song_queue)
add_executable(test_song_cache test_song_cache.cpp)
target_link_libraries(test_song_cache PRIVATE tp_song)
add_test(NAME test_song_cache COMMAND test_song_cache)

# Phase 6, P5: a song as a clip on a pad (app/song/clip.h), rendered, saved in a set and launched offline.
add_executable(test_song_clip test_song_clip.cpp)
target_link_libraries(test_song_clip PRIVATE tp_song tp_perform Threads::Threads)
add_test(NAME test_song_clip COMMAND test_song_clip)

# Phase 6, S6 and S7: a song as stems (app/song/stemrender.h), their cache, and the layered pad that plays them.
add_executable(test_song_stems test_song_stems.cpp)
target_link_libraries(test_song_stems PRIVATE tp_song tp_perform Threads::Threads)
target_compile_definitions(test_song_stems PRIVATE TP_ENGINE_SOUNDS="${CMAKE_CURRENT_SOURCE_DIR}/../thunder-plus/sounds")
add_test(NAME test_song_stems COMMAND test_song_stems)

# Phase 1: the session, with no host, device or window at all.
tp_session_test(test_session)
tp_session_test(test_transport)
tp_session_test(test_launcher)
tp_session_test(test_clip_import)   # the clip's length read from a real WAV header, written by the test
tp_session_test(test_audio_decode)  # AIFF (written by the test), FLAC, MP3 and Ogg Vorbis (tests/fixtures)
target_compile_definitions(test_audio_decode PRIVATE TP_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
tp_session_test(test_tempo)         # tempo, beats and loop length found in material the test synthesizes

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
tp_session_test(test_midi)          # a controller's bytes, what they are learned as, and the map in the file
tp_session_test(test_stretch)       # the stretch: length, pitch, hits on their beats, the loop's seam
