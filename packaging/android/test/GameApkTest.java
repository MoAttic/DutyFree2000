// SPDX-License-Identifier: GPL-3.0-or-later
package org.dutyfree2000.installer;

import io.shimmy.installer.*;
import java.io.*;
import java.nio.*;
import java.nio.file.*;
import java.security.*;
import java.util.*;
import java.util.zip.*;
import static java.nio.ByteOrder.LITTLE_ENDIAN;

public final class GameApkTest {
    private static byte[] read(ByteBuffer data) {
        byte[] bytes = new byte[data.getInt()];
        data.get(bytes);
        return bytes;
    }

    private static ByteBuffer field(ByteBuffer data) {
        return ByteBuffer.wrap(read(data)).order(LITTLE_ENDIAN);
    }

    private static void verify(byte[] apk, PublicKey publicKey) throws Exception {
        ByteBuffer zip = ByteBuffer.wrap(apk).order(LITTLE_ENDIAN);
        int directory = zip.getInt(apk.length - 6);
        int start = directory - (int)zip.getLong(directory - 24) - 8;
        assert new String(apk, directory - 16, 16, "US-ASCII").equals("APK Sig Block 42");
        assert zip.getLong(start) == directory - start - 8;
        assert zip.getInt(start + 16) == 0x7109871a;
        zip.position(start + 20);
        ByteBuffer signer = field(field(zip));
        byte[] signed = read(signer);
        ByteBuffer signature = field(field(signer));
        assert signature.getInt() == 0x0103;
        Signature rsa = Signature.getInstance("SHA256withRSA");
        rsa.initVerify(publicKey);
        rsa.update(signed);
        assert rsa.verify(read(signature));
        assert Arrays.equals(read(signer), publicKey.getEncoded());

        ByteBuffer digest = field(field(ByteBuffer.wrap(signed).order(LITTLE_ENDIAN)));
        assert digest.getInt() == 0x0103;
        ByteArrayOutputStream hashes = new ByteArrayOutputStream();
        byte[] end = Arrays.copyOfRange(apk, apk.length - 22, apk.length);
        ByteBuffer.wrap(end).order(LITTLE_ENDIAN).putInt(16, start);
        for (byte[] region : new byte[][]{Arrays.copyOf(apk, start),
                Arrays.copyOfRange(apk, directory, apk.length - 22), end}) {
            for (int offset = 0; offset < region.length; offset += 1048576) {
                int length = Math.min(1048576, region.length - offset);
                MessageDigest sha = MessageDigest.getInstance("SHA-256");
                sha.update(ByteBuffer.allocate(5).order(LITTLE_ENDIAN).put((byte)0xa5).putInt(length).array());
                sha.update(region, offset, length);
                hashes.write(sha.digest());
            }
        }
        MessageDigest sha = MessageDigest.getInstance("SHA-256");
        sha.update(ByteBuffer.allocate(5).order(LITTLE_ENDIAN).put((byte)0x5a).putInt(hashes.size()/32).array());
        assert Arrays.equals(read(digest), sha.digest(hashes.toByteArray()));

        int entries = 0;
        for (int pos = 0; pos < start;) {
            assert zip.getInt(pos) == 0x04034b50;
            int length = Short.toUnsignedInt(zip.getShort(pos + 26));
            String name = new String(apk, pos + 30, length, "UTF-8");
            int data = pos + 30 + length + Short.toUnsignedInt(zip.getShort(pos + 28));
            if (zip.getShort(pos + 8) == 0) assert data % (name.endsWith(".so") ? 16384 : 4) == 0 : name;
            pos = data + zip.getInt(pos + 18);
            entries++;
        }
        assert entries >= 4;
    }

    public static void main(String[] args) throws Exception {
        ShimmyLocalSigningKey key = ShimmyLocalSigningKey.generate("Test");
        File stage = new File("edition");
        Files.createDirectories(stage.toPath());
        byte[] disc = new byte[2100001];
        new Random(42).nextBytes(disc);
        Files.write(new File(stage, "disc.bin").toPath(), disc);
        Files.write(new File(stage, "version.json").toPath(), "{}".getBytes("UTF-8"));
        CRC32 crc = new CRC32();
        crc.update(disc);
        File template = new File("template.apk");
        if (args.length == 0) {
            ShimmyApkZipBuilder base = new ShimmyApkZipBuilder();
            for (String name : new String[]{"AndroidManifest.xml", "resources.arsc", "res/drawable/icon.png",
                    "lib/arm64-v8a/libdutyfree2000.so", "classes.dex"})
                base.addStoredEntry(name, disc, 4);
            base.writeTo(template);
        } else template = new File(args[0]);
        File apk = new File("game.apk");
        File unsigned = new File("unsigned.apk");
        ShimmyApkZipBuilder builder = new ShimmyApkZipBuilder();
        try (InputStream in = new FileInputStream(template)) {
            builder.importTemplateApk(in);
        }
        builder.addDirectory("assets/edition", stage, true);
        builder.writeTo(unsigned);
        ShimmyApkV2Signer.sign(unsigned, apk, key);
        verify(Files.readAllBytes(apk.toPath()), key.getCertificate().getPublicKey());
        try (ZipFile zip = new ZipFile(apk)) {
            assert zip.getEntry("assets/edition/disc.bin").getCrc() == crc.getValue();
            try (ZipFile original = new ZipFile(template)) {
                assert zip.getEntry("res/drawable/icon.png").getSize() ==
                    original.getEntry("res/drawable/icon.png").getSize();
            }
        }
    }
}
