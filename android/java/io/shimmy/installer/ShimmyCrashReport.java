// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import java.io.PrintWriter;
import java.io.StringWriter;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Date;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.TimeZone;

/**
 * One crash record in the shared Shimmy format ({@code shimmy-crash-1}, one {@code key=value} per
 * line). The native signal handler writes the same format, so a native crash and a Java crash on
 * Android both reach the same report Activity. Pure JVM: no Android class is used here.
 */
public final class ShimmyCrashReport {
    public static final String FORMAT = "shimmy-crash-1";

    private final Map<String, String> fields;
    private final List<String> stack;
    private final List<String> registers;
    private final List<String> stackWords;
    private final List<String> backtrace;
    private final List<String> modules;

    private ShimmyCrashReport(Map<String, String> fields,
                              List<String> stack,
                              List<String> registers,
                              List<String> stackWords,
                              List<String> backtrace,
                              List<String> modules) {
        this.fields = fields;
        this.stack = stack;
        this.registers = registers;
        this.stackWords = stackWords;
        this.backtrace = backtrace;
        this.modules = modules;
    }

    /** Static facts about the running game, known before any crash. */
    public static final class Header {
        public final String gameId;
        public final String title;
        public final String version;
        public final String os;
        public final String arch;
        public final long pid;

        public Header(String gameId, String title, String version, String os, String arch, long pid) {
            this.gameId = gameId == null ? "" : gameId;
            this.title = title == null ? "" : title;
            this.version = version == null ? "" : version;
            this.os = os == null ? "" : os;
            this.arch = arch == null ? "" : arch;
            this.pid = pid;
        }
    }

    /** Builds a record for an uncaught Java exception. */
    public static ShimmyCrashReport fromThrowable(Header header, Thread thread, Throwable error, long timeUnix) {
        Map<String, String> f = new LinkedHashMap<>();
        f.put("format", FORMAT);
        f.put("game_id", header.gameId);
        f.put("title", header.title);
        f.put("version", header.version);
        f.put("platform", "android");
        f.put("os", header.os);
        f.put("arch", header.arch);
        f.put("pid", Long.toString(header.pid));
        f.put("time_unix", Long.toString(timeUnix));
        if (thread != null) {
            f.put("thread_id", Long.toString(thread.getId()));
            f.put("thread_name", thread.getName());
        }
        f.put("exception_class", error == null ? "unknown" : error.getClass().getName());
        String message = error == null ? null : error.getMessage();
        if (message != null) {
            f.put("exception_message", message);
        }
        List<String> lines = new ArrayList<>();
        if (error != null) {
            StringWriter sw = new StringWriter();
            error.printStackTrace(new PrintWriter(sw));
            for (String line : sw.toString().split("\r?\n")) {
                if (!line.isEmpty()) {
                    lines.add(line);
                }
            }
        }
        f.put("end", "1");
        return new ShimmyCrashReport(f, lines, Collections.emptyList(), Collections.emptyList(),
            Collections.emptyList(), Collections.emptyList());
    }

    /** Parses record text. Returns null when the format line is missing or foreign. */
    public static ShimmyCrashReport parse(String text) {
        if (text == null) {
            return null;
        }
        Map<String, String> f = new LinkedHashMap<>();
        List<String> lines = new ArrayList<>();
        List<String> regs = new ArrayList<>();
        List<String> words = new ArrayList<>();
        List<String> bt = new ArrayList<>();
        List<String> mods = new ArrayList<>();
        for (String raw : text.split("\n")) {
            String line = raw.endsWith("\r") ? raw.substring(0, raw.length() - 1) : raw;
            int eq = line.indexOf('=');
            if (eq <= 0) {
                continue;
            }
            String key = line.substring(0, eq);
            String value = line.substring(eq + 1);
            if (key.equals("stack")) {
                lines.add(value);
            } else if (key.equals("reg")) {
                regs.add(value);
            } else if (key.equals("stack_word")) {
                words.add(value);
            } else if (key.equals("backtrace")) {
                bt.add(value);
            } else if (key.equals("module")) {
                mods.add(value);
            } else {
                f.put(key, value);
            }
        }
        if (!FORMAT.equals(f.get("format"))) {
            return null;
        }
        return new ShimmyCrashReport(f, lines, regs, words, bt, mods);
    }

