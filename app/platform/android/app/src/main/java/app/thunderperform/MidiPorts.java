package app.thunderperform;

import android.content.Context;
import android.content.pm.PackageManager;
import android.media.midi.MidiDevice;
import android.media.midi.MidiDeviceInfo;
import android.media.midi.MidiManager;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;

import java.io.IOException;
import java.util.HashMap;
import java.util.HashSet;

/**
 * Finds the MIDI devices for app/midi/midi_android.cpp, which reads them: only Java's MidiManager can list and open them.
 * Every device with an output port (what the app reads from) is opened and handed to native code. Everything here runs on
 * the main thread; start and close only post to it, so the native caller never waits. The native methods are registered
 * by the C++ before it makes one of these.
 */
@SuppressWarnings("deprecation")   // getDevices and registerDeviceCallback: their replacements need API 33, the app 29
final class MidiPorts {
    private final Handler main = new Handler(Looper.getMainLooper());
    private final MidiManager manager;   // null: this device has no MIDI
    private final long token;            // which native input the devices are for

    private final HashMap<Integer, MidiDevice> open = new HashMap<>();
    private final HashSet<Integer> wanted = new HashSet<>();   // open or being opened, by id
    private boolean closed;

    private final MidiManager.DeviceCallback callback = new MidiManager.DeviceCallback() {
        @Override
        public void onDeviceAdded(MidiDeviceInfo info) {
            add(info);
        }

        @Override
        public void onDeviceRemoved(MidiDeviceInfo info) {
            remove(info.getId());
        }
    };

    MidiPorts(Context context, long token) {
        this.token = token;
        boolean has = context.getPackageManager().hasSystemFeature(PackageManager.FEATURE_MIDI);
        manager = has ? (MidiManager) context.getSystemService(Context.MIDI_SERVICE) : null;
    }

    void start() {
        main.post(() -> {
            if (closed || manager == null) return;
            manager.registerDeviceCallback(callback, main);
            for (MidiDeviceInfo info : manager.getDevices()) add(info);
        });
    }

    /** Called by native code, after it has let go of its own side of every device. */
    void close() {
        main.post(() -> {
            if (closed) return;
            closed = true;
            if (manager != null) manager.unregisterDeviceCallback(callback);
            for (MidiDevice device : open.values()) shut(device);
            open.clear();
            wanted.clear();
        });
    }

    private void add(MidiDeviceInfo info) {
        final int id = info.getId();
        if (closed || info.getOutputPortCount() == 0 || !wanted.add(id)) return;
        final String name = nameOf(info);
        manager.openDevice(info, device -> {
            if (device == null) {
                wanted.remove(id);
                return;
            }
            // gone, or closed, while it was opening
            if (closed || !wanted.contains(id) || open.containsKey(id) || !nativeMidiAdded(token, device, id, name)) {
                shut(device);
                return;
            }
            open.put(id, device);
        }, main);
    }

    private void remove(int id) {
        wanted.remove(id);
        MidiDevice device = open.remove(id);
        if (device == null) return;
        nativeMidiRemoved(token, id);   // native lets go first
        shut(device);
    }

    private static String nameOf(MidiDeviceInfo info) {
        Bundle properties = info.getProperties();
        String name = properties.getString(MidiDeviceInfo.PROPERTY_NAME);
        if (name == null || name.isEmpty()) name = properties.getString(MidiDeviceInfo.PROPERTY_PRODUCT);
        return name == null || name.isEmpty() ? "MIDI device" : name;
    }

    private static void shut(MidiDevice device) {
        try {
            device.close();
        } catch (IOException ignored) {
            // it is going away either way
        }
    }

    private static native boolean nativeMidiAdded(long token, MidiDevice device, int id, String name);

    private static native void nativeMidiRemoved(long token, int id);
}
