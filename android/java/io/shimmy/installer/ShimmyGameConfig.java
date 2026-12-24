// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import android.content.Context;
import android.content.pm.PackageManager;

import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.Locale;
import java.util.Properties;

/**
 * Immutable settings of a game APK, read from {@code assets/shimmy-game.properties}, which
 * {@code cmake/ShimmyAndroidApk.cmake} writes.
 *
 * <p>Keys: gameId, title, accentRgb, issueUrl, captureStderrLog (default false) and targetActivityClass (default
 * {@link #DEFAULT_TARGET_ACTIVITY}).
 */
public final class ShimmyGameConfig {
    /** Asset the game APK carries its declarative config in. */
    public static final String PROPERTIES_ASSET = "shimmy-game.properties";

    /** The Activity ShimmyLaunchActivity starts when the port names none. */
    public static final String DEFAULT_TARGET_ACTIVITY = "io.shimmy.installer.ShimmyNativeGameActivity";

    private final String gameId;
    private final String title;
    private final int accentRgb;
    private final String issueUrl;
    private final boolean captureStderrLog;
    private final String targetActivityClass;

    private ShimmyGameConfig(Properties p) {
        this.gameId = required(p, "gameId");
        this.title = required(p, "title");
        String accent = trimmed(p, "accentRgb");
        this.accentRgb = accent == null ? 0x2563EB : parseRgb(accent, "accentRgb");
        this.issueUrl = trimmed(p, "issueUrl");
        this.captureStderrLog = parseBoolean(p.getProperty("captureStderrLog"), false, "captureStderrLog");
        String target = trimmed(p, "targetActivityClass");
        if (target == null) {
            target = DEFAULT_TARGET_ACTIVITY;
        } else if (!target.matches("[A-Za-z_$][A-Za-z0-9_$]*(\\.[A-Za-z_$][A-Za-z0-9_$]*)+")) {
            throw new IllegalArgumentException("targetActivityClass must be a fully qualified class name, not "
                + target);
        }
        this.targetActivityClass = target;
    }

    /**
     * Reads a config from properties text, as UTF-8.
     *
     * @throws IllegalArgumentException when a key is missing or malformed; the message names it
     */
    public static ShimmyGameConfig fromProperties(InputStream in) throws IOException {
        if (in == null) {
            throw new IllegalArgumentException("Game properties stream is null.");
        }
        Properties p = new Properties();
        p.load(new InputStreamReader(in, StandardCharsets.UTF_8));
        return new ShimmyGameConfig(p);
    }

    /** Reads {@code assets/shimmy-game.properties} of the running game. */
    public static ShimmyGameConfig fromAssets(Context context) {
        try (InputStream in = context.getAssets().open(PROPERTIES_ASSET)) {
            return fromProperties(in);
        } catch (IOException e) {
            throw new IllegalStateException("Missing game settings. Rebuild the game APK.", e);
        }
    }

    /** The versionName of the running game, or "0" when the system has none. */
    public static String versionName(Context context) {
        try {
            String v = context.getPackageManager().getPackageInfo(context.getPackageName(), 0).versionName;
            return blankToNull(v) == null ? "0" : v.trim();
        } catch (PackageManager.NameNotFoundException e) {
            return "0";
        }
    }

    public String getGameId() {
        return gameId;
    }

    public String getTitle() {
        return title;
    }

    public int getAccentRgb() {
        return accentRgb;
    }

    public int getAccentArgb() {
        return 0xFF000000 | accentRgb;
    }

    /** New issue page of the port, or null. */
    public String getIssueUrl() {
        return issueUrl;
    }

    /** True when the game Activity copies native stderr to runtime.log and previous.log. */
    public boolean isCaptureStderrLog() {
        return captureStderrLog;
    }

    /** The Activity ShimmyLaunchActivity starts. */
    public String getTargetActivityClass() {
        return targetActivityClass;
    }

    /** Parses 0xRRGGBB, #RRGGBB or RRGGBB. */
    static int parseRgb(String text, String key) {
        String t = text.trim();
        if (t.startsWith("#")) {
            t = t.substring(1);
        } else if (t.startsWith("0x") || t.startsWith("0X")) {
            t = t.substring(2);
        }
        if (!t.matches("[0-9A-Fa-f]{6}")) {
            throw new IllegalArgumentException(key + " must be six hex digits such as 0x2563EB, not " + text);
        }
        return Integer.parseInt(t, 16);
    }

    static boolean parseBoolean(String text, boolean fallback, String key) {
        if (blankToNull(text) == null) {
            return fallback;
        }
        String t = text.trim().toLowerCase(Locale.ROOT);
        if (t.equals("true") || t.equals("1") || t.equals("yes") || t.equals("on")) {
            return true;
        }
        if (t.equals("false") || t.equals("0") || t.equals("no") || t.equals("off")) {
            return false;
        }
        throw new IllegalArgumentException(key + " must be true or false, not " + text);
    }

    static String blankToNull(String s) {
        return s == null || s.trim().isEmpty() ? null : s;
    }

    private static String required(Properties p, String key) {
        String v = trimmed(p, key);
        if (v == null) {
            throw new IllegalArgumentException(key + " must not be empty");
        }
        return v;
    }

    private static String trimmed(Properties p, String key) {
        String v = blankToNull(p.getProperty(key));
        return v == null ? null : v.trim();
    }
}
