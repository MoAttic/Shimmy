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
import java.util.Arrays;
import java.util.Enumeration;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.zip.CRC32;
import java.util.zip.Deflater;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import java.util.zip.ZipInputStream;

/**
 * Host command line APK assembler and verifier, run by cmake/ShimmyAndroidApk.cmake. It never runs
 * on a device and never signs: apksigner from the Android SDK build-tools signs the result.
 *
 * <pre>
 * ShimmyApkPack assemble --base aapt2.apk --out unsigned.apk [--dex classes.dex]...
 *                        [--lib abi=libgame.so]... [--asset name=file]... [--asset-dir prefix=dir]...
 *                        [--native-libs stored|deflated]
 * ShimmyApkPack verify --apk file.apk [--entry name]... [--native-libs stored|deflated]
 *                      [--allow-unstripped yes|no]
 * </pre>
 *
 * <p>assemble keeps every native library stored and 16 KiB aligned, every other stored entry 4 byte
 * aligned, and every asset stored. verify checks that alignment and the named entries.
 *
 * <p>Both commands take {@code --native-libs stored|deflated}. The default, stored, goes with
 * android:extractNativeLibs="false": the system maps each library straight out of the APK, so it
 * must be uncompressed and 16 KiB aligned. deflated goes with extractNativeLibs="true": the APK
 * holds every library compressed at level 9 and the package manager extracts it at install, so the
 * download shrinks and the installed size grows by the extracted copy. The 16 KiB rule for the
 * ELF segments (p_align) holds in both modes. verify also refuses a library that still carries a
 * symbol table unless {@code --allow-unstripped yes} is given.
 */
public final class ShimmyApkPack {
    /** Page alignment of native libraries, for 16 KiB page devices. */
    public static final int ALIGN_LIB = 16384;
    /** Alignment of every other stored entry. */
    public static final int ALIGN_STORED = 4;

    private static final int CHUNK = 64 * 1024;
    /** The entry count of a ZIP without the 64 bit extension. */
    private static final int MAX_ENTRIES = 0xFFFF;

    private ShimmyApkPack() {
    }

    public static void main(String[] args) {
        try {
            run(args);
        } catch (UsageException e) {
            System.err.println("shimmy_apk_pack: " + e.getMessage());
            System.exit(2);
        } catch (IOException | RuntimeException e) {
            System.err.println("shimmy_apk_pack: " + e.getMessage());
            System.exit(1);
        }
    }

    /** A malformed command line. */
    public static final class UsageException extends Exception {
        UsageException(String message) {
            super(message);
        }
    }

    /** Runs one command. Returns the lines it printed, for tests. */
    public static List<String> run(String[] args) throws UsageException, IOException {
        if (args.length == 0) {
            throw new UsageException("name a command: assemble or verify");
        }
        List<String> out = new ArrayList<>();
        switch (args[0]) {
            case "assemble":
                out.add(assemble(new Options(args, "--base", "--out", "--dex", "--lib", "--asset", "--asset-dir",
                    "--native-libs")));
                break;
            case "verify":
                out.add(verify(new Options(args, "--apk", "--entry", "--native-libs", "--allow-unstripped")));
                break;
            default:
                throw new UsageException("unknown command " + args[0] + ". Use assemble or verify.");
        }
        for (String line : out) {
            System.out.println(line);
        }
        return out;
    }

    private static final class Options {
        final List<String[]> pairs = new ArrayList<>();

        Options(String[] args, String... known) throws UsageException {
            for (int i = 1; i < args.length; i++) {
                String flag = args[i];
                if (!Arrays.asList(known).contains(flag)) {
                    throw new UsageException(args[0] + " takes " + String.join(", ", known) + ", not " + flag);
                }
                if (i + 1 >= args.length) {
                    throw new UsageException(flag + " needs a value");
                }
                pairs.add(new String[] {flag, args[++i]});
            }
        }

        List<String> all(String flag) {
            List<String> v = new ArrayList<>();
            for (String[] p : pairs) {
                if (p[0].equals(flag)) {
                    v.add(p[1]);
                }
            }
            return v;
        }

