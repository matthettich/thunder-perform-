package app.thunderperform;

import android.app.NativeActivity;
import android.content.Intent;
import android.net.Uri;

/**
 * The one Java class in the app (docs/DECISIONS.md 29).
 *
 * <p>android.app.NativeActivity drops onActivityResult: ANativeActivity has no callback for it, so the Storage Access
 * Framework — which answers through an activity result — cannot be reached from native code alone. This class forwards
 * the one result the app starts to the native method that C++ registers on it, and does nothing else. It loads no
 * library: NativeActivity loads the app's (android.app.lib_name in the manifest) exactly as before.
 *
 * <p>It also makes the {@link MidiPorts} when the C++ asks for MIDI input.
 */
public class ThunderActivity extends NativeActivity {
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
