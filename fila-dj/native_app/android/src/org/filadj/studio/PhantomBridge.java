package org.filadj.studio;

import android.app.Activity;
import android.app.ActivityManager;
import android.app.ApplicationExitInfo;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.database.Cursor;
import android.media.AudioAttributes;
import android.media.AudioDeviceInfo;
import android.media.AudioFocusRequest;
import android.media.AudioManager;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.provider.OpenableColumns;
import android.view.Window;
import android.view.WindowManager;
import android.view.WindowInsets;
import android.view.View;
import android.view.ViewGroup;
import android.view.DisplayCutout;
import android.graphics.Insets;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicInteger;

/**
 * PHANTOM Android Platform Bridge:
 * - Storage Access Framework (content://) display-name resolution
 * - AudioManager audio focus + AUDIO_BECOMING_NOISY headphone unplug protection
 * - Keep-screen-on live performance wake lock
 * Zero online permissions or external cloud dependencies.
 */
public final class PhantomBridge {
    private static AudioFocusRequest sFocusRequest = null;
    private static BroadcastReceiver sNoisyReceiver = null;
    private static volatile int sFocusGeneration = 0;
    private static volatile boolean sFocusHeld = false;
    private static volatile String sAudioFocusError = "";
    private static Context sAudioContext = null;
    private static final AtomicInteger sInterruptionEvents = new AtomicInteger();
    private static volatile long sWindowInsets = 0L;
    private static final AtomicBoolean sInsetsPending = new AtomicBoolean(false);
    private static final AtomicBoolean sAnrTraceStarted = new AtomicBoolean(false);
    private static volatile String sAnrSummary = "";
    private static final int FOCUS_LOST = 1;
    private static final int BECOMING_NOISY = 2;

    private PhantomBridge() {}

    // Optional OS metadata for our own previous process. No broad log access,
    // private descriptions, raw tombstones, permission requests or network.
    public static String previousExitReason(int pid, long started) {
        if (Build.VERSION.SDK_INT < 30 || pid <= 0 || started <= 0) return "";
        final Activity act = PhantomActivity.activity();
        if (act == null) return "";
        try {
            ActivityManager manager = (ActivityManager) act.getSystemService(Context.ACTIVITY_SERVICE);
            if (manager == null) return "";
            for (ApplicationExitInfo info : manager.getHistoricalProcessExitReasons(
                    act.getPackageName(), pid, 5)) {
                if (info.getPid() != pid || info.getTimestamp() < started ||
                        info.getTimestamp() > System.currentTimeMillis() ||
                        !act.getPackageName().equals(info.getProcessName())) continue;
                String reason;
                switch (info.getReason()) {
                    case ApplicationExitInfo.REASON_CRASH_NATIVE: reason = "native crash"; break;
                    case ApplicationExitInfo.REASON_CRASH: reason = "managed crash"; break;
                    case ApplicationExitInfo.REASON_ANR:
                        reason = "application not responding";
                        startAnrTrace(info, pid);
                        break;
                    case ApplicationExitInfo.REASON_LOW_MEMORY: reason = "low-memory kill"; break;
                    case ApplicationExitInfo.REASON_USER_REQUESTED: reason = "user-requested stop"; break;
                    case ApplicationExitInfo.REASON_EXIT_SELF: reason = "process exited"; break;
                    case ApplicationExitInfo.REASON_SIGNALED: reason = "process signaled"; break;
                    default: reason = "other OS exit reason " + info.getReason(); break;
                }
                return reason + " (status " + info.getStatus() + ")";
            }
        } catch (RuntimeException ignored) {
            // History is best effort and may have been evicted by the OS.
        }
        return "";
    }

    // Exactly one managed worker for the previous matched exit record.
    // The trace file descriptor is acquired/read/closed off both UI threads.
    // No Activity reference is captured, no retries or task queue, and no
    // raw trace is saved, logged or transmitted. A slow OS read never gates
    // playback or report copying.
    private static void startAnrTrace(final ApplicationExitInfo info, final int pid) {
        if (!sAnrTraceStarted.compareAndSet(false, true)) return;
        try {
            Thread reader = new Thread(() -> {
                try {
                    sAnrSummary = PhantomAnrTrace.read(info.getTraceInputStream(), pid);
                } catch (java.io.IOException | RuntimeException ignored) {
                    sAnrSummary = PhantomAnrTrace.UNAVAILABLE;
                }
            }, "PhantomAnrReader");
            reader.setDaemon(true);
            reader.start();
        } catch (RuntimeException ignored) {
            sAnrSummary = PhantomAnrTrace.UNAVAILABLE;
        }
    }

