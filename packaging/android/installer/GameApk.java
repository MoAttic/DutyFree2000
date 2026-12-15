// SPDX-License-Identifier: GPL-3.0-or-later
package org.dutyfree2000.installer;

import java.io.*;
import java.nio.ByteBuffer;
import java.security.*;
import java.security.cert.Certificate;
import java.util.Arrays;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import java.util.zip.*;
import static java.nio.ByteOrder.LITTLE_ENDIAN;

final class GameApk {
    private static final Pattern VERSION = Pattern.compile(
        "(0|[1-9][0-9]*)\\.(0|[1-9][0-9]*)\\.(0|[1-9][0-9]*)" +
        "(?:-([A-Za-z0-9-]+(?:\\.[A-Za-z0-9-]+)*))?(?:\\+[A-Za-z0-9-]+(?:\\.[A-Za-z0-9-]+)*)?");

    private static String[] fields(String version) {
        if (version == null || version.length() >= 128) return null;
        Matcher match = VERSION.matcher(version);
        if (!match.matches()) return null;
        String pre = match.group(4);
        String[] parts = (match.group(1) + "." + match.group(2) + "." + match.group(3) +
                          (pre == null ? "" : "." + pre)).split("\\.");
        for (int i = 3; i < parts.length; ++i)
            if (parts[i].matches("0[0-9]+")) return null;
        return parts;
    }

    static int compareVersions(String left, String right) {
        String[] a = fields(left), b = fields(right);
        if (a == null || b == null) return 0;
        for (int i = 0; i < Math.min(a.length, b.length); ++i) {
            if (a[i].equals(b[i])) continue;
            boolean na = a[i].matches("[0-9]+"), nb = b[i].matches("[0-9]+");
            if (na != nb) return na ? -1 : 1;
            if (na && a[i].length() != b[i].length()) return Integer.compare(a[i].length(), b[i].length());
            return a[i].compareTo(b[i]);
        }
        if (a.length == b.length) return 0;
        if (a.length == 3 || b.length == 3) return a.length == 3 ? 1 : -1;
        return Integer.compare(a.length, b.length);
    }

    static String versionLabel(String version) {
        if (version != null && version.matches("nightly(-[0-9]{8})?")) return version;
        return fields(version) == null ? "unknown version" : "v" + version;
    }

    interface Progress { void update(String step, long bytes, long total); }

    static void copy(InputStream in, OutputStream out, String step, long size, Progress progress)
            throws IOException {
        byte[] buffer = new byte[256 * 1024];
        long copied = 0;
        for (int n; (n = in.read(buffer)) != -1;) {
            out.write(buffer, 0, n);
            copied += n;
            progress.update(step, copied, size);
        }
        if (size >= 0 && copied != size) throw new IOException("Incomplete input. Select the full image.");
    }

    static void add(FileOutputStream file, ZipOutputStream zip, String name,
                            InputStream data, long size, long crc, Progress progress) throws IOException {
        ZipEntry entry = new ZipEntry(name);
        entry.setMethod(ZipEntry.STORED);
        entry.setSize(size);
        entry.setCompressedSize(size);
        entry.setCrc(crc);
        int alignment = name.endsWith(".so") ? 16384 : 4;
        long offset = file.getChannel().position() + 30 + name.getBytes("UTF-8").length;
        int padding = (int)(-offset & (alignment - 1));
        if (padding != 0) {
            // A complete extra field needs a tag and a length.
            if (padding < 4) padding += alignment;
            byte[] extra = new byte[padding];
            ByteBuffer.wrap(extra).order(LITTLE_ENDIAN).putShort((short)0xcafe).putShort((short)(padding - 4));
            entry.setExtra(extra);
        }
        zip.putNextEntry(entry);
        copy(data, zip, "Build " + name, size, progress);
        zip.closeEntry();
    }