        /** The value of a flag that may be absent, which answers the fallback. */
        String optional(String flag, String fallback) throws UsageException {
            List<String> v = all(flag);
            if (v.size() > 1) {
                throw new UsageException(flag + " is given more than once");
            }
            return v.isEmpty() ? fallback : v.get(0);
        }

        /** True when the flag asks for the word on. It takes on or off, and off when it is absent. */
        boolean choice(String flag, String on, String off) throws UsageException {
            String value = optional(flag, off);
            if (!value.equals(on) && !value.equals(off)) {
                throw new UsageException(flag + " takes " + off + " or " + on + ", not " + value);
            }
            return value.equals(on);
        }

        /** True when --native-libs deflated asks for compressed libraries. */
        boolean deflatedLibs() throws UsageException {
            return choice("--native-libs", "deflated", "stored");
        }

        String required(String flag) throws UsageException {
            List<String> v = all(flag);
            if (v.size() > 1) {
                throw new UsageException(flag + " is given more than once");
            }
            if (v.isEmpty() || v.get(0).isEmpty()) {
                throw new UsageException(flag + " is required");
            }
            return v.get(0);
        }
    }

    private static String[] split(String flag, String value) throws UsageException {
        int eq = value.indexOf('=');
        if (eq <= 0 || eq == value.length() - 1) {
            throw new UsageException(flag + " takes name=path, not " + value);
        }
        return new String[] {value.substring(0, eq), value.substring(eq + 1)};
    }

    private static File existingFile(String path) throws IOException {
        File f = new File(path);
        if (!f.isFile()) {
            throw new IOException("no such file: " + path);
        }
        return f;
    }

    private static void checkRelative(String flag, String name) throws UsageException {
        if (name.startsWith("/") || name.contains("..") || name.contains("\\") || name.isEmpty()) {
            throw new UsageException(flag + " names a relative asset path, not " + name);
        }
    }

    /** True for lib/<abi>/<name>.so. */
    static boolean isNativeLib(String name) {
        String lower = name.toLowerCase(Locale.ROOT);
        return lower.startsWith("lib/") && lower.endsWith(".so");
    }

    /** One APK entry: bytes from the aapt2 base, or a file streamed at write time. */
    private static final class Entry {
        final byte[] data;
        final File file;
        final boolean stored;

        Entry(byte[] data, File file, boolean stored) {
            this.data = data;
            this.file = file;
            this.stored = stored;
        }
    }

    private static final class Assembly {
        final Map<String, Entry> entries = new LinkedHashMap<>();

        void put(String name, Entry e, String flag) throws UsageException {
            Entry old = entries.get(name);
            if (old != null) {
                boolean sameFile = old.file != null && e.file != null
                    && old.file.getAbsoluteFile().equals(e.file.getAbsoluteFile());
                if (!sameFile) {
                    throw new UsageException(flag + " adds " + name + " twice from different sources");
                }
                return;
            }
            entries.put(name, e);
        }
    }

    static String assemble(Options o) throws UsageException, IOException {
        File base = existingFile(o.required("--base"));
        File out = new File(o.required("--out"));
        boolean deflatedLibs = o.deflatedLibs();
        Assembly apk = new Assembly();
        try (ZipInputStream zis = new ZipInputStream(new FileInputStream(base))) {
            ZipEntry ze;
            while ((ze = zis.getNextEntry()) != null) {
                if (ze.isDirectory()) {
                    continue;
                }
                String name = ze.getName();
                boolean stored = ze.getMethod() == ZipEntry.STORED || name.equals("resources.arsc")
                    || (isNativeLib(name) && !deflatedLibs);
                apk.put(name, new Entry(readAll(zis), null, stored), "--base");
            }
        }
        for (String dex : o.all("--dex")) {
            File f = existingFile(dex);
            if (!f.getName().matches("classes[0-9]*\\.dex")) {
                throw new UsageException("--dex takes classes.dex, classes2.dex and so on, not " + f.getName());
            }
            apk.put(f.getName(), new Entry(null, f, false), "--dex");
        }
        for (String lib : o.all("--lib")) {
            String[] kv = split("--lib", lib);
            File f = existingFile(kv[1]);
            if (!kv[0].matches("[a-z0-9_-]+") || !f.getName().matches("lib[A-Za-z0-9_.+-]+\\.so")) {
                throw new UsageException("--lib takes abi=path/libname.so, not " + lib);
            }
            apk.put("lib/" + kv[0] + "/" + f.getName(), new Entry(null, f, !deflatedLibs), "--lib");
        }
        for (String asset : o.all("--asset")) {
            String[] kv = split("--asset", asset);
            checkRelative("--asset", kv[0]);
            apk.put("assets/" + kv[0], new Entry(null, existingFile(kv[1]), true), "--asset");
        }
        for (String dir : o.all("--asset-dir")) {
            String[] kv = split("--asset-dir", dir);
            checkRelative("--asset-dir", kv[0]);
            File d = new File(kv[1]);
            if (!d.isDirectory()) {
                throw new IOException("no such folder: " + kv[1]);
            }
            addDirectory(apk, "assets/" + kv[0], d);
        }
        write(apk, out);
        return "assembled " + out + " (" + apk.entries.size() + " entries)";
    }

