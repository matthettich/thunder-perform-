package app.thunderperform;

import android.Manifest;
import android.app.NativeActivity;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.content.res.Configuration;
import android.graphics.Insets;
import android.graphics.Point;
import android.graphics.Rect;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.view.Display;
import android.view.DisplayCutout;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;

import java.nio.charset.StandardCharsets;

/**
 * The one Java class in the app (docs/DECISIONS.md 29).
 *
 * <p>android.app.NativeActivity drops onActivityResult: ANativeActivity has no callback for it, so the Storage Access
 * Framework — which answers through an activity result — cannot be reached from native code alone. This class forwards
 * the one result the app starts to the native method that C++ registers on it, and does nothing else. It loads no
 * library: NativeActivity loads the app's (android.app.lib_name in the manifest) exactly as before.
 *
 * <p>It also makes the {@link MidiPorts} when the C++ asks for MIDI input, and starts and stops the {@link PlayService}
 * that keeps a playing set playing (decision 70).
 *
 * <p>And it hides the system's bars (the crossfader lies where the gesture to go home starts) and keeps what of the
 * window is still not free, a camera cutout or bars that stay, for the C++ to leave empty (decision 68).
 */
public class ThunderActivity extends NativeActivity {
    /** Left, top, right, bottom, in pixels. Written whole on the UI thread, read by the native thread. */
    private volatile int[] insets = new int[4];
    /** The configuration's, as it is now. Written on the UI thread, read by the native thread. */
    private volatile int densityDpi;
    /** Destroyed: what the native thread asked for before that is not to be done after it. UI thread. */
    private boolean gone;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        densityDpi = getResources().getConfiguration().densityDpi;   // before super, which starts the native side
        PlayService.alive = true;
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
        // Again after every change: a fold, a turn, multi-window, bars that come and go. refreshInsets() looks as well,
        // since a NativeActivity hands its window's surface to native code and this may not be called.
        window.getDecorView().setOnApplyWindowInsetsListener(new View.OnApplyWindowInsetsListener() {
            @Override
            public WindowInsets onApplyWindowInsets(View view, WindowInsets windowInsets) {
                int[] next = new int[4];
                take(next, windowInsets);
                takeDisplay(next, view);
                insets = next;
                return view.onApplyWindowInsets(windowInsets);
            }
        });
        hideBars();
        askToNotify(savedInstanceState);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            hideBars();
        }
        askInsets();
    }

    @Override
    public void onAttachedToWindow() {
        super.onAttachedToWindow();
        askInsets();
    }

    /** A fold, a turn: handled here, so the activity stays. The insets are asked for again, and once more when laid out. */
    @Override
    public void onConfigurationChanged(Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        densityDpi = getResources().getConfiguration().densityDpi;
        askInsets();
    }

    @Override
    protected void onDestroy() {
        gone = true;
        PlayService.alive = false;
        PlayService.end(this);   // before super, which ends the native side
        super.onDestroy();
    }

    /** Once, at the first start: never while a set may be playing. Without it only the notification is missing. */
    private void askToNotify(Bundle savedInstanceState) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU || savedInstanceState != null
                || checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED) {
            return;
        }
        SharedPreferences preferences = getPreferences(MODE_PRIVATE);
        if (!preferences.getBoolean("askedToNotify", false)) {
            preferences.edit().putBoolean("askedToNotify", true).apply();
            requestPermissions(new String[] {Manifest.permission.POST_NOTIFICATIONS}, 1);
        }
    }

    private void askInsets() {
        final View decor = getWindow().getDecorView();
        decor.requestApplyInsets();
        refreshInsets();
        decor.post(new Runnable() {
            @Override
            public void run() {
                refreshInsets();
            }
        });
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
    private static void take(int[] next, WindowInsets windowInsets) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            Insets both = windowInsets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
            raise(next, both.left, both.top, both.right, both.bottom);
        } else {
            raise(next, windowInsets.getSystemWindowInsetLeft(), windowInsets.getSystemWindowInsetTop(),
                    windowInsets.getSystemWindowInsetRight(), windowInsets.getSystemWindowInsetBottom());
        }
        DisplayCutout cutout = windowInsets.getDisplayCutout();
        if (cutout != null) {
            raise(next, cutout.getSafeInsetLeft(), cutout.getSafeInsetTop(), cutout.getSafeInsetRight(),
                    cutout.getSafeInsetBottom());
        }
    }

    private static void raise(int[] next, int left, int top, int right, int bottom) {
        next[0] = Math.max(next[0], left);
        next[1] = Math.max(next[1], top);
        next[2] = Math.max(next[2], right);
        next[3] = Math.max(next[3], bottom);
    }

    /**
     * The same, from the display the window is on (a Fold has two, each with its own camera hole), for when the window's
     * insets come late, as nothing, or not at all. The display's holes are in its own coordinates: only one that lies on
     * the window counts, by how far it reaches into it.
     */
    @SuppressWarnings("deprecation")
    private void takeDisplay(int[] next, View decor) {
        Display display = Build.VERSION.SDK_INT >= Build.VERSION_CODES.R
                ? getDisplay() : getWindowManager().getDefaultDisplay();
        DisplayCutout cutout = display != null ? display.getCutout() : null;
        int width = decor.getWidth();
        int height = decor.getHeight();
        if (cutout == null || width <= 0 || height <= 0) {
            return;
        }
        int[] at = new int[2];
        decor.getLocationOnScreen(at);
        Point screen = new Point();
        display.getRealSize(screen);
        Rect window = new Rect(at[0], at[1], at[0] + width, at[1] + height);
        for (Rect hole : cutout.getBoundingRects()) {
            if (!Rect.intersects(window, hole)) {
                continue;
            }
            if (cutout.getSafeInsetTop() > 0 && hole.bottom <= cutout.getSafeInsetTop()) {
                raise(next, 0, hole.bottom - window.top, 0, 0);
            } else if (cutout.getSafeInsetBottom() > 0 && hole.top >= screen.y - cutout.getSafeInsetBottom()) {
                raise(next, 0, 0, 0, window.bottom - hole.top);
            } else if (cutout.getSafeInsetLeft() > 0 && hole.right <= cutout.getSafeInsetLeft()) {
                raise(next, hole.right - window.left, 0, 0, 0);
            } else if (cutout.getSafeInsetRight() > 0 && hole.left >= screen.x - cutout.getSafeInsetRight()) {
                raise(next, 0, 0, window.right - hole.left, 0);
            }
        }
    }

    /** On the UI thread: the most that the window's insets and the display say, as they are now. */
    private void refreshInsets() {
        View decor = getWindow().getDecorView();
        WindowInsets now = decor.getRootWindowInsets();
        if (now == null) {
            return;   // not attached: what is known stays
        }
        int[] next = new int[4];
        take(next, now);
        takeDisplay(next, decor);
        insets = next;
    }

    /** For saf.cpp, from the native thread: what was last known, and another look for the next time it asks. */
    int[] safeInsets() {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                refreshInsets();
            }
        });
        return insets;
    }

    /** For saf.cpp, from the native thread. */
    int densityDpi() {
        return densityDpi;
    }

    /** For saf.cpp, from the native thread: the set plays (its name, UTF-8) or, with null, nothing does. */
    void showPlaying(final byte[] set) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (set == null || gone) {
                    PlayService.end(ThunderActivity.this);
                } else {
                    PlayService.show(ThunderActivity.this, new String(set, StandardCharsets.UTF_8));
                }
            }
        });
    }

    /** For saf.cpp, from the native thread. */
    boolean takeStop() {
        return PlayService.takeStop();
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
