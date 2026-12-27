// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;

/** Copies the bytes of a picked file into app storage. It never reads what they mean. */
public final class ShimmyPickCopy {
    private ShimmyPickCopy() {
    }

    /**
     * Copies {@code in} to {@code destination} under {@code root}. The bytes go to a file beside the
     * destination that is renamed over it when they are all written.
     *
     * @throws IOException when the destination leaves root, or a read or write fails; an older file
     *     at the destination then stays as it was
     */
    public static void copy(InputStream in, File root, String destination) throws IOException {
        File target = new File(root, destination).getCanonicalFile();
        if (!target.getPath().startsWith(root.getCanonicalPath() + File.separator)) {
            throw new IOException("Destination leaves app storage: " + destination);
        }
        File folder = target.getParentFile();
        Files.createDirectories(folder.toPath());
        File part = new File(folder, target.getName() + ".part");
        try {
            try (FileOutputStream out = new FileOutputStream(part)) {
                byte[] buffer = new byte[65536];
                for (int count = in.read(buffer); count >= 0; count = in.read(buffer)) {
                    out.write(buffer, 0, count);
                }
                out.getFD().sync();
            }
            Files.move(part.toPath(), target.toPath(), StandardCopyOption.REPLACE_EXISTING,
                StandardCopyOption.ATOMIC_MOVE);
        } finally {
            Files.deleteIfExists(part.toPath());
        }
    }
}
