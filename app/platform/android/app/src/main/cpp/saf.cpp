// The Fold's file picker: the Storage Access Framework, through the one Java class in the app (docs/DECISIONS.md 29).
//
// A SAF pick is an Activity result, and android.app.NativeActivity does not forward onActivityResult to native code —
// ANativeActivity has no callback for it. ThunderActivity (app/src/main/java/app/thunderperform) is the one Java class:
// it forwards the pick's result to the native method registered below, and does nothing else.
//
// The result is a content:// URI, and a set stores file paths (decision 25). So the picker copies the chosen document
// into the set's media folder — the app's own media folder for a set that has no folder yet — after reading the WAV
// header from a temporary copy in the app's own storage, so a file the app would refuse leaves nothing behind and no
// half-imported clip. The copy is what a set can name after a restart; the URI cannot be.
//
// The set file is the app's own too: `<the app's private storage>/performance.tpset` (decision 30). SAVE asks this
// module where the set goes and gets that path back — no dialog, because a SAF save would hand back a document and the
// UI writes the set with a path. The start of the app opens the same file, so an import survives a restart.
//
// A set that came from somewhere else is opened through the same picker (decision 31): the document goes to a temporary
// file and the set's parser has to accept it before it replaces the phone's set file, so a file that is not a set
// costs the person nothing.
//
// Threads: the UI asks from inside a frame, on native_app_glue's thread, and is told "nothing yet". The picker is another
// activity, so ours is paused, and the glue's onPause holds the Java main thread until OUR thread has handled the pause:
// a thread that sat waiting for the answer would wait for ever, because the answer comes on that same Java thread. The
// answer is therefore kept until the frame loop asks for it (deliver).
#include "saf.h"

#include <android_native_app_glue.h>
#include <jni.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "clip.h"        // looksLikeSong
#include "audiofile.h"   // readAudioFileInfo, uniqueImportPath: the picked file is checked and named here
#include "session.h"     // loadSet: a picked set is parsed before it replaces the phone's
#include "ui.h"