    public static String previousAnrSummary() { return sAnrSummary; }

    public static String queryDisplayName(String uriString) {
        Activity act = PhantomActivity.activity();
        if (act == null || uriString == null) return "";
        Cursor cursor = null;
        try {
            cursor = act.getContentResolver().query(Uri.parse(uriString),
                    new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null);
            if (cursor != null && cursor.moveToFirst()) {
                int idx = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                if (idx >= 0) return cursor.getString(idx);
            }
        } catch (Throwable ignored) {
        } finally {
            if (cursor != null) cursor.close();
        }
        return "";
    }

    private static AudioAttributes mediaAttributes() {
        return new AudioAttributes.Builder()
                .setUsage(AudioAttributes.USAGE_MEDIA)
                .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                .build();
    }

    // IDs match Qt 6.8 Android's QAudioDevice identifiers. Do not force
    // communication mode or speakerphone: respect the OS media route.
    public static String preferredMediaOutputId() {
        Activity act = PhantomActivity.activity();
        if (act == null || Build.VERSION.SDK_INT < 33) return "";
        AudioManager am = (AudioManager) act.getSystemService(Context.AUDIO_SERVICE);
        if (am == null) return "";
        try {
            AudioDeviceInfo speaker = null;
            for (AudioDeviceInfo d : am.getAudioDevicesForAttributes(mediaAttributes())) {
                if (d.getType() == AudioDeviceInfo.TYPE_BUILTIN_EARPIECE) continue;
                if (d.getType() == AudioDeviceInfo.TYPE_BUILTIN_SPEAKER ||
                    d.getType() == AudioDeviceInfo.TYPE_BUILTIN_SPEAKER_SAFE) speaker = d;
                else return Integer.toString(d.getId());
            }
            // Qt 6.8 enumerates the regular speaker, not Android's separate
            // safe-speaker policy endpoint. Resolve that route to the same
            // physical speaker ID rather than misclassifying it as disconnected.
            if (speaker != null && speaker.getType() == AudioDeviceInfo.TYPE_BUILTIN_SPEAKER_SAFE) {
                for (AudioDeviceInfo d : am.getDevices(AudioManager.GET_DEVICES_OUTPUTS))
                    if (d.getType() == AudioDeviceInfo.TYPE_BUILTIN_SPEAKER)
                        return Integer.toString(d.getId());
                return "";
            }
            return speaker == null ? "" : Integer.toString(speaker.getId());
        } catch (RuntimeException ex) {
            Log.w("PhantomAudio", "Could not query media output", ex);
            return "";
        }
    }

    public static String lastAudioFocusError() { return sAudioFocusError; }

