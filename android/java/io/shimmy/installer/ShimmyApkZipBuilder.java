// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import java.io.BufferedOutputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.zip.CRC32;
import java.util.zip.Deflater;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * Pure-Java APK ZIP builder enforcing 16 KiB alignment for native libraries and uncompressed assets.
 */
public final class ShimmyApkZipBuilder {
    public static final int ALIGN_NONE = 1;
    public static final int ALIGN_4 = 4;
    public static final int ALIGN_16K = 16384;

    private static final int METHOD_STORED = 0;
    private static final int METHOD_DEFLATED = 8;

    private static final class EntrySpec {
        final String name;
        final byte[] rawData;
        final boolean stored;
        final int alignment;

        EntrySpec(String name, byte[] rawData, boolean stored, int alignment) {
            this.name = name;
            this.rawData = rawData;
            this.stored = stored;
            this.alignment = alignment;
        }
    }

    private static final class WrittenEntry {
        final String name;
        final byte[] nameBytes;
        final int method;
        final long crc32;
        final int compressedSize;
        final int uncompressedSize;
        final long localHeaderOffset;

        WrittenEntry(String name, byte[] nameBytes, int method, long crc32,
                     int compressedSize, int uncompressedSize, long localHeaderOffset) {
            this.name = name;
            this.nameBytes = nameBytes;
            this.method = method;
            this.crc32 = crc32;
            this.compressedSize = compressedSize;
            this.uncompressedSize = uncompressedSize;
            this.localHeaderOffset = localHeaderOffset;
        }
    }

    private final Map<String, EntrySpec> entries = new LinkedHashMap<>();

    public static boolean isSignatureEntry(String entryName) {
        if (entryName == null) {
            return false;
        }
        String upper = entryName.toUpperCase(Locale.ROOT);
        if (!upper.startsWith("META-INF/")) {
            return false;
        }
        return upper.equals("META-INF/MANIFEST.MF")
            || upper.endsWith(".SF")
            || upper.endsWith(".RSA")
            || upper.endsWith(".DSA")
            || upper.endsWith(".EC");
    }

    public static boolean requires16KAlignment(String entryName, boolean stored) {
        if (entryName == null) {
            return false;
        }
        String lower = entryName.toLowerCase(Locale.ROOT);
        if (lower.startsWith("lib/") && lower.endsWith(".so")) {
            return true;
        }
        if (stored && (lower.startsWith("assets/") || lower.equals("resources.arsc"))) {
            return true;
        }
        return false;
    }

    public ShimmyApkZipBuilder addStoredEntry(String name, byte[] data, int alignment) {
        validateName(name);
        int effAlign = Math.max(alignment, requires16KAlignment(name, true) ? ALIGN_16K : ALIGN_4);
        entries.put(name, new EntrySpec(name, data == null ? new byte[0] : data, true, effAlign));
        return this;
    }

    public ShimmyApkZipBuilder addDeflatedEntry(String name, byte[] data) {
        validateName(name);
        if (name.toLowerCase(Locale.ROOT).startsWith("lib/") && name.toLowerCase(Locale.ROOT).endsWith(".so")) {
            return addStoredEntry(name, data, ALIGN_16K);
        }
        entries.put(name, new EntrySpec(name, data == null ? new byte[0] : data, false, ALIGN_NONE));
        return this;
    }

    public ShimmyApkZipBuilder addFile(String entryName, File file, boolean stored) throws IOException {
        byte[] data = readAllBytes(file);
        if (stored || (entryName.toLowerCase(Locale.ROOT).startsWith("lib/")
                       && entryName.toLowerCase(Locale.ROOT).endsWith(".so"))) {
            return addStoredEntry(entryName, data, requires16KAlignment(entryName, true) ? ALIGN_16K : ALIGN_4);
        }
        return addDeflatedEntry(entryName, data);
    }

    public ShimmyApkZipBuilder addDirectory(String entryPrefix, File dir, boolean stored) throws IOException {
        if (dir == null || !dir.isDirectory()) {
            return this;
        }
        String cleanPrefix = entryPrefix == null ? "" : entryPrefix.replace('\\', '/');
        while (cleanPrefix.startsWith("/")) {
            cleanPrefix = cleanPrefix.substring(1);
        }
        while (cleanPrefix.endsWith("/")) {
            cleanPrefix = cleanPrefix.substring(0, cleanPrefix.length() - 1);
        }
        addDirectoryRecursive(cleanPrefix, dir, stored);
        return this;
    }

