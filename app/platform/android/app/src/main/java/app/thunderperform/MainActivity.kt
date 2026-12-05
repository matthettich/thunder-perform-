// The Android shell: one activity with one WebView showing the app's page (assets/web), and the shared host
// (tp::HostCore, compiled into libthunderperform.so) behind it. The host owns the engine and miniaudio's AAudio
// output; this file only moves messages between the page and the host (docs/ARCHITECTURE.md).
package app.thunderperform

import android.app.Activity
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.view.WindowManager
import android.webkit.JavascriptInterface
import android.webkit.WebView
import android.webkit.WebViewClient
import org.json.JSONObject

// The engine, through JNI (app/platform/android/app/src/main/cpp/jni_bridge.cpp).
object Engine {
    init {
        System.loadLibrary("thunderperform")
    }

    // Opens the sound card and creates the engine for its rate. Returns the rate, or -1.
    external fun start(platform: String): Int
    external fun stop()

    // A UI message (one JSON object with a "t"): the reply, if any, comes back through drain().
    external fun post(message: String)

    // Everything the host has said since the last call: one JSON object per line.
    external fun drain(): String
}

// The page's window.TP (addJavascriptInterface). Called on the web view's JavaScript thread: it only queues.
class TPBridge {
    @JavascriptInterface
    fun postMessage(text: String) {
        Engine.post(text)
    }
}

class MainActivity : Activity() {
    private lateinit var web: WebView
    private val handler = Handler(Looper.getMainLooper())
    private var running = false

    // Host -> page: the one place that touches the web view, ten times a second.
    private val pump = object : Runnable {
        override fun run() {
            try {
                val lines = Engine.drain()
                if (lines.isNotEmpty()) {
                    web.evaluateJavascript("window.__tpReceive(" + JSONObject.quote(lines) + ")", null)
                }
            } catch (e: Throwable) {
                // A destroyed web view (the activity is going away) is not an error worth crashing over.
            }
            if (running) handler.postDelayed(this, 50)
        }
    }

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)   // a performance app: the screen stays on while it plays
        web = WebView(this)
        web.settings.javaScriptEnabled = true
        web.settings.allowFileAccess = true
        web.settings.mediaPlaybackRequiresUserGesture = false
        web.addJavascriptInterface(TPBridge(), "TP")
        web.webViewClient = WebViewClient()
        web.setBackgroundColor(0xFF0E0B12.toInt())
        setContentView(web)

        web.loadUrl("file:///android_asset/web/index.html")
        Engine.start("android")
        running = true
        handler.post(pump)
    }

    override fun onDestroy() {
        running = false
        handler.removeCallbacks(pump)
        Engine.stop()
        web.destroy()
        super.onDestroy()
    }
}