namespace tp {
namespace android {
namespace {

// The one request code this app starts an activity with ("TP"). The callback ignores anything else.
constexpr jint kPickAudio = 0x5450;

// The set this app keeps for itself, in its private storage (decision 30). A fixed name: the phone keeps one set, and a
// document's URI cannot be a set's path.
constexpr char kSetFileName[] = "performance.tpset";

// One chunk, for both the file writes and the Java read buffer.
constexpr jsize kChunk = 1 << 16;

ANativeActivity* gActivity = nullptr;   // installed once, before the first frame
JavaVM* gVm = nullptr;
bool gRegistered = false;               // the result method is registered once per process

// The picker's answer, handed from the Java main thread to the frame thread, and what was asked for.
std::mutex gMutex;
tp::ui::FileRequest gRequest;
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

// `<app storage>/performance.tpset`, or "" when the framework gave the activity no storage folder (it always does).
std::string setFileIn(const char* appDir) {
  if (!appDir || !*appDir) return std::string();
  return std::string(appDir) + "/" + kSetFileName;
}

std::string appSetPath() { return gActivity ? setFileIn(gActivity->internalDataPath) : std::string(); }

// The media folder is one level below a folder that already exists — the set's own, or the app's — so one mkdir is
// enough; walking the path would only re-ask about folders that are there.
bool makeFolder(const std::string& dir, std::string* error) {
  if (dir.empty()) return true;
  if (::mkdir(dir.c_str(), 0775) == 0 || errno == EEXIST) return true;
  if (error) *error = "cannot make the folder " + dir + " (" + std::strerror(errno) + ")";
  return false;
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
  std::vector<char> buffer(kChunk);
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
  jclass stringClass = env->FindClass("java/lang/String");
  jclass openable = env->FindClass("android/provider/OpenableColumns");
  jfieldID nameField = openable ? env->GetStaticFieldID(openable, "DISPLAY_NAME", "Ljava/lang/String;") : nullptr;
  // Any of these missing — an old framework, a provider with no name column — is not a failure: the URI's last part is
  // the fallback. One clear here, rather than after each look-up, so a pending exception cannot take the rest with it.
  if (env->ExceptionCheck()) env->ExceptionClear();
  if (query && stringClass && nameField) {
    jstring column = (jstring)env->GetStaticObjectField(openable, nameField);
    jobjectArray projection = env->NewObjectArray(1, stringClass, column);
    jobject cursor = projection ? env->CallObjectMethod(resolver, query, uri, projection, nullptr, nullptr, nullptr)
                                : nullptr;
    if (cursor) {
      jclass cursorClass = env->FindClass("android/database/Cursor");
      jmethodID moveToFirst = cursorClass ? env->GetMethodID(cursorClass, "moveToFirst", "()Z") : nullptr;
      jmethodID columnIndex =
          cursorClass ? env->GetMethodID(cursorClass, "getColumnIndex", "(Ljava/lang/String;)I") : nullptr;
      jmethodID getString =
          cursorClass ? env->GetMethodID(cursorClass, "getString", "(I)Ljava/lang/String;") : nullptr;
      jmethodID close = cursorClass ? env->GetMethodID(cursorClass, "close", "()V") : nullptr;
      if (moveToFirst && columnIndex && getString && env->CallBooleanMethod(cursor, moveToFirst)) {
        const jint index = env->CallIntMethod(cursor, columnIndex, column);
        if (index >= 0) name = fromJava(env, (jstring)env->CallObjectMethod(cursor, getString, index));
      }
      if (close) env->CallVoidMethod(cursor, close);
    }
  }
  // A pending exception from the query above would take the fallback down with it.
  if (env->ExceptionCheck()) env->ExceptionClear();
  if (name.empty()) {
    jclass uriClass = env->FindClass("android/net/Uri");
    jmethodID lastSegment = uriClass ? env->GetMethodID(uriClass, "getLastPathSegment", "()Ljava/lang/String;") : nullptr;
    if (lastSegment) name = fromJava(env, (jstring)env->CallObjectMethod(uri, lastSegment));
    if (env->ExceptionCheck()) env->ExceptionClear();
  }
  return name;
}

// The bytes of the document the picker returned, into `temp` in the app's own storage. The provider's stream is closed
// on every path, and a copy that fails leaves no file behind. `resolver` and `uri` are getResolver()/Uri.parse()'s.
bool copyDocument(JNIEnv* env, jobject resolver, jobject uri, const std::string& temp, std::string* error) {
  auto fail = [&](const std::string& why) {
    if (error) *error = why;
    return false;
  };
  jclass resolverClass = env->GetObjectClass(resolver);
  jmethodID openStream =
      resolverClass ? env->GetMethodID(resolverClass, "openInputStream", "(Landroid/net/Uri;)Ljava/io/InputStream;")
                    : nullptr;
  jobject stream = openStream ? env->CallObjectMethod(resolver, openStream, uri) : nullptr;
  if (!stream) {
    env->ExceptionDescribe();
    env->ExceptionClear();
    return fail("the picked file could not be opened; pick it again");
  }
  jclass streamClass = env->FindClass("java/io/InputStream");
  jmethodID read = streamClass ? env->GetMethodID(streamClass, "read", "([B)I") : nullptr;
  jmethodID closeStream = streamClass ? env->GetMethodID(streamClass, "close", "()V") : nullptr;
  jbyteArray buffer = read ? env->NewByteArray(kChunk) : nullptr;
  if (!read || !buffer) {
    env->ExceptionClear();
    return fail("the picked file could not be read");
  }

  std::FILE* out = std::fopen(temp.c_str(), "wb");
  if (!out) {   // close the provider's stream too: it is an open file, not just a local reference
    if (closeStream) env->CallVoidMethod(stream, closeStream);
    if (env->ExceptionCheck()) env->ExceptionClear();
    return fail("the app has nowhere to put the picked file (" + temp + ")");
  }
  bool written = true;
  std::vector<char> chunk(kChunk);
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
  return true;
}

bool copyAudio(JNIEnv* env, const std::string& uri, const tp::ui::FileRequest& request, std::string* path,
               std::string* error) {
  auto fail = [&](const std::string& why) {
    if (error) *error = why;
    return false;
  };
  jobject activity = gActivity->clazz;
  jclass activityClass = env->GetObjectClass(activity);
  jmethodID getResolver =
      activityClass ? env->GetMethodID(activityClass, "getContentResolver", "()Landroid/content/ContentResolver;")
                    : nullptr;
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

  // The app's own storage: the picked bytes sit here until the WAV header says they are worth keeping, and every path
  // below either renames that file away or deletes it, so there is nothing to clean up on a later start.
  const std::string appDir = gActivity->internalDataPath ? gActivity->internalDataPath : "";
  if (appDir.empty()) return fail("the app has no storage folder to copy the file into");
  const std::string name = displayName(env, resolver, uriObject);
  const std::string temp = appDir + "/tp-pick-" + std::to_string((long long)::getpid()) + ".wav";
  if (!copyDocument(env, resolver, uriObject, temp, error)) return false;

  // ---- the header, before anything is kept: what the import would refuse leaves nothing behind (decision 26's rule,
  // done here too because the copy is already a file of ours)
  tp::session::AudioFileInfo info;
  std::string why;
  if (!tp::looksLikeSong(temp) && !tp::session::readAudioFileInfo(temp, &info, &why)) {   // a song is read by the renderer
    std::remove(temp.c_str());
    const std::string prefix = temp + ": ";   // readAudioFileInfo names the file it refused, and this one is ours
    if (why.rfind(prefix, 0) == 0) why.erase(0, prefix.size());
    return fail("the picked file cannot be used: " + why);
  }

  // ---- the copy the set can name: <set folder>/media, or the app's own media folder for a set that has no folder
  const std::string mediaDir = (request.folder.empty() ? appDir : request.folder) + "/" + tp::session::kMediaFolder;
  std::string mkdirWhy;
  if (!makeFolder(mediaDir, &mkdirWhy)) {
    std::remove(temp.c_str());
    return fail(mkdirWhy);
  }
  const std::string target = tp::session::uniqueImportPath(mediaDir, name);
  if (std::rename(temp.c_str(), target.c_str()) != 0) {
    // The app's storage and the set's folder can be on different volumes: copy, then drop the temporary.
    std::string copyWhy;
    const bool copied = copyFile(temp, target, &copyWhy);
    std::remove(temp.c_str());
    if (!copied) return fail(copyWhy);
  }
  if (path) *path = target;
  if (error) error->clear();
  return true;
}

// The set the picker returned: its bytes first, then the set's own parser. A document that is not a set must not
// replace the one the phone already has, so the temporary is deleted and the set file is left alone (decision 31).
bool copySet(JNIEnv* env, const std::string& uri, const tp::ui::FileRequest& request, std::string* path,
             std::string* error) {
  (void)request;   // a set goes to the one fixed name, not into a folder the request names
  auto fail = [&](const std::string& why) {
    if (error) *error = why;
    return false;
  };
  jobject activity = gActivity->clazz;
  jclass activityClass = env->GetObjectClass(activity);
  jmethodID getResolver =
      activityClass ? env->GetMethodID(activityClass, "getContentResolver", "()Landroid/content/ContentResolver;")
                    : nullptr;
  jobject resolver = getResolver ? env->CallObjectMethod(activity, getResolver) : nullptr;
  if (!resolver) {
    env->ExceptionClear();
    return fail("the app cannot reach the set file the picker returned");
  }

  jclass uriClass = env->FindClass("android/net/Uri");
  jmethodID parse = uriClass ? env->GetStaticMethodID(uriClass, "parse", "(Ljava/lang/String;)Landroid/net/Uri;") : nullptr;
  jobject uriObject = parse ? env->CallStaticObjectMethod(uriClass, parse, env->NewStringUTF(uri.c_str())) : nullptr;
  if (!uriObject) {
    env->ExceptionClear();
    return fail("the picker returned a file this app cannot read");
  }

  const std::string appDir = gActivity->internalDataPath ? gActivity->internalDataPath : "";
  const std::string target = setFileIn(appDir.c_str());
  if (target.empty()) return fail("the app has no storage folder to copy the set into");
  const std::string temp = appDir + "/tp-set-" + std::to_string((long long)::getpid()) + ".tpset";
  if (!copyDocument(env, resolver, uriObject, temp, error)) return false;

  tp::session::Set parsed;
  std::string why;
  if (!tp::session::loadSet(temp, &parsed, &why)) {
    std::remove(temp.c_str());
    const std::string prefix = temp + ": ";   // loadSet names the file it refused, and this one is ours
    if (why.rfind(prefix, 0) == 0) why.erase(0, prefix.size());
    return fail("the picked file is not a set: " + why);
  }
  if (std::rename(temp.c_str(), target.c_str()) != 0) {
    // The app's storage and the picked document can be on different volumes: copy, then drop the temporary.
    std::string copyWhy;
    const bool copied = copyFile(temp, target, &copyWhy);
    std::remove(temp.c_str());
    if (!copied) return fail(copyWhy);
  }
  if (path) *path = target;
  if (error) error->clear();
  return true;
}

// The set file, out to the document the picker made (decision 67). Written over whatever the provider put there; every
// write and the close are checked, because a provider may only send the bytes on at the close.
bool copyOut(JNIEnv* env, const std::string& uri, const tp::ui::FileRequest& request, std::string* path,
             std::string* error) {
  auto fail = [&](const std::string& why) {
    env->ExceptionClear();
    if (error) *error = why;
    return false;
  };
  jobject activity = gActivity->clazz;
  jclass activityClass = env->GetObjectClass(activity);
  jmethodID getResolver =
      activityClass ? env->GetMethodID(activityClass, "getContentResolver", "()Landroid/content/ContentResolver;")
                    : nullptr;
  jobject resolver = getResolver ? env->CallObjectMethod(activity, getResolver) : nullptr;
  if (!resolver || env->ExceptionCheck()) return fail("the app cannot reach the place the picker returned");

  jclass uriClass = env->FindClass("android/net/Uri");
  jmethodID parse = uriClass ? env->GetStaticMethodID(uriClass, "parse", "(Ljava/lang/String;)Landroid/net/Uri;") : nullptr;
  jobject uriObject = parse ? env->CallStaticObjectMethod(uriClass, parse, env->NewStringUTF(uri.c_str())) : nullptr;
  if (!uriObject || env->ExceptionCheck()) return fail("the picker returned a place this app cannot write");

  jclass resolverClass = env->GetObjectClass(resolver);
  jmethodID openStream =
      resolverClass ? env->GetMethodID(resolverClass, "openOutputStream",
                                       "(Landroid/net/Uri;Ljava/lang/String;)Ljava/io/OutputStream;")
                    : nullptr;
  jclass streamClass = openStream ? env->FindClass("java/io/OutputStream") : nullptr;
  jmethodID write = streamClass ? env->GetMethodID(streamClass, "write", "([BII)V") : nullptr;
  jmethodID flush = write ? env->GetMethodID(streamClass, "flush", "()V") : nullptr;
  jmethodID closeStream = flush ? env->GetMethodID(streamClass, "close", "()V") : nullptr;
  jbyteArray buffer = closeStream ? env->NewByteArray(kChunk) : nullptr;
  if (!buffer || env->ExceptionCheck()) return fail("the copy could not be written");

  std::FILE* in = std::fopen(request.source.c_str(), "rb");
  if (!in) return fail("the saved set could not be read");
  jobject stream = env->CallObjectMethod(resolver, openStream, uriObject, env->NewStringUTF("wt"));
  if (env->ExceptionCheck() || !stream) {
    env->ExceptionDescribe();
    std::fclose(in);
    return fail("the copy could not be opened for writing");
  }
  // Once the document is open for writing what was in it is gone: a copy that fails after that takes it away again, where
  // the provider lets it. Before that it may be a file the person picked to replace, and is left alone.
  auto discard = [&](const std::string& why) {
    env->ExceptionClear();
    jclass contract = env->FindClass("android/provider/DocumentsContract");
    jmethodID remove = contract ? env->GetStaticMethodID(contract, "deleteDocument",
                                                         "(Landroid/content/ContentResolver;Landroid/net/Uri;)Z")
                                : nullptr;
    if (remove) env->CallStaticBooleanMethod(contract, remove, resolver, uriObject);
    return fail(why);   // which clears whatever that threw
  };

  bool ok = true;
  std::vector<char> chunk(kChunk);
  while (ok) {
    const size_t n = std::fread(chunk.data(), 1, chunk.size(), in);
    if (n == 0) break;
    env->SetByteArrayRegion(buffer, 0, (jsize)n, reinterpret_cast<const jbyte*>(chunk.data()));
    if (!env->ExceptionCheck()) env->CallVoidMethod(stream, write, buffer, (jint)0, (jint)n);
    if (env->ExceptionCheck()) {
      env->ExceptionDescribe();
      env->ExceptionClear();
      ok = false;
    }
  }
  if (std::ferror(in)) ok = false;
  std::fclose(in);
  if (ok) env->CallVoidMethod(stream, flush);
  if (env->ExceptionCheck()) {
    env->ExceptionDescribe();
    env->ExceptionClear();
    ok = false;
  }
  env->CallVoidMethod(stream, closeStream);
  if (env->ExceptionCheck()) {
    env->ExceptionDescribe();
    env->ExceptionClear();
    ok = false;
  }
  if (!ok) return discard("the copy was not written whole; try another place");
  if (path) *path = uri;
  if (error) error->clear();
  return true;
}

// Starts the picker for `mime`. Always false: with an error when it did not start, without one when its answer will come.
// With `newName` it asks where to make a document of that name, instead of which one to open.
bool pickDocument(const char* mime, const tp::ui::FileRequest& request, std::string* error, const char* newName = nullptr) {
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
    jobject activity = gActivity->clazz;
    jclass activityClass = env->GetObjectClass(activity);
    jclass intentClass = env->FindClass("android/content/Intent");
    // Nothing is called on a class that is not there, and these look-ups arrive together on any device with
    // ACTION_OPEN_DOCUMENT (API 19+): one check says "no picker" instead of a diagnosis per call.
    jmethodID startForResult =
        activityClass ? env->GetMethodID(activityClass, "startActivityForResult", "(Landroid/content/Intent;I)V")
                      : nullptr;
    jmethodID constructor = intentClass ? env->GetMethodID(intentClass, "<init>", "(Ljava/lang/String;)V") : nullptr;
    jfieldID actionField =
        intentClass ? env->GetStaticFieldID(intentClass, newName ? "ACTION_CREATE_DOCUMENT" : "ACTION_OPEN_DOCUMENT",
                                            "Ljava/lang/String;")
                    : nullptr;
    jfieldID categoryField =
        intentClass ? env->GetStaticFieldID(intentClass, "CATEGORY_OPENABLE", "Ljava/lang/String;") : nullptr;
    jmethodID addCategory =
        intentClass ? env->GetMethodID(intentClass, "addCategory", "(Ljava/lang/String;)Landroid/content/Intent;")
                    : nullptr;
    jmethodID setType =
        intentClass ? env->GetMethodID(intentClass, "setType", "(Ljava/lang/String;)Landroid/content/Intent;")
                    : nullptr;

    if (env->ExceptionCheck() || !startForResult || !constructor || !actionField || !categoryField || !addCategory ||
        !setType) {
      env->ExceptionClear();
      ok = fail("this Android version has no document picker");
    } else if (!registerResult(env, error)) {
      ok = false;
    } else {
      jobject intent =
          env->NewObject(intentClass, constructor, env->GetStaticObjectField(intentClass, actionField));
      jobject category = env->GetStaticObjectField(intentClass, categoryField);
      if (intent && category) {
        env->CallObjectMethod(intent, addCategory, category);
        env->CallObjectMethod(intent, setType, env->NewStringUTF(mime));
      }
      if (intent && newName && !env->ExceptionCheck()) {
        jfieldID titleField = env->GetStaticFieldID(intentClass, "EXTRA_TITLE", "Ljava/lang/String;");
        jmethodID putExtra = titleField ? env->GetMethodID(intentClass, "putExtra",
                                                           "(Ljava/lang/String;Ljava/lang/String;)Landroid/content/Intent;")
                                        : nullptr;
        if (putExtra)
          env->CallObjectMethod(intent, putExtra, env->GetStaticObjectField(intentClass, titleField), env->NewStringUTF(newName));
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
          gRequest = request;
        }
        env->CallVoidMethod(activity, startForResult, intent, kPickAudio);
        if (env->ExceptionCheck()) {
          env->ExceptionDescribe();
          env->ExceptionClear();
          std::lock_guard<std::mutex> lock(gMutex);
          gWaiting = false;
          ok = fail("the document picker did not start");
        } else if (error) {
          error->clear();   // it is open: no answer yet, and nothing wrong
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

bool pickAudio(const tp::ui::FileRequest& request, std::string* path, std::string* error) {
  // Every file, as for a set: a Thunder Plus song has no registered type, and an audio-only picker would grey it out.
  (void)path;
  return pickDocument("*/*", request, error);
}

bool pickSet(const tp::ui::FileRequest& request, std::string* path, std::string* error) {
  // A .tpset has no registered type, so the picker shows every file; the set's own parser refuses one that is not a
  // set, before the phone's set file is replaced (decision 31).
  (void)path;
  return pickDocument("*/*", request, error);
}

bool chooseFile(void*, const tp::ui::FileRequest& request, std::string* path, std::string* error) {
  if (request.purpose == tp::ui::FilePurpose::OpenSet) return pickSet(request, path, error);
  if (request.purpose == tp::ui::FilePurpose::SaveSet) {
    // The phone has one set file, in its own storage (decision 30): the UI writes the set to a path, and this is that
    // path. A SAF save would hand back a document, which a set cannot store (decision 25).
    const std::string file = appSetPath();
    if (file.empty()) {
      if (error) *error = "the app has no storage folder to save the set in";
      return false;
    }
    if (path) *path = file;
    if (error) error->clear();
    return true;
  }
  // A type of its own, so that no provider adds an extension to the name.
  if (request.purpose == tp::ui::FilePurpose::KeepSet)
    return pickDocument("application/octet-stream", request, error, request.suggested.c_str());
  return pickAudio(request, path, error);
}

}  // namespace

void install(ui::Ui& ui, android_app* app) {
  if (!app || !app->activity) return;
  gActivity = app->activity;
  gVm = app->activity->vm;
  ui.setFileChooser(&chooseFile);
}

bool safeInsets(int out[4]) {
  if (!gActivity) return false;
  bool attached = false;
  std::string why;
  JNIEnv* env = attachVm(&why, &attached);
  if (!env) return false;
  bool ok = false;
  if (env->PushLocalFrame(8) == JNI_OK) {
    jclass activityClass = env->GetObjectClass(gActivity->clazz);
    jmethodID ask = activityClass ? env->GetMethodID(activityClass, "safeInsets", "()[I") : nullptr;
    if (ask && !env->ExceptionCheck()) {
      jintArray got = static_cast<jintArray>(env->CallObjectMethod(gActivity->clazz, ask));
      if (got && !env->ExceptionCheck() && env->GetArrayLength(got) == 4) {
        jint edges[4] = {0, 0, 0, 0};
        env->GetIntArrayRegion(got, 0, 4, edges);
        for (int i = 0; i < 4; i++) out[i] = static_cast<int>(edges[i]);
        ok = true;
      }
    }
    if (env->ExceptionCheck()) env->ExceptionClear();
    env->PopLocalFrame(nullptr);
  } else {
    env->ExceptionClear();
  }
  if (attached) gVm->DetachCurrentThread();
  return ok;
}

// From the app struct, not gActivity: the first window asks before there is a Ui to install the picker on.
int densityDpi(android_app* app) {
  if (!app || !app->activity) return 0;
  JavaVM* vm = app->activity->vm;
  JNIEnv* env = nullptr;
  if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK || !env) return 0;   // android_main attaches
  int dpi = 0;
  if (env->PushLocalFrame(8) == JNI_OK) {
    jclass activityClass = env->GetObjectClass(app->activity->clazz);
    jmethodID ask = activityClass ? env->GetMethodID(activityClass, "densityDpi", "()I") : nullptr;
    if (ask && !env->ExceptionCheck()) dpi = static_cast<int>(env->CallIntMethod(app->activity->clazz, ask));
    if (env->ExceptionCheck()) {
      env->ExceptionClear();
      dpi = 0;
    }
    env->PopLocalFrame(nullptr);
  } else {
    env->ExceptionClear();
  }
  return dpi;
}

void showPlaying(const std::string* set) {
  if (!gActivity) return;
  bool attached = false;
  std::string why;
  JNIEnv* env = attachVm(&why, &attached);
  if (!env) return;
  if (env->PushLocalFrame(8) == JNI_OK) {
    jclass activityClass = env->GetObjectClass(gActivity->clazz);
    // The name goes as bytes: NewStringUTF takes Java's own UTF-8, which a set's name need not be.
    jmethodID show = activityClass ? env->GetMethodID(activityClass, "showPlaying", "([B)V") : nullptr;
    if (show && !env->ExceptionCheck()) {
      jbyteArray bytes = nullptr;
      if (set) {
        bytes = env->NewByteArray((jsize)set->size());
        if (bytes) env->SetByteArrayRegion(bytes, 0, (jsize)set->size(), reinterpret_cast<const jbyte*>(set->data()));
      }
      if (!env->ExceptionCheck()) env->CallVoidMethod(gActivity->clazz, show, bytes);
    }
    if (env->ExceptionCheck()) {
      env->ExceptionDescribe();
      env->ExceptionClear();
    }
    env->PopLocalFrame(nullptr);
  } else {
    env->ExceptionClear();
  }
  if (attached) gVm->DetachCurrentThread();
}

bool takeStop() {
  if (!gActivity) return false;
  bool attached = false;
  std::string why;
  JNIEnv* env = attachVm(&why, &attached);
  if (!env) return false;
  bool asked = false;
  if (env->PushLocalFrame(8) == JNI_OK) {
    jclass activityClass = env->GetObjectClass(gActivity->clazz);
    jmethodID take = activityClass ? env->GetMethodID(activityClass, "takeStop", "()Z") : nullptr;
    if (take && !env->ExceptionCheck()) asked = env->CallBooleanMethod(gActivity->clazz, take) == JNI_TRUE;
    if (env->ExceptionCheck()) {
      env->ExceptionClear();
      asked = false;
    }
    env->PopLocalFrame(nullptr);
  } else {
    env->ExceptionClear();
  }
  if (attached) gVm->DetachCurrentThread();
  return asked;
}

void deliver(ui::Ui& ui) {
  int code = 0;
  std::string uri;
  ui::FileRequest request;
  {
    std::lock_guard<std::mutex> lock(gMutex);
    if (!gWaiting || !gHaveResult) return;
    gWaiting = gHaveResult = false;
    code = gResultCode;
    uri = gUri;
    request = gRequest;
  }
  if (code != -1) return;   // Activity.RESULT_OK is -1: the person backed out
  std::string path, why;
  bool attached = false;
  if (JNIEnv* env = attachVm(&why, &attached)) {
    if (env->PushLocalFrame(96) == JNI_OK) {
      const bool ok = !uri.empty() && (request.purpose == ui::FilePurpose::OpenSet   ? copySet(env, uri, request, &path, &why)
                                       : request.purpose == ui::FilePurpose::KeepSet ? copyOut(env, uri, request, &path, &why)
                                                                                     : copyAudio(env, uri, request, &path, &why));
      if (!ok && why.empty()) why = "the picker returned no file";
      if (env->ExceptionCheck()) env->ExceptionClear();
      env->PopLocalFrame(nullptr);
    } else {
      env->ExceptionClear();
      why = "the Java runtime is out of local references";
    }
    if (attached) gVm->DetachCurrentThread();
  }
  ui.filePicked(request.purpose, path, why, uri);   // `path` is a copy: the URI says which document it was
}

std::string setPath(android_app* app) {
  return setFileIn(app && app->activity ? app->activity->internalDataPath : nullptr);
}

}  // namespace android
}  // namespace tp
