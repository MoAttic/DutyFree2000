// SPDX-License-Identifier: GPL-3.0-or-later
package org.dutyfree2000.installer;

import android.content.pm.PackageManager;
import android.graphics.Bitmap;
import io.shimmy.installer.ShimmyAndroidConfig;
import io.shimmy.installer.ShimmyInstallerActivity;
import io.shimmy.installer.ShimmyNativeExtractor;
import java.io.ByteArrayOutputStream;
import java.io.IOException;

public final class SetupActivity extends ShimmyInstallerActivity {
    @Override protected ShimmyAndroidConfig createShimmyConfig() {
        try {
            return new ShimmyAndroidConfig.Builder()
                .gameId("dutyfree2000").title("DutyFree2000")
                .installerPackageId(getPackageName()).gamePackageId("org.dutyfree2000")
                .targetVersion(getPackageManager().getPackageInfo(getPackageName(), 0).versionName)
                .mediaLabel("TimeSplitters disc image").mediaExtensions("iso", "bin", "chd")
                .logoAsset("dutyfree2000-title.png").templateApkAsset("game-template.apk")
                .extractor(new ShimmyNativeExtractor("dfinstaller")).build();
        } catch (PackageManager.NameNotFoundException e) {
            throw new IllegalStateException("Missing installer metadata. Reinstall setup.", e);
        }
    }

    private static byte[] icon(int[] pixels) throws IOException {
        if (pixels == null) return null;
        Bitmap source = Bitmap.createBitmap(pixels, 2, pixels[0], pixels[0], pixels[1], Bitmap.Config.ARGB_8888);
        Bitmap image = Bitmap.createScaledBitmap(source, 192, 192, true);
        ByteArrayOutputStream png = new ByteArrayOutputStream();
        if (!image.compress(Bitmap.CompressFormat.PNG, 100, png)) throw new IOException("Cannot encode game icon");
        return png.toByteArray();
    }
}
