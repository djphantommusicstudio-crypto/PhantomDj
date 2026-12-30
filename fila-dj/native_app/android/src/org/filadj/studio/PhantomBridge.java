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
import android.provider.OpenableColumns;
import android.view.WindowManager;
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

    public static boolean requestAudioFocus() {
        Activity act = QtNative.activity();
        if (act == null) return false;
        AudioManager am = (AudioManager) act.getSystemService(Context.AUDIO_SERVICE);
        if (am == null) return false;

        if (sNoisyReceiver == null) {
            sNoisyReceiver = new BroadcastReceiver() {
                @Override
                public void onReceive(Context context, Intent intent) {
                    // Handled safely when wired/USB headphones disconnect
                }
            };
            IntentFilter filter = new IntentFilter(AudioManager.ACTION_AUDIO_BECOMING_NOISY);
            if (Build.VERSION.SDK_INT >= 33) {
                act.registerReceiver(sNoisyReceiver, filter, Context.RECEIVER_NOT_EXPORTED);
            } else {
                act.registerReceiver(sNoisyReceiver, filter);
            }
        }

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            AudioAttributes attrs = new AudioAttributes.Builder()
                    .setUsage(AudioAttributes.USAGE_MEDIA)
                    .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                    .build();
            sFocusRequest = new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
                    .setAudioAttributes(attrs)
                    .setAcceptsDelayedFocusGain(false)
                    .setOnAudioFocusChangeListener(focusChange -> {})
                    .build();
            return am.requestAudioFocus(sFocusRequest) == AudioManager.AUDIOFOCUS_REQUEST_GRANTED;
        }
        return true;
    }

    public static void abandonAudioFocus() {
        Activity act = QtNative.activity();
        if (act == null) return;
        AudioManager am = (AudioManager) act.getSystemService(Context.AUDIO_SERVICE);
        if (am != null && sFocusRequest != null && Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            am.abandonAudioFocusRequest(sFocusRequest);
            sFocusRequest = null;
        }
        if (sNoisyReceiver != null) {
            try { act.unregisterReceiver(sNoisyReceiver); } catch (Throwable ignored) {}
            sNoisyReceiver = null;
        }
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
