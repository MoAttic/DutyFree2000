// SPDX-License-Identifier: GPL-3.0-or-later
package org.dutyfree2000;

import java.io.*;
import java.nio.file.*;

public final class CrashReportTest {
    public static void main(String[] args) throws IOException {
        File marker = new File("crash.pending").getAbsoluteFile();
        Files.write(marker.toPath(), "Signal: SIGSEGV".getBytes("UTF-8"));
        Files.write(Paths.get("runtime.log"), new byte[20000]);
        Files.write(Paths.get("runtime.log"), "last line".getBytes("UTF-8"), StandardOpenOption.APPEND);
        String text = CrashReport.format(marker, "Android arm64-v8a");
        assert text.startsWith("Signal: SIGSEGV\nTime: ");
        assert text.contains("Device: Android arm64-v8a");
        assert text.endsWith("last line") && text.length() < 17000;
    }
}
