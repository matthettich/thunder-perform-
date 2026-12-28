// The Android app: a NativeActivity whose window is drawn with OpenGL ES 3 through Dear ImGui, with the shared host
// (engine + AAudio) in the same process. No web view and no page: the UI is app/ui/ui.cpp, compiled in. The Java is
// ThunderActivity, which forwards the document picker's Activity result to native code (saf.cpp, decision 29), and
// MidiPorts, which opens MIDI devices (app/midi/midi_android.cpp).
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
#include <android/asset_manager.h>
#include <android/configuration.h>
#include <android/log.h>
#include <sys/stat.h>
#include <android_native_app_glue.h>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "host.h"
#include "imgui.h"
#include "imgui_impl_android.h"
#include "imgui_impl_opengl3.h"
#include "midi_in.h"
#include "saf.h"
#include "ui.h"

#ifndef TP_ENGINE_PIN
#define TP_ENGINE_PIN "unknown"
#endif
#ifndef TP_APP_BUILD
#define TP_APP_BUILD ""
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
bool gHidden = false;     // between APP_CMD_STOP and APP_CMD_START: nothing of the window is seen
float gDensity = 0.0f;    // what the UI was made for
bool gShowing = false;    // the phone was told that the app plays (PlayService), under the name gShown
bool gTell = false;       // ... and is to be told again
std::string gShown;

std::unique_ptr<tp::HostCore> gHost;
std::unique_ptr<tp::ui::Ui> gUi;
std::unique_ptr<tp::midi::Input> gMidi;   // lives with the Ui, which is detached from it before either goes

