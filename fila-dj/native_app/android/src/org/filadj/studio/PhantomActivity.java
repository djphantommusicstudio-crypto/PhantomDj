package org.filadj.studio;

import android.app.Activity;
import android.os.Bundle;
import java.lang.ref.WeakReference;
import org.qtproject.qt.android.bindings.QtActivity;

/** Qt's public Activity extension point; bridge code never relies on package-private QtNative. */
public final class PhantomActivity extends QtActivity {
    private static volatile WeakReference<PhantomActivity> current = new WeakReference<>(null);

    public static Activity activity() {
        return current.get();
    }

    @Override public void onCreate(Bundle savedInstanceState) {
        current = new WeakReference<>(this);
        super.onCreate(savedInstanceState);
    }

    @Override public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] results) {
        super.onRequestPermissionsResult(requestCode, permissions, results);
        MusicDiscovery.permissionResult(this, requestCode);
    }

    @Override protected void onDestroy() {
        MusicDiscovery.activityDestroyed(this);
        if (current.get() == this) current = new WeakReference<>(null);
        super.onDestroy();
    }
}
