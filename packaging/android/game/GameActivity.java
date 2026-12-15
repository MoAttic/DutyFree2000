// SPDX-License-Identifier: GPL-3.0-or-later
package org.dutyfree2000;

import android.app.NativeActivity;
import android.content.Intent;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.system.*;
import android.util.Log;
import java.io.*;
import java.nio.file.*;

public final class GameActivity extends NativeActivity {
    @Override public void onCreate(Bundle state) {
        captureLog();
        startService(new Intent(this, CrashWatch.class));
        super.onCreate(state);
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