    private void addDirectoryRecursive(String prefix, File dir, boolean stored) throws IOException {
        File[] children = dir.listFiles();
        if (children == null) {
            return;
        }
        java.util.Arrays.sort(children, (a, b) -> a.getName().compareTo(b.getName()));
        for (File child : children) {
            String rel = prefix.isEmpty() ? child.getName() : (prefix + "/" + child.getName());
            if (child.isDirectory()) {
                addDirectoryRecursive(rel, child, stored);
            } else if (child.isFile()) {
                addFile(rel, child, stored);
            }
        }
    }

    public ShimmyApkZipBuilder importTemplateApk(InputStream templateStream) throws IOException {
        if (templateStream == null) {
            throw new IllegalArgumentException("templateStream is required");
        }
        try (ZipInputStream zis = new ZipInputStream(templateStream)) {
            ZipEntry ze;
            while ((ze = zis.getNextEntry()) != null) {
                String name = ze.getName();
                if (ze.isDirectory() || isSignatureEntry(name)) {
                    continue;
                }
                byte[] data = readStream(zis);
                boolean keepStored = ze.getMethod() == ZipEntry.STORED
                    || requires16KAlignment(name, true)
                    || name.equals("resources.arsc");
                if (keepStored) {
                    int align = requires16KAlignment(name, true) ? ALIGN_16K : ALIGN_4;
                    addStoredEntry(name, data, align);
                } else {
                    addDeflatedEntry(name, data);
                }
            }
        }
        return this;
    }

    public void writeTo(File outputApk) throws IOException {
        File parent = outputApk.getParentFile();
        if (parent != null && !parent.exists() && !parent.mkdirs()) {
            throw new IOException("Failed to create output directory: " + parent);
        }
        List<WrittenEntry> written = new ArrayList<>(entries.size());
        long offset = 0L;

        try (OutputStream out = new BufferedOutputStream(new FileOutputStream(outputApk))) {
            for (EntrySpec spec : entries.values()) {
                byte[] nameBytes = spec.name.getBytes(StandardCharsets.UTF_8);
                CRC32 crc = new CRC32();
                crc.update(spec.rawData);
                long crcVal = crc.getValue();

                int method;
                byte[] payload;
                int align;
                if (spec.stored) {
                    method = METHOD_STORED;
                    payload = spec.rawData;
                    align = Math.max(ALIGN_NONE, spec.alignment);
                } else {
                    method = METHOD_DEFLATED;
                    payload = deflateRaw(spec.rawData);
                    align = ALIGN_NONE;
                }

                int padLen = 0;
                if (method == METHOD_STORED && align > 1) {
                    long unalignedDataOffset = offset + 30L + nameBytes.length;
                    padLen = (int) ((align - (unalignedDataOffset % align)) % align);
                }

                long lfhOffset = offset;
                ByteArrayOutputStream lfh = new ByteArrayOutputStream(30 + nameBytes.length + padLen);
                writeLe32(lfh, 0x04034B50);
                writeLe16(lfh, 20);
                writeLe16(lfh, 0);
                writeLe16(lfh, method);
                writeLe16(lfh, 0);
                writeLe16(lfh, 0);
                writeLe32(lfh, (int) crcVal);
                writeLe32(lfh, payload.length);
                writeLe32(lfh, spec.rawData.length);
                writeLe16(lfh, nameBytes.length);
                writeLe16(lfh, padLen);
                lfh.write(nameBytes);
                if (padLen > 0) {
                    lfh.write(new byte[padLen]);
                }

                byte[] lfhBytes = lfh.toByteArray();
                out.write(lfhBytes);
                out.write(payload);
                offset += lfhBytes.length + payload.length;

                written.add(new WrittenEntry(spec.name, nameBytes, method, crcVal,
                                             payload.length, spec.rawData.length, lfhOffset));
            }

            long cdOffset = offset;
            ByteArrayOutputStream cd = new ByteArrayOutputStream();
            for (WrittenEntry we : written) {
                writeLe32(cd, 0x02014B50);
                writeLe16(cd, 20);
                writeLe16(cd, 20);
                writeLe16(cd, 0);
                writeLe16(cd, we.method);
                writeLe16(cd, 0);
                writeLe16(cd, 0);
                writeLe32(cd, (int) we.crc32);
                writeLe32(cd, we.compressedSize);
                writeLe32(cd, we.uncompressedSize);
                writeLe16(cd, we.nameBytes.length);
                writeLe16(cd, 0);
                writeLe16(cd, 0);
                writeLe16(cd, 0);
                writeLe16(cd, 0);
                writeLe32(cd, 0);
                writeLe32(cd, (int) we.localHeaderOffset);
                cd.write(we.nameBytes);
            }
            byte[] cdBytes = cd.toByteArray();
            out.write(cdBytes);

            ByteArrayOutputStream eocd = new ByteArrayOutputStream(22);
            writeLe32(eocd, 0x06054B50);
            writeLe16(eocd, 0);
            writeLe16(eocd, 0);
            writeLe16(eocd, written.size());
            writeLe16(eocd, written.size());
            writeLe32(eocd, cdBytes.length);
            writeLe32(eocd, (int) cdOffset);
            writeLe16(eocd, 0);
            out.write(eocd.toByteArray());
        }
    }

