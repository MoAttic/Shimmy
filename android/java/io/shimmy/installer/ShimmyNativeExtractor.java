// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import java.io.File;
import java.io.IOException;
import java.util.List;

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

    private static native boolean nativeValidateMedia(String sourcePath, String[] outMeta);

    private static native String nativeExtractMediaSet(String[] sourcePaths,
                                                       String stageDir,
                                                       String expectedEdition,
                                                       ProgressListener progress);
}
