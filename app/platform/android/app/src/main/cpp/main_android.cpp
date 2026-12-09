// The Android app: a NativeActivity whose window is drawn with OpenGL ES 3 through Dear ImGui, with the shared host
// (engine + AAudio) in the same process. No web view and no page: the UI is app/ui/ui.cpp, compiled in. The one Java
// class is ThunderActivity, which forwards the document picker's Activity result to native code (saf.cpp, decision 29).
//
// The activity is `app.thunderperform.ThunderActivity`, a subclass of `android.app.NativeActivity` that adds nothing
// else: Android starts this process, and the native_app_glue loop below owns the window's lifecycle. Folding the Fold
// does not restart anything: the activity declares the configuration changes it handles, so the surface is resized in
// place.
//
// The app keeps one set for itself, in its private storage (saf.cpp, decision 30): SAVE writes it and a new Ui opens it,
// so an import made with the picker is still there after a restart.
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <android/configuration.h>
#include <android/log.h>
#include <android_native_app_glue.h>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <string>

#include "host.h"
#include "imgui.h"
#include "imgui_impl_android.h"
#include "imgui_impl_opengl3.h"
#include "saf.h"
#include "ui.h"

#ifndef TP_ENGINE_PIN
#define TP_ENGINE_PIN "unknown"
#endif
#ifndef TP_APP_PLATFORM
#define TP_APP_PLATFORM "unknown"
#endif

