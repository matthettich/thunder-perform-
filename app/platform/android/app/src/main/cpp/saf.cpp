// The Fold's file picker: the Storage Access Framework, through the one Java class in the app (docs/DECISIONS.md 29).
//
// A SAF pick is an Activity result, and android.app.NativeActivity does not forward onActivityResult to native code —
// ANativeActivity has no callback for it. ThunderActivity (app/src/main/java/app/thunderperform) is the one Java class:
// it forwards the pick's result to the native method registered below, and does nothing else.
//
// The result is a content:// URI, and a set stores file paths (decision 25). So the picker copies the chosen document
// into the set's media folder — the app's own media folder for a set that has no folder yet — after reading the WAV
// header from the copy in the app's cache, so a file the app would refuse leaves nothing behind and no half-imported
// clip. The copy is what a set can name after a restart; the URI cannot be.
//
// Threads: the UI asks from inside a frame, on native_app_glue's thread, and this blocks that thread until the result
// arrives on the Java main thread. The Java thread is not blocked, which is why that is not a deadlock. Lifecycle events
// queue up while the picker is open and are handled when the frame returns; this deliberately does not pump them,
// because a TERM_WINDOW handled in here would tear the UI down under the frame that opened the picker.
#include "saf.h"

#include <android/log.h>
#include <android_native_app_glue.h>
#include <jni.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "audiofile.h"   // readAudioFileInfo, uniqueImportPath: the picked file is checked and named here
#include "ui.h"