    // Callbacks never directly change native audio state on Android's UI thread.
    // The native StudioBackend polls event bits and handles interruption on its own thread.
    public static synchronized boolean requestAudioFocus() {
        Activity act = PhantomActivity.activity();
        sAudioFocusError = "";
        if (act == null) {
            sAudioFocusError = "Android activity is not available.";
            return false;
        }
        Context context = act.getApplicationContext();
        AudioManager am = (AudioManager) context.getSystemService(Context.AUDIO_SERVICE);
        if (am == null) {
            sAudioFocusError = "Android audio service is not available.";
            return false;
        }

        if (sFocusRequest != null && sFocusHeld) return true;
        abandonAudioFocus();
        sAudioContext = context;
        final int generation = ++sFocusGeneration;
        try {
            sFocusRequest = new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
                    .setAudioAttributes(mediaAttributes())
                    .setAcceptsDelayedFocusGain(false)
                    .setWillPauseWhenDucked(true)
                    .setOnAudioFocusChangeListener(focusChange -> {
                        if (generation == sFocusGeneration) {
                            sFocusHeld = focusChange == AudioManager.AUDIOFOCUS_GAIN;
                            if (focusChange < 0) sInterruptionEvents.getAndUpdate(bits -> bits | FOCUS_LOST);
                        }
                    }, new Handler(Looper.getMainLooper()))
                    .build();
            final int result = am.requestAudioFocus(sFocusRequest);
            if (result != AudioManager.AUDIOFOCUS_REQUEST_GRANTED) {
                sAudioFocusError = "Android did not grant media audio focus (result " + result +
                        ", window focus " + act.hasWindowFocus() + ").";
                Log.w("PhantomAudio", sAudioFocusError);
                abandonAudioFocus();
                return false;
            }
            sFocusHeld = true;
        } catch (RuntimeException ex) {
            sAudioFocusError = "Audio focus request failed: " + ex.getClass().getSimpleName();
            Log.w("PhantomAudio", sAudioFocusError, ex);
            abandonAudioFocus();
            return false;
        }

        // Register noisy-device notifications independently. A failed broadcast
        // registration is not an AudioManager focus denial. Qt's device removal
        // notification still stops the sink if its selected endpoint disappears.
        sNoisyReceiver = new BroadcastReceiver() {
            @Override public void onReceive(Context ctx, Intent intent) {
                if (generation == sFocusGeneration &&
                    AudioManager.ACTION_AUDIO_BECOMING_NOISY.equals(intent.getAction())) {
                    sInterruptionEvents.getAndUpdate(bits -> bits | BECOMING_NOISY);
                }
            }
        };
        try {
            IntentFilter filter = new IntentFilter(AudioManager.ACTION_AUDIO_BECOMING_NOISY);
            if (Build.VERSION.SDK_INT >= 33) {
                context.registerReceiver(sNoisyReceiver, filter, Context.RECEIVER_NOT_EXPORTED);
            } else {
                context.registerReceiver(sNoisyReceiver, filter);
            }
        } catch (RuntimeException ex) {
            Log.w("PhantomAudio", "Headphone-disconnect receiver unavailable", ex);
            sNoisyReceiver = null;
        }
        return true;
    }

    public static synchronized void abandonAudioFocus() {
        ++sFocusGeneration;
        sFocusHeld = false;
        Context context = sAudioContext;
        AudioManager am = context == null ? null :
                (AudioManager) context.getSystemService(Context.AUDIO_SERVICE);
        if (am != null && sFocusRequest != null) {
            try { am.abandonAudioFocusRequest(sFocusRequest); } catch (RuntimeException ignored) {}
        }
        sFocusRequest = null;
        if (context != null && sNoisyReceiver != null) {
            try { context.unregisterReceiver(sNoisyReceiver); } catch (RuntimeException ignored) {}
        }
        sNoisyReceiver = null;
        sAudioContext = null;
        sInterruptionEvents.set(0);
    }

    public static int takeInterruptionEvents() {
        return sInterruptionEvents.getAndSet(0);
    }

