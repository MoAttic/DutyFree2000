// SPDX-License-Identifier: GPL-3.0-or-later
package org.dutyfree2000.installer;

import android.app.Activity;
import android.content.*;
import android.content.pm.PackageManager;
import android.content.res.AssetFileDescriptor;
import android.graphics.*;
import android.net.Uri;
import android.os.Bundle;
import android.provider.Settings;
import android.security.keystore.*;
import android.view.*;
import android.widget.*;
import java.io.*;
import java.nio.file.*;
import java.security.*;
import java.util.concurrent.*;
import org.dutyfree2000.ui.Screen;
import static org.dutyfree2000.installer.ApkFileProvider.*;

public final class SetupActivity extends Activity {
    static { System.loadLibrary("dfinstaller"); }
    private static final ExecutorService worker = Executors.newSingleThreadExecutor();
    private native int[] extract(String directory) throws IOException;
    private Button choose, install;
    private ProgressBar bar;
    private TextView status, log;
    private ScrollView history;
    private String lastStep = "";
    private int lastPercent = -1;

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        Screen screen = new Screen(this);
        ImageView title = new ImageView(this);
        try (InputStream asset = getAssets().open("dutyfree2000-title.png")) {
            title.setImageBitmap(BitmapFactory.decodeStream(asset));
        } catch (IOException error) {
            throw new IllegalStateException(error);
        }
        title.setAdjustViewBounds(true);
        title.setContentDescription("DutyFree2000");
        screen.addView(title);
        showVersions(screen);
        choose = screen.button("Choose Disc Image", v ->
            startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT)
                .addCategory(Intent.CATEGORY_OPENABLE).setType("*/*")
                .putExtra(Intent.EXTRA_MIME_TYPES, new String[]{
                    "application/octet-stream", "application/x-iso9660-image", "application/x-cd-image",
                    "application/x-raw-disk-image", "application/x-chd", "application/x-mame-chd",
                    "application/x-compressed-hunks-of-data", "application/x-binary"}), 1));
        status = screen.text("Select a TimeSplitters disc image (.iso, .bin or .chd) to install.", 18);
        bar = screen.progress();
        install = screen.button("Install DutyFree2000", v -> prompt());
        install.setEnabled(new File(getFilesDir(), NAME).isFile());
        history = new ScrollView(this);
        log = new TextView(this);
        log.setTextIsSelectable(true);
        history.addView(log);
        screen.addView(history, -1, Math.round(200 * getResources().getDisplayMetrics().density));
    }

    private void showVersions(Screen screen) {
        PackageManager packages = getPackageManager();
        try {
            String detected = packages.getPackageInfo("org.dutyfree2000", 0).versionName;
            String incoming = packages.getPackageInfo(getPackageName(), 0).versionName;
            TextView line = screen.text("Detected " + GameApk.versionLabel(detected) +
                                        ", installing " + GameApk.versionLabel(incoming), 16);
            line.setMaxLines(1);
            line.setAutoSizeTextTypeUniformWithConfiguration(10, 16, 1, android.util.TypedValue.COMPLEX_UNIT_SP);
            int order = GameApk.compareVersions(incoming, detected);
            if (order > 0) line.setTextColor(Color.rgb(20, 112, 48));
            if (order < 0) line.setTextColor(Color.rgb(180, 32, 32));
        } catch (PackageManager.NameNotFoundException | SecurityException ignored) {
            // No visible game package. Leave the setup screen unchanged.
        }
    }

    private void prompt() {
        try {
            if (!getPackageManager().canRequestPackageInstalls()) {
                status.setText("Allow installation from DutyFree2000Installer.");
                startActivityForResult(new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
                    Uri.parse("package:" + getPackageName())), 2);
                return;
            }
            startActivity(new Intent(Intent.ACTION_VIEW).setDataAndType(URI, MIME)
                .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION));
        } catch (ActivityNotFoundException | SecurityException error) {
            status.setText("Android blocked installation. Review app installation settings.");
        }
    }

    @Override protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request == 2) {
            if (getPackageManager().canRequestPackageInstalls()) prompt();
        } else if (request == 1 && result == RESULT_OK && data != null && data.getData() != null) {
            choose.setEnabled(false);
            install.setEnabled(false);
            log.setText("");
            worker.execute(() -> prepare(data.getData()));
        }
    }

    private void progress(String step, long bytes, long total) {
        int percent = total > 0 ? (int)(100 * bytes / total) : -1;
        boolean changed = !step.equals(lastStep);
        if (!changed && percent == lastPercent) return;
        lastStep = step;
        lastPercent = percent;
        runOnUiThread(() -> {
            bar.setIndeterminate(percent < 0);
            if (percent >= 0) bar.setProgress(percent);
            status.setText(step + (percent < 0 ? "" : " " + percent + "%"));
            if (changed) {
                log.append(step + "\n");
                history.post(() -> history.fullScroll(View.FOCUS_DOWN));
            }
        });
    }

    private static KeyStore.PrivateKeyEntry signingKey() throws Exception {
        String alias = "DutyFree2000";
        KeyStore store = KeyStore.getInstance("AndroidKeyStore");
        store.load(null);
        if (!store.containsAlias(alias)) {
            KeyPairGenerator generator = KeyPairGenerator.getInstance("RSA", "AndroidKeyStore");
            generator.initialize(new KeyGenParameterSpec.Builder(alias, KeyProperties.PURPOSE_SIGN)
                .setKeySize(2048).setDigests(KeyProperties.DIGEST_SHA256)
                .setSignaturePaddings(KeyProperties.SIGNATURE_PADDING_RSA_PKCS1).build());
            generator.generateKeyPair();
        }
        return (KeyStore.PrivateKeyEntry)store.getEntry(alias, null);
    }

    private static byte[] icon(int[] pixels) throws IOException {
        if (pixels == null) return null;
        Bitmap source = Bitmap.createBitmap(pixels, 2, pixels[0], pixels[0], pixels[1], Bitmap.Config.ARGB_8888);
        Bitmap image = Bitmap.createScaledBitmap(source, 192, 192, true);
        ByteArrayOutputStream png = new ByteArrayOutputStream();
        if (!image.compress(Bitmap.CompressFormat.PNG, 100, png)) throw new IOException("Cannot encode game icon");
        return png.toByteArray();
    }

    private void prepare(Uri uri) {
        File stage = new File(getCacheDir(), "edition");
        File partial = new File(getFilesDir(), "game.part");
        File result = new File(getFilesDir(), NAME);
        try {
            clear(stage);
            Files.createDirectory(stage.toPath());
            progress("Copy", 0, -1);
            try (AssetFileDescriptor source = getContentResolver().openAssetFileDescriptor(uri, "r")) {
                if (source == null) throw new IOException("Cannot open image. Choose the disc again.");
                try (InputStream in = source.createInputStream();
                     OutputStream out = new FileOutputStream(new File(stage, "disc.input"))) {
                    GameApk.copy(in, out, "Copy", source.getLength(), this::progress);
                }
            }
            progress("Verify SHA-256", 0, -1);
            byte[] image = icon(extract(stage.getPath()));
            clear(new File(stage, "PAK"));
            progress("Build & Sign Game APK", 0, -1);
            KeyStore.PrivateKeyEntry key = signingKey();
            try (InputStream template = getAssets().open("game-template.apk")) {
                GameApk.build(template, stage, image, partial,
                              key.getPrivateKey(), key.getCertificate(), this::progress);
            }
            Files.move(partial.toPath(), result.toPath(), StandardCopyOption.ATOMIC_MOVE);
            progress("Game APK ready", 1, 1);
            runOnUiThread(() -> { if (!isFinishing() && !isDestroyed()) prompt(); });
        } catch (Exception error) {
            progress("Setup failed. " + error.getMessage(), 0, 1);
        } finally {
            try {
                clear(stage);
                Files.deleteIfExists(partial.toPath());
            } catch (IOException error) {
                progress("Cannot clear temporary files. Clear the app cache.", 0, 1);
            }
            runOnUiThread(() -> {
                choose.setEnabled(true);
                install.setEnabled(result.isFile());
            });
        }
    }

    private static void clear(File file) throws IOException {
        File[] children = file.listFiles();
        if (children != null) for (File child : children) clear(child);
        Files.deleteIfExists(file.toPath());
    }
}