    private static void addDirectory(Assembly apk, String prefix, File dir) throws UsageException, IOException {
        File[] children = dir.listFiles();
        if (children == null) {
            throw new IOException("cannot read the folder " + dir);
        }
        Arrays.sort(children, (a, b) -> a.getName().compareTo(b.getName()));
        for (File child : children) {
            String rel = prefix + "/" + child.getName();
            if (child.isDirectory()) {
                addDirectory(apk, rel, child);
            } else {
                apk.put(rel, new Entry(null, existingFile(child.getPath()), true), "--asset-dir");
            }
        }
    }

    private static void write(Assembly apk, File out) throws IOException {
        if (apk.entries.size() > MAX_ENTRIES) {
            throw new IOException(apk.entries.size() + " entries are over the ZIP limit of " + MAX_ENTRIES);
        }
        File parent = out.getAbsoluteFile().getParentFile();
        if (parent != null && !parent.isDirectory() && !parent.mkdirs()) {
            throw new IOException("cannot create " + parent);
        }
        ByteArrayOutputStream cd = new ByteArrayOutputStream();
        long offset = 0;
        int count = 0;
        try (OutputStream os = new BufferedOutputStream(new FileOutputStream(out))) {
            for (Map.Entry<String, Entry> me : apk.entries.entrySet()) {
                String name = me.getKey();
                Entry e = me.getValue();
                byte[] raw = e.data;
                long[] crcLen = raw != null ? crcAndLength(raw) : crcAndLength(e.file);
                byte[] payload = null;
                long payloadLen;
                if (e.stored) {
                    payloadLen = crcLen[1];
                } else {
                    payload = deflate(raw != null ? raw : readFile(e.file));
                    payloadLen = payload.length;
                }
                requireZip32(name, crcLen[1]);
                requireZip32(name, offset);
                byte[] nameBytes = name.getBytes(StandardCharsets.UTF_8);
                int pad = 0;
                if (e.stored) {
                    int align = isNativeLib(name) ? ALIGN_LIB : ALIGN_STORED;
                    long dataAt = offset + 30L + nameBytes.length;
                    pad = (int) ((align - dataAt % align) % align);
                }
                int method = e.stored ? 0 : 8;
                ByteArrayOutputStream lfh = new ByteArrayOutputStream();
                le32(lfh, 0x04034B50);
                le16(lfh, 20);
                le16(lfh, 0x0800);
                le16(lfh, method);
                le16(lfh, 0);
                le16(lfh, 0x21);
                le32(lfh, (int) crcLen[0]);
                le32(lfh, (int) payloadLen);
                le32(lfh, (int) crcLen[1]);
                le16(lfh, nameBytes.length);
                le16(lfh, pad);
                lfh.write(nameBytes);
                lfh.write(new byte[pad]);
                lfh.writeTo(os);

                if (payload != null) {
                    os.write(payload);
                } else if (raw != null) {
                    os.write(raw);
                } else {
                    long copied = copy(e.file, os);
                    if (copied != payloadLen) {
                        throw new IOException("file changed while writing: " + e.file);
                    }
                }

                le32(cd, 0x02014B50);
                le16(cd, 20);
                le16(cd, 20);
                le16(cd, 0x0800);
                le16(cd, method);
                le16(cd, 0);
                le16(cd, 0x21);
                le32(cd, (int) crcLen[0]);
                le32(cd, (int) payloadLen);
                le32(cd, (int) crcLen[1]);
                le16(cd, nameBytes.length);
                le16(cd, 0);
                le16(cd, 0);
                le16(cd, 0);
                le16(cd, 0);
                le32(cd, 0);
                le32(cd, (int) offset);
                cd.write(nameBytes);

                offset += lfh.size() + payloadLen;
                count++;
            }
            requireZip32("central directory", offset);
            cd.writeTo(os);
            ByteArrayOutputStream eocd = new ByteArrayOutputStream();
            le32(eocd, 0x06054B50);
            le16(eocd, 0);
            le16(eocd, 0);
            le16(eocd, count);
            le16(eocd, count);
            le32(eocd, cd.size());
            le32(eocd, (int) offset);
            le16(eocd, 0);
            eocd.writeTo(os);
        }
    }

