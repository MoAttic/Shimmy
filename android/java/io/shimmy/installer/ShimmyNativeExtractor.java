// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.util.List;
import java.util.zip.CRC32;
import java.util.zip.Deflater;

/**
 * JNI bridge to a port's C extractor.
 *
 * <p>The port writes plain C callbacks and binds them with {@code SHIMMY_ANDROID_EXTRACTOR} from
 * {@code include/shimmy/android_jni.h}, which defines every native method below. No port writes
 * JNI by hand.
 */
public final class ShimmyNativeExtractor implements ShimmyMediaExtractor {
    private final String nativeLibraryName;
    private volatile boolean libraryLoaded;

    public ShimmyNativeExtractor(String nativeLibraryName) {
        if (nativeLibraryName == null || nativeLibraryName.trim().isEmpty()) {
            throw new IllegalArgumentException("nativeLibraryName is required");
        }
        this.nativeLibraryName = nativeLibraryName.trim();
    }

    public String getNativeLibraryName() {
        return nativeLibraryName;
    }

    private void ensureLoaded() {
        if (!libraryLoaded) {
            synchronized (this) {
                if (!libraryLoaded) {
                    System.loadLibrary(nativeLibraryName);
                    libraryLoaded = true;
                }
            }
        }
    }

    @Override
    public ValidationResult validateMedia(File sourceFile) {
        if (sourceFile == null || !sourceFile.isFile()) {
            return ValidationResult.error("Media file does not exist.");
        }
        ensureLoaded();
        String[] outMeta = new String[3]; // [0]=editionKey, [1]=editionLabel, [2]=error
        boolean ok = nativeValidateMedia(sourceFile.getAbsolutePath(), outMeta);
        if (!ok) {
            String err = (outMeta[2] != null && !outMeta[2].isEmpty())
                ? outMeta[2]
                : "Media validation failed.";
            return ValidationResult.error(err);
        }
        return ValidationResult.ok(outMeta[0], outMeta[1]);
    }

    @Override
    public void extractMedia(File sourceFile, File stageDir, String expectedEdition, ProgressListener progress)
        throws IOException {
        extractMediaSet(java.util.Collections.singletonList(sourceFile), stageDir, expectedEdition, progress);
    }

    @Override
    public void extractMediaSet(List<File> sources, File stageDir, String expectedEdition,
                                ProgressListener progress) throws IOException {
        String[] paths = paths(sources);
        if (stageDir == null) {
            throw new IOException("Stage directory is null.");
        }
        ensureLoaded();
        String err = nativeExtractMediaSet(paths, stageDir.getAbsolutePath(),
            expectedEdition == null ? "" : expectedEdition, progress);
        if (err != null && !err.isEmpty()) {
            throw new IOException(err);
        }
    }

    @Override
    public byte[] extractAdaptiveIconPng(File sourceFile) {
        try {
            return extractIconPng(java.util.Collections.singletonList(sourceFile), null);
        } catch (IOException e) {
            return null;
        }
    }

    @Override
    public byte[] extractIconPng(List<File> sources, File stageDir) throws IOException {
        String[] paths = paths(sources);
        ensureLoaded();
        byte[] png = nativeExtractIconPng(paths, stageDir == null ? "" : stageDir.getAbsolutePath());
        return png == null || png.length < 8 ? null : png;
    }

    private static String[] paths(List<File> sources) throws IOException {
        if (sources == null || sources.isEmpty()) {
            throw new IOException("Select at least one media file.");
        }
        String[] paths = new String[sources.size()];
        for (int i = 0; i < paths.length; i++) {
            File f = sources.get(i);
            if (f == null || !f.isFile()) {
                throw new IOException("Media file does not exist: " + f);
            }
            paths[i] = f.getAbsolutePath();
        }
        return paths;
    }

    /**
     * Encodes 0xAARRGGBB pixels, row by row, as an RGBA PNG. android_jni.h calls this when a C
     * icon callback hands back pixels instead of PNG bytes.
     */
    public static byte[] encodeArgbPng(int[] argb, int width, int height) {
        if (argb == null || width <= 0 || height <= 0 || (long) width * height > argb.length
            || (long) width * height > 16L * 1024 * 1024) {
            throw new IllegalArgumentException("Icon pixels do not match " + width + "x" + height);
        }
        byte[] raw = new byte[height * (1 + width * 4)];
        int o = 0;
        for (int y = 0; y < height; y++) {
            raw[o++] = 0;
            for (int x = 0; x < width; x++) {
                int p = argb[y * width + x];
                raw[o++] = (byte) (p >>> 16);
                raw[o++] = (byte) (p >>> 8);
                raw[o++] = (byte) p;
                raw[o++] = (byte) (p >>> 24);
            }
        }
        Deflater deflater = new Deflater(Deflater.BEST_COMPRESSION);
        deflater.setInput(raw);
        deflater.finish();
        ByteArrayOutputStream z = new ByteArrayOutputStream();
        byte[] buf = new byte[65536];
        while (!deflater.finished()) {
            int n = deflater.deflate(buf);
            z.write(buf, 0, n);
        }
        deflater.end();

        ByteArrayOutputStream png = new ByteArrayOutputStream();
        png.write(new byte[] {(byte) 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'}, 0, 8);
        byte[] ihdr = new byte[13];
        putBe32(ihdr, 0, width);
        putBe32(ihdr, 4, height);
        ihdr[8] = 8;  // bit depth
        ihdr[9] = 6;  // RGBA
        chunk(png, "IHDR", ihdr);
        chunk(png, "IDAT", z.toByteArray());
        chunk(png, "IEND", new byte[0]);
        return png.toByteArray();
    }

    private static void chunk(ByteArrayOutputStream out, String type, byte[] data) {
        byte[] len = new byte[4];
        putBe32(len, 0, data.length);
        out.write(len, 0, 4);
        byte[] t = type.getBytes(java.nio.charset.StandardCharsets.US_ASCII);
        out.write(t, 0, 4);
        out.write(data, 0, data.length);
        CRC32 crc = new CRC32();
        crc.update(t);
        crc.update(data);
        byte[] c = new byte[4];
        putBe32(c, 0, (int) crc.getValue());
        out.write(c, 0, 4);
    }

    private static void putBe32(byte[] b, int off, int v) {
        b[off] = (byte) (v >>> 24);
        b[off + 1] = (byte) (v >>> 16);
        b[off + 2] = (byte) (v >>> 8);
        b[off + 3] = (byte) v;
    }

    private static native boolean nativeValidateMedia(String sourcePath, String[] outMeta);

    private static native String nativeExtractMediaSet(String[] sourcePaths,
                                                       String stageDir,
                                                       String expectedEdition,
                                                       ProgressListener progress);

    private static native byte[] nativeExtractIconPng(String[] sourcePaths, String stageDir);
}