    /**
     * Parses raw ZIP local headers in apkFile and returns the exact byte offset of entryName's data,
     * or -1 if not found.
     */
    public static long findEntryDataOffset(File apkFile, String entryName) throws IOException {
        try (RandomAccessFile raf = new RandomAccessFile(apkFile, "r")) {
            long pos = 0L;
            long len = raf.length();
            byte[] hdr = new byte[30];
            while (pos + 30 <= len) {
                raf.seek(pos);
                raf.readFully(hdr);
                int sig = readLe32(hdr, 0);
                if (sig != 0x04034B50) {
                    break;
                }
                int compSize = readLe32(hdr, 18);
                int nameLen = readLe16(hdr, 26);
                int extraLen = readLe16(hdr, 28);
                byte[] nameBytes = new byte[nameLen];
                raf.readFully(nameBytes);
                String name = new String(nameBytes, StandardCharsets.UTF_8);
                long dataOffset = pos + 30L + nameLen + extraLen;
                if (name.equals(entryName)) {
                    return dataOffset;
                }
                pos = dataOffset + (compSize & 0xFFFFFFFFL);
            }
        }
        return -1L;
    }

    public static boolean verifyEntryAlignment(File apkFile, String entryName, int requiredAlignment)
        throws IOException {
        long dataOffset = findEntryDataOffset(apkFile, entryName);
        return dataOffset >= 0 && (dataOffset % requiredAlignment) == 0L;
    }

    private static void validateName(String name) {
        if (name == null || name.isEmpty() || name.startsWith("/") || name.contains("..")) {
            throw new IllegalArgumentException("Invalid ZIP entry name: " + name);
        }
    }

    private static byte[] deflateRaw(byte[] input) {
        Deflater deflater = new Deflater(Deflater.DEFAULT_COMPRESSION, true);
        deflater.setInput(input);
        deflater.finish();
        ByteArrayOutputStream out = new ByteArrayOutputStream(Math.max(64, input.length / 2));
        byte[] buf = new byte[8192];
        while (!deflater.finished()) {
            int n = deflater.deflate(buf);
            if (n > 0) {
                out.write(buf, 0, n);
            }
        }
        deflater.end();
        return out.toByteArray();
    }

    private static byte[] readAllBytes(File f) throws IOException {
        try (InputStream in = new FileInputStream(f)) {
            return readStream(in);
        }
    }

    private static byte[] readStream(InputStream in) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        byte[] buf = new byte[16384];
        int n;
        while ((n = in.read(buf)) >= 0) {
            if (n > 0) {
                out.write(buf, 0, n);
            }
        }
        return out.toByteArray();
    }

    private static void writeLe16(OutputStream out, int v) throws IOException {
        out.write(v & 0xFF);
        out.write((v >>> 8) & 0xFF);
    }

    private static void writeLe32(OutputStream out, int v) throws IOException {
        out.write(v & 0xFF);
        out.write((v >>> 8) & 0xFF);
        out.write((v >>> 16) & 0xFF);
        out.write((v >>> 24) & 0xFF);
    }

    private static int readLe16(byte[] b, int off) {
        return (b[off] & 0xFF) | ((b[off + 1] & 0xFF) << 8);
    }

    private static int readLe32(byte[] b, int off) {
        return (b[off] & 0xFF)
            | ((b[off + 1] & 0xFF) << 8)
            | ((b[off + 2] & 0xFF) << 16)
            | ((b[off + 3] & 0xFF) << 24);
    }
}