    static String verify(Options o) throws UsageException, IOException {
        File apk = existingFile(o.required("--apk"));
        boolean deflatedLibs = o.deflatedLibs();
        boolean allowUnstripped = o.choice("--allow-unstripped", "yes", "no");
        List<String> problems = new ArrayList<>();
        int count = 0;
        try (ZipFile zip = new ZipFile(apk)) {
            if (zip.getEntry("AndroidManifest.xml") == null) {
                problems.add("missing AndroidManifest.xml");
            }
            for (String name : o.all("--entry")) {
                if (zip.getEntry(name) == null) {
                    problems.add("missing " + name);
                }
            }
            Map<String, Long> offsets = dataOffsets(apk);
            Enumeration<? extends ZipEntry> entries = zip.entries();
            while (entries.hasMoreElements()) {
                ZipEntry e = entries.nextElement();
                count++;
                String name = e.getName();
                if (isNativeLib(name)) {
                    if (deflatedLibs && e.getMethod() != ZipEntry.DEFLATED) {
                        problems.add(name + " is stored; this APK compresses its native libraries");
                    } else if (!deflatedLibs && e.getMethod() != ZipEntry.STORED) {
                        problems.add(name + " is compressed; native libraries must be stored");
                    }
                    if (!allowUnstripped) {
                        try (InputStream in = zip.getInputStream(e)) {
                            if (hasSymbolTable(readAll(in))) {
                                problems.add(name + " is not stripped; run llvm-strip --strip-unneeded on it");
                            }
                        }
                    }
                }
                if (e.getMethod() == ZipEntry.STORED && !(deflatedLibs && isNativeLib(name))) {
                    int align = isNativeLib(name) ? ALIGN_LIB : ALIGN_STORED;
                    Long at = offsets.get(name);
                    if (at == null || at % align != 0) {
                        problems.add(name + " is not " + align + " byte aligned");
                    }
                }
            }
        }
        if (!problems.isEmpty()) {
            throw new IOException(apk + ": " + String.join("; ", problems));
        }
        return "verified " + apk + " (" + count + " entries)";
    }

    /** Reads the local headers in file order and maps each entry name to its data offset. */
    static Map<String, Long> dataOffsets(File apk) throws IOException {
        Map<String, Long> out = new LinkedHashMap<>();
        try (RandomAccessFile raf = new RandomAccessFile(apk, "r")) {
            long pos = 0;
            byte[] hdr = new byte[30];
            while (pos + 30 <= raf.length()) {
                raf.seek(pos);
                raf.readFully(hdr);
                if (rd32(hdr, 0) != 0x04034B50) {
                    break;
                }
                long size = rd32(hdr, 18) & 0xFFFFFFFFL;
                int nameLen = rd16(hdr, 26);
                int extraLen = rd16(hdr, 28);
                byte[] name = new byte[nameLen];
                raf.readFully(name);
                long data = pos + 30L + nameLen + extraLen;
                out.put(new String(name, StandardCharsets.UTF_8), data);
                pos = data + size;
            }
        }
        return out;
    }

