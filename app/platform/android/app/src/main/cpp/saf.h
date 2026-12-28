// Android's file picker: the Storage Access Framework, through the one Java class in the app (docs/DECISIONS.md 29).
//
// The shared UI asks a shell for a dialog through tp::ui::FileChooser (app/ui/ui.h). On Windows and macOS that is a
// modal dialog in the shell. On Android a SAF pick is an Activity result, and Android delivers results to Java, not to
// native_app_glue — so ThunderActivity (app/src/main/java/app/thunderperform) forwards the one result this app starts
// to the native method this module registers. It does nothing else, and no library is loaded there.
#ifndef TP_ANDROID_SAF_H
#define TP_ANDROID_SAF_H

#include <string>

struct android_app;   // native_app_glue's struct: the shell hands it in; this module keeps the activity

namespace tp {
namespace ui {
class Ui;
}

namespace android {

// Installs the picker on the UI, once per Ui.
// `app` is the glue loop's struct: its activity is what starts the picker and what the result comes back to.
void install(ui::Ui& ui, android_app* app);

// The frame loop's, before each frame: a picker's answer, when one has come, goes to the UI (Ui::filePicked).
void deliver(ui::Ui& ui);

// What the system keeps of the window's edges, left, top, right, bottom, in pixels (ThunderActivity.safeInsets). False
// when it cannot be asked; `out` is then as it was.
bool safeInsets(int out[4]);

// The configuration's density as Java has it now (ThunderActivity.densityDpi), 0 when it cannot be asked. The native
// thread, attached.
int densityDpi(android_app* app);

// The activity's PlayService (decision 70): up, with `set` in its notification, or down (null). Java does it on its own
// thread later; nothing here waits for that.
void showPlaying(const std::string* set);
// True once after the notification's STOP was pressed.
bool takeStop();

// The file the phone keeps its set in: `<the app's private storage>/performance.tpset`. SAVE writes it and the start of
// the app opens it, so an import survives a restart (docs/DECISIONS.md 30). "" when the app has no storage folder.
std::string setPath(android_app* app);

}  // namespace android
}  // namespace tp
#endif
