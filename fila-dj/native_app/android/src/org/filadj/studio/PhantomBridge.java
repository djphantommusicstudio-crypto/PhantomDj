package org.filadj.studio;

import android.app.Activity;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.database.Cursor;
import android.media.AudioAttributes;
import android.media.AudioFocusRequest;
import android.media.AudioManager;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.provider.OpenableColumns;
import android.view.WindowManager;
import android.view.WindowInsets;
import android.graphics.Insets;
import java.util.concurrent.atomic.AtomicInteger;
import org.qtproject.qt.android.QtNative;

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
    private static Context sAudioContext = null;
    private static final AtomicInteger sInterruptionEvents = new AtomicInteger();
    private static volatile long sWindowInsets = 0L;
    private static final int FOCUS_LOST = 1;
    private static final int BECOMING_NOISY = 2;

    private PhantomBridge() {}

    public static String queryDisplayName(String uriString) {
        Activity act = QtNative.activity();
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

    // Callbacks never directly change native audio state on Android's UI thread.
    // The native StudioBackend polls event bits and handles interruption on its own thread.
    public static synchronized boolean requestAudioFocus() {
        Activity act = QtNative.activity();
        if (act == null) return false;
        Context context = act.getApplicationContext();
        AudioManager am = (AudioManager) context.getSystemService(Context.AUDIO_SERVICE);
        if (am == null) return false;

        if (sFocusRequest != null && sFocusHeld) return true;
        abandonAudioFocus();
        sAudioContext = context;
        final int generation = ++sFocusGeneration;
        sNoisyReceiver = new BroadcastReceiver() {
            @Override
            public void onReceive(Context ctx, Intent intent) {
                if (generation == sFocusGeneration &&
                    AudioManager.ACTION_AUDIO_BECOMING_NOISY.equals(intent.getAction())) {
                    sInterruptionEvents.getAndUpdate(bits -> bits | BECOMING_NOISY);
                }
            }
        };
        IntentFilter filter = new IntentFilter(AudioManager.ACTION_AUDIO_BECOMING_NOISY);
        try {
            if (Build.VERSION.SDK_INT >= 33) {
                context.registerReceiver(sNoisyReceiver, filter, Context.RECEIVER_NOT_EXPORTED);
            } else {
                context.registerReceiver(sNoisyReceiver, filter);
            }

            AudioAttributes attrs = new AudioAttributes.Builder()
                    .setUsage(AudioAttributes.USAGE_MEDIA)
                    .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                    .build();
            sFocusRequest = new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
                    .setAudioAttributes(attrs)
                    .setAcceptsDelayedFocusGain(false)
                    .setWillPauseWhenDucked(true)
                    .setOnAudioFocusChangeListener(focusChange -> {
                        if (generation == sFocusGeneration) {
                            sFocusHeld = focusChange == AudioManager.AUDIOFOCUS_GAIN;
                            if (focusChange < 0) sInterruptionEvents.getAndUpdate(bits -> bits | FOCUS_LOST);
                        }
                    }, new Handler(Looper.getMainLooper()))
                    .build();
            if (am.requestAudioFocus(sFocusRequest) == AudioManager.AUDIOFOCUS_REQUEST_GRANTED) {
                sFocusHeld = true;
                return true;
            }
        } catch (RuntimeException ignored) {
        }
        abandonAudioFocus();
        return false;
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

    // Android 15+ targetSdk 35 enforces edge-to-edge. Earlier releases already fit
    // the Qt content area to system bars; avoid applying those insets twice.
    // Read decor insets on Android's UI thread; return latest cached physical px.
    public static long windowInsets() {
        if (Build.VERSION.SDK_INT < 35) return 0L;
        final Activity act = QtNative.activity();
        if (act == null) return 0L;
        act.runOnUiThread(() -> {
            WindowInsets window = act.getWindow().getDecorView().getRootWindowInsets();
            if (window == null) return;
            Insets insets = window.getInsets(WindowInsets.Type.systemBars() |
                    WindowInsets.Type.displayCutout());
            // Qt safe-area values should remain valid when bars animate.
            sWindowInsets = ((long)(insets.left & 0xffff) << 48) |
                    ((long)(insets.top & 0xffff) << 32) |
                    ((long)(insets.right & 0xffff) << 16) |
                    ((long)(insets.bottom & 0xffff));
        });
        return sWindowInsets;
    }

    public static void setKeepScreenOn(final boolean keepOn) {
        final Activity act = QtNative.activity();
        if (act == null) return;
        act.runOnUiThread(() -> {
            if (keepOn) act.getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
            else act.getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        });
    }

    public static boolean installVerifiedApk(final String apkPath) {
        final Activity act = QtNative.activity();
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
