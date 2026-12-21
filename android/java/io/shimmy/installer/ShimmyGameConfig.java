// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import android.content.Context;
import android.content.pm.PackageManager;

import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Locale;
import java.util.Properties;

/**
 * Immutable settings of a game APK, read from {@code assets/shimmy-game.properties}, which
 * {@code cmake/ShimmyAndroidApk.cmake} writes.
 *
 * <p>Keys: gameId, title, extractorLibrary, accentRgb, issueUrl, supportUrl, mediaLabel,
 * mediaExtensions (comma separated), multiMedia, logoAsset, dataDir (default {@link #DEFAULT_DATA_DIR}),
 * dataMarkerFile, packSchemaVersion (default 1), captureStderrLog (default false) and targetActivityClass (default
 * {@link #DEFAULT_TARGET_ACTIVITY}).
 */
public final class ShimmyGameConfig {
    /** Asset the game APK carries its declarative config in. */
    public static final String PROPERTIES_ASSET = "shimmy-game.properties";

    /** The Activity ShimmyLaunchActivity starts when the port names none. */
    public static final String DEFAULT_TARGET_ACTIVITY = "io.shimmy.installer.ShimmyNativeGameActivity";

    /** The folder under filesDir the setup fills when the port names none. */
    public static final String DEFAULT_DATA_DIR = "game";

    /** Support page the Ko-fi badge opens at the end of setup when a port names none. */
    public static final String DEFAULT_SUPPORT_URL = "https://ko-fi.com/moalawi";

    /**
     * The clickable Ko-fi support badge, a PNG rasterized from the badge SVG that every game APK
     * carries in its assets. Nothing is fetched at run time.
     */
    public static final String SUPPORT_BADGE_ASSET = "shimmy-kofi-badge.png";
    /** The badge's accessible name, the text it shows. */
    public static final String SUPPORT_BADGE_LABEL = "Support me on Ko-fi";
    /** The badge's size in dp, the size of the badge SVG. */
    public static final int SUPPORT_BADGE_WIDTH_DP = 197;
    public static final int SUPPORT_BADGE_HEIGHT_DP = 28;

    private static final String RELATIVE_PATH = "[A-Za-z0-9._-]+(/[A-Za-z0-9._-]+)*";

    private final String gameId;
    private final String title;
    private final String extractorLibrary;
    private final int accentRgb;
    private final String issueUrl;
    private final String supportUrl;
    private final String mediaLabel;
    private final List<String> mediaExtensions;
    private final boolean multiMedia;
    private final String logoAsset;
    private final String dataDir;
    private final String dataMarkerFile;
    private final int packSchemaVersion;
    private final boolean captureStderrLog;
    private final String targetActivityClass;

    private ShimmyGameConfig(Properties p) {
        this.gameId = required(p, "gameId");
        this.title = required(p, "title");
        this.extractorLibrary = required(p, "extractorLibrary");
        if (!extractorLibrary.matches("[A-Za-z0-9_.+-]+")) {
            throw new IllegalArgumentException("extractorLibrary is a library name without lib and .so, not "
                + extractorLibrary);
        }
        String accent = trimmed(p, "accentRgb");
        this.accentRgb = accent == null ? 0x2563EB : parseRgb(accent, "accentRgb");
        this.issueUrl = trimmed(p, "issueUrl");
        String support = trimmed(p, "supportUrl");
        this.supportUrl = support == null ? DEFAULT_SUPPORT_URL : support;
        String label = trimmed(p, "mediaLabel");
        this.mediaLabel = label == null ? "Game media" : label;
        List<String> exts = new ArrayList<>();
        Collections.addAll(exts, splitList(p.getProperty("mediaExtensions")));
        this.mediaExtensions = Collections.unmodifiableList(exts);
        this.multiMedia = parseBoolean(p.getProperty("multiMedia"), false, "multiMedia");
        this.logoAsset = trimmed(p, "logoAsset");
        this.dataDir = relativePath(p, "dataDir", DEFAULT_DATA_DIR);
        this.dataMarkerFile = relativePath(p, "dataMarkerFile", null);
        this.packSchemaVersion = parsePackSchema(p.getProperty("packSchemaVersion"));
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

    /** The native extractor library name, without lib and .so. */
    public String getExtractorLibrary() {
        return extractorLibrary;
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

    /** The port's support page, or {@link #DEFAULT_SUPPORT_URL} when it names none. */
    public String getSupportUrl() {
        return supportUrl;
    }

    public String getMediaLabel() {
        return mediaLabel;
    }

    public List<String> getMediaExtensions() {
        return mediaExtensions;
    }

    /** True when the player may pick several media files, such as several ROM dumps. */
    public boolean isMultiMedia() {
        return multiMedia;
    }

    /** PNG asset the setup header shows, or null to show the launcher icon. */
    public String getLogoAsset() {
        return logoAsset;
    }

    /** Folder under filesDir that the setup fills and the game reads. */
    public String getDataDir() {
        return dataDir;
    }

    /** File inside the data folder that must exist for the game to start, or null. */
    public String getDataMarkerFile() {
        return dataMarkerFile;
    }

    /**
     * Layout version of the extracted data folder. A release that changes that layout raises it, and
     * the setup then replaces the old data and keeps user/. A release that only changes code keeps it.
     */
    public int getPackSchemaVersion() {
        return packSchemaVersion;
    }

    static int parsePackSchema(String text) {
        if (text == null || text.trim().isEmpty()) {
            return 1;
        }
        try {
            int v = Integer.parseInt(text.trim());
            if (v >= 1) {
                return v;
            }
        } catch (NumberFormatException ignored) {
            // falls through to the message below
        }
        throw new IllegalArgumentException("packSchemaVersion must be a positive whole number, not " + text.trim());
    }

    /** True when the game Activity copies native stderr to runtime.log and previous.log. */
    public boolean isCaptureStderrLog() {
        return captureStderrLog;
    }

    /** The Activity ShimmyLaunchActivity starts once the game data is in place. */
    public String getTargetActivityClass() {
        return targetActivityClass;
    }

    public boolean matchesMediaFilename(String filename) {
        if (filename == null || filename.isEmpty()) {
            return false;
        }
        if (mediaExtensions.isEmpty()) {
            return true;
        }
        String lower = filename.toLowerCase(Locale.ROOT);
        for (String ext : mediaExtensions) {
            String norm = ext.startsWith(".") ? ext.toLowerCase(Locale.ROOT) : ("." + ext.toLowerCase(Locale.ROOT));
            if (lower.endsWith(norm)) {
                return true;
            }
        }
        return false;
    }

    private static String relativePath(Properties p, String key, String fallback) {
        String v = trimmed(p, key);
        if (v == null) {
            return fallback;
        }
        while (v.endsWith("/")) {
            v = v.substring(0, v.length() - 1);
        }
        if (!v.matches(RELATIVE_PATH) || v.contains("..")) {
            throw new IllegalArgumentException(key + " must be a relative path inside filesDir, not "
                + p.getProperty(key));
        }
        return v;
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

    static String[] splitList(String text) {
        if (blankToNull(text) == null) {
            return new String[0];
        }
        List<String> out = new ArrayList<>();
        for (String part : text.split("[,;]")) {
            if (!part.trim().isEmpty()) {
                out.add(part.trim());
            }
        }
        return out.toArray(new String[0]);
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