    static void build(InputStream template, File edition, byte[] icon, File apk,
                      PrivateKey key, Certificate cert, Progress progress) throws Exception {
        try (ZipInputStream base = new ZipInputStream(template);
             FileOutputStream file = new FileOutputStream(apk);
             ZipOutputStream zip = new ZipOutputStream(file)) {
            for (ZipEntry entry; (entry = base.getNextEntry()) != null;) {
                if (icon != null && entry.getName().equals("res/drawable/icon.png")) {
                    CRC32 crc = new CRC32();
                    crc.update(icon);
                    add(file, zip, entry.getName(), new ByteArrayInputStream(icon), icon.length, crc.getValue(), progress);
                } else if (!entry.isDirectory())
                    add(file, zip, entry.getName(), base, entry.getSize(), entry.getCrc(), progress);
            }
            File[] files = edition.listFiles();
            if (files == null) throw new IOException("Cannot read edition. Choose the disc again.");
            Arrays.sort(files);
            for (File source : files) {
                // The runtime reads PAK sectors directly from disc.bin.
                if (!source.isFile()) continue;
                // A CHD expands during extraction. Hash the actual stored bytes.
                CRC32 checksum = new CRC32();
                try (InputStream in = new FileInputStream(source)) {
                    byte[] buffer = new byte[65536];
                    for (int n; (n = in.read(buffer)) != -1;) checksum.update(buffer, 0, n);
                }
                try (InputStream in = new FileInputStream(source)) {
                    add(file, zip, "assets/edition/" + source.getName(), in, source.length(), checksum.getValue(), progress);
                }
            }
        }
        try (RandomAccessFile file = new RandomAccessFile(apk, "rw")) {
            sign(file, key, cert, progress);
        }
    }

    private static byte[] integer(int value) {
        return ByteBuffer.allocate(4).order(LITTLE_ENDIAN).putInt(value).array();
    }

    private static byte[] join(byte[]... values) {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        for (byte[] value : values) out.write(value, 0, value.length);
        return out.toByteArray();
    }

    private static byte[] field(byte[]... values) {
        byte[] bytes = join(values);
        return join(integer(bytes.length), bytes);
    }

    private static void sign(RandomAccessFile file, PrivateKey key, Certificate cert,
                             Progress progress) throws Exception {
        // ZipOutputStream emits a comment-free EOCD. Hash each region separately
        // with the directory offset still pointing to the future signing block.
        long end = file.length() - 22;
        if (end >= Integer.MAX_VALUE) throw new IOException("APK too large. Select a supported disc.");
        byte[] eocd = new byte[22];
        file.seek(end);
        file.readFully(eocd);
        ByteBuffer header = ByteBuffer.wrap(eocd).order(LITTLE_ENDIAN);
        int start = header.getInt(16);
        if (header.getInt(0) != 0x06054b50 || end - start != header.getInt(12))
            throw new IOException("Invalid ZIP directory. Rebuild the game.");
        byte[] directory = new byte[(int)(end - start)];
        file.seek(start);
        file.readFully(directory);
        file.seek(0);
        byte[] buffer = new byte[1 << 20];
        MessageDigest sha = MessageDigest.getInstance("SHA-256");
        ByteArrayOutputStream chunks = new ByteArrayOutputStream();
        for (long limit : new long[]{start, end, end + 22}) {
            while (file.getFilePointer() < limit) {
                int length = (int)Math.min(buffer.length, limit - file.getFilePointer());
                file.readFully(buffer, 0, length);
                sha.update((byte)0xa5);
                sha.update(integer(length));
                sha.update(buffer, 0, length);
                chunks.write(sha.digest());
                progress.update("Sign game APK", file.getFilePointer(), end + 22);
            }
        }
        byte[] digest = sha.digest(join(new byte[]{0x5a}, integer(chunks.size()/32), chunks.toByteArray()));
        byte[] algorithm = integer(0x0103);
        byte[] signed = join(field(field(algorithm, field(digest))), field(field(cert.getEncoded())), field());
        Signature rsa = Signature.getInstance("SHA256withRSA");
        rsa.initSign(key);
        rsa.update(signed);
        byte[] signer = join(field(signed), field(field(algorithm, field(rsa.sign()))),
                             field(cert.getPublicKey().getEncoded()));
        byte[] pair = join(integer(0x7109871a), field(field(signer)));
        int size = pair.length + 32;
        ByteBuffer block = ByteBuffer.allocate(size + 8).order(LITTLE_ENDIAN);
        block.putLong(size).putLong(pair.length).put(pair).putLong(size).put("APK Sig Block 42".getBytes("US-ASCII"));
        header.putInt(16, Math.addExact(start, block.capacity()));
        file.seek(start);
        file.write(block.array());
        file.write(directory);
        file.write(eocd);
        file.getFD().sync();
    }
}
