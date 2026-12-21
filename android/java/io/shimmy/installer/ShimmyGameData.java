// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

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
    /** Suffix of the old data folder while a commit swaps the new one in. */
    public static final String PREVIOUS_SUFFIX = ".previous";
    /** The install manifest, shared with the desktop installer and the Portable Archive. */
    public static final String MANIFEST_FILE = "install-manifest.json";
    /** Sacred player data: saves, memory cards, settings and mods. A commit never touches it. */
    public static final String USER_DIR = "user";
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
        if (marker != null && !new File(dir, marker).isFile()) {
            return false;
        }
        // A manifest from an older pack layout sends the player back to setup, which keeps user/.
        int schema = installedPackSchema(dir);
        return schema < 0 || schema == config.getPackSchemaVersion();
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
        writeManifest(partial, config, version);

        // The old folder steps aside first, so a failed swap puts it back and user/ is never lost.
        File dir = dir(filesDir, config);
        File previous = new File(filesDir, config.getDataDir() + PREVIOUS_SUFFIX);
        deleteRecursive(previous);
        boolean hadOld = dir.exists();
        if (hadOld) {
            Files.move(dir.toPath(), previous.toPath(), StandardCopyOption.ATOMIC_MOVE);
        }
        try {
            Files.move(partial.toPath(), dir.toPath(), StandardCopyOption.ATOMIC_MOVE);
        } catch (IOException e) {
            if (hadOld) {
                Files.move(previous.toPath(), dir.toPath(), StandardCopyOption.ATOMIC_MOVE);
            }
            throw e;
        }
        File oldUser = new File(previous, USER_DIR);
        if (oldUser.isDirectory()) {
            File newUser = new File(dir, USER_DIR);
            deleteRecursive(newUser);
            Files.move(oldUser.toPath(), newUser.toPath(), StandardCopyOption.ATOMIC_MOVE);
        }
        deleteRecursive(previous);
    }

    /**
     * Writes install-manifest.json into folder, the same file the desktop installer writes. The
     * extracted files form one pack, the default edition. user/ and the manifest itself are not
     * pack files.
     */
    static void writeManifest(File folder, ShimmyGameConfig config, String version) throws IOException {
        List<String> owned = new ArrayList<>();
        collect(folder, "", owned);
        Collections.sort(owned);
        StringBuilder b = new StringBuilder();
        b.append("{\n  \"manifest_format\": 1,\n  \"game_id\": ").append(quote(config.getGameId()));
        b.append(",\n  \"version\": ").append(quote(version == null ? "" : version));
        b.append(",\n  \"portable\": false,\n  \"binary\": [\n    ").append(quote(READY_STAMP));
        b.append("\n  ],\n  \"packs\": [\n    {\n      \"edition_key\": \"default\",\n");
        b.append("      \"media_sha256\": \"\",\n      \"pack_schema_version\": ")
            .append(config.getPackSchemaVersion()).append(",\n      \"owned_files\": [");
        for (int i = 0; i < owned.size(); i++) {
            b.append(i == 0 ? "\n        " : ",\n        ").append(quote(owned.get(i)));
        }
        b.append(owned.isEmpty() ? "]" : "\n      ]").append("\n    }\n  ]\n}\n");
        File tmp = new File(folder, MANIFEST_FILE + ".tmp");
        Files.write(tmp.toPath(), b.toString().getBytes(StandardCharsets.UTF_8));
        Files.move(tmp.toPath(), new File(folder, MANIFEST_FILE).toPath(), StandardCopyOption.ATOMIC_MOVE,
            StandardCopyOption.REPLACE_EXISTING);
    }

    private static void collect(File dir, String rel, List<String> out) {
        File[] kids = dir.listFiles();
        if (kids == null) {
            return;
        }
        for (File k : kids) {
            String name = rel.isEmpty() ? k.getName() : rel + "/" + k.getName();
            if (rel.isEmpty() && (k.getName().equals(USER_DIR) || k.getName().equals(READY_STAMP)
                    || k.getName().startsWith(MANIFEST_FILE))) {
                continue;
            }
            if (k.isDirectory() && !Files.isSymbolicLink(k.toPath())) {
                collect(k, name, out);
            } else {
                out.add(name);
            }
        }
    }

    private static String quote(String s) {
        StringBuilder b = new StringBuilder("\"");
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            if (c == '"' || c == '\\') {
                b.append('\\').append(c);
            } else if (c < 0x20) {
                b.append(String.format("\\u%04x", (int) c));
            } else {
                b.append(c);
            }
        }
        return b.append('"').toString();
    }

    /**
     * The pack_schema_version the data folder's manifest records, or -1 when there is no manifest
     * or it names no pack.
     */
    public static int installedPackSchema(File dir) {
        File f = new File(dir, MANIFEST_FILE);
        if (!f.isFile()) {
            return -1;
        }
        try {
            String text = new String(Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8);
            Matcher m = Pattern.compile("\"pack_schema_version\"\\s*:\\s*(\\d+)").matcher(text);
            return m.find() ? Integer.parseInt(m.group(1)) : -1;
        } catch (IOException | NumberFormatException e) {
            return -1;
        }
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
