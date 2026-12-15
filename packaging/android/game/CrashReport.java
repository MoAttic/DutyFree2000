// SPDX-License-Identifier: GPL-3.0-or-later
package org.dutyfree2000;

import java.io.*;
import java.nio.charset.StandardCharsets;
import java.time.Instant;

final class CrashReport {
    static String tail(File source) throws IOException {
        if (!source.exists()) return "";
        try (RandomAccessFile file = new RandomAccessFile(source, "r")) {
            int count = (int)Math.min(16384, file.length());
            byte[] data = new byte[count];
            file.seek(file.length() - count);
            file.readFully(data);
            return new String(data, StandardCharsets.UTF_8);
        }
    }

    static String format(File marker, String device) throws IOException {
        File dir = marker.getParentFile();
        return tail(marker).trim() + "\nTime: " + Instant.ofEpochMilli(marker.lastModified())
            + "\nDevice: " + device + "\n\nRuntime log\n"
            + tail(new File(dir, "previous.log")) + tail(new File(dir, "runtime.log"));
    }
}
