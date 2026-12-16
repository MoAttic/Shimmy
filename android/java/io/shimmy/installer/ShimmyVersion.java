// SPDX-License-Identifier: MIT
package io.shimmy.installer;

/**
 * Semantic version comparison matching Shimmy's C11 shimmy_compare_versions rules.
 */
public final class ShimmyVersion {
    public enum Relation {
        FRESH,
        UPGRADE,
        SAME,
        DOWNGRADE,
        UNKNOWN
    }

    public enum Tone {
        NEUTRAL,
        POSITIVE,
        WARNING
    }

    public static final class Summary {
        public final Relation relation;
        public final Tone tone;
        public final String label;

        public Summary(Relation relation, Tone tone, String label) {
            this.relation = relation;
            this.tone = tone;
            this.label = label;
        }
    }

    private static final class Parsed {
        long major;
        long minor;
        long patch;
        long commits;
        boolean hasPrerelease;
        String prerelease = "";
        boolean valid;
    }

    private ShimmyVersion() {
    }

    private static Parsed parse(String raw) {
        Parsed pv = new Parsed();
        if (raw == null) {
            return pv;
        }
        String s = raw.trim();
        if (s.isEmpty()) {
            return pv;
        }
        int idx = 0;
        if (s.charAt(idx) == 'v' || s.charAt(idx) == 'V') {
            idx++;
        }
        long[] out = new long[1];
        idx = readNumber(s, idx, out);
        if (idx < 0 || idx >= s.length() || s.charAt(idx) != '.') {
            return pv;
        }
        pv.major = out[0];
        idx++;

        idx = readNumber(s, idx, out);
        if (idx < 0) {
            return pv;
        }
        pv.minor = out[0];

        if (idx < s.length() && s.charAt(idx) == '.') {
            idx++;
            idx = readNumber(s, idx, out);
            if (idx < 0) {
                return pv;
            }
            pv.patch = out[0];
        }

        if (idx < s.length() && s.charAt(idx) == '-') {
            idx++;
            pv.hasPrerelease = true;
            int start = idx;
            while (idx < s.length() && s.charAt(idx) != '+' && !Character.isWhitespace(s.charAt(idx))) {
                idx++;
            }
            pv.prerelease = s.substring(start, idx);
        }

        if (idx < s.length() && s.charAt(idx) == '+') {
            idx++;
            int next = readNumber(s, idx, out);
            if (next > idx) {
                pv.commits = out[0];
            }
        }

        pv.valid = true;
        return pv;
    }

    private static int readNumber(String s, int pos, long[] out) {
        if (pos >= s.length() || !Character.isDigit(s.charAt(pos))) {
            return -1;
        }
        long v = 0;
        while (pos < s.length() && Character.isDigit(s.charAt(pos))) {
            int d = s.charAt(pos) - '0';
            if (v > (Long.MAX_VALUE - d) / 10L) {
                return -1;
            }
            v = v * 10L + d;
            pos++;
        }
        out[0] = v;
        return pos;
    }

    private static int compareParsed(Parsed a, Parsed b) {
        if (a.major != b.major) return Long.compare(a.major, b.major);
        if (a.minor != b.minor) return Long.compare(a.minor, b.minor);
        if (a.patch != b.patch) return Long.compare(a.patch, b.patch);
        if (a.hasPrerelease != b.hasPrerelease) return a.hasPrerelease ? -1 : 1;
        if (a.hasPrerelease) {
            int c = a.prerelease.compareTo(b.prerelease);
            if (c != 0) return c < 0 ? -1 : 1;
        }
        if (a.commits != b.commits) return Long.compare(a.commits, b.commits);
        return 0;
    }

    public static Summary compare(String installed, String target) {
        String inst = installed == null ? "" : installed.trim();
        String targ = target == null ? "" : target.trim();

        if (inst.isEmpty()) {
            return new Summary(Relation.FRESH, Tone.POSITIVE, "Fresh install");
        }
        if (targ.isEmpty()) {
            return new Summary(Relation.UNKNOWN, Tone.NEUTRAL, "Version unknown");
        }
        Parsed a = parse(inst);
        Parsed b = parse(targ);
        if (!a.valid || !b.valid) {
            if (inst.equals(targ)) {
                return new Summary(Relation.SAME, Tone.NEUTRAL, "Reinstall same version");
            }
            return new Summary(Relation.UNKNOWN, Tone.NEUTRAL, "Version differs");
        }
        int cmp = compareParsed(a, b);
        if (cmp < 0) {
            return new Summary(Relation.UPGRADE, Tone.POSITIVE, "Upgrade");
        }
        if (cmp > 0) {
            return new Summary(Relation.DOWNGRADE, Tone.WARNING, "Downgrade");
        }
        if (!inst.equals(targ)) {
            return new Summary(Relation.SAME, Tone.NEUTRAL, "Update build");
        }
        return new Summary(Relation.SAME, Tone.NEUTRAL, "Reinstall same version");
    }
}