    /** Writes the record text. Every value stays on its own line. */
    public String toRecordText() {
        StringBuilder sb = new StringBuilder();
        for (Map.Entry<String, String> e : fields.entrySet()) {
            if (e.getKey().equals("end")) {
                continue;
            }
            sb.append(e.getKey()).append('=').append(oneLine(e.getValue())).append('\n');
        }
        for (String line : stack) {
            sb.append("stack=").append(oneLine(line)).append('\n');
        }
        for (String line : registers) {
            sb.append("reg=").append(oneLine(line)).append('\n');
        }
        for (String line : stackWords) {
            sb.append("stack_word=").append(oneLine(line)).append('\n');
        }
        for (String line : backtrace) {
            sb.append("backtrace=").append(oneLine(line)).append('\n');
        }
        for (String line : modules) {
            sb.append("module=").append(oneLine(line)).append('\n');
        }
        sb.append("end=1\n");
        return sb.toString();
    }

    public String get(String key) {
        String v = fields.get(key);
        return v == null ? "" : v;
    }

    public long getLong(String key) {
        String v = fields.get(key);
        if (v == null || v.isEmpty()) {
            return 0L;
        }
        try {
            return v.startsWith("0x") ? Long.parseUnsignedLong(v.substring(2), 16) : Long.parseLong(v);
        } catch (NumberFormatException e) {
            return 0L;
        }
    }

    public List<String> getStack() {
        return Collections.unmodifiableList(stack);
    }

    /** The crash screen summary under its heading. record may be null when the record is unreadable. */
    public static String summary(ShimmyCrashReport record) {
        return "The game stopped with " + (record != null ? record.what() : "an error")
            + ". A report was saved on this device.";
    }

    public List<String> getRegisters() {
        return Collections.unmodifiableList(registers);
    }

    public List<String> getStackWords() {
        return Collections.unmodifiableList(stackWords);
    }

    public List<String> getBacktrace() {
        return Collections.unmodifiableList(backtrace);
    }

    public List<String> getModules() {
        return Collections.unmodifiableList(modules);
    }

    /** What stopped the game: an exception class, a signal name, or a Windows exception name. */
    public String what() {
        if (!get("exception_class").isEmpty()) {
            return get("exception_class");
        }
        if (!get("signal_name").isEmpty()) {
            return get("signal_name");
        }
        if (!get("exception_name").isEmpty()) {
            return get("exception_name");
        }
        return "an error";
    }