    private static void requireZip32(String name, long value) throws IOException {
        if (value < 0 || value > 0xFFFFFFFFL) {
            throw new IOException("entry exceeds the 4 GiB ZIP limit: " + name);
        }
    }

    private static long[] crcAndLength(byte[] data) {
        CRC32 crc = new CRC32();
        crc.update(data);
        return new long[] {crc.getValue(), data.length};
    }

    private static long[] crcAndLength(File f) throws IOException {
        CRC32 crc = new CRC32();
        byte[] buf = new byte[CHUNK];
        long total = 0;
        try (InputStream in = new FileInputStream(f)) {
            for (int n; (n = in.read(buf)) >= 0;) {
                crc.update(buf, 0, n);
                total += n;
            }
        }
        return new long[] {crc.getValue(), total};
    }

    private static long copy(File f, OutputStream out) throws IOException {
        byte[] buf = new byte[CHUNK];
        long total = 0;
        try (InputStream in = new FileInputStream(f)) {
            for (int n; (n = in.read(buf)) >= 0;) {
                out.write(buf, 0, n);
                total += n;
            }
        }
        return total;
    }

    private static byte[] readFile(File f) throws IOException {
        try (InputStream in = new FileInputStream(f)) {
            return readAll(in);
        }
    }

    private static byte[] readAll(InputStream in) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        byte[] buf = new byte[CHUNK];
        for (int n; (n = in.read(buf)) >= 0;) {
            out.write(buf, 0, n);
        }
        return out.toByteArray();
    }

    private static byte[] deflate(byte[] input) {
        Deflater deflater = new Deflater(Deflater.BEST_COMPRESSION, true);
        deflater.setInput(input);
        deflater.finish();
        ByteArrayOutputStream out = new ByteArrayOutputStream(Math.max(64, input.length / 2));
        byte[] buf = new byte[CHUNK];
        while (!deflater.finished()) {
            out.write(buf, 0, deflater.deflate(buf));
        }
        deflater.end();
        return out.toByteArray();
    }

    private static void le16(ByteArrayOutputStream out, int v) {
        out.write(v & 0xFF);
        out.write((v >>> 8) & 0xFF);
    }

    private static void le32(ByteArrayOutputStream out, int v) {
        le16(out, v);
        le16(out, v >>> 16);
    }

    private static int rd16(byte[] b, int off) {
        return (b[off] & 0xFF) | ((b[off + 1] & 0xFF) << 8);
    }

    private static int rd32(byte[] b, int off) {
        return rd16(b, off) | (rd16(b, off + 2) << 16);
    }

    private static long rd64(byte[] b, int off) {
        return (rd32(b, off) & 0xFFFFFFFFL) | ((rd32(b, off + 4) & 0xFFFFFFFFL) << 32);
    }

    /**
     * True when a little endian ELF file holds a symbol table section (SHT_SYMTAB). llvm-strip
     * --strip-unneeded removes it, so a hit means an unstripped library. Anything that is not an
     * ELF file answers false.
     */
    public static boolean hasSymbolTable(byte[] b) {
        if (b.length < 52 || b[0] != 0x7F || b[1] != 'E' || b[2] != 'L' || b[3] != 'F' || b[5] != 1) {
            return false;
        }
        boolean is64 = b[4] == 2;
        if (is64 && b.length < 64) {
            return false;
        }
        long shoff = is64 ? rd64(b, 0x28) : (rd32(b, 0x20) & 0xFFFFFFFFL);
        int shentsize = is64 ? rd16(b, 0x3A) : rd16(b, 0x2E);
        int shnum = is64 ? rd16(b, 0x3C) : rd16(b, 0x30);
        if (shoff <= 0 || shentsize < 8) {
            return false;
        }
        for (int i = 0; i < shnum; i++) {
            long at = shoff + (long) i * shentsize;
            if (at + 8 > b.length) {
                return false;
            }
            if (rd32(b, (int) at + 4) == 2) {
                return true;
            }
        }
        return false;
    }
}