// The display's density, so the UI is finger-sized on a phone and not tiny on a tablet.
float windowDensity(android_app* app) {
  int dpi = tp::android::densityDpi(app);   // the asset manager's can keep what it had at the start
  if (dpi <= 0) {
    AConfiguration* config = AConfiguration_new();
    AConfiguration_fromAssetManager(config, app->activity->assetManager);
    dpi = AConfiguration_getDensity(config);
    AConfiguration_delete(config);
  }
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

// The set as it was when the app was last left, beside the one SAVE writes: Android may end the app while it is away.
std::string autosavePath(android_app* app) {
  const std::string set = tp::android::setPath(app);
  return set.empty() ? set : set.substr(0, set.find_last_of('/') + 1) + "autosave.tpset";
}

// The folder for the app's own files: where the set is (saf.cpp).
std::string profileFolder(android_app* app) {
  const std::string set = tp::android::setPath(app);
  if (set.empty()) return set;
  const std::string folder = set.substr(0, set.find_last_of('/'));
  ::mkdir(folder.c_str(), 0700);   // usually there already, not on every phone at a first start
  return folder;
}

// The General MIDI font, from the APK's assets (app/build.gradle.kts puts it there). Null when it is not in this build.
// Read on the render thread, which the Ui ends before the activity goes.
tp::FontReader gmFontAsset(AAssetManager* assets) {
  static const char* const kPath = "sounds/FluidR3Mono_GM.sf3";
  AAsset* there = AAssetManager_open(assets, kPath, AASSET_MODE_UNKNOWN);
  if (!there) return nullptr;
  AAsset_close(there);
  return [assets] {
    std::vector<uint8_t> bytes;
    AAsset* asset = AAssetManager_open(assets, kPath, AASSET_MODE_STREAMING);
    if (!asset) return bytes;
    bytes.resize(static_cast<size_t>(AAsset_getLength64(asset)));
    size_t got = 0;
    while (got < bytes.size()) {
      const int n = AAsset_read(asset, bytes.data() + got, bytes.size() - got);
      if (n <= 0) break;
      got += static_cast<size_t>(n);
    }
    AAsset_close(asset);
    if (got != bytes.size()) bytes.clear();
    return bytes;
  };
}

// The Ui and the performance in it live as long as the activity, not as long as its window: a look at another app must
// not cost what was not saved, nor stop the set that is open. It needs ImGui, so the first window makes it.
void openUi(android_app* app) {
  gUi.reset(new tp::ui::Ui(*gHost));
  // The document picker answers through an Activity result, so the Ui asks the shell for one and this shell's answer is
  // the Storage Access Framework (saf.cpp, decision 29).
  tp::android::install(*gUi, app);
  gUi->setGmFont(gmFontAsset(app->activity->assetManager));
  gUi->setProfileFolder(profileFolder(app));
  // Removed by SAVE and by an OPEN that gives work up, so that it does not come back (decision 67). Written at pause.
  gUi->setAutosave(autosavePath(app), 0.0);
  gUi->setOpenReplaces(true);   // the phone keeps one set
  gMidi = tp::midi::openInput(app);
  gUi->setMidiInput(gMidi.get());
  // The set this app keeps (decision 30): SAVE writes this file. What was open when the app was last left is newer when
  // it was not saved. A first start has neither and keeps the starter set. A file that will not load leaves what is open
  // and says so in the log: refusing to start over one bad file would leave the phone with no way back into the app.
  const std::string setFile = tp::android::setPath(app), autosaved = gUi->autosaveFile();
  struct stat saved {}, left {};
  const bool haveSet = !setFile.empty() && ::stat(setFile.c_str(), &saved) == 0;
  const bool haveLeft = !autosaved.empty() && ::stat(autosaved.c_str(), &left) == 0;
  const bool newer = haveLeft && (!haveSet || left.st_mtim.tv_sec > saved.st_mtim.tv_sec ||
                                  (left.st_mtim.tv_sec == saved.st_mtim.tv_sec && left.st_mtim.tv_nsec >= saved.st_mtim.tv_nsec));
  std::string why;
  // Called without one too: a restore that never finished has left it under another name, which is to be said.
  if (!((!haveLeft || newer) && gUi->restoreAutosave(&why, &setFile)) && haveSet) gUi->loadSet(setFile, &why);
  if (!why.empty()) __android_log_print(ANDROID_LOG_WARN, kTag, "set: %s", why.c_str());
  gUi->start();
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
  display.d = gDensity = windowDensity(app);
  display.unitsArePixels = true;
  display.platform = TP_APP_PLATFORM;
  display.touch = true;
  display.build = TP_APP_BUILD;
  tp::ui::init(display);

  ImGui_ImplAndroid_Init(app->window);
  ImGui_ImplOpenGL3_Init("#version 300 es");

  if (!gUi) openUi(app);
  gInitialized = true;
}

// The finger that is ImGui's mouse, by its pointer id; -1 when there is none. ImGui has one mouse and its Android backend
// drops every finger after the first, so the others go to the Ui, which knows what it drew where (Ui::finger).
int32_t gFirst = -1;

void shutdownGraphics() {
  if (!gInitialized) return;
  // Only what draws goes with the surface. Whatever a finger held is let go of: its Up will not come.
  if (gUi) gUi->letGoTouches();
  gFirst = -1;
  ImGui_ImplOpenGL3_Shutdown();
  ImGui_ImplAndroid_Shutdown();
  tp::ui::shutdown();

  teardownEgl();
  gInitialized = false;
}

// Holds the app up while it plays, or lets go (decision 70), and takes the notification's STOP.
void keepPlaying() {
  if (!gUi) return;
  if (gShowing && tp::android::takeStop()) gUi->stopFromOutside();
  const bool want = gUi->playingOn();
  const std::string name = want ? gUi->perform().set().name : std::string();
  if (!gTell && want == gShowing && name == gShown) return;
  gShowing = want;
  gShown = name;
  gTell = false;
  tp::android::showPlaying(want ? &gShown : nullptr);
}

void drawFrame(android_app* app) {
  if (!gInitialized || !gUi) return;
  // A fold can hand the window to a display of another density without taking it away.
  static unsigned looks = 0;
  if (looks++ % 30 == 29 && app->window && windowDensity(app) != gDensity) {
    shutdownGraphics();
    initGraphics(app);
    if (!gInitialized) return;
  }
  ImGuiIO& io = ImGui::GetIO();
  tp::android::deliver(*gUi);
  // The cutout and any bars that stay (they change with a fold, a turn, multi-window): asked a few times a second.
  static unsigned frames = 0;
  static ImVec2 size;
  const bool resized = size.x != io.DisplaySize.x || size.y != io.DisplaySize.y;
  size = io.DisplaySize;
  if (frames++ % 30 == 0 || resized) {
    int edges[4];
    if (tp::android::safeInsets(edges)) gUi->setInsets((float)edges[0], (float)edges[1], (float)edges[2], (float)edges[3]);
  }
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
      // A set that is heard goes on: another app, the screen off, a fold (decision 70). The engine, the audio and MIDI stay
      // and PlayService keeps the process up. Else the audio stops with the app, as a pad on a controller must not start it.
      if (gUi) gUi->leave();
      else if (gHost) gHost->stop();
      keepPlaying();   // while the app still counts as in sight, where a service may be started
      break;
    case APP_CMD_RESUME:
      if (gUi) gUi->comeBack(gMidi.get());
      gTell = true;   // a start the phone refused while the app was away is asked for again
      break;
    case APP_CMD_START:
      gHidden = false;
      break;
    case APP_CMD_STOP:
      gHidden = true;
      // Looked at again: a pause can come before the first window has started the grid (the permission's dialog).
      if (gUi) gUi->leave();
      keepPlaying();
      break;
    default:
      break;
  }
}

