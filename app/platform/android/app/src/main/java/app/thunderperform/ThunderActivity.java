package app.thunderperform;

import android.app.NativeActivity;
import android.content.Intent;
import android.graphics.Insets;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.view.DisplayCutout;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;

/**
 * The one Java class in the app (docs/DECISIONS.md 29).
 *
 * <p>android.app.NativeActivity drops onActivityResult: ANativeActivity has no callback for it, so the Storage Access
 * Framework — which answers through an activity result — cannot be reached from native code alone. This class forwards
 * the one result the app starts to the native method that C++ registers on it, and does nothing else. It loads no
 * library: NativeActivity loads the app's (android.app.lib_name in the manifest) exactly as before.
 *
 * <p>It also makes the {@link MidiPorts} when the C++ asks for MIDI input.
 *
 * <p>And it hides the system's bars (the crossfader lies where the gesture to go home starts) and keeps what of the
 * window is still not free, a camera cutout or bars that stay, for the C++ to leave empty (decision 68).
 */
public class ThunderActivity extends NativeActivity {
    /** Left, top, right, bottom, in pixels. Written whole on the UI thread, read by the native thread. */
    private volatile int[] insets = new int[4];

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        Window window = getWindow();
        WindowManager.LayoutParams params = window.getAttributes();
        params.layoutInDisplayCutoutMode = Build.VERSION.SDK_INT >= Build.VERSION_CODES.R
                ? WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS
                : WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        window.setAttributes(params);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            window.setDecorFitsSystemWindows(false);
        }
        // Again after every change: a fold, a turn, multi-window, bars that come and go.
        window.getDecorView().setOnApplyWindowInsetsListener(new View.OnApplyWindowInsetsListener() {
            @Override
            public WindowInsets onApplyWindowInsets(View view, WindowInsets windowInsets) {
                keep(windowInsets);
                return view.onApplyWindowInsets(windowInsets);
            }
        });
        hideBars();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            hideBars();
        }
    }

    /** Immersive: a swipe from an edge shows the bars for a moment, over the app. */
    @SuppressWarnings("deprecation")
    private void hideBars() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            WindowInsetsController controller = getWindow().getInsetsController();
            if (controller != null) {
                controller.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                controller.hide(WindowInsets.Type.systemBars());
            }
        } else {
            getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                    | View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                    | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
        }
    }

    /** The cutout's safe insets, and those of the bars that are on the screen all the same. */
    @SuppressWarnings("deprecation")
    private void keep(WindowInsets windowInsets) {
        int[] next = new int[4];
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            Insets both = windowInsets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
            next[0] = both.left;
            next[1] = both.top;
            next[2] = both.right;
            next[3] = both.bottom;
        } else {
            next[0] = windowInsets.getSystemWindowInsetLeft();
            next[1] = windowInsets.getSystemWindowInsetTop();
            next[2] = windowInsets.getSystemWindowInsetRight();
            next[3] = windowInsets.getSystemWindowInsetBottom();
            DisplayCutout cutout = windowInsets.getDisplayCutout();
            if (cutout != null) {
                next[0] = Math.max(next[0], cutout.getSafeInsetLeft());
                next[1] = Math.max(next[1], cutout.getSafeInsetTop());
                next[2] = Math.max(next[2], cutout.getSafeInsetRight());
                next[3] = Math.max(next[3], cutout.getSafeInsetBottom());
            }
        }
        insets = next;
    }

    /** For saf.cpp, from the native thread. */
    int[] safeInsets() {
        return insets;
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        Uri uri = data != null ? data.getData() : null;
        nativeActivityResult(requestCode, resultCode, uri != null ? uri.toString() : null);
    }

    /** For app/midi/midi_android.cpp, which has registered MidiPorts' native methods by the time it calls this. */
    Object openMidi(long token) {
        MidiPorts ports = new MidiPorts(getApplicationContext(), token);
        ports.start();
        return ports;
    }

    private static native void nativeActivityResult(int requestCode, int resultCode, String uri);
}
