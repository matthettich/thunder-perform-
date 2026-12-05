// JNI: the Kotlin Engine object (app.thunderperform.Engine) over the shared host.
//
// Threads: start / stop / post may come from any thread (post comes from the web view's JavaScript thread);
// drain runs on the UI thread's timer. The host's own contract is one producer for commands and one consumer for
// events, so the reply of post() is queued here under a mutex and handed out with the next drain().
#include <jni.h>

#include <mutex>
#include <string>

#include "host.h"

namespace {

tp::HostCore* g_host = nullptr;
std::mutex g_mu;
std::string g_replies;   // replies from post(), waiting for drain()

std::string toUtf8(JNIEnv* env, jstring s) {
  if (!s) return std::string();
  const jsize n = env->GetStringLength(s);
  const jchar* chars = env->GetStringChars(s, nullptr);
  if (!chars) return std::string();
  std::string out;
  out.reserve((size_t)n);
  for (jsize i = 0; i < n; i++) {
    unsigned c = chars[i];
    if (c >= 0xD800 && c <= 0xDBFF && i + 1 < n) {   // a surrogate pair (UTF-16 -> UTF-8)
      const unsigned lo = chars[i + 1];
      if (lo >= 0xDC00 && lo <= 0xDFFF) {
        c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
        i++;
      }
    }
    if (c < 0x80) {
      out += (char)c;
    } else if (c < 0x800) {
      out += (char)(0xC0 | (c >> 6));
      out += (char)(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
      out += (char)(0xE0 | (c >> 12));
      out += (char)(0x80 | ((c >> 6) & 0x3F));
      out += (char)(0x80 | (c & 0x3F));
    } else {
      out += (char)(0xF0 | (c >> 18));
      out += (char)(0x80 | ((c >> 12) & 0x3F));
      out += (char)(0x80 | ((c >> 6) & 0x3F));
      out += (char)(0x80 | (c & 0x3F));
    }
  }
  env->ReleaseStringChars(s, chars);
  return out;
}

jstring toJava(JNIEnv* env, const std::string& s) {
  std::u16string u16;
  for (size_t i = 0; i < s.size();) {
    unsigned c = (unsigned char)s[i];
    int extra = 0;
    if (c < 0x80) { extra = 0; }
    else if ((c & 0xE0) == 0xC0) { c &= 0x1F; extra = 1; }
    else if ((c & 0xF0) == 0xE0) { c &= 0x0F; extra = 2; }
    else if ((c & 0xF8) == 0xF0) { c &= 0x07; extra = 3; }
    else { i++; continue; }
    if (extra && i + (size_t)extra >= s.size()) break;   // a truncated sequence: nothing to decode
    for (int k = 1; k <= extra && i + k < s.size(); k++) c = (c << 6) | ((unsigned char)s[i + k] & 0x3F);
    i += (size_t)extra + 1;
    if (c >= 0x10000 && c <= 0x10FFFF) {
      c -= 0x10000;
      u16.push_back((char16_t)(0xD800 + (c >> 10)));
      u16.push_back((char16_t)(0xDC00 + (c & 0x3FF)));
    } else {
      u16.push_back((char16_t)c);
    }
  }
  return env->NewString(reinterpret_cast<const jchar*>(u16.data()), (jsize)u16.size());
}

}  // namespace

extern "C" {

JNIEXPORT jint JNICALL Java_app_thunderperform_Engine_start(JNIEnv* env, jobject, jstring platform) {
  std::lock_guard<std::mutex> lock(g_mu);
  if (g_host) return g_host->sampleRate();
  tp::HostOptions o;
  o.platform = toUtf8(env, platform);
  o.enginePin = TP_ENGINE_PIN;
  tp::HostCore* host = new tp::HostCore(o);
  std::string err;
  if (!host->start(&err)) {
    delete host;
    return -1;
  }
  g_host = host;
  return host->sampleRate();
}

JNIEXPORT void JNICALL Java_app_thunderperform_Engine_stop(JNIEnv*, jobject) {
  std::lock_guard<std::mutex> lock(g_mu);
  if (!g_host) return;
  g_host->stop();
  delete g_host;
  g_host = nullptr;
  g_replies.clear();
}

JNIEXPORT void JNICALL Java_app_thunderperform_Engine_post(JNIEnv* env, jobject, jstring message) {
  const std::string text = toUtf8(env, message);
  std::lock_guard<std::mutex> lock(g_mu);
  if (!g_host) return;
  const std::string reply = g_host->handle(text);
  if (!reply.empty()) {
    g_replies += reply;
    g_replies += '\n';
  }
}

JNIEXPORT jstring JNICALL Java_app_thunderperform_Engine_drain(JNIEnv* env, jobject) {
  std::lock_guard<std::mutex> lock(g_mu);
  std::string out;
  if (!g_replies.empty()) {
    out = g_replies;
    g_replies.clear();
  }
  if (g_host) out += g_host->drain();
  return toJava(env, out);
}

}  // extern "C"
