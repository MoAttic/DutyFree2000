// SPDX-License-Identifier: GPL-3.0-or-later
package org.dutyfree2000;

import android.app.Activity;
import android.content.*;
import android.net.Uri;
import android.os.*;
import android.widget.Toast;
import java.io.*;
import java.nio.file.*;
import org.dutyfree2000.ui.Screen;

public final class CrashActivity extends Activity {
    private String report;

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        File marker = new File(getFilesDir(), "crash.pending");
        File saved = new File(getFilesDir(), "crash.report");
        try {
            if (marker.length() > 0) {
                report = CrashReport.format(marker, Build.MANUFACTURER + " " + Build.MODEL
                    + "  Android " + Build.VERSION.RELEASE + "  " + Build.SUPPORTED_ABIS[0]);
                Files.write(saved.toPath(), report.getBytes("UTF-8"));
                Files.delete(marker.toPath());
            } else {
                report = new String(Files.readAllBytes(saved.toPath()), "UTF-8");
            }
        } catch (IOException error) {
            report = "Cannot read the crash report. " + error.getMessage();
        }
        Screen screen = new Screen(this);
        screen.text("DutyFree2000 stopped", 26);
        screen.button("Copy", v -> {
            getSystemService(ClipboardManager.class).setPrimaryClip(ClipData.newPlainText("DutyFree2000", report));
            Toast.makeText(this, "Report copied", Toast.LENGTH_SHORT).show();
        });
        screen.button("Share crash report", v -> startActivity(Intent.createChooser(
            new Intent(Intent.ACTION_SEND).setType("text/plain").putExtra(Intent.EXTRA_TEXT, report), "Share crash report")));
        screen.button("Open GitHub Issue", v -> {
            try {
                startActivity(new Intent(Intent.ACTION_VIEW,
                    Uri.parse("https://github.com/MoAttic/DutyFree2000/issues/new")));
            } catch (ActivityNotFoundException error) {
                Toast.makeText(this, "Install a browser to open GitHub.", Toast.LENGTH_LONG).show();
            }
        });
        screen.button("Close", v -> finishAndRemoveTask());
        screen.text(report, 16).setTextIsSelectable(true);
    }
}
