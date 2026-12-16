// SPDX-License-Identifier: GPL-3.0-or-later
package org.dutyfree2000.installer;

import io.shimmy.installer.ShimmyApkZipBuilder;
import java.io.*;

public final class Assemble {
    public static void main(String[] args) throws IOException {
        ShimmyApkZipBuilder apk = new ShimmyApkZipBuilder();
        try (InputStream base = new FileInputStream(args[0])) {
            apk.importTemplateApk(base);
        }
        for (int i = 2; i < args.length; i++) apk.addFile(args[i], new File(args[i]), true);
        apk.writeTo(new File(args[1]));
    }
}
