// MIDI in on Android: AMidi, with a little Java (MidiPorts.java) to find the devices, because only Java's MidiManager can
// (midi_in.h). `platform` is the android_app*.
//
// Threads: the Input is made, read and destroyed on native_app_glue's thread. Devices come and go on the Java main thread.
// One small thread of ours reads the open ports. The Java main thread can be held waiting for the glue thread, so nothing
// here ever waits for Java's main thread: what is asked of Java is only posted to it.
#include <amidi/AMidi.h>
#include <android_native_app_glue.h>
#include <jni.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>

#include "midi_in.h"

namespace tp {
namespace midi {
namespace {

class AndroidInput;

// Java holds a number, not a pointer: a notice that arrives after its Input has gone finds nothing and does nothing. The
// lock is held while a notice is handled, so an Input cannot go away in the middle of one. It outlives the activity, as
// the process does.
std::mutex gMutex;
std::map<jlong, AndroidInput*> gInputs;
jlong gNext = 1;

// This thread's way into Java for as long as the object lives; detaches only what it attached.
struct Java {
  explicit Java(JavaVM* machine) : vm(machine) {
    if (!vm) return;
    const jint state = vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
    if (state == JNI_OK) return;
    env = nullptr;
    if (state == JNI_EDETACHED && vm->AttachCurrentThread(&env, nullptr) == JNI_OK) attached = true;
    else env = nullptr;
  }
  ~Java() {
    if (attached) vm->DetachCurrentThread();
  }
  JavaVM* vm = nullptr;
  JNIEnv* env = nullptr;
  bool attached = false;
};

bool threw(JNIEnv* env) {
  if (!env->ExceptionCheck()) return false;
  env->ExceptionDescribe();
  env->ExceptionClear();
  return true;
}

struct Port {
  AMidiOutputPort* port = nullptr;   // the device's output: what the app reads
  session::MidiParser parser;
};

struct Device {
  jint id = 0;
  std::string name;
  AMidiDevice* device = nullptr;
  std::vector<Port> ports;
};

// Ports before their device, and the device before Java closes it. Only on a thread that Java knows:
// AMidiDevice_release stops the process on one it does not.
void release(Device& device) {
  for (Port& port : device.ports) AMidiOutputPort_close(port.port);
  device.ports.clear();
  if (device.device) AMidiDevice_release(device.device);
  device.device = nullptr;
}

jboolean JNICALL midiAdded(JNIEnv* env, jclass, jlong token, jobject device, jint id, jstring name);
void JNICALL midiRemoved(JNIEnv* env, jclass, jlong token, jint id);

class AndroidInput : public Input {
 public:
  explicit AndroidInput(android_app* app) {
    if (!app || !app->activity) return;
    vm_ = app->activity->vm;
    {
      std::lock_guard<std::mutex> lock(gMutex);
      token_ = gNext++;
      gInputs[token_] = this;
    }
    reader_ = std::thread([this] { readPorts(); });
    start(app->activity->clazz);
  }

  ~AndroidInput() override {
    if (!vm_) return;
    {   // first: from here on no notice from Java reaches this object
      std::lock_guard<std::mutex> lock(gMutex);
      gInputs.erase(token_);
    }
    {
      std::lock_guard<std::mutex> lock(lock_);
      stop_ = true;
    }
    wake_.notify_all();
    if (reader_.joinable()) reader_.join();
    Java java(vm_);
    if (!java.env) return;
    for (Device& device : devices_) release(device);
    devices_.clear();
    if (ports_) {
      jclass portsClass = java.env->GetObjectClass(ports_);
      jmethodID close = java.env->GetMethodID(portsClass, "close", "()V");
      if (close) java.env->CallVoidMethod(ports_, close);   // posted: it does not wait
      threw(java.env);
      java.env->DeleteLocalRef(portsClass);
      java.env->DeleteGlobalRef(ports_);
      ports_ = nullptr;
    }
  }

  std::vector<std::string> devices() const override {
    std::lock_guard<std::mutex> lock(lock_);
    std::vector<std::string> names;
    for (const Device& device : devices_) names.push_back(device.name);
    return names;
  }

  unsigned generation() const override { return generation_.load(); }

  // The Java main thread, with gMutex held. False: Java is to close the device again.
  bool add(JNIEnv* env, jobject javaDevice, jint id, const std::string& name) {
    Device device;
    device.id = id;
    device.name = name;
    if (AMidiDevice_fromJava(env, javaDevice, &device.device) != AMEDIA_OK || !device.device) return false;
    const ssize_t count = AMidiDevice_getNumOutputPorts(device.device);
    for (ssize_t i = 0; i < count; i++) {
      Port port;
      if (AMidiOutputPort_open(device.device, (int32_t)i, &port.port) == AMEDIA_OK && port.port) {
        device.ports.push_back(port);
      }
    }
    if (device.ports.empty()) {   // none, or another program holds them all
      release(device);
      return false;
    }
    {
      std::lock_guard<std::mutex> lock(lock_);
      devices_.push_back(std::move(device));
    }
    generation_++;
    wake_.notify_all();
    return true;
  }

