// SPDX-License-Identifier: GPL-3.0-or-later
package org.dutyfree2000;

import android.app.Service;
import android.content.Intent;
import android.os.*;
import java.io.File;

// A separate process survives a fatal signal. Android can deny a background
// activity start, so only the displayed activity consumes the marker.
public final class CrashWatch extends Service {
    private FileObserver observer;

    @Override public void onCreate() {
        super.onCreate();
        observer = new FileObserver(getFilesDir().getPath(), FileObserver.CLOSE_WRITE) {
            @Override public void onEvent(int event, String path) {
                if ("crash.pending".equals(path)) showPending();
            }
        };
        observer.startWatching();
        showPending();
    }

    private void showPending() {
        if (new File(getFilesDir(), "crash.pending").length() > 0)
            startActivity(new Intent(this, CrashActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
    }

    @Override public IBinder onBind(Intent intent) { return null; }
    @Override public int onStartCommand(Intent intent, int flags, int id) { return START_NOT_STICKY; }
    @Override public void onDestroy() {
        observer.stopWatching();
        super.onDestroy();
    }
}
