// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;

/**
 * Pending crash records and crash bundles on disk. Pure JVM.
 *
 * <p>The uncaught exception handler writes one pending record synchronously and then hands the
 * exception to the previous handler, which ends the process. No timer, no Activity start and no
 * second process is involved in the crashing path. The next start calls {@link #collect} and shows
 * the newest bundle in {@code ShimmyCrashReportActivity}.
 */
public final class ShimmyCrashStore {
    public static final String PENDING_PREFIX = "pending-";
    public static final String PENDING_SUFFIX = ".crash";
    public static final String REPORT_FILE = "report.txt";
    public static final String RAW_FILE = "crash.txt";

    private ShimmyCrashStore() {
    }

    /** A collected crash: its bundle folder, record and readable report. */
    public static final class Bundle {
        public final File dir;
        public final ShimmyCrashReport record;
        public final String report;

        Bundle(File dir, ShimmyCrashReport record, String report) {
            this.dir = dir;
            this.record = record;
            this.report = report;
        }

        public File reportFile() {
            return new File(dir, REPORT_FILE);
        }
    }

    /** Writes the pending record for this process. */
    public static File writePending(File crashDir, ShimmyCrashReport record) throws IOException {
        if (!crashDir.isDirectory() && !crashDir.mkdirs()) {
            throw new IOException("cannot create " + crashDir);
        }
        File out = new File(crashDir, PENDING_PREFIX + record.getLong("pid") + PENDING_SUFFIX);
        write(out, record.toRecordText());
        return out;
    }

    /**
     * Returns an uncaught exception handler that writes the record and then calls previous.
     * When previous is null the thread's group handles the exception, which ends the process.
     */
    public static Thread.UncaughtExceptionHandler handler(final File crashDir,
                                                          final ShimmyCrashReport.Header header,
                                                          final Thread.UncaughtExceptionHandler previous) {
        return new Thread.UncaughtExceptionHandler() {
            @Override
            public void uncaughtException(Thread thread, Throwable error) {
                try {
                    writePending(crashDir, ShimmyCrashReport.fromThrowable(
                        header, thread, error, System.currentTimeMillis() / 1000L));
                } catch (Throwable ignored) {
                    // The crash continues even when the record cannot be written.
                }
                if (previous != null) {
                    previous.uncaughtException(thread, error);
                } else {
                    thread.getThreadGroup().uncaughtException(thread, error);
                }
            }
        };
    }

    /**
     * Moves every pending record in crashDir into a bundle folder holding report.txt and crash.txt.
     * Returns the newest bundle, or null when nothing was pending. A torn or foreign record is
     * renamed with an {@code .unreadable} suffix and never shown.
     */
    public static Bundle collect(File crashDir, String fallbackTitle, String fallbackVersion) {
        File[] files = crashDir.listFiles();
        if (files == null) {
            return null;
        }
        Bundle newest = null;
        for (File f : files) {
            String name = f.getName();
            if (!f.isFile() || !name.startsWith(PENDING_PREFIX) || !name.endsWith(PENDING_SUFFIX)) {
                continue;
            }
            String text;
            try {
                text = read(f);
            } catch (IOException e) {
                continue;
            }
            ShimmyCrashReport record = ShimmyCrashReport.parse(text);
            if (record == null) {
                if (!f.renameTo(new File(crashDir, name + ".unreadable"))) {
                    f.delete();
                }
                continue;
            }
            File dir = uniqueDir(crashDir, record.bundleName());
            String report = record.formatReport(fallbackTitle, fallbackVersion);
            try {
                if (!dir.mkdirs()) {
                    continue;
                }
                write(new File(dir, REPORT_FILE), report);
                File raw = new File(dir, RAW_FILE);
                if (!f.renameTo(raw)) {
                    write(raw, text);
                    f.delete();
                }
            } catch (IOException e) {
                // The record stays pending, so the next start tries again in a fresh folder.
                discard(dir);
                continue;
            }
            if (newest == null || record.getLong("time_unix") >= newest.record.getLong("time_unix")) {
                newest = new Bundle(dir, record, report);
            }
        }
        return newest;
    }

    /** Removes a half made bundle and its two files. A folder that stays is skipped by uniqueDir. */
    private static void discard(File dir) {
        new File(dir, REPORT_FILE).delete();
        new File(dir, RAW_FILE).delete();
        dir.delete();
    }

    private static File uniqueDir(File parent, String base) {
        File dir = new File(parent, base);
        for (int i = 2; dir.exists() && i < 100; i++) {
            dir = new File(parent, base + "-" + i);
        }
        return dir;
    }

    static void write(File f, String text) throws IOException {
        try (OutputStream out = new FileOutputStream(f)) {
            out.write(text.getBytes(StandardCharsets.UTF_8));
            out.flush();
        }
    }

    static String read(File f) throws IOException {
        try (InputStream in = new FileInputStream(f)) {
            ByteArrayOutputStream bytes = new ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            int n;
            while ((n = in.read(buf)) > 0) {
                bytes.write(buf, 0, n);
            }
            return new String(bytes.toByteArray(), StandardCharsets.UTF_8);
        }
    }
}
