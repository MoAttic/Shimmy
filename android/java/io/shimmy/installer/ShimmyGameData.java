// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;

/**
 * The game data folder in app private storage. Pure JVM.
 *
 * <p>The setup extracts the player's media into {@code filesDir/<dataDir>.partial}. {@link #commit}
 * checks the marker file, writes the ready stamp and renames the folder to {@code filesDir/<dataDir>}
 * in one step, so a setup that stops halfway leaves no folder the launcher mistakes for game data.
 * The data lives in app private storage, so Android's own uninstall removes it, or keeps it when the
 * player ticks Keep app data.
 */
public final class ShimmyGameData {
    /** File the setup writes last into the data folder. It holds the versionName that wrote it. */
    public static final String READY_STAMP = ".shimmy-ready";
    /** Suffix of the folder the setup extracts into before the commit. */
    public static final String PARTIAL_SUFFIX = ".partial";
    /** Prefix of the media copies the setup keeps in cacheDir while it runs. */
    public static final String MEDIA_COPY_PREFIX = "setup_media_";

    private ShimmyGameData() {
    }

    /** The folder the game reads its data from. */
    public static File dir(File filesDir, ShimmyGameConfig config) {
        return new File(filesDir, config.getDataDir());
    }

    /** The folder the extractor fills before the commit. */
    public static File partialDir(File filesDir, ShimmyGameConfig config) {
        return new File(filesDir, config.getDataDir() + PARTIAL_SUFFIX);
    }

    /** True when a finished setup left the ready stamp and the marker file, when the port names one. */
    public static boolean isReady(File filesDir, ShimmyGameConfig config) {
        File dir = dir(filesDir, config);
        if (!new File(dir, READY_STAMP).isFile()) {
            return false;
        }
        String marker = config.getDataMarkerFile();
        return marker == null || new File(dir, marker).isFile();
    }

    /** Empties and creates the partial folder, and returns it for the extractor. */
    public static File begin(File filesDir, ShimmyGameConfig config) throws IOException {
        File partial = partialDir(filesDir, config);
        deleteRecursive(partial);
        Files.createDirectories(partial.toPath());
        return partial;
    }

    /**
     * Publishes the partial folder as the game data folder. The old data folder, if any, goes first.
     *
     * @throws IOException when the extractor left no marker file or the rename fails
     */
    public static void commit(File filesDir, ShimmyGameConfig config, String version) throws IOException {
        File partial = partialDir(filesDir, config);
        if (!partial.isDirectory()) {
            throw new IOException("The setup folder is missing. Run the setup again.");
        }
        String marker = config.getDataMarkerFile();
        if (marker != null && !new File(partial, marker).isFile()) {
            throw new IOException("The extracted game data lacks " + marker + ".");
        }
        Files.write(new File(partial, READY_STAMP).toPath(),
            (version == null ? "" : version).getBytes(StandardCharsets.UTF_8));
        File dir = dir(filesDir, config);
        deleteRecursive(dir);
        Files.move(partial.toPath(), dir.toPath(), StandardCopyOption.ATOMIC_MOVE);
    }

    /** Removes the partial folder of a setup that failed or was closed. */
    public static void abandon(File filesDir, ShimmyGameConfig config) {
        deleteRecursive(partialDir(filesDir, config));
    }

    /** The cache copy of one picked media file. */
    public static File mediaCopy(File cacheDir, String displayName) {
        String safe = displayName == null ? "media.bin" : displayName.replaceAll("[^A-Za-z0-9._-]", "_");
        return new File(cacheDir, MEDIA_COPY_PREFIX + Integer.toHexString(safe.hashCode()) + "_" + safe);
    }

    /** Deletes every media copy in cacheDir. Returns how many it removed. */
    public static int clearMediaCopies(File cacheDir) {
        File[] files = cacheDir.listFiles((d, name) -> name.startsWith(MEDIA_COPY_PREFIX));
        int removed = 0;
        if (files != null) {
            for (File f : files) {
                if (f.delete()) {
                    removed++;
                }
            }
        }
        return removed;
    }

    static void deleteRecursive(File f) {
        if (f == null || !f.exists()) {
            return;
        }
        if (f.isDirectory() && !Files.isSymbolicLink(f.toPath())) {
            File[] kids = f.listFiles();
            if (kids != null) {
                for (File k : kids) {
                    deleteRecursive(k);
                }
            }
        }
        f.delete();
    }
}