namespace {

const char* kTag = "ThunderPerform";

EGLDisplay gDisplay = EGL_NO_DISPLAY;
EGLSurface gSurface = EGL_NO_SURFACE;
EGLContext gContext = EGL_NO_CONTEXT;
bool gInitialized = false;

std::unique_ptr<tp::HostCore> gHost;
std::unique_ptr<tp::ui::Ui> gUi;

// The display's density, so the UI is finger-sized on a phone and not tiny on a tablet.
float windowDensity(android_app* app) {
  AConfiguration* config = AConfiguration_new();
  AConfiguration_fromAssetManager(config, app->activity->assetManager);
  const int dpi = AConfiguration_getDensity(config);
  AConfiguration_delete(config);
  if (dpi <= 0) return 2.0f;
  return std::min(3.5f, std::max(1.0f, (float)dpi / 160.0f));
}

// Gives back everything EGL has acquired so far, in the order the spec asks for, and leaves the globals empty so the
// next APP_CMD_INIT_WINDOW starts from nothing. Every failure path below calls it: without this, a half-built display
// was leaked, and the retry re-ran eglInitialize on a display that was still live (phase 0 code review, finding #11).
void teardownEgl() {
  if (gDisplay != EGL_NO_DISPLAY) {
    eglMakeCurrent(gDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (gContext != EGL_NO_CONTEXT) eglDestroyContext(gDisplay, gContext);
    if (gSurface != EGL_NO_SURFACE) eglDestroySurface(gDisplay, gSurface);
    eglTerminate(gDisplay);
  }
  gDisplay = EGL_NO_DISPLAY;
  gContext = EGL_NO_CONTEXT;
  gSurface = EGL_NO_SURFACE;
}

void initGraphics(android_app* app) {
  if (gInitialized) return;

  gDisplay = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (gDisplay == EGL_NO_DISPLAY) {
    __android_log_print(ANDROID_LOG_ERROR, kTag, "EGL: no display");
    return;
  }
  if (eglInitialize(gDisplay, nullptr, nullptr) != EGL_TRUE) {
    __android_log_print(ANDROID_LOG_ERROR, kTag, "EGL: the display did not initialise");
    gDisplay = EGL_NO_DISPLAY;   // nothing was acquired: no eglTerminate on a display that never came up
    return;
  }
  const EGLint attributes[] = {EGL_BLUE_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_RED_SIZE, 8, EGL_DEPTH_SIZE, 24,
                               EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_NONE};
  EGLConfig config = nullptr;
  EGLint count = 0;
  if (eglChooseConfig(gDisplay, attributes, &config, 1, &count) != EGL_TRUE || count == 0) {
    __android_log_print(ANDROID_LOG_ERROR, kTag, "EGL: no config");
    teardownEgl();
    return;
  }
  EGLint format = 0;
  eglGetConfigAttrib(gDisplay, config, EGL_NATIVE_VISUAL_ID, &format);
  ANativeWindow_setBuffersGeometry(app->window, 0, 0, format);

  const EGLint contextAttributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
  gContext = eglCreateContext(gDisplay, config, EGL_NO_CONTEXT, contextAttributes);
  gSurface = eglCreateWindowSurface(gDisplay, config, app->window, nullptr);
  if (gContext == EGL_NO_CONTEXT || gSurface == EGL_NO_SURFACE ||
      eglMakeCurrent(gDisplay, gSurface, gSurface, gContext) != EGL_TRUE) {
    __android_log_print(ANDROID_LOG_ERROR, kTag, "EGL: no context or surface");
    teardownEgl();
    return;
  }

  tp::ui::Display display;
  display.d = windowDensity(app);
  display.unitsArePixels = true;
  display.platform = TP_APP_PLATFORM;
  display.touch = true;
  tp::ui::init(display);

  ImGui_ImplAndroid_Init(app->window);
  ImGui_ImplOpenGL3_Init("#version 300 es");

  if (!gUi) gUi.reset(new tp::ui::Ui(*gHost));
  // The document picker answers through an Activity result, so the Ui asks the shell for one and this shell's answer is
  // the Storage Access Framework (saf.cpp, decision 29). Installed per Ui: a new surface is a new Ui.
  tp::android::install(*gUi, app);
  // The set this app keeps (decision 30): SAVE writes this file and every new Ui opens it, so an import outlives the
  // window. A first start has no file and keeps the starter set. A file that will not load leaves the starter set open
  // and says so in the log: refusing to start over one bad file would leave the phone with no way back into the app.
  const std::string setFile = tp::android::setPath(app);
  std::FILE* found = setFile.empty() ? nullptr : std::fopen(setFile.c_str(), "rb");
  if (found) {
    std::fclose(found);
    std::string why;
    if (!gUi->loadSet(setFile, &why)) __android_log_print(ANDROID_LOG_WARN, kTag, "set: %s", why.c_str());
  }
  gUi->start();

  gInitialized = true;
}

void shutdownGraphics() {
  if (!gInitialized) return;
  // The UI object belongs to the surface (it re-reads the display's size every frame); the host and the audio it
  // owns are not the surface's: they live for the process.
  gUi.reset();
  ImGui_ImplOpenGL3_Shutdown();
  ImGui_ImplAndroid_Shutdown();
  tp::ui::shutdown();

  teardownEgl();
  gInitialized = false;
}

void drawFrame() {
  if (!gInitialized || !gUi) return;
  ImGuiIO& io = ImGui::GetIO();
  ImGui_ImplOpenGL3_NewFrame();
  ImGui_ImplAndroid_NewFrame();
  ImGui::NewFrame();
  gUi->frame();
  ImGui::Render();

  glViewport(0, 0, (int)io.DisplaySize.x, (int)io.DisplaySize.y);
  glClearColor(tp::ui::kBackground[0], tp::ui::kBackground[1], tp::ui::kBackground[2], 1.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
  eglSwapBuffers(gDisplay, gSurface);
}

void handleCommand(android_app* app, int32_t command) {
  switch (command) {
    case APP_CMD_INIT_WINDOW:
      if (app->window) initGraphics(app);
      break;
    case APP_CMD_TERM_WINDOW:
      shutdownGraphics();
      break;
    case APP_CMD_PAUSE:
      // No foreground service yet (docs/REVIEW-PHASE-0.md): the audio stops with the app instead of playing on
      // silently in the background. The engine goes with it, so the pad has to stop claiming the tone is playing: a
      // resume starts a fresh engine, and a stale "playing" would send test.stop to it (review finding #6).
      if (gHost) gHost->stop();
      if (gUi) gUi->onHostStopped();
      break;
    case APP_CMD_RESUME:
      if (gUi) gUi->start();
      break;
    default:
      break;
  }
}

int32_t handleInput(android_app*, AInputEvent* event) { return ImGui_ImplAndroid_HandleInputEvent(event); }

}  // namespace

void android_main(android_app* app) {
  app->onAppCmd = handleCommand;
  app->onInputEvent = handleInput;

  tp::HostOptions options;
  options.platform = TP_APP_PLATFORM;
  options.enginePin = TP_ENGINE_PIN;
  gHost.reset(new tp::HostCore(options));

  while (true) {
    int events = 0;
    android_poll_source* source = nullptr;
    // While there is no window, block: nothing to draw and nothing to drain.
    while (ALooper_pollOnce(gInitialized ? 0 : -1, nullptr, &events, reinterpret_cast<void**>(&source)) >= 0) {
      if (source) source->process(app, source);
      if (app->destroyRequested) {
        shutdownGraphics();
        gHost->stop();
        return;
      }
    }
    drawFrame();
  }
}