int32_t handleInput(android_app*, AInputEvent* event) {
  if (AInputEvent_getType(event) != AINPUT_EVENT_TYPE_MOTION || AMotionEvent_getPointerCount(event) == 0 || !gUi ||
      (AInputEvent_getSource(event) & AINPUT_SOURCE_TOUCHSCREEN) != AINPUT_SOURCE_TOUCHSCREEN ||
      AMotionEvent_getToolType(event, 0) != AMOTION_EVENT_TOOL_TYPE_FINGER)
    return ImGui_ImplAndroid_HandleInputEvent(event);   // keys, a mouse, a pen
  using Touch = tp::ui::Ui::Touch;
  ImGuiIO& io = ImGui::GetIO();
  const int32_t action = AMotionEvent_getAction(event);
  const size_t index = (size_t)((action & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT);
  const int32_t id = AMotionEvent_getPointerId(event, index);
  const float x = AMotionEvent_getX(event, index), y = AMotionEvent_getY(event, index);
  io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
  switch (action & AMOTION_EVENT_ACTION_MASK) {
    case AMOTION_EVENT_ACTION_DOWN:
    case AMOTION_EVENT_ACTION_POINTER_DOWN:
      if ((action & AMOTION_EVENT_ACTION_MASK) == AMOTION_EVENT_ACTION_DOWN) {   // a new gesture: nothing is held from the last
        gUi->finger(0, Touch::Cancel, 0.0f, 0.0f);
        gFirst = -1;
      }
      if (gFirst < 0) {
        gFirst = id;
        io.AddMousePosEvent(x, y);
        io.AddMouseButtonEvent(0, true);
      } else {
        gUi->finger(id, Touch::Down, x, y);
      }
      return 1;
    case AMOTION_EVENT_ACTION_UP:
    case AMOTION_EVENT_ACTION_POINTER_UP:
      if (id == gFirst) {
        gFirst = -1;
        io.AddMousePosEvent(x, y);
        io.AddMouseButtonEvent(0, false);
      } else {
        gUi->finger(id, Touch::Up, x, y);
      }
      return 1;
    case AMOTION_EVENT_ACTION_MOVE:   // one event for all of them
      for (size_t i = 0; i < AMotionEvent_getPointerCount(event); i++) {
        const int32_t each = AMotionEvent_getPointerId(event, i);
        if (each == gFirst) io.AddMousePosEvent(AMotionEvent_getX(event, i), AMotionEvent_getY(event, i));
        else gUi->finger(each, Touch::Move, AMotionEvent_getX(event, i), AMotionEvent_getY(event, i));
      }
      return 1;
    case AMOTION_EVENT_ACTION_CANCEL:   // the system took the touch (a gesture, a call)
      gUi->finger(0, Touch::Cancel, 0.0f, 0.0f);
      if (gFirst >= 0) io.AddMouseButtonEvent(0, false);
      gFirst = -1;
      return 1;
    default:
      return 0;
  }
}

}  // namespace

void android_main(android_app* app) {
  app->onAppCmd = handleCommand;
  app->onInputEvent = handleInput;

  tp::HostOptions options;
  options.platform = TP_APP_PLATFORM;
  options.enginePin = TP_ENGINE_PIN;
  gHost.reset(new tp::HostCore(options));

  // This thread asks Java several times a second: attached once, for as long as it runs.
  JNIEnv* env = nullptr;
  const bool attached = app->activity->vm->AttachCurrentThread(&env, nullptr) == JNI_OK;

  gHidden = gShowing = gTell = false;
  gShown.clear();
  while (true) {
    int events = 0;
    android_poll_source* source = nullptr;
    // With nothing to draw: look in thirty times a second while the audio runs, else block.
    const auto wait = [] { return gInitialized && !gHidden ? 0 : gHost->running() ? 30 : -1; };
    while (ALooper_pollOnce(wait(), nullptr, &events, reinterpret_cast<void**>(&source)) >= 0) {
      if (source) source->process(app, source);
      if (app->destroyRequested) {
        shutdownGraphics();
        if (gUi && gUi->away()) gUi->saveAway();   // swiped away while it played
        gHost->stop();
        if (gUi) gUi->setMidiInput(nullptr);
        gMidi.reset();
        gUi.reset();
        gHost.reset();
        if (attached) app->activity->vm->DetachCurrentThread();
        return;
      }
    }
    if (gInitialized && !gHidden) drawFrame(app);
    else if (gUi && gHost->running()) gUi->pumpAway();
    keepPlaying();
  }
}