    /** Folder name for this record's bundle: UTC stamp and pid. */
    public String bundleName() {
        SimpleDateFormat fmt = new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US);
        fmt.setTimeZone(TimeZone.getTimeZone("UTC"));
        return fmt.format(new Date(getLong("time_unix") * 1000L)) + "-" + getLong("pid");
    }

    /** The readable report the dialog shows and copies. */
    public String formatReport(String fallbackTitle, String fallbackVersion) {
        String title = pick(get("title"), fallbackTitle, "Game");
        String version = pick(get("version"), fallbackVersion, "unknown");
        SimpleDateFormat fmt = new SimpleDateFormat("yyyy-MM-dd HH:mm:ss 'UTC'", Locale.US);
        fmt.setTimeZone(TimeZone.getTimeZone("UTC"));
        StringBuilder sb = new StringBuilder();
        sb.append(title).append(" crash report\n\n");
        sb.append("Game: ").append(title).append(' ').append(version).append(" (")
            .append(pick(get("game_id"), null, "unknown")).append(")\n");
        if (!get("build_commit").isEmpty()) {
            sb.append("Build commit: ").append(get("build_commit")).append('\n');
        }
        sb.append("Platform: ").append(pick(get("platform"), null, "unknown")).append(", ")
            .append(pick(get("os"), null, "unknown")).append(", ")
            .append(pick(get("arch"), null, "unknown")).append('\n');
        sb.append("Time: ").append(fmt.format(new Date(getLong("time_unix") * 1000L))).append('\n');
        sb.append("Process: ").append(getLong("pid")).append('\n');
        if (!get("thread_name").isEmpty()) {
            sb.append("Thread: ").append(get("thread_name")).append('\n');
        }
        if (!get("exception_class").isEmpty()) {
            sb.append("Exception: ").append(get("exception_class"));
            if (!get("exception_message").isEmpty()) {
                sb.append(": ").append(get("exception_message"));
            }
            sb.append('\n');
        } else if (!get("signal").isEmpty()) {
            sb.append("Signal: ").append(pick(get("signal_name"), null, "UNKNOWN")).append(" (")
                .append(get("signal")).append("), code ").append(pick(get("signal_code"), null, "0")).append('\n');
            sb.append("Fault address: ").append(pick(get("fault_address"), null, "0x0")).append('\n');
            if (!get("program_counter").isEmpty()) {
                sb.append("Program counter: ").append(get("program_counter")).append('\n');
            }
            if (!get("stack_pointer").isEmpty()) {
                sb.append("Stack pointer: ").append(get("stack_pointer")).append('\n');
            }
        }
        if (!registers.isEmpty()) {
            sb.append("\nRegisters:\n");
            for (String line : registers) {
                sb.append("  ").append(line).append('\n');
            }
        }
        if (!stackWords.isEmpty()) {
            sb.append("\nStack words (from SP):\n");
            for (int i = 0; i < stackWords.size(); i++) {
                sb.append("  [").append(i).append("] ").append(stackWords.get(i)).append('\n');
            }
        }
        if (!backtrace.isEmpty()) {
            sb.append("\nBacktrace:\n");
            for (int i = 0; i < backtrace.size(); i++) {
                sb.append("  #").append(i).append(' ').append(backtrace.get(i)).append('\n');
            }
        }
        if (!modules.isEmpty()) {
            sb.append("\nLoaded modules:\n");
            for (String line : modules) {
                sb.append("  ").append(line).append('\n');
            }
        }
        if (!stack.isEmpty()) {
            sb.append("\nStack:\n");
            for (String line : stack) {
                sb.append(line).append('\n');
            }
        }
        return sb.toString();
    }

    /** One line issue title, e.g. "Crash: java.lang.IllegalStateException in Example Game 1.2.0". */
    public String issueTitle(String fallbackTitle, String fallbackVersion) {
        String version = pick(get("version"), fallbackVersion, "");
        return "Crash: " + what() + " in " + pick(get("title"), fallbackTitle, "Game")
            + (version.isEmpty() ? "" : " " + version);
    }

    /**
     * Builds the issue link with title and body query parameters. The body is the report cut at
     * bodyLimit bytes on a line end. Returns null when issueUrl is empty.
     */
    public static String issueLink(String issueUrl, String title, String report, int bodyLimit) {
        if (issueUrl == null || issueUrl.isEmpty()) {
            return null;
        }
        StringBuilder sb = new StringBuilder(issueUrl);
        sb.append(issueUrl.indexOf('?') >= 0 ? '&' : '?').append("title=").append(encode(title));
        if (report != null && !report.isEmpty()) {
            byte[] bytes = report.getBytes(StandardCharsets.UTF_8);
            String body = report;
            if (bytes.length > bodyLimit) {
                int cut = bodyLimit;
                while (cut > 0 && bytes[cut - 1] != '\n') {
                    cut--;
                }
                if (cut == 0) {
                    cut = bodyLimit;
                    while (cut > 0 && (bytes[cut] & 0xC0) == 0x80) {
                        cut--;
                    }
                }
                body = new String(bytes, 0, cut, StandardCharsets.UTF_8)
                    + "\n(The full report is in the crash folder. Copy Report puts all of it on the clipboard.)\n";
            }
            sb.append("&body=").append(encode(body));
        }
        return sb.toString();
    }

    /** Percent encodes every byte outside A-Z a-z 0-9 - . _ ~ exactly like the C library. */
    public static String encode(String s) {
        StringBuilder sb = new StringBuilder();
        for (byte b : s.getBytes(StandardCharsets.UTF_8)) {
            int c = b & 0xFF;
            boolean plain = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
                || c == '-' || c == '.' || c == '_' || c == '~';
            if (plain) {
                sb.append((char) c);
            } else {
                sb.append('%').append(Character.toUpperCase(Character.forDigit(c >> 4, 16)))
                    .append(Character.toUpperCase(Character.forDigit(c & 15, 16)));
            }
        }
        return sb.toString();
    }

    private static String oneLine(String s) {
        return s == null ? "" : s.replace('\n', ' ').replace('\r', ' ');
    }

    private static String pick(String a, String b, String fallback) {
        if (a != null && !a.isEmpty()) {
            return a;
        }
        if (b != null && !b.isEmpty()) {
            return b;
        }
        return fallback;
    }
}
