// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import java.io.File;
import java.io.IOException;

/**
 * JNI bridge allowing C/C++ port extractors to implement ShimmyMediaExtractor directly.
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
        if (sourceFile == null || !sourceFile.isFile()) {
            throw new IOException("Media file does not exist.");
        }
        if (stageDir == null) {
            throw new IOException("Stage directory is null.");
        }
        ensureLoaded();
        String err = nativeExtractMedia(
            sourceFile.getAbsolutePath(),
            stageDir.getAbsolutePath(),
            expectedEdition == null ? "" : expectedEdition,
            progress
        );
        if (err != null && !err.isEmpty()) {
            throw new IOException(err);
        }
    }

    @Override
    public byte[] extractAdaptiveIconPng(File sourceFile) {
        if (sourceFile == null || !sourceFile.isFile()) {
            return null;
        }
        ensureLoaded();
        return nativeExtractIconPng(sourceFile.getAbsolutePath());
    }

    private static native boolean nativeValidateMedia(String sourcePath, String[] outMeta);

    private static native String nativeExtractMedia(String sourcePath,
                                                    String stageDir,
                                                    String expectedEdition,
                                                    ProgressListener progress);

    private static native byte[] nativeExtractIconPng(String sourcePath);
}
