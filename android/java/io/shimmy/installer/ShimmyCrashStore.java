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
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Date;
import java.util.List;
import java.util.Locale;
import java.util.TimeZone;
import java.util.regex.Pattern;

/**
 * Pending crash records and crash bundles on disk. Pure JVM.
 *
 * <p>The uncaught exception handler writes one pending record synchronously and then hands the
 * exception to the previous handler, which ends the process. No timer, no Activity start and no
 * second process is involved in the crashing path. The next start calls {@link #collect} and shows
 * the newest bundle in {@code ShimmyCrashReportActivity}. Dismissed bundles stay, up to
 * {@link #MAX_RETAINED}.
 */
public final class ShimmyCrashStore {
    public static final String PENDING_PREFIX = "pending-";
    public static final String PENDING_SUFFIX = ".crash";
    public static final String REPORT_FILE = "report.txt";
    public static final String RAW_FILE = "crash.txt";
    public static final String UNREADABLE_SUFFIX = ".unreadable";
    /** Bundles kept, and set aside records kept. The oldest past this go. */
    public static final int MAX_RETAINED = 20;

    private static final String STAMP = "\\d{8}-\\d{6}-";
    private static final Pattern BUNDLE_NAME = Pattern.compile(STAMP + "\\d+(-\\d+)?");
    private static final Pattern UNREADABLE_NAME = Pattern.compile(
        "(" + STAMP + ")?" + PENDING_PREFIX + ".*\\" + PENDING_SUFFIX + "\\" + UNREADABLE_SUFFIX);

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
     * renamed to {@code <UTC stamp>-<name>.unreadable} and never shown. Then the oldest bundles
     * and set aside records past {@link #MAX_RETAINED} are removed.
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
                if (!f.renameTo(new File(crashDir, stampNow() + "-" + name + UNREADABLE_SUFFIX))) {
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
        prune(crashDir, newest == null ? null : newest.dir.getName());
        return newest;
    }

    private static String stampNow() {
        SimpleDateFormat fmt = new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US);
        fmt.setTimeZone(TimeZone.getTimeZone("UTC"));
        return fmt.format(new Date());
    }

    /** Holds bundles and set aside records to the cap. keep is never removed. */
    private static void prune(File crashDir, String keep) {
        File[] files = crashDir.listFiles();
        if (files == null) {
            return;
        }
        List<String> bundles = new ArrayList<>();
        List<String> unreadable = new ArrayList<>();
        for (File f : files) {
            String name = f.getName();
            if (f.isDirectory() && BUNDLE_NAME.matcher(name).matches() && !isLink(crashDir, f)) {
                bundles.add(name);
            } else if (f.isFile() && UNREADABLE_NAME.matcher(name).matches()) {
                unreadable.add(name);
            }
        }
        removeOldest(crashDir, bundles, keep);
        removeOldest(crashDir, unreadable, null);
    }

    /** Removes the oldest names past the cap. A name without a stamp is older than any stamp. */
    private static void removeOldest(File crashDir, List<String> names, String keep) {
        Collections.sort(names, (a, b) -> {
            boolean bare = a.startsWith(PENDING_PREFIX);
            if (bare != b.startsWith(PENDING_PREFIX)) {
                return bare ? -1 : 1;
            }
            return a.compareTo(b);
        });
        int excess = names.size() - MAX_RETAINED;
        for (String name : names) {
            if (excess <= 0) {
                break;
            }
            if (name.equals(keep)) {
                continue;
            }
            File entry = new File(crashDir, name);
            // A bundle holds only files. A link among them is removed, never followed.
            File[] inside = entry.listFiles();
            if (inside != null) {
                for (File child : inside) {
                    child.delete();
                }
            }
            entry.delete();
            excess--;
        }
    }

    /** True when entry leads somewhere else than its own place in parent. */
    private static boolean isLink(File parent, File entry) {
        try {
            return !entry.getCanonicalFile().equals(new File(parent.getCanonicalFile(), entry.getName()));
        } catch (IOException e) {
            return true;
        }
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
