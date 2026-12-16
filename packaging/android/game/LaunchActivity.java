// SPDX-License-Identifier: GPL-3.0-or-later
package org.dutyfree2000;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.os.Bundle;
import android.widget.*;
import io.shimmy.installer.ShimmyCrash;
import java.io.*;
import java.nio.file.*;
import java.util.concurrent.Executors;
import java.util.concurrent.ExecutorService;
import org.dutyfree2000.ui.Screen;

public final class LaunchActivity extends Activity {
    private static final ExecutorService worker = Executors.newSingleThreadExecutor();

    static ShimmyCrash.Info crashInfo(Context context) {
        String version = "0.1.0-unstable";
        try {
            String v = context.getPackageManager().getPackageInfo(context.getPackageName(), 0).versionName;
            if (v != null && !v.isEmpty()) version = v;
        } catch (PackageManager.NameNotFoundException ignored) {}
        return new ShimmyCrash.Info(
            "dutyfree2000", "DutyFree2000", version, 0x2563EB,
            "https://github.com/MoAttic/DutyFree2000/issues/new", false);
    }

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        ShimmyCrash.Info info = crashInfo(this);
        ShimmyCrash.install(this, info);
        if (ShimmyCrash.showPendingIfAny(this, info)) {
            finish();
            return;
        }
        Screen screen = new Screen(this);
        TextView status = screen.text("Preparing DutyFree2000", 22);
        ProgressBar bar = screen.progress();
        worker.execute(() -> {
            try {
                unpack(bar);
                runOnUiThread(() -> launch(GameActivity.class));
            } catch (IOException error) {
                runOnUiThread(() -> status.setText("Cannot prepare game. " + error.getMessage()));
            }
        });
    }

    private void launch(Class<?> activity) {
        if (isFinishing() || isDestroyed()) return;
        startActivity(new Intent(this, activity).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        finish();
    }

    private void unpack(ProgressBar bar) throws IOException {
        File dir = new File(getFilesDir(), "edition");
        Files.createDirectories(dir.toPath());
        File ready = new File(dir, ".ready");
        String revision = getPackageCodePath();
        if (ready.isFile() && revision.equals(new String(Files.readAllBytes(ready.toPath()), "UTF-8"))) return;
        Files.deleteIfExists(ready.toPath());
        File[] old = dir.listFiles();
        if (old != null) for (File file : old) if (file.isFile()) Files.delete(file.toPath());
        byte[] buffer = new byte[256 * 1024];
        for (String name : getAssets().list("edition")) {
            try (InputStream in = getAssets().open("edition/" + name);
                 FileOutputStream out = new FileOutputStream(new File(dir, name))) {
                long size = in.available(), copied = 0;
                int last = -1;
                for (int n; (n = in.read(buffer)) != -1;) {
                    out.write(buffer, 0, n);
                    copied += n;
                    int percent = (int)(100 * copied / size);
                    if (last != percent) runOnUiThread(() -> bar.setProgress(percent));
                    last = percent;
                }
                if (copied != size) throw new IOException("Incomplete game assets. Rebuild the APK.");
            }
        }
        if (!new File(dir, "disc.bin").isFile()) throw new IOException("Missing disc. Rebuild the APK.");
        Files.write(ready.toPath(), revision.getBytes("UTF-8"));
    }
}