  // The Java main thread, with gMutex held.
  void remove(jint id) {
    std::lock_guard<std::mutex> lock(lock_);   // the reader is not in a port while this is held
    for (size_t i = 0; i < devices_.size(); i++) {
      if (devices_[i].id != id) continue;
      release(devices_[i]);
      devices_.erase(devices_.begin() + (std::ptrdiff_t)i);
      generation_++;
      return;
    }
  }

 private:
  // Registers the notices on MidiPorts and has the activity make one. The class is loaded through the activity's own
  // class loader (this thread's FindClass knows only the system's), and the notices are registered rather than found by
  // a Java_... name, which does not work for a library NativeActivity loaded (saf.cpp).
  void start(jobject activity) {
    Java java(vm_);
    JNIEnv* env = java.env;
    if (!env || env->PushLocalFrame(32) != JNI_OK) return;
    [&] {
      jclass activityClass = env->GetObjectClass(activity);
      jclass classClass = env->FindClass("java/lang/Class");
      jclass loaderClass = env->FindClass("java/lang/ClassLoader");
      if (threw(env) || !activityClass || !classClass || !loaderClass) return;
      jmethodID getLoader = env->GetMethodID(classClass, "getClassLoader", "()Ljava/lang/ClassLoader;");
      if (threw(env) || !getLoader) return;
      jmethodID loadClass = env->GetMethodID(loaderClass, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
      if (threw(env) || !loadClass) return;
      jobject loader = env->CallObjectMethod(activityClass, getLoader);
      if (threw(env) || !loader) return;
      jstring className = env->NewStringUTF("app.thunderperform.MidiPorts");
      if (threw(env) || !className) return;
      jclass portsClass = static_cast<jclass>(env->CallObjectMethod(loader, loadClass, className));
      if (threw(env) || !portsClass) return;
      const JNINativeMethod methods[] = {
          {const_cast<char*>("nativeMidiAdded"),
           const_cast<char*>("(JLandroid/media/midi/MidiDevice;ILjava/lang/String;)Z"),
           reinterpret_cast<void*>(&midiAdded)},
          {const_cast<char*>("nativeMidiRemoved"), const_cast<char*>("(JI)V"), reinterpret_cast<void*>(&midiRemoved)}};
      if (env->RegisterNatives(portsClass, methods, 2) != JNI_OK) {
        threw(env);
        return;
      }
      // Only now may Java be told to start.
      jmethodID open = env->GetMethodID(activityClass, "openMidi", "(J)Ljava/lang/Object;");
      if (threw(env) || !open) return;
      jobject ports = env->CallObjectMethod(activity, open, token_);
      if (threw(env) || !ports) return;
      ports_ = env->NewGlobalRef(ports);
    }();
    env->PopLocalFrame(nullptr);
  }

  // The reading thread. It asks every port every 2 ms (receiving does not block) and sleeps while there is none. It makes
  // no Java calls.
  void readPorts() {
    std::unique_lock<std::mutex> lock(lock_);
    uint8_t bytes[1024];
    while (!stop_) {
      if (devices_.empty()) {
        wake_.wait(lock, [this] { return stop_ || !devices_.empty(); });
        continue;
      }
      for (Device& device : devices_) {
        for (Port& port : device.ports) {
          for (int n = 0; n < 64; n++) {   // bounded: a device that floods does not starve the others
            int32_t opcode = 0;
            size_t size = 0;
            int64_t time = 0;
            if (AMidiOutputPort_receive(port.port, &opcode, bytes, sizeof(bytes), &size, &time) <= 0) break;
            if (opcode == AMIDI_OPCODE_FLUSH) port.parser.reset();
            if (opcode != AMIDI_OPCODE_DATA) continue;
            for (size_t i = 0; i < size; i++) {
              session::MidiMessage message;
              if (port.parser.feed(bytes[i], &message)) queue_.push(message);
            }
          }
        }
      }
      wake_.wait_for(lock, std::chrono::milliseconds(2));   // lets go of the lock
    }
  }

  JavaVM* vm_ = nullptr;
  jlong token_ = 0;
  jobject ports_ = nullptr;   // the MidiPorts, a global reference
  mutable std::mutex lock_;   // devices_ and stop_
  std::condition_variable wake_;
  std::vector<Device> devices_;
  bool stop_ = false;
  std::atomic<unsigned> generation_{0};
  std::thread reader_;
};

jboolean JNICALL midiAdded(JNIEnv* env, jclass, jlong token, jobject device, jint id, jstring name) {
  std::string text;
  if (name) {
    if (const char* utf = env->GetStringUTFChars(name, nullptr)) {
      text = utf;
      env->ReleaseStringUTFChars(name, utf);
    }
  }
  std::lock_guard<std::mutex> lock(gMutex);
  const auto found = gInputs.find(token);
  if (found == gInputs.end() || !device) return JNI_FALSE;
  return found->second->add(env, device, id, text) ? JNI_TRUE : JNI_FALSE;
}

void JNICALL midiRemoved(JNIEnv*, jclass, jlong token, jint id) {
  std::lock_guard<std::mutex> lock(gMutex);
  const auto found = gInputs.find(token);
  if (found != gInputs.end()) found->second->remove(id);
}

}  // namespace

std::unique_ptr<Input> openInput(void* platform) {
  return std::unique_ptr<Input>(new AndroidInput(static_cast<android_app*>(platform)));
}

}  // namespace midi
}  // namespace tp
