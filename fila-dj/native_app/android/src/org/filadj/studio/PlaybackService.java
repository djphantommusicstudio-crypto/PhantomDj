package org.filadj.studio;

import android.app.*;
import android.content.*;
import android.content.pm.ServiceInfo;
import android.media.session.MediaSession;
import android.media.session.PlaybackState;
import android.os.*;
import android.util.Log;

/** Same-process lifetime owner for an already-playing native PHANTOM engine.
 * No second player, microphone, boot receiver, or automatic restart. */
public final class PlaybackService extends Service {
    private static final String CHANNEL = "phantom_playback";
    private static final String STOP = "org.filadj.studio.STOP_PLAYBACK";
    private static long generation;
    private static Context appContext;
    private static volatile boolean requested, active, stopRequested;
    private static boolean launchPending, closing;
    private PowerManager.WakeLock wake;
    private MediaSession session;

    public static synchronized boolean begin() {
        if (requested) return true;
        if (launchPending || closing) return false;
        Activity activity = PhantomActivity.activity();
        if (activity == null || !activity.hasWindowFocus() || activity.isFinishing()) return false;
        appContext = activity.getApplicationContext();
        requested = true;
        launchPending = true;
        stopRequested = false;
        long turn = ++generation;
        try {
            activity.startForegroundService(new Intent(activity, PlaybackService.class)
                    .putExtra("generation", turn));
            return true;
        } catch (RuntimeException e) {
            requested = false;
            launchPending = false;
            Log.w("PhantomPlayback", "Foreground service unavailable", e);
            return false;
        }
    }

    public static boolean isActive() { return active && requested && !stopRequested; }
    public static boolean takeStopRequest() {
        synchronized (PlaybackService.class) {
            boolean result = stopRequested;
            stopRequested = false;
            return result;
        }
    }
    public static synchronized void end() {
        final boolean wasActive = active;
        requested = false;
        active = false;
        ++generation;
        // A queued startForegroundService must first complete its foreground
        // handshake. Stopping it early can cause a system FGS timeout crash.
        if (!launchPending && wasActive && appContext != null) {
            closing = true;
            appContext.stopService(new Intent(appContext, PlaybackService.class));
        }
    }
    private static synchronized void requestStop() {
        requested = false;
        active = false;
        stopRequested = true;
        closing = true;
        ++generation;
    }
    @Override public IBinder onBind(Intent intent) { return null; }
    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent == null || STOP.equals(intent.getAction())) {
            requestStop();
            stopSelf();
            return START_NOT_STICKY;
        }
        synchronized (PlaybackService.class) {
            final boolean cancelled = !requested || intent.getLongExtra("generation", -1) != generation;
            launchPending = false;
            try {
                if (!active) {
                    NotificationManager nm = getSystemService(NotificationManager.class);
                    NotificationChannel channel = new NotificationChannel(CHANNEL, "PHANTOM playback",
                            NotificationManager.IMPORTANCE_LOW);
                    nm.createNotificationChannel(channel);
                    session = new MediaSession(this, "PHANTOM");
                    session.setCallback(new MediaSession.Callback() {
                        @Override public void onStop() { requestStop(); stopSelf(); }
                        @Override public void onPause() { onStop(); }
                    });
                    session.setPlaybackState(new PlaybackState.Builder()
                            .setActions(PlaybackState.ACTION_STOP | PlaybackState.ACTION_PAUSE)
                            .setState(PlaybackState.STATE_PLAYING, PlaybackState.PLAYBACK_POSITION_UNKNOWN, 1f)
                            .build());
                    session.setActive(true);
                    PendingIntent stop = PendingIntent.getService(this, 1,
                            new Intent(this, PlaybackService.class).setAction(STOP),
                            PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
                    PendingIntent open = PendingIntent.getActivity(this, 2,
                            new Intent(this, PhantomActivity.class).setFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP),
                            PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
                    Notification notice = new Notification.Builder(this, CHANNEL)
                            .setSmallIcon(android.R.drawable.ic_media_play)
                            .setContentTitle("PHANTOM")
                            .setContentText("Local DJ playback")
                            .setContentIntent(open)
                            .setOnlyAlertOnce(true)
                            .setOngoing(true)
                            .addAction(new Notification.Action.Builder(null, "Stop", stop).build())
                            .setStyle(new Notification.MediaStyle().setMediaSession(session.getSessionToken())
                                    .setShowActionsInCompactView(0))
                            .build();
                    if (Build.VERSION.SDK_INT >= 29) startForeground(71, notice,
                            ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK);
                    else startForeground(71, notice);
                    if (cancelled) {
                        closing = true;
                        stopSelf(startId);
                        return START_NOT_STICKY;
                    }
                    PowerManager pm = getSystemService(PowerManager.class);
                    wake = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "PHANTOM:playback");
                    wake.setReferenceCounted(false);
                    wake.acquire();
                    active = true;
                }
            } catch (RuntimeException ex) {
                Log.w("PhantomPlayback", "Cannot maintain foreground playback", ex);
                // Failed service setup leaves visible playback intact; native
                // lifecycle gate will stop it if the app is hidden.
                requested = false;
                active = false;
                closing = true;
                stopSelf();
            }
        }
        return START_NOT_STICKY;
    }
    @Override public void onTaskRemoved(Intent intent) { requestStop(); stopSelf(); }
    @Override public void onDestroy() {
        synchronized (PlaybackService.class) {
            if (requested) requestStop();
            active = false;
            if (wake != null && wake.isHeld()) wake.release();
            if (session != null) { session.setActive(false); session.release(); }
            stopForeground(STOP_FOREGROUND_REMOVE);
            launchPending = false;
            closing = false;
        }
        super.onDestroy();
    }
}
