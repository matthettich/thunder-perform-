# The app: a shared host library (engine + audio + bridge) and, per platform, a thin shell that puts its web view in
# front of it. Nothing about clips, tracks or the mixer lives here yet: that is phase 1 onward, in the UI and (for the
# clock and the audio) in the engine.
add_library(tp_host STATIC host/host.cpp host/audio.cpp)
target_include_directories(tp_host PUBLIC host)
target_link_libraries(tp_host PUBLIC thunder_core)
target_compile_features(tp_host PUBLIC cxx_std_17)
if(MSVC)
  target_compile_options(tp_host PRIVATE /W4 /EHsc /utf-8)
  target_compile_definitions(tp_host PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(tp_host PRIVATE -Wall -Wextra)
endif()
# miniaudio's header, vendored by the engine submodule (the same copy Thunder Plus's native hosts use).
target_include_directories(tp_host PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../thunder-plus/io/vendor/miniaudio")
find_package(Threads REQUIRED)
target_link_libraries(tp_host PUBLIC Threads::Threads)
# miniaudio's CoreAudio and WASAPI backends need their platform libraries; PUBLIC so the shells and the tests (which
# link the host) get them too.
if(APPLE)
  target_link_libraries(tp_host PUBLIC "-framework CoreFoundation" "-framework CoreAudio" "-framework AudioToolbox")
elseif(WIN32)
  target_link_libraries(tp_host PUBLIC winmm avrt ole32 oleaut32 uuid)
endif()

# The version the host reports (the page shows it) and the engine commit it was built from (docs/ARCHITECTURE.md).
set(TP_ENGINE_PIN "unknown")
find_package(Git QUIET)
if(GIT_FOUND AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../../thunder-plus/native/core")
  execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${CMAKE_CURRENT_SOURCE_DIR}/../../thunder-plus" rev-parse --short=8 HEAD
                  OUTPUT_VARIABLE TP_ENGINE_PIN OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE TP_GIT_RC)
  if(NOT TP_GIT_RC EQUAL 0)
    set(TP_ENGINE_PIN "unknown")
  endif()
endif()
target_compile_definitions(tp_host PUBLIC TP_ENGINE_PIN="${TP_ENGINE_PIN}")

# The web UI: one page, copied next to (or into) each shell. No build step, as in Thunder Plus: what is in app/web is
# what the app shows.
add_custom_target(tp_web SOURCES web/index.html)

# ---- Linux: the headless harness (CI's test tone, and a console demo) -------------------------------------------
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_executable(thunder_perform_dev dev/main_linux.cpp)
  target_link_libraries(thunder_perform_dev PRIVATE tp_host)
  target_compile_definitions(thunder_perform_dev PRIVATE TP_APP_VERSION="0.1.0")
endif()

# ---- Windows: Win32 + WebView2 ----------------------------------------------------------------------------------
if(WIN32 AND THUNDER_BUILD_SHELLS)
  if(NOT THUNDER_WEBVIEW2_DIR OR NOT EXISTS "${THUNDER_WEBVIEW2_DIR}/build/native/include/WebView2.h")
    message(FATAL_ERROR "THUNDER_BUILD_SHELLS on Windows needs -DTHUNDER_WEBVIEW2_DIR=<Microsoft.Web.WebView2 package folder>")
  endif()
  if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(WV2_ARCH x64)
  else()
    set(WV2_ARCH x86)
  endif()
  add_executable(ThunderPerform WIN32 platform/win/main_win.cpp)
  target_include_directories(ThunderPerform PRIVATE "${THUNDER_WEBVIEW2_DIR}/build/native/include")
  target_link_libraries(ThunderPerform PRIVATE tp_host
    "${THUNDER_WEBVIEW2_DIR}/build/native/${WV2_ARCH}/WebView2Loader.dll.lib"
    user32 ole32 shell32 shlwapi advapi32 oleaut32 runtimeobject)
  target_compile_definitions(ThunderPerform PRIVATE TP_APP_VERSION="0.1.0" UNICODE _UNICODE)
  target_compile_options(ThunderPerform PRIVATE /EHsc /utf-8 /W3)
  # The page travels with the exe (web/ next to it), as Thunder Plus's shells bundle their page.
  add_custom_command(TARGET ThunderPerform POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/web" "$<TARGET_FILE_DIR:ThunderPerform>/web"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${THUNDER_WEBVIEW2_DIR}/build/native/${WV2_ARCH}/WebView2Loader.dll" "$<TARGET_FILE_DIR:ThunderPerform>"
    COMMENT "Bundling the page and WebView2Loader.dll")
endif()

# ---- macOS: Cocoa + WKWebView -----------------------------------------------------------------------------------
if(APPLE AND THUNDER_BUILD_SHELLS)
  enable_language(OBJCXX)
  add_executable(ThunderPerform MACOSX_BUNDLE platform/mac/main_mac.mm)
  target_link_libraries(ThunderPerform PRIVATE tp_host "-framework Cocoa" "-framework WebKit")
  target_compile_definitions(ThunderPerform PRIVATE TP_APP_VERSION="0.1.0")
  target_compile_options(ThunderPerform PRIVATE -fobjc-arc)
  set_target_properties(ThunderPerform PROPERTIES
    OUTPUT_NAME "Thunder Perform"
    MACOSX_BUNDLE_BUNDLE_NAME "Thunder Perform"
    MACOSX_BUNDLE_GUI_IDENTIFIER "com.matthettich.thunderperform"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "0.1.0"
    MACOSX_BUNDLE_BUNDLE_VERSION "0.1.0"
    MACOSX_BUNDLE_INFO_STRING "Thunder Perform (phase 0 shell, unsigned)")
  add_custom_command(TARGET ThunderPerform POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/web" "$<TARGET_BUNDLE_CONTENT_DIR:ThunderPerform>/Resources/web"
    COMMENT "Bundling the page into the app")
endif()
