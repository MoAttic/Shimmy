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

    private static final int COPY_CHUNK = 64 * 1024;
    private static final int METHOD_STORED = 0;
    private static final int METHOD_DEFLATED = 8;

    private static final class EntrySpec {
        final String name;
        final byte[] rawData;
        final File file;
        final boolean stored;
        final int alignment;

        EntrySpec(String name, byte[] rawData, File file, boolean stored, int alignment) {
            this.name = name;
            this.rawData = rawData;
            this.file = file;
            this.stored = stored;
            this.alignment = alignment;
        }
    }

    private static final class WrittenEntry {
        final String name;
        final byte[] nameBytes;
        final int method;
        final long crc32;
        final long compressedSize;
        final long uncompressedSize;
        final long localHeaderOffset;

        WrittenEntry(String name, byte[] nameBytes, int method, long crc32,
                     long compressedSize, long uncompressedSize, long localHeaderOffset) {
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
        entries.put(name, new EntrySpec(name, data == null ? new byte[0] : data, null, true, effAlign));
        return this;
    }

    private static boolean isNativeLib(String name) {
        String lower = name.toLowerCase(Locale.ROOT);
        return lower.startsWith("lib/") && lower.endsWith(".so");
    }

    public ShimmyApkZipBuilder addDeflatedEntry(String name, byte[] data) {
        validateName(name);
        if (name.toLowerCase(Locale.ROOT).startsWith("lib/") && name.toLowerCase(Locale.ROOT).endsWith(".so")) {
            return addStoredEntry(name, data, ALIGN_16K);
        }
        entries.put(name, new EntrySpec(name, data == null ? new byte[0] : data, null, false, ALIGN_NONE));
        return this;
    }

    /**
     * Adds a file-backed entry. The file is never loaded into the heap: its CRC-32 and length are
     * computed by streaming it in 64 KiB chunks when the APK is written, and the bytes are copied
     * straight from the file to the output.
     */
    public ShimmyApkZipBuilder addFile(String entryName, File file, boolean stored) throws IOException {
        validateName(entryName);
        if (file == null || !file.isFile()) {
            throw new IOException("Not a regular file: " + file);
        }
        if (stored || isNativeLib(entryName)) {
            int align = requires16KAlignment(entryName, true) ? ALIGN_16K : ALIGN_4;
            entries.put(entryName, new EntrySpec(entryName, null, file, true, align));
        } else {
            entries.put(entryName, new EntrySpec(entryName, null, file, false, ALIGN_NONE));
        }
        return this;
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

    /**
     * Replaces launcher icon PNGs that the template APK already carries with game icons, for example
     * icons a port extracts from its ROM or disc.
     *
     * <p>Each key is a resource file path relative to {@code res/}: a {@code mipmap} or {@code drawable}
     * directory with its qualifiers, then the PNG file name. Examples:
     * {@code mipmap-mdpi/ic_launcher.png} through {@code mipmap-xxxhdpi/ic_launcher.png},
     * {@code mipmap-xxhdpi/ic_launcher_round.png}, and the adaptive icon layers
     * {@code drawable-xxxhdpi/ic_launcher_foreground.png} or
     * {@code mipmap-xxxhdpi/ic_launcher_monochrome.png}.
     *
     * <p>A key matches the template entry {@code res/<dir>/<file>} and the entry aapt2 wrote with an
     * implied version qualifier, {@code res/<dir>-v<N>/<file>}. Every match is replaced in place: the
     * entry keeps its position and compression, so the APK holds each name once and the paths that
     * {@code resources.arsc} names stay valid. New paths are never added, because the compiled resource
     * table would not reference them.
     *
     * <p>Call this after {@link #importTemplateApk(InputStream)} and before {@link #writeTo(File)}.
     *
     * @param icons resource key to PNG bytes, applied in iteration order
     * @return the APK entry names replaced, in the order applied
     * @throws IllegalArgumentException when a key is malformed, its bytes are not a PNG, or the
     *     template has no entry for it; the message names the key and the cure
     */
    public List<String> overrideLauncherIcons(Map<String, byte[]> icons) {
        if (icons == null) {
            throw new IllegalArgumentException("Launcher icon map is null. Pass an empty map for no overrides.");
        }
        List<String> replaced = new ArrayList<>();
        for (Map.Entry<String, byte[]> icon : icons.entrySet()) {
            String key = icon.getKey();
            byte[] png = icon.getValue();
            validateIconKey(key);
            if (!isPng(png)) {
                throw new IllegalArgumentException("Launcher icon " + key
                    + " is not a PNG. Supply PNG bytes that start with the PNG signature.");
            }
            int slash = key.indexOf('/');
            String dir = key.substring(0, slash);
            String file = key.substring(slash + 1);
            List<String> matches = new ArrayList<>();
            for (String name : entries.keySet()) {
                if (isIconEntryFor(name, dir, file)) {
                    matches.add(name);
                }
            }
            if (matches.isEmpty()) {
                throw new IllegalArgumentException("Template APK has no entry res/" + key
                    + ". Add that icon to the template resources or drop the key.");
            }
            for (String name : matches) {
                EntrySpec old = entries.get(name);
                entries.put(name, new EntrySpec(name, png.clone(), null, old.stored, old.alignment));
                replaced.add(name);
            }
        }
        return replaced;
    }

    /**
     * Puts one PNG in place of every launcher icon PNG the template carries: each
     * {@code res/mipmap-<qualifiers>/ic_launcher*.png} entry, with or without an aapt2 version
     * qualifier. Entries keep their position and compression, and nothing is added.
     *
     * @return the APK entry names replaced, in APK order; empty when the template has none
     * @throws IllegalArgumentException when png is not a PNG
     */
    public List<String> replaceAllLauncherIcons(byte[] png) {
        if (!isPng(png)) {
            throw new IllegalArgumentException("Launcher icon is not a PNG. Supply PNG bytes that start with"
                + " the PNG signature.");
        }
        List<String> replaced = new ArrayList<>();
        for (Map.Entry<String, EntrySpec> e : entries.entrySet()) {
            if (isLauncherIconEntry(e.getKey())) {
                replaced.add(e.getKey());
            }
        }
        for (String name : replaced) {
            EntrySpec old = entries.get(name);
            entries.put(name, new EntrySpec(name, png.clone(), null, old.stored, old.alignment));
        }
        return replaced;
    }

    /** True for res/mipmap-<qualifiers>/ic_launcher*.png. */
    public static boolean isLauncherIconEntry(String entryName) {
        return entryName != null && entryName.matches("res/mipmap(-[A-Za-z0-9]+)*/ic_launcher[a-z0-9_]*\\.png");
    }

    /** The entry names queued so far, in APK order. */
    public List<String> entryNames() {
        return new ArrayList<>(entries.keySet());
    }

    private static final byte[] PNG_SIGNATURE = {
        (byte) 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'
    };

    private static boolean isPng(byte[] data) {
        if (data == null || data.length < PNG_SIGNATURE.length) {
            return false;
        }
        for (int i = 0; i < PNG_SIGNATURE.length; ++i) {
            if (data[i] != PNG_SIGNATURE[i]) {
                return false;
            }
        }
        return true;
    }

    private static void validateIconKey(String key) {
        boolean ok = key != null
            && key.matches("(mipmap|drawable)(-[A-Za-z0-9]+)*/[a-z0-9_]+\\.png")
            && !key.matches("[^/]*-v[0-9]+/.*");
        if (!ok) {
            throw new IllegalArgumentException("Launcher icon key " + key
                + " is malformed. Use mipmap-<qualifiers>/<name>.png or drawable-<qualifiers>/<name>.png"
                + " with no version qualifier.");
        }
    }

    private static boolean isIconEntryFor(String entryName, String dir, String file) {
        String prefix = "res/" + dir;
        String suffix = "/" + file;
        if (!entryName.startsWith(prefix) || !entryName.endsWith(suffix)) {
            return false;
        }
        String middle = entryName.substring(prefix.length(), entryName.length() - suffix.length());
        return middle.isEmpty() || middle.matches("-v[0-9]+");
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
                long crcVal;
                long rawLen;
                long payloadLen;
                byte[] payload = null;
                File payloadFile = null;
                File tempFile = null;
                int method;
                int align;
                try {
                    if (spec.file == null) {
                        CRC32 crc = new CRC32();
                        crc.update(spec.rawData);
                        crcVal = crc.getValue();
                        rawLen = spec.rawData.length;
                        if (spec.stored) {
                            payload = spec.rawData;
                        } else {
                            payload = deflateRaw(spec.rawData);
                        }
                        payloadLen = payload.length;
                    } else if (spec.stored) {
                        long[] stat = crcAndLength(spec.file);
                        crcVal = stat[0];
                        rawLen = stat[1];
                        payloadFile = spec.file;
                        payloadLen = rawLen;
                    } else {
                        tempFile = File.createTempFile("shimmy_deflate_", ".tmp", tempDirFor(outputApk));
                        long[] stat = deflateFileTo(spec.file, tempFile);
                        crcVal = stat[0];
                        rawLen = stat[1];
                        payloadLen = stat[2];
                        payloadFile = tempFile;
                    }
                    requireZip32(spec.name, rawLen);
                    requireZip32(spec.name, payloadLen);

                    if (spec.stored) {
                        method = METHOD_STORED;
                        align = Math.max(ALIGN_NONE, spec.alignment);
                    } else {
                        method = METHOD_DEFLATED;
                        align = ALIGN_NONE;
                    }
                    offset = writeEntry(out, spec, nameBytes, method, align, crcVal, rawLen, payloadLen,
                                        payload, payloadFile, offset, written);
                } finally {
                    if (tempFile != null && !tempFile.delete()) {
                        tempFile.deleteOnExit();
                    }
                }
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
                writeLe32(cd, (int) we.compressedSize);
                writeLe32(cd, (int) we.uncompressedSize);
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

    private static File tempDirFor(File outputApk) {
        File parent = outputApk.getAbsoluteFile().getParentFile();
        return parent != null ? parent : new File(System.getProperty("java.io.tmpdir"));
    }

    private static void requireZip32(String name, long value) throws IOException {
        if (value < 0 || value > 0xFFFFFFFFL) {
            throw new IOException("Entry exceeds the 4 GiB ZIP limit: " + name);
        }
    }

    /** Streams a file once in 64 KiB chunks and returns {crc32, length}. */
    private static long[] crcAndLength(File file) throws IOException {
        CRC32 crc = new CRC32();
        byte[] buf = new byte[COPY_CHUNK];
        long total = 0L;
        try (InputStream in = new FileInputStream(file)) {
            int n;
            while ((n = in.read(buf)) >= 0) {
                crc.update(buf, 0, n);
                total += n;
            }
        }
        return new long[] { crc.getValue(), total };
    }

    /** Deflates src into dst in 64 KiB chunks and returns {crc32, rawLength, deflatedLength}. */
    private static long[] deflateFileTo(File src, File dst) throws IOException {
        CRC32 crc = new CRC32();
        Deflater deflater = new Deflater(Deflater.DEFAULT_COMPRESSION, true);
        byte[] inBuf = new byte[COPY_CHUNK];
        byte[] outBuf = new byte[COPY_CHUNK];
        long raw = 0L;
        long packed = 0L;
        try (InputStream in = new FileInputStream(src);
             OutputStream out = new FileOutputStream(dst)) {
            int n;
            while ((n = in.read(inBuf)) >= 0) {
                if (n == 0) {
                    continue;
                }
                crc.update(inBuf, 0, n);
                raw += n;
                deflater.setInput(inBuf, 0, n);
                while (!deflater.needsInput()) {
                    int d = deflater.deflate(outBuf);
                    if (d > 0) {
                        out.write(outBuf, 0, d);
                        packed += d;
                    }
                }
            }
            deflater.finish();
            while (!deflater.finished()) {
                int d = deflater.deflate(outBuf);
                if (d > 0) {
                    out.write(outBuf, 0, d);
                    packed += d;
                }
            }
        } finally {
            deflater.end();
        }
        return new long[] { crc.getValue(), raw, packed };
    }

    private static long writeEntry(OutputStream out, EntrySpec spec, byte[] nameBytes, int method, int align,
                                   long crcVal, long rawLen, long payloadLen, byte[] payload,
                                   File payloadFile, long offset, List<WrittenEntry> written)
        throws IOException {
        int padLen = 0;
        if (method == METHOD_STORED && align > 1) {
            long unalignedDataOffset = offset + 30L + nameBytes.length;
            padLen = (int) ((align - (unalignedDataOffset % align)) % align);
        }
        requireZip32(spec.name, offset);

        ByteArrayOutputStream lfh = new ByteArrayOutputStream(30 + nameBytes.length + padLen);
        writeLe32(lfh, 0x04034B50);
        writeLe16(lfh, 20);
        writeLe16(lfh, 0);
        writeLe16(lfh, method);
        writeLe16(lfh, 0);
        writeLe16(lfh, 0);
        writeLe32(lfh, (int) crcVal);
        writeLe32(lfh, (int) payloadLen);
        writeLe32(lfh, (int) rawLen);
        writeLe16(lfh, nameBytes.length);
        writeLe16(lfh, padLen);
        lfh.write(nameBytes);
        if (padLen > 0) {
            lfh.write(new byte[padLen]);
        }
        byte[] lfhBytes = lfh.toByteArray();
        out.write(lfhBytes);

        if (payload != null) {
            out.write(payload);
        } else {
            long copied = 0L;
            byte[] buf = new byte[COPY_CHUNK];
            try (InputStream in = new FileInputStream(payloadFile)) {
                int n;
                while ((n = in.read(buf)) >= 0) {
                    out.write(buf, 0, n);
                    copied += n;
                }
            }
            if (copied != payloadLen) {
                throw new IOException("Entry changed while writing: " + spec.name);
            }
        }

        written.add(new WrittenEntry(spec.name, nameBytes, method, crcVal, payloadLen, rawLen, offset));
        return offset + lfhBytes.length + payloadLen;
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