    // Qt 6.8 uses a QtRootLayout as the Activity's content view. Its bounds can
    // already exclude the system bars (e.g. the API 35 opt-out theme), or extend
    // edge-to-edge. Measure the residual overlap rather than adding raw Android
    // margins twice. Values are physical px; C++ converts to Qt logical px.
    public static long windowInsets() {
        final Activity act = PhantomActivity.activity();
        if (act == null || act.isFinishing() || act.isDestroyed()) return sWindowInsets;
        if (!sInsetsPending.compareAndSet(false, true)) return sWindowInsets;
        try {
            act.runOnUiThread(() -> {
                try {
                    if (PhantomActivity.activity() != act || act.isFinishing() || act.isDestroyed()) return;
                    final Window actWindow = act.getWindow();
                    if (actWindow == null) return;
                    final View decor = actWindow.getDecorView();
                    final ViewGroup content = act.findViewById(android.R.id.content);
                    if (decor == null || content == null || decor.getWidth() <= 0 || decor.getHeight() <= 0) return;

                    // QtActivityDelegate.setUpLayout() installs QtRootLayout as this
                    // FrameLayout's direct child via Activity.setContentView(...).
                    final View qtLayout = content.getChildCount() > 0 ? content.getChildAt(0) : content;
                    if (qtLayout == null || qtLayout.getWidth() <= 0 || qtLayout.getHeight() <= 0) return;

                    final WindowInsets window = decor.getRootWindowInsets();
                    if (window == null) return; // wait for the first inset dispatch
                    int left, top, right, bottom;
                    if (Build.VERSION.SDK_INT >= 30) {
                        final int types = WindowInsets.Type.systemBars() |
                                WindowInsets.Type.displayCutout() |
                                WindowInsets.Type.mandatorySystemGestures();
                        final Insets insets = window.getInsets(types);
                        left = insets.left;
                        top = insets.top;
                        right = insets.right;
                        bottom = insets.bottom;
                        // Root dispatch can be consumed by another view; WindowMetrics
                        // supplies the same window's unconsumed OS insets.
                        final WindowManager wm = act.getWindowManager();
                        if (wm != null) {
                            final Insets raw = wm.getCurrentWindowMetrics()
                                    .getWindowInsets().getInsets(types);
                            left = Math.max(left, raw.left);
                            top = Math.max(top, raw.top);
                            right = Math.max(right, raw.right);
                            bottom = Math.max(bottom, raw.bottom);
                        }
                    } else {
                        left = window.getSystemWindowInsetLeft();
                        top = window.getSystemWindowInsetTop();
                        right = window.getSystemWindowInsetRight();
                        bottom = window.getSystemWindowInsetBottom();
                        final DisplayCutout cutout = window.getDisplayCutout();
                        if (cutout != null) {
                            left = Math.max(left, cutout.getSafeInsetLeft());
                            top = Math.max(top, cutout.getSafeInsetTop());
                            right = Math.max(right, cutout.getSafeInsetRight());
                            bottom = Math.max(bottom, cutout.getSafeInsetBottom());
                        }
                    }

                    final int[] decorPos = new int[2];
                    final int[] qtPos = new int[2];
                    decor.getLocationInWindow(decorPos);
                    qtLayout.getLocationInWindow(qtPos);
                    // Both positions use one window coordinate system, including in
                    // multi-window and landscape when a cutout/navigation bar is lateral.
                    final int alreadyLeft = Math.max(0, qtPos[0] - decorPos[0]);
                    final int alreadyTop = Math.max(0, qtPos[1] - decorPos[1]);
                    final int alreadyRight = Math.max(0,
                            decorPos[0] + decor.getWidth() - qtPos[0] - qtLayout.getWidth());
                    final int alreadyBottom = Math.max(0,
                            decorPos[1] + decor.getHeight() - qtPos[1] - qtLayout.getHeight());
                    left = Math.max(0, left - alreadyLeft);
                    top = Math.max(0, top - alreadyTop);
                    right = Math.max(0, right - alreadyRight);
                    bottom = Math.max(0, bottom - alreadyBottom);
                    sWindowInsets = ((long)(left & 0xffff) << 48) |
                            ((long)(top & 0xffff) << 32) |
                            ((long)(right & 0xffff) << 16) |
                            ((long)(bottom & 0xffff));
                } catch (RuntimeException ignored) {
                } finally {
                    sInsetsPending.set(false);
                }
            });
        } catch (RuntimeException ignored) {
            sInsetsPending.set(false);
        }
        return sWindowInsets;
    }

    public static void setKeepScreenOn(final boolean keepOn) {
        final Activity act = PhantomActivity.activity();
        if (act == null || act.isFinishing() || act.isDestroyed()) return;
        try {
            act.runOnUiThread(() -> {
                try {
                    if (PhantomActivity.activity() != act || act.isFinishing() || act.isDestroyed()) return;
                    final Window win = act.getWindow();
                    if (win == null) return;
                    if (keepOn) win.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                    else win.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                } catch (RuntimeException ignored) {}
            });
        } catch (RuntimeException ignored) {}
    }

    public static boolean installVerifiedApk(final String apkPath) {
        final Activity act = PhantomActivity.activity();
        if (act == null || apkPath == null || apkPath.isEmpty()) return false;
        try {
            java.io.File apkFile = new java.io.File(apkPath);
            if (!apkFile.isFile()) return false;
            Uri contentUri = androidx.core.content.FileProvider.getUriForFile(
                    act, "org.filadj.studio.fileprovider", apkFile);
            Intent intent = new Intent(Intent.ACTION_VIEW);
            intent.setDataAndType(contentUri, "application/vnd.android.package-archive");
            intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
            act.startActivity(intent);
            return true;
        } catch (Throwable ignored) {
            return false;
        }
    }
}
