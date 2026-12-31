package org.filadj.studio;

import android.Manifest;
import android.app.Activity;
import android.content.ContentUris;
import android.content.Context;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.net.Uri;
import android.os.Build;
import android.os.CancellationSignal;
import android.os.SystemClock;
import java.lang.ref.WeakReference;
import android.provider.DocumentsContract;
import android.provider.MediaStore;

import org.json.JSONArray;
import org.json.JSONObject;

/** User-initiated, metadata-only lookup of shared music. No filesystem traversal. */
public final class MusicDiscovery {
    private static final long REQUEST_LIMIT_MS = 45000L;
    private static int nextRequest = 0x504D;
    private static int pendingRequest = -1;
    private static long permissionDeadline;
    private static WeakReference<Activity> permissionOwner = new WeakReference<>(null);
    // Only the native serial index worker reads/writes cursor. Cancellation may
    // be requested on Qt's GUI thread and interrupts the provider query.
    private static Cursor cursor;
    private static volatile CancellationSignal cancellation;

    private MusicDiscovery() {}

    private static String permission() {
        return Build.VERSION.SDK_INT >= 33
                ? Manifest.permission.READ_MEDIA_AUDIO : Manifest.permission.READ_EXTERNAL_STORAGE;
    }

    private static void clearPermissionRequest() {
        pendingRequest = -1;
        permissionDeadline = 0;
        permissionOwner.clear();
    }

    private static boolean pendingFor(Activity activity) {
        if (pendingRequest < 0) return false;
        if (permissionOwner.get() != activity || activity == null || activity.isDestroyed() ||
                activity.isFinishing() || SystemClock.elapsedRealtime() >= permissionDeadline) {
            clearPermissionRequest();
            return false;
        }
        return true;
    }

    public static synchronized int permissionState() {
        Activity activity = PhantomActivity.activity();
        if (activity == null || activity.isDestroyed() || activity.isFinishing()) {
            clearPermissionRequest();
            return 0;
        }
        if (activity.checkSelfPermission(permission()) == PackageManager.PERMISSION_GRANTED) {
            clearPermissionRequest();
            return 1;
        }
        return pendingFor(activity) ? 2 : 0;
    }

    public static synchronized boolean requestPermission() {
        final Activity activity = PhantomActivity.activity();
        if (activity == null || activity.isDestroyed() || activity.isFinishing()) return false;
        if (permissionState() == 1 || pendingFor(activity)) return true;
        // Only explicit Find Music invokes this method. A request cancelled
        // in Qt may still have a live Android dialog; attach to that request
        // until it completes/expires, never start overlapping dialogs.
        final int request = nextRequest++;
        if (nextRequest >= 0x6000) nextRequest = 0x5000;
        pendingRequest = request;
        permissionOwner = new WeakReference<>(activity);
        permissionDeadline = SystemClock.elapsedRealtime() + REQUEST_LIMIT_MS;
        activity.runOnUiThread(() -> {
            synchronized (MusicDiscovery.class) {
                if (pendingRequest != request || !pendingFor(activity) ||
                        PhantomActivity.activity() != activity) return;
                try {
                    activity.requestPermissions(new String[]{permission()}, request);
                } catch (RuntimeException e) {
                    clearPermissionRequest();
                }
            }
        });
        return true;
    }

    static synchronized void permissionResult(Activity activity, int requestCode) {
        // Late callbacks from an expired, replaced or destroyed Activity can
        // never clear a newer request. The actual OS permission is queried
        // independently for every discovery and every content URI load.
        if (pendingRequest == requestCode && permissionOwner.get() == activity)
            clearPermissionRequest();
    }

    static synchronized void activityDestroyed(Activity activity) {
        if (permissionOwner.get() == activity) clearPermissionRequest();
    }

    private static String[] projection() {
        java.util.ArrayList<String> columns = new java.util.ArrayList<>();
        java.util.Collections.addAll(columns, MediaStore.Audio.Media._ID,
                MediaStore.Audio.Media.DISPLAY_NAME, MediaStore.Audio.Media.TITLE,
                MediaStore.Audio.Media.ARTIST, MediaStore.Audio.Media.ALBUM,
                MediaStore.Audio.Media.DURATION, MediaStore.Audio.Media.SIZE,
                MediaStore.Audio.Media.DATE_MODIFIED, MediaStore.Audio.Media.MIME_TYPE);
        if (Build.VERSION.SDK_INT >= 29) columns.add(MediaStore.MediaColumns.VOLUME_NAME);
        if (Build.VERSION.SDK_INT >= 30) columns.add(MediaStore.MediaColumns.GENERATION_MODIFIED);
        return columns.toArray(new String[0]);
    }

    private static String text(Cursor c, String name) {
        int index = c.getColumnIndex(name);
        if (index < 0 || c.isNull(index)) return "";
        String value = c.getString(index);
        return value == null || MediaStore.UNKNOWN_STRING.equals(value) ? "" : value;
    }

    private static long number(Cursor c, String name) {
        int index = c.getColumnIndex(name);
        return index < 0 || c.isNull(index) ? 0L : c.getLong(index);
    }

    private static Uri rowUri(Cursor c) {
        String volume = Build.VERSION.SDK_INT >= 29 ? text(c, MediaStore.MediaColumns.VOLUME_NAME) : "external";
        if (volume.isEmpty()) volume = "external";
        return ContentUris.withAppendedId(MediaStore.Audio.Media.getContentUri(volume),
                number(c, MediaStore.Audio.Media._ID));
    }

