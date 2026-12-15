// SPDX-License-Identifier: GPL-3.0-or-later
package org.dutyfree2000.installer;

import java.io.*;
import java.nio.file.*;
import java.util.*;
import java.util.zip.*;

// Host packaging uses the same storage and alignment rules as the device.
public final class Assemble {
    public static void main(String[] args) throws Exception {
        GameApk.Progress quiet = (step, bytes, total) -> {};
        try (ZipFile base = new ZipFile(args[0]);
             FileOutputStream file = new FileOutputStream(args[1]);
             ZipOutputStream zip = new ZipOutputStream(file)) {
            for (ZipEntry e : Collections.list(base.entries())) {
                try (InputStream in = base.getInputStream(e)) {
                    GameApk.add(file, zip, e.getName(), in, e.getSize(), e.getCrc(), quiet);
                }
            }
            for (int i = 2; i < args.length; i++) {
                byte[] data = Files.readAllBytes(Paths.get(args[i]));
                CRC32 crc = new CRC32();
                crc.update(data);
                GameApk.add(file, zip, args[i], new ByteArrayInputStream(data), data.length, crc.getValue(), quiet);
            }
        }
    }
}