namespace tp {
namespace android {
namespace {

// The one request code this app starts an activity with ("TP"). The callback ignores anything else.
constexpr jint kPickAudio = 0x5450;

ANativeActivity* gActivity = nullptr;   // installed once, before the first frame
JavaVM* gVm = nullptr;
bool gRegistered = false;               // the result method is registered once per process

// The picker's answer, handed from the Java main thread to the frame thread that is waiting for it.
std::mutex gMutex;
std::condition_variable gAnswered;
bool gWaiting = false;
bool gHaveResult = false;
int gResultCode = 0;
std::string gUri;

std::string fromJava(JNIEnv* env, jstring text) {
  if (!text) return std::string();
  const char* utf = env->GetStringUTFChars(text, nullptr);
  std::string out = utf ? utf : std::string();
  if (utf) env->ReleaseStringUTFChars(text, utf);
  return out;
}

// The activity's own Java method: this class is ThunderActivity, because the manifest names it (decision 29).
// extern "C": JNI calls this through a plain function pointer, so it is not a C++ symbol.
extern "C" void JNICALL onActivityResult(JNIEnv* env, jclass, jint requestCode, jint resultCode, jstring uri) {
  if (requestCode != kPickAudio) return;
  const std::string picked = fromJava(env, uri);
  {
    std::lock_guard<std::mutex> lock(gMutex);
    if (!gWaiting) return;   // a stale result: nothing is waiting for a file
    gHaveResult = true;
    gResultCode = (int)resultCode;
    gUri = picked;
  }
  gAnswered.notify_all();
}

JNIEnv* attachVm(std::string* error, bool* attached) {
  *attached = false;
  if (!gVm) {
    if (error) *error = "the file picker is not installed";
    return nullptr;
  }
  JNIEnv* env = nullptr;
  const jint state = gVm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
  if (state == JNI_OK && env) return env;
  if (state != JNI_EDETACHED) {
    if (error) *error = "the Java runtime did not hand over an environment";
    return nullptr;
  }
  if (gVm->AttachCurrentThread(&env, nullptr) != JNI_OK || !env) {
    if (error) *error = "this thread could not attach to the Java runtime";
    return nullptr;
  }
  *attached = true;
  return env;
}

// Registers the result method on the activity's class. RegisterNatives (rather than a Java_... symbol) is what works
// here: NativeActivity loads this library itself, so the app's class loader never sees it and implicit resolution
// would not find the symbol.
bool registerResult(JNIEnv* env, std::string* error) {
  if (gRegistered) return true;
  jclass activityClass = env->GetObjectClass(gActivity->clazz);
  if (!activityClass) {
    env->ExceptionClear();
    if (error) *error = "the activity's class is not available";
    return false;
  }
  JNINativeMethod method = {const_cast<char*>("nativeActivityResult"),
                            const_cast<char*>("(IILjava/lang/String;)V"),
                            reinterpret_cast<void*>(&onActivityResult)};
  const jint ok = env->RegisterNatives(activityClass, &method, 1);
  if (ok != JNI_OK || env->ExceptionCheck()) {
    env->ExceptionDescribe();
    env->ExceptionClear();
    if (error) {
      *error =
          "this build cannot receive the picker's result (its activity is not ThunderActivity; docs/DECISIONS.md 29)";
    }
    return false;
  }
  gRegistered = true;
  return true;
}

bool makeFolder(const std::string& dir, std::string* error) {
  if (dir.empty()) return true;
  for (size_t i = 1; i <= dir.size(); i++) {
    if (i != dir.size() && dir[i] != '/') continue;
    const std::string part = dir.substr(0, i);
    if (part.empty() || part == "/") continue;
    if (::mkdir(part.c_str(), 0775) != 0 && errno != EEXIST) {
      if (error) *error = "cannot make the folder " + part + " (" + std::strerror(errno) + ")";
      return false;
    }
  }
  return true;
}

bool copyFile(const std::string& from, const std::string& to, std::string* error) {
  std::FILE* in = std::fopen(from.c_str(), "rb");
  if (!in) {
    if (error) *error = "cannot read the copy that was just made";
    return false;
  }
  std::FILE* out = std::fopen(to.c_str(), "wb");
  if (!out) {
    std::fclose(in);
    if (error) *error = "cannot write " + to;
    return false;
  }
  std::vector<char> buffer(1 << 16);
  bool ok = true;
  for (;;) {
    const size_t n = std::fread(buffer.data(), 1, buffer.size(), in);
    if (n == 0) break;
    if (std::fwrite(buffer.data(), 1, n, out) != n) {
      ok = false;
      break;
    }
  }
  if (std::ferror(in)) ok = false;
  std::fclose(in);
  if (std::fclose(out) != 0) ok = false;
  if (!ok) {
    std::remove(to.c_str());
    if (error) *error = "the file could not be copied into the set";
  }
  return ok;
}

}  // namespace

namespace {

// The name the picker's provider gives the document: the column the Storage Access Framework defines for it, with the
// URI's own last part as the fallback. `uniqueImportPath` has the last word on what is safe to write.
std::string displayName(JNIEnv* env, jobject resolver, jobject uri) {
  std::string name;
  jclass resolverClass = env->GetObjectClass(resolver);
  jmethodID query = env->GetMethodID(
      resolverClass, "query",
      "(Landroid/net/Uri;[Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;Ljava/lang/String;)"
      "Landroid/database/Cursor;");
  if (env->ExceptionCheck()) env->ExceptionClear();   // no name column is fine: the URI is the fallback
  jclass openable = env->FindClass("android/provider/OpenableColumns");
  if (env->ExceptionCheck()) env->ExceptionClear();
  jfieldID nameField = openable ? env->GetStaticFieldID(openable, "DISPLAY_NAME", "Ljava/lang/String;") : nullptr;
  jstring column = nameField ? (jstring)env->GetStaticObjectField(openable, nameField) : nullptr;
  jclass stringClass = env->FindClass("java/lang/String");
  if (env->ExceptionCheck()) env->ExceptionClear();
  if (query && column && stringClass) {
    jobjectArray projection = env->NewObjectArray(1, stringClass, column);
    jobject cursor = projection ? env->CallObjectMethod(resolver, query, uri, projection, nullptr, nullptr, nullptr)
                                : nullptr;
    if (cursor) {
      jclass cursorClass = env->FindClass("android/database/Cursor");
      jmethodID moveToFirst = env->GetMethodID(cursorClass, "moveToFirst", "()Z");
      jmethodID columnIndex = env->GetMethodID(cursorClass, "getColumnIndex", "(Ljava/lang/String;)I");
      jmethodID getString = env->GetMethodID(cursorClass, "getString", "(I)Ljava/lang/String;");
      jmethodID close = env->GetMethodID(cursorClass, "close", "()V");
      if (moveToFirst && columnIndex && getString && close && env->CallBooleanMethod(cursor, moveToFirst)) {
        const jint index = env->CallIntMethod(cursor, columnIndex, column);
        if (index >= 0) name = fromJava(env, (jstring)env->CallObjectMethod(cursor, getString, index));
      }
      if (close) env->CallVoidMethod(cursor, close);
    }
  }
  if (env->ExceptionCheck()) {
    // A provider with no such column is not a failure: the URI's own name is the fallback.
    env->ExceptionDescribe();
    env->ExceptionClear();
  }
  if (name.empty()) {
    jclass uriClass = env->FindClass("android/net/Uri");
    jmethodID lastSegment = uriClass ? env->GetMethodID(uriClass, "getLastPathSegment", "()Ljava/lang/String;") : nullptr;
    if (lastSegment) name = fromJava(env, (jstring)env->CallObjectMethod(uri, lastSegment));
    if (env->ExceptionCheck()) env->ExceptionClear();
  }
  return name;
}

// The app's own cache folder: where the picked bytes land before the WAV header says they are worth keeping.
std::string cacheFolder(JNIEnv* env, jobject activity, jclass activityClass) {
  jmethodID getCacheDir = env->GetMethodID(activityClass, "getCacheDir", "()Ljava/io/File;");
  jobject cache = getCacheDir ? env->CallObjectMethod(activity, getCacheDir) : nullptr;
  std::string path;
  if (cache) {
    jclass fileClass = env->FindClass("java/io/File");
    jmethodID absolute = fileClass ? env->GetMethodID(fileClass, "getAbsolutePath", "()Ljava/lang/String;") : nullptr;
    if (absolute) path = fromJava(env, (jstring)env->CallObjectMethod(cache, absolute));
  }
  if (env->ExceptionCheck()) env->ExceptionClear();
  return path;
}

bool copyPicked(JNIEnv* env, const std::string& uri, const tp::ui::FileRequest& request, std::string* path,
                std::string* error) {
  auto fail = [&](const std::string& why) {
    if (error) *error = why;
    return false;
  };
  jobject activity = gActivity->clazz;
  jclass activityClass = env->GetObjectClass(activity);
  if (!activityClass) {
    env->ExceptionClear();
    return fail("the activity is not available");
  }

  jmethodID getResolver = env->GetMethodID(activityClass, "getContentResolver", "()Landroid/content/ContentResolver;");
  jobject resolver = getResolver ? env->CallObjectMethod(activity, getResolver) : nullptr;
  if (!resolver) {
    env->ExceptionClear();
    return fail("the app cannot reach the file the picker returned");
  }

  jclass uriClass = env->FindClass("android/net/Uri");
  jmethodID parse = uriClass ? env->GetStaticMethodID(uriClass, "parse", "(Ljava/lang/String;)Landroid/net/Uri;") : nullptr;
  jobject uriObject = parse ? env->CallStaticObjectMethod(uriClass, parse, env->NewStringUTF(uri.c_str())) : nullptr;
  if (!uriObject) {
    env->ExceptionClear();
    return fail("the picker returned a file this app cannot read");
  }

  const std::string name = displayName(env, resolver, uriObject);
  const std::string cache = cacheFolder(env, activity, activityClass);
  const std::string base = !cache.empty() ? cache : (gActivity->internalDataPath ? gActivity->internalDataPath : "/data/local/tmp");
  const std::string temp = base + "/tp-pick-" + std::to_string((long long)::getpid()) + ".wav";

  // ---- the bytes, into the cache
  jclass resolverClass = env->GetObjectClass(resolver);
  jmethodID openStream = env->GetMethodID(resolverClass, "openInputStream", "(Landroid/net/Uri;)Ljava/io/InputStream;");
  jobject stream = openStream ? env->CallObjectMethod(resolver, openStream, uriObject) : nullptr;
  if (!stream) {
    env->ExceptionDescribe();
    env->ExceptionClear();
    return fail("the picked file could not be opened; pick it again");
  }
  jclass streamClass = env->FindClass("java/io/InputStream");
  jmethodID read = streamClass ? env->GetMethodID(streamClass, "read", "([B)I") : nullptr;
  jmethodID closeStream = streamClass ? env->GetMethodID(streamClass, "close", "()V") : nullptr;
  jbyteArray buffer = read ? env->NewByteArray(1 << 16) : nullptr;
  if (!read || !buffer) {
    env->ExceptionClear();
    return fail("the picked file could not be read");
  }

  std::FILE* out = std::fopen(temp.c_str(), "wb");
  if (!out) return fail("the app has nowhere to put the picked file (" + temp + ")");
  bool written = true;
  std::vector<char> chunk(1 << 16);
  for (;;) {
    const jint n = env->CallIntMethod(stream, read, buffer);
    if (env->ExceptionCheck()) {
      env->ExceptionDescribe();
      env->ExceptionClear();
      written = false;
      break;
    }
    if (n <= 0) break;
    env->GetByteArrayRegion(buffer, 0, n, reinterpret_cast<jbyte*>(chunk.data()));
    if (env->ExceptionCheck()) {
      env->ExceptionClear();
      written = false;
      break;
    }
    if (std::fwrite(chunk.data(), 1, (size_t)n, out) != (size_t)n) {
      written = false;
      break;
    }
  }
  if (closeStream) env->CallVoidMethod(stream, closeStream);
  if (env->ExceptionCheck()) env->ExceptionClear();
  if (std::fclose(out) != 0) written = false;
  if (!written) {
    std::remove(temp.c_str());
    return fail("the picked file could not be copied out of the picker's app");
  }

  // ---- the header, before anything is kept: what the import would refuse leaves nothing behind (decision 26's rule,
  // done here too because the copy is already a file of ours)
  tp::session::AudioFileInfo info;
  std::string why;
  if (!tp::session::readAudioFileInfo(temp, &info, &why)) {
    std::remove(temp.c_str());
    const std::string prefix = temp + ": ";
    if (why.compare(0, prefix.size(), prefix) == 0) why = why.substr(prefix.size());
    return fail("the picked file cannot be used: " + why);
  }

  // ---- the copy the set can name: <set folder>/media, or the app's own media folder for a set that has no folder
  const std::string mediaDir =
      request.folder.empty() ? std::string(gActivity->internalDataPath ? gActivity->internalDataPath : "") + "/media"
                             : request.folder + "/media";
  std::string mkdirWhy;
  if (!makeFolder(mediaDir, &mkdirWhy)) {
    std::remove(temp.c_str());
    return fail(mkdirWhy);
  }
  const std::string target = tp::session::uniqueImportPath(mediaDir, name);
  if (std::rename(temp.c_str(), target.c_str()) != 0) {
    // The cache and the set's folder can be on different volumes: copy, then drop the temporary.
    std::string copyWhy;
    const bool copied = copyFile(temp, target, &copyWhy);
    std::remove(temp.c_str());
    if (!copied) return fail(copyWhy);
  }
  if (path) *path = target;
  if (error) error->clear();
  return true;
}

bool pickAudio(const tp::ui::FileRequest& request, std::string* path, std::string* error) {
  if (!gActivity) {
    if (error) *error = "the file picker is not installed";
    return false;
  }
  bool attached = false;
  JNIEnv* env = attachVm(error, &attached);
  if (!env) return false;

  bool ok = false;
  if (env->PushLocalFrame(96) == JNI_OK) {
    auto fail = [&](const std::string& why) {
      if (error) *error = why;
      return false;
    };
    auto get = [&](auto value, const char* what) {
      if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
        if (error) *error = what;
        return false;
      }
      if (!value) {
        if (error) *error = what;
        return false;
      }
      return true;
    };

    jobject activity = gActivity->clazz;
    jclass activityClass = env->GetObjectClass(activity);
    jmethodID startForResult =
        activityClass ? env->GetMethodID(activityClass, "startActivityForResult", "(Landroid/content/Intent;I)V")
                      : nullptr;
    jclass intentClass = env->FindClass("android/content/Intent");
    jmethodID constructor = intentClass ? env->GetMethodID(intentClass, "<init>", "(Ljava/lang/String;)V") : nullptr;
    jfieldID actionField =
        intentClass ? env->GetStaticFieldID(intentClass, "ACTION_OPEN_DOCUMENT", "Ljava/lang/String;") : nullptr;
    jmethodID addCategory =
        intentClass ? env->GetMethodID(intentClass, "addCategory", "(Ljava/lang/String;)Landroid/content/Intent;")
                    : nullptr;
    jmethodID setType =
        intentClass ? env->GetMethodID(intentClass, "setType", "(Ljava/lang/String;)Landroid/content/Intent;") : nullptr;
    jfieldID categoryField =
        intentClass ? env->GetStaticFieldID(intentClass, "CATEGORY_OPENABLE", "Ljava/lang/String;") : nullptr;

    if (!get(startForResult, "this build cannot start the document picker") ||
        !get(constructor, "this Android version has no document picker") ||
        !get(actionField, "this Android version has no document picker") ||
        !get(addCategory, "this Android version has no document picker") ||
        !get(setType, "this Android version has no document picker") ||
        !get(categoryField, "this Android version has no document picker") ||
        !registerResult(env, error)) {
      ok = false;
    } else {
      jobject intent =
          env->NewObject(intentClass, constructor, env->GetStaticObjectField(intentClass, actionField));
      jobject category = env->GetStaticObjectField(intentClass, categoryField);
      if (intent && category) {
        env->CallObjectMethod(intent, addCategory, category);
        env->CallObjectMethod(intent, setType, env->NewStringUTF("audio/*"));
      }
      if (!intent || env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
        ok = fail("the document picker could not be opened");
      } else {
        {
          std::lock_guard<std::mutex> lock(gMutex);
          gWaiting = true;
          gHaveResult = false;
          gResultCode = 0;
          gUri.clear();
        }
        env->CallVoidMethod(activity, startForResult, intent, kPickAudio);
        if (env->ExceptionCheck()) {
          env->ExceptionDescribe();
          env->ExceptionClear();
          std::lock_guard<std::mutex> lock(gMutex);
          gWaiting = false;
          ok = fail("the document picker did not start");
        } else {
          std::unique_lock<std::mutex> lock(gMutex);
          const bool answered =
              gAnswered.wait_for(lock, std::chrono::minutes(10), [] { return gHaveResult; });
          gWaiting = false;
          if (!answered) {
            lock.unlock();
            ok = fail("the document picker did not come back");
          } else if (gResultCode != -1) {   // Activity.RESULT_OK is -1
            lock.unlock();
            if (error) error->clear();    // the person backed out: a cancel, not an error
            ok = false;
          } else {
            const std::string uri = gUri;
            lock.unlock();
            ok = uri.empty() ? fail("the picker returned no file") : copyPicked(env, uri, request, path, error);
          }
        }
      }
    }
    if (env->ExceptionCheck()) env->ExceptionClear();   // nothing may leave an exception pending
    env->PopLocalFrame(nullptr);
  } else if (error) {
    *error = "the Java runtime is out of local references";
  }

  if (attached) gVm->DetachCurrentThread();
  return ok;
}

bool chooseFile(void*, const tp::ui::FileRequest& request, std::string* path, std::string* error) {
  if (request.purpose == tp::ui::FilePurpose::SaveSet) {
    // A set saved through SAF is a document, not a path, and the set's media folder is a path (decision 25). Set files
    // on the phone are their own slice; until then the phone opens the starter set.
    if (error) *error = "saving a set on Android is not wired yet; it needs a set file on the phone first";
    return false;
  }
  return pickAudio(request, path, error);
}

}  // namespace

void install(ui::Ui& ui, android_app* app) {
  if (!app || !app->activity) return;
  gActivity = app->activity;
  gVm = app->activity->vm;
  ui.setFileChooser(&chooseFile);
}

}  // namespace android
}  // namespace tp