    private static boolean supported(String filename) {
        String name = filename.toLowerCase(java.util.Locale.ROOT);
        for (String suffix : new String[]{".wav",".mp3",".flac",".aac",".m4a",".ogg",".opus",".aif",".aiff"})
            if (name.endsWith(suffix)) return true;
        return false;
    }

    private static JSONObject metadata(Cursor c) throws Exception {
        String display = text(c, MediaStore.Audio.Media.DISPLAY_NAME);
        if (!supported(display)) return null;
        String title = text(c, MediaStore.Audio.Media.TITLE);
        String uri = rowUri(c).toString();
        JSONObject row = new JSONObject();
        row.put("path",uri);
        row.put("sourceUri",uri);
        row.put("sourceIdentity",uri);
        row.put("sourceKind","mediastore");
        row.put("sourceDisplayName", display);
        row.put("name", title.isEmpty() ? display : title);
        row.put("title",title);
        row.put("artist",text(c, MediaStore.Audio.Media.ARTIST));
        row.put("album",text(c, MediaStore.Audio.Media.ALBUM));
        row.put("duration", number(c, MediaStore.Audio.Media.DURATION)/1000.0);
        row.put("indexSignature", "media-"+number(c, MediaStore.Audio.Media.SIZE)+"-"+
                number(c, MediaStore.Audio.Media.DATE_MODIFIED)+"-"+
                (Build.VERSION.SDK_INT >= 30 ? number(c, MediaStore.MediaColumns.GENERATION_MODIFIED) : 0));
        row.put("exists",true);
        row.put("status","Unanalyzed");
        return row;
    }

    // Called once on the serial index worker. Return an actionable message on failure.
    public static String beginScan() {
        endScan();
        Activity activity = PhantomActivity.activity();
        if (activity == null || permissionState() != 1) return "Music access not granted.";
        CancellationSignal signal = new CancellationSignal();
        cancellation = signal;
        try {
            String selection = MediaStore.Audio.Media.IS_MUSIC+"!=0";
            if (Build.VERSION.SDK_INT >= 29) selection += " AND "+MediaStore.MediaColumns.IS_PENDING+"=0";
            if (Build.VERSION.SDK_INT >= 30) selection += " AND "+MediaStore.MediaColumns.IS_TRASHED+"=0";
            cursor = activity.getContentResolver().query(MediaStore.Audio.Media.EXTERNAL_CONTENT_URI,
                    projection(), selection, null, MediaStore.Audio.Media._ID+" ASC", signal);
            return cursor == null ? "Android music storage is unavailable." : "";
        } catch (SecurityException e) {
            endScan();
            return "Music access denied or revoked.";
        } catch (RuntimeException e) {
            endScan();
            return "Unable to read Android music storage.";
        }
    }

    public static String nextBatch(int requested) {
        JSONArray rows = new JSONArray();
        JSONObject result = new JSONObject();
        try {
            if (cursor == null || permissionState() != 1 || cancellation == null || cancellation.isCanceled())
                throw new IllegalStateException("Music access or scan unavailable.");
            int count = Math.max(1, Math.min(128, requested));
            boolean done = false;
            for (int i=0; i<count; ++i) {
                if (cancellation.isCanceled()) throw new IllegalStateException("Scan cancelled.");
                if (!cursor.moveToNext()) { done=true; break; }
                JSONObject row=metadata(cursor);
                if (row != null) rows.put(row);
            }
            result.put("rows", rows);
            result.put("done",done);
            return result.toString();
        } catch (Exception e) {
            return "{\"error\":\"Android music access interrupted; existing tracks retained.\"}";
        }
    }

    public static void cancelScan() {
        CancellationSignal signal = cancellation;
        if (signal != null) signal.cancel();
    }

    public static void endScan() {
        if (cursor != null) {
            try { cursor.close(); } catch (RuntimeException ignored) {}
            cursor=null;
        }
        cancellation=null;
    }

    /** Resolve known MediaStore and document-provider aliases without granting access. */
    public static String canonicalUri(String input) {
        Activity activity=PhantomActivity.activity();
        if (activity==null || input==null) return input == null ? "" : input;
        Uri uri=Uri.parse(input);
        try {
            if (Build.VERSION.SDK_INT >= 29 && DocumentsContract.isDocumentUri(activity,uri)) {
                Uri media=MediaStore.getMediaUri(activity,uri);
                if (media != null) uri=media;
            }
            if (!"media".equals(uri.getAuthority()) || !uri.getPathSegments().contains("audio"))
                return input;
            String[] columns=Build.VERSION.SDK_INT >= 29
                    ? new String[]{MediaStore.Audio.Media._ID, MediaStore.MediaColumns.VOLUME_NAME}
                    : new String[]{MediaStore.Audio.Media._ID};
            try (Cursor c=activity.getContentResolver().query(uri,columns,null,null,null)) {
                if (c != null && c.moveToFirst()) return rowUri(c).toString();
            }
        } catch (RuntimeException ignored) {}
        return input;
    }

    /** Recheck a single discovered file at load time to detect removal or modification. */
    public static String trackInfo(String input) {
        Activity activity=PhantomActivity.activity();
        if (activity==null || permissionState()!=1 || input==null) return "";
        Uri uri=Uri.parse(input);
        if (!"media".equals(uri.getAuthority()) || !uri.getPathSegments().contains("audio")) return "";
        try (Cursor c=activity.getContentResolver().query(uri,projection(),null,null,null)) {
            if (c==null || !c.moveToFirst()) return "";
            JSONObject row=metadata(c);
            return row==null ? "" : row.toString();
        } catch (Exception ignored) {}
        return "";
    }
}
