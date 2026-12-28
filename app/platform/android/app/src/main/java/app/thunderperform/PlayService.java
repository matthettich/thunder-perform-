package app.thunderperform;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.graphics.drawable.Icon;
import android.os.Build;
import android.os.IBinder;
import android.util.Log;

/**
 * A foreground service of the type mediaPlayback, up for as long as a set plays (docs/DECISIONS.md 70), so that Android
 * neither freezes nor ends the app when it is left. It holds nothing and plays nothing: the audio is the native side's, in
 * the same process. Its notification says which set, opens the app, and has a STOP, which the native loop picks up.
 *
 * <p>It is started with startService while the activity is in sight and only then puts itself in the foreground, so there
 * is no five-second promise to keep when the set stops at once. Every call is on the main thread but takeStop().
 */
public class PlayService extends Service {
    private static final String TAG = "ThunderPerform";
    private static final String STOP = "app.thunderperform.STOP";
    private static final String SET = "set";
    private static final String CHANNEL = "playing";
    private static final int ID = 1;

    private static volatile boolean stopAsked;
    private static boolean wanted;
    /** There is an activity, and with it a native side that hears STOP. Main thread. */
    static boolean alive;

    /** Up, or its notification brought up to date. */
    static void show(Context context, String set) {
        if (!wanted) {
            stopAsked = false;   // one that is up may have a STOP the native loop has not seen yet
        }
        wanted = true;
        try {
            context.startService(new Intent(context, PlayService.class).putExtra(SET, set));
        } catch (RuntimeException e) {   // Android will not have it started from where the app is now
            Log.w(TAG, "the playing service did not start", e);
        }
    }

    static void end(Context context) {
        wanted = false;
        context.stopService(new Intent(context, PlayService.class));
    }

    /** From the native thread. */
    static boolean takeStop() {
        boolean asked = stopAsked;
        if (asked) {
            stopAsked = false;
        }
        return asked;
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent != null && STOP.equals(intent.getAction())) {
            stopAsked = true;
            if (!wanted || !alive) {
                stopSelf();   // a notification that outlived what it was about
            }
            return START_NOT_STICKY;
        }
        if (intent == null || !wanted) {
            stopSelf();
            return START_NOT_STICKY;
        }
        try {
            startForeground(ID, notification(intent.getStringExtra(SET)), ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK);
        } catch (RuntimeException e) {   // ForegroundServiceStartNotAllowedException and its kind
            Log.w(TAG, "the playing service could not go to the foreground", e);
            stopSelf();
        }
        return START_NOT_STICKY;
    }

    /** Swiped out of the recent apps: the activity goes, and the audio with it. */
    @Override
    public void onTaskRemoved(Intent rootIntent) {
        stopSelf();
    }

    private Notification notification(String set) {
        NotificationChannel channel = new NotificationChannel(CHANNEL, "Playing", NotificationManager.IMPORTANCE_LOW);
        channel.setShowBadge(false);
        getSystemService(NotificationManager.class).createNotificationChannel(channel);   // no change when it is there

        Notification.Builder builder = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(android.R.drawable.ic_media_play)
                .setContentTitle("Playing: " + set)
                .setOngoing(true)
                .setOnlyAlertOnce(true);
        // The launcher's own intent: it brings the app that is there to the front.
        Intent open = getPackageManager().getLaunchIntentForPackage(getPackageName());
        if (open != null) {
            builder.setContentIntent(PendingIntent.getActivity(this, 0, open, PendingIntent.FLAG_IMMUTABLE));
        }
        PendingIntent stop = PendingIntent.getService(this, 1,
                new Intent(this, PlayService.class).setAction(STOP), PendingIntent.FLAG_IMMUTABLE);
        builder.addAction(new Notification.Action.Builder(
                Icon.createWithResource(this, android.R.drawable.ic_media_pause), "STOP", stop).build());
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            builder.setForegroundServiceBehavior(Notification.FOREGROUND_SERVICE_IMMEDIATE);
        }
        return builder.build();
    }
}
