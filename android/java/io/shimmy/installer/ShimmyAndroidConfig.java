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
 * Immutable configuration describing a game port for the pure Android SDK Shimmy installer.
 *
 * <p>A port declares it in {@code assets/shimmy-installer.properties}, which
 * {@code cmake/ShimmyAndroidApk.cmake} writes, and the installer reads it with
 * {@link #fromAssets(Context)}. The keys are the field names: gameId, title, installerPackageId,
 * gamePackageId, accentRgb, mediaLabel, mediaExtensions (comma separated), multiMedia, logoAsset,
 * gameIconAsset, templateApkAsset, generatedApkName, signingName, nativeLibrary, issueUrl and
 * supportUrl.
 */
public final class ShimmyAndroidConfig {
    /** Support page the Ko-fi badge opens at the end of install and uninstall when a port names none. */
    public static final String DEFAULT_SUPPORT_URL = "https://ko-fi.com/moalawi";

    /**
     * The clickable Ko-fi support badge, a PNG rasterized from the badge SVG that every installer
     * APK carries in its assets. Nothing is fetched at run time.
     */
    public static final String SUPPORT_BADGE_ASSET = "shimmy-kofi-badge.png";
    /** The badge's accessible name, the text it shows. */
    public static final String SUPPORT_BADGE_LABEL = "Support me on Ko-fi";
    /** The badge's size in dp, the size of the badge SVG. */
    public static final int SUPPORT_BADGE_WIDTH_DP = 197;
    public static final int SUPPORT_BADGE_HEIGHT_DP = 28;

    /** Asset the installer APK carries its declarative config in. */
    public static final String PROPERTIES_ASSET = "shimmy-installer.properties";

    private final String gameId;
    private final String title;
    private final String installerPackageId;
    private final String gamePackageId;
    private final String targetVersion;
    private final int accentRgb;
    private final String mediaLabel;
    private final List<String> mediaExtensions;
    private final boolean multiMedia;
    private final String logoAsset;
    private final String templateApkAsset;
    private final ShimmyMediaExtractor extractor;
    private final String supportUrl;
    private final String gameIconAsset;
    private final String generatedApkName;
    private final String signingName;
    private final String nativeLibrary;
    private final String issueUrl;

    private ShimmyAndroidConfig(Builder b) {
        this.gameId = b.gameId.trim();
        this.title = b.title.trim();
        this.installerPackageId = b.installerPackageId.trim();
        this.gamePackageId = b.gamePackageId.trim();
        this.targetVersion = b.targetVersion.trim();
        this.accentRgb = b.accentRgb & 0x00FFFFFF;
        this.mediaLabel = b.mediaLabel;
        this.mediaExtensions = Collections.unmodifiableList(new ArrayList<>(b.mediaExtensions));
        this.multiMedia = b.multiMedia;
        this.logoAsset = blankToNull(b.logoAsset);
        this.templateApkAsset = b.templateApkAsset.trim();
        this.extractor = b.extractor;
        this.supportUrl = blankToNull(b.supportUrl) == null ? DEFAULT_SUPPORT_URL : b.supportUrl.trim();
        this.gameIconAsset = blankToNull(b.gameIconAsset);
        this.generatedApkName = blankToNull(b.generatedApkName) == null
            ? this.gameId + ".apk" : b.generatedApkName.trim();
        this.signingName = blankToNull(b.signingName) == null ? this.title : b.signingName.trim();
        this.nativeLibrary = blankToNull(b.nativeLibrary);
        this.issueUrl = blankToNull(b.issueUrl);
    }

    /**
     * Reads a config from properties text.
     *
     * @param in the properties stream, read as UTF-8
     * @param targetVersion the version the installer installs, normally its own versionName
     * @param extractor the media extractor, or null to bind {@link ShimmyNativeExtractor} to the
     *     {@code nativeLibrary} key
     * @throws IOException when the stream cannot be read
     * @throws IllegalArgumentException when a key is missing or malformed; the message names it
     */
    public static ShimmyAndroidConfig fromProperties(InputStream in, String targetVersion,
                                                     ShimmyMediaExtractor extractor) throws IOException {
        if (in == null) {
            throw new IllegalArgumentException("Installer properties stream is null.");
        }
        return fromProperties(load(in), targetVersion, extractor);
    }

    private static Properties load(InputStream in) throws IOException {
        Properties p = new Properties();
        p.load(new InputStreamReader(in, StandardCharsets.UTF_8));
        return p;
    }

    private static ShimmyAndroidConfig fromProperties(Properties p, String targetVersion,
                                                      ShimmyMediaExtractor extractor) {
        Builder b = new Builder()
            .gameId(p.getProperty("gameId"))
            .title(p.getProperty("title"))
            .installerPackageId(p.getProperty("installerPackageId"))
            .gamePackageId(p.getProperty("gamePackageId"))
            .targetVersion(targetVersion)
            .multiMedia(parseBoolean(p.getProperty("multiMedia"), false, "multiMedia"))
            .logoAsset(p.getProperty("logoAsset"))
            .gameIconAsset(p.getProperty("gameIconAsset"))
            .templateApkAsset(p.getProperty("templateApkAsset"))
            .generatedApkName(p.getProperty("generatedApkName"))
            .signingName(p.getProperty("signingName"))
            .nativeLibrary(p.getProperty("nativeLibrary"))
            .issueUrl(p.getProperty("issueUrl"))
            .supportUrl(p.getProperty("supportUrl"));
        String accent = p.getProperty("accentRgb");
        if (blankToNull(accent) != null) {
            b.accentRgb(parseRgb(accent, "accentRgb"));
        }
        String label = p.getProperty("mediaLabel");
        if (blankToNull(label) != null) {
            b.mediaLabel(label.trim());
        }
        b.mediaExtensions(splitList(p.getProperty("mediaExtensions")));
        if (extractor != null) {
            b.extractor(extractor);
        } else if (blankToNull(p.getProperty("nativeLibrary")) != null) {
            b.extractor(new ShimmyNativeExtractor(p.getProperty("nativeLibrary").trim()));
        }
        return b.build();
    }

    /**
     * Reads {@code assets/shimmy-installer.properties} of the running installer. The target
     * version is the installer's own versionName, the installer package defaults to the running
     * package, and the extractor binds the {@code nativeLibrary} key.
     */
    public static ShimmyAndroidConfig fromAssets(Context context) {
        String version = packageVersionName(context);
        Properties p;
        try (InputStream in = context.getAssets().open(PROPERTIES_ASSET)) {
            p = load(in);
        } catch (IOException e) {
            throw new IllegalStateException("Missing installer settings. Reinstall setup.", e);
        }
        if (blankToNull(p.getProperty("installerPackageId")) == null) {
            p.setProperty("installerPackageId", context.getPackageName());
        }
        return fromProperties(p, version, null);
    }

    /** The versionName of the running package, or "0" when the system has none. */
    static String packageVersionName(Context context) {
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

    public String getInstallerPackageId() {
        return installerPackageId;
    }

    public String getGamePackageId() {
        return gamePackageId;
    }

    public String getTargetVersion() {
        return targetVersion;
    }

    public int getAccentRgb() {
        return accentRgb;
    }

    public int getAccentArgb() {
        return 0xFF000000 | accentRgb;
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

    public String getLogoAsset() {
        return logoAsset;
    }

    public String getTemplateApkAsset() {
        return templateApkAsset;
    }

    public ShimmyMediaExtractor getExtractor() {
        return extractor;
    }

    public String getGameIconAsset() {
        return gameIconAsset;
    }

    /** File name of the generated game APK, gameId.apk by default. */
    public String getGeneratedApkName() {
        return generatedApkName;
    }

    /** Common name of the local signing certificate, the title by default. */
    public String getSigningName() {
        return signingName;
    }

    /** The native extractor library name, or null when the port supplies a Java extractor. */
    public String getNativeLibrary() {
        return nativeLibrary;
    }

    /** New issue page of the port, or null. */
    public String getIssueUrl() {
        return issueUrl;
    }

    /**
     * The PNG asset a header shows: the installer logo first, or the game icon first when preferGame
     * is set. Null when the port has neither, and the header keeps a plain accent square.
     */
    public String headerIconAsset(boolean preferGame) {
        String first = preferGame ? gameIconAsset : logoAsset;
        String second = preferGame ? logoAsset : gameIconAsset;
        if (first != null) {
            return first;
        }
        return second;
    }

    /** The port's support page, or {@link #DEFAULT_SUPPORT_URL} when it names none. */
    public String getSupportUrl() {
        return supportUrl;
    }

    /**
     * The support link the uninstall screen shows once the installer files are removed, or null
     * while some could not be removed.
     */
    public String supportLinkAfterUninstall(int failedFiles) {
        return failedFiles == 0 ? supportUrl : null;
    }

    public String getFileProviderAuthority() {
        return installerPackageId + ".shimmy.apkprovider";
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

    public static final class Builder {
        private String gameId;
        private String title;
        private String installerPackageId;
        private String gamePackageId;
        private String targetVersion;
        private int accentRgb = 0x2563EB;
        private String mediaLabel = "Game media";
        private final List<String> mediaExtensions = new ArrayList<>();
        private boolean multiMedia;
        private String logoAsset;
        private String templateApkAsset;
        private ShimmyMediaExtractor extractor;
        private String supportUrl;
        private String gameIconAsset;
        private String generatedApkName;
        private String signingName;
        private String nativeLibrary;
        private String issueUrl;

        public Builder gameId(String gameId) {
            this.gameId = gameId;
            return this;
        }

        public Builder title(String title) {
            this.title = title;
            return this;
        }

        public Builder installerPackageId(String installerPackageId) {
            this.installerPackageId = installerPackageId;
            return this;
        }

        public Builder gamePackageId(String gamePackageId) {
            this.gamePackageId = gamePackageId;
            return this;
        }

        public Builder targetVersion(String targetVersion) {
            this.targetVersion = targetVersion;
            return this;
        }

        public Builder accentRgb(int accentRgb) {
            this.accentRgb = accentRgb & 0x00FFFFFF;
            return this;
        }

        public Builder mediaLabel(String mediaLabel) {
            this.mediaLabel = mediaLabel;
            return this;
        }

        public Builder mediaExtensions(String... extensions) {
            this.mediaExtensions.clear();
            if (extensions != null) {
                for (String ext : extensions) {
                    if (ext != null && !ext.trim().isEmpty()) {
                        this.mediaExtensions.add(ext.trim());
                    }
                }
            }
            return this;
        }

        /** Lets the player pick several media files at once. False by default. */
        public Builder multiMedia(boolean multiMedia) {
            this.multiMedia = multiMedia;
            return this;
        }

        public Builder logoAsset(String logoAsset) {
            this.logoAsset = logoAsset;
            return this;
        }

        public Builder templateApkAsset(String templateApkAsset) {
            this.templateApkAsset = templateApkAsset;
            return this;
        }

        public Builder extractor(ShimmyMediaExtractor extractor) {
            this.extractor = extractor;
            return this;
        }

        /** PNG asset of the game icon, shown in the uninstaller header. */
        public Builder gameIconAsset(String gameIconAsset) {
            this.gameIconAsset = gameIconAsset;
            return this;
        }

        /** Support page for the end of install and uninstall. Null or blank keeps the default. */
        public Builder supportUrl(String supportUrl) {
            this.supportUrl = supportUrl;
            return this;
        }

        /** File name of the generated game APK. Null or blank keeps gameId.apk. */
        public Builder generatedApkName(String generatedApkName) {
            this.generatedApkName = generatedApkName;
            return this;
        }

        /** Common name of the local signing certificate. Null or blank keeps the title. */
        public Builder signingName(String signingName) {
            this.signingName = signingName;
            return this;
        }

        /** Name of the native extractor library, without lib and .so. */
        public Builder nativeLibrary(String nativeLibrary) {
            this.nativeLibrary = nativeLibrary;
            return this;
        }

        /** New issue page of the port. */
        public Builder issueUrl(String issueUrl) {
            this.issueUrl = issueUrl;
            return this;
        }

        public ShimmyAndroidConfig build() {
            requireNonEmpty(gameId, "gameId");
            requireNonEmpty(title, "title");
            requireNonEmpty(installerPackageId, "installerPackageId");
            requireNonEmpty(gamePackageId, "gamePackageId");
            requireNonEmpty(targetVersion, "targetVersion");
            requireNonEmpty(templateApkAsset, "templateApkAsset");
            if (installerPackageId.trim().equals(gamePackageId.trim())) {
                throw new IllegalArgumentException("installerPackageId and gamePackageId must be distinct");
            }
            if (generatedApkName != null && !generatedApkName.trim().isEmpty()
                && !generatedApkName.trim().matches("[A-Za-z0-9._-]+\\.apk")) {
                throw new IllegalArgumentException("generatedApkName must be a plain file name ending in .apk");
            }
            if (extractor == null) {
                throw new IllegalArgumentException("extractor callback is required. Set nativeLibrary or pass one.");
            }
            return new ShimmyAndroidConfig(this);
        }

        private static void requireNonEmpty(String val, String field) {
            if (val == null || val.trim().isEmpty()) {
                throw new IllegalArgumentException(field + " must not be empty");
            }
        }
    }
}
