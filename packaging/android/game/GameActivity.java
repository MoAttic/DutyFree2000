// SPDX-License-Identifier: GPL-3.0-or-later
package org.dutyfree2000;

import android.app.NativeActivity;
import android.graphics.Color;
import android.graphics.drawable.ColorDrawable;
import android.os.Build;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.system.*;
import android.util.Log;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import io.shimmy.installer.ShimmyCrash;
import java.io.*;
import java.nio.file.*;

public final class GameActivity extends NativeActivity {
    @Override public void onCreate(Bundle state) {
        captureLog();
        ShimmyCrash.install(this, LaunchActivity.crashInfo(this));
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        getWindow().setBackgroundDrawable(new ColorDrawable(Color.BLACK));
        applyFullscreen();
    }

    @Override public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) applyFullscreen();
    }

    @SuppressWarnings("deprecation")
    private void applyFullscreen() {
        View decor = getWindow().getDecorView();
        if (decor == null) return;
        if (Build.VERSION.SDK_INT >= 30) {
            WindowInsetsController controller = decor.getWindowInsetsController();
            if (controller != null) {
                controller.hide(WindowInsets.Type.statusBars() | WindowInsets.Type.navigationBars());
                controller.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            }
        } else {
            decor.setSystemUiVisibility(
                View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                | View.SYSTEM_UI_FLAG_FULLSCREEN
                | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
        }
    }
    private static boolean capturing;

    private void captureLog() {
        if (capturing) return;
        File dir = getFilesDir();
        try {
            ParcelFileDescriptor[] pipe = ParcelFileDescriptor.createPipe();
            try (ParcelFileDescriptor writer = pipe[1]) {
                Os.dup2(writer.getFileDescriptor(), 2);
            }
            capturing = true;
            new Thread(() -> {
                File log = new File(dir, "runtime.log");
                File previous = new File(dir, "previous.log");
                try (InputStream in = new ParcelFileDescriptor.AutoCloseInputStream(pipe[0])) {
                    Files.deleteIfExists(previous.toPath());
                    byte[] buffer = new byte[4096];
                    for (;;) {
                        try (FileOutputStream out = new FileOutputStream(log)) {
                            int length = 0;
                            while (length < 16384) {
                                int count = in.read(buffer);
                                if (count < 0) return;
                                out.write(buffer, 0, count);
                                length += count;
                            }
                        }
                        Files.move(log.toPath(), previous.toPath(), StandardCopyOption.ATOMIC_MOVE);
                    }
                } catch (IOException error) {
                    Log.e("DutyFree2000", "Cannot save runtime log", error);
                }
            }, "Runtime log").start();
        } catch (IOException | ErrnoException error) {
            Log.e("DutyFree2000", "Cannot capture runtime log", error);
        }
    }
}
