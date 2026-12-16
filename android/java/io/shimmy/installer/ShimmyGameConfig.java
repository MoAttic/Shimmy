// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import android.content.Context;

import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.Properties;

/**
 * Immutable game APK settings, read from {@code assets/shimmy-game.properties}, which
 * {@code cmake/ShimmyAndroidApk.cmake} writes.
 *
 * <p>Keys: gameId, title, accentRgb, issueUrl, captureStderrLog (default false), unpackAssetDir,
 * unpackMarkerFile and targetActivityClass (default {@link #DEFAULT_TARGET_ACTIVITY}).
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
    private final String unpackAssetDir;
    private final String unpackMarkerFile;
    private final String targetActivityClass;

    private ShimmyGameConfig(String gameId, String title, int accentRgb, String issueUrl,
                             boolean captureStderrLog, String unpackAssetDir, String unpackMarkerFile,
                             String targetActivityClass) {
        this.gameId = gameId;
        this.title = title;
        this.accentRgb = accentRgb & 0x00FFFFFF;
        this.issueUrl = issueUrl;
        this.captureStderrLog = captureStderrLog;
        this.unpackAssetDir = unpackAssetDir;
        this.unpackMarkerFile = unpackMarkerFile;
        this.targetActivityClass = targetActivityClass;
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
        String gameId = required(p, "gameId");
        String title = required(p, "title");
        String accent = ShimmyAndroidConfig.blankToNull(p.getProperty("accentRgb"));
        int rgb = accent == null ? 0x2563EB : ShimmyAndroidConfig.parseRgb(accent, "accentRgb");
        String issueUrl = trimmed(p, "issueUrl");
        boolean capture = ShimmyAndroidConfig.parseBoolean(p.getProperty("captureStderrLog"), false,
            "captureStderrLog");
        String unpackDir = trimmed(p, "unpackAssetDir");
        if (unpackDir != null) {
            while (unpackDir.endsWith("/")) {
                unpackDir = unpackDir.substring(0, unpackDir.length() - 1);
            }
            if (!unpackDir.matches("[A-Za-z0-9._-]+(/[A-Za-z0-9._-]+)*") || unpackDir.contains("..")) {
                throw new IllegalArgumentException("unpackAssetDir must be a relative asset folder, not "
                    + p.getProperty("unpackAssetDir"));
            }
        }
        String marker = trimmed(p, "unpackMarkerFile");
        if (marker != null && unpackDir == null) {
            throw new IllegalArgumentException("unpackMarkerFile needs unpackAssetDir");
        }
        if (marker != null && (marker.contains("/") || marker.contains(".."))) {
            throw new IllegalArgumentException("unpackMarkerFile must be a file name inside unpackAssetDir");
        }
        String target = trimmed(p, "targetActivityClass");
        if (target == null) {
            target = DEFAULT_TARGET_ACTIVITY;
        } else if (!target.matches("[A-Za-z_$][A-Za-z0-9_$]*(\\.[A-Za-z_$][A-Za-z0-9_$]*)+")) {
            throw new IllegalArgumentException("targetActivityClass must be a fully qualified class name, not "
                + target);
        }
        return new ShimmyGameConfig(gameId, title, rgb, issueUrl, capture, unpackDir, marker, target);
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
        return ShimmyAndroidConfig.packageVersionName(context);
    }

    private static String required(Properties p, String key) {
        String v = trimmed(p, key);
        if (v == null) {
            throw new IllegalArgumentException(key + " must not be empty");
        }
        return v;
    }

    private static String trimmed(Properties p, String key) {
        String v = ShimmyAndroidConfig.blankToNull(p.getProperty(key));
        return v == null ? null : v.trim();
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

    /** New issue page of the port, or null. */
    public String getIssueUrl() {
        return issueUrl;
    }

    /** True when the game Activity copies native stderr to runtime.log and previous.log. */
    public boolean isCaptureStderrLog() {
        return captureStderrLog;
    }

    /** Asset folder unpacked into filesDir on first start, or null when the game reads assets in place. */
    public String getUnpackAssetDir() {
        return unpackAssetDir;
    }

    /** File the unpacked folder must hold for the game to start, or null. */
    public String getUnpackMarkerFile() {
        return unpackMarkerFile;
    }

    /** The Activity ShimmyLaunchActivity starts. */
    public String getTargetActivityClass() {
        return targetActivityClass;
    }
}
