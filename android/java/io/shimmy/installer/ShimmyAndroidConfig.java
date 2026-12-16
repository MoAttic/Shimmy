// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Locale;

/**
 * Immutable configuration describing a game port for the pure Android SDK Shimmy installer.
 */
public final class ShimmyAndroidConfig {
    /** Support page linked at the end of install and uninstall when a port names none. */
    public static final String DEFAULT_SUPPORT_URL = "https://ko-fi.com/moalawi";
    /** Caption shown above the support link. */
    public static final String SUPPORT_CAPTION = "Support the developer";

    private final String gameId;
    private final String title;
    private final String installerPackageId;
    private final String gamePackageId;
    private final String targetVersion;
    private final int accentRgb;
    private final String mediaLabel;
    private final List<String> mediaExtensions;
    private final String logoAsset;
    private final String templateApkAsset;
    private final ShimmyMediaExtractor extractor;
    private final String supportUrl;
    private final String gameIconAsset;

    private ShimmyAndroidConfig(Builder b) {
        this.gameId = b.gameId;
        this.title = b.title;
        this.installerPackageId = b.installerPackageId;
        this.gamePackageId = b.gamePackageId;
        this.targetVersion = b.targetVersion;
        this.accentRgb = b.accentRgb & 0x00FFFFFF;
        this.mediaLabel = b.mediaLabel;
        this.mediaExtensions = Collections.unmodifiableList(new ArrayList<>(b.mediaExtensions));
        this.logoAsset = b.logoAsset;
        this.templateApkAsset = b.templateApkAsset;
        this.extractor = b.extractor;
        this.supportUrl = (b.supportUrl == null || b.supportUrl.trim().isEmpty())
            ? DEFAULT_SUPPORT_URL : b.supportUrl.trim();
        this.gameIconAsset = b.gameIconAsset;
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

    /**
     * The PNG asset a header shows: the installer logo first, or the game icon first when preferGame
     * is set. Null when the port has neither, and the header keeps a plain accent square.
     */
    public String headerIconAsset(boolean preferGame) {
        String first = preferGame ? gameIconAsset : logoAsset;
        String second = preferGame ? logoAsset : gameIconAsset;
        if (first != null && !first.trim().isEmpty()) {
            return first;
        }
        if (second != null && !second.trim().isEmpty()) {
            return second;
        }
        return null;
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
            if (ext == null || ext.isEmpty()) {
                continue;
            }
            String norm = ext.startsWith(".") ? ext.toLowerCase(Locale.ROOT) : ("." + ext.toLowerCase(Locale.ROOT));
            if (lower.endsWith(norm)) {
                return true;
            }
        }
        return false;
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
        private String logoAsset;
        private String templateApkAsset;
        private ShimmyMediaExtractor extractor;
        private String supportUrl;
        private String gameIconAsset;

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

        public ShimmyAndroidConfig build() {
            requireNonEmpty(gameId, "gameId");
            requireNonEmpty(title, "title");
            requireNonEmpty(installerPackageId, "installerPackageId");
            requireNonEmpty(gamePackageId, "gamePackageId");
            requireNonEmpty(targetVersion, "targetVersion");
            requireNonEmpty(templateApkAsset, "templateApkAsset");
            if (installerPackageId.equals(gamePackageId)) {
                throw new IllegalArgumentException("installerPackageId and gamePackageId must be distinct");
            }
            if (extractor == null) {
                throw new IllegalArgumentException("extractor callback is required");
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
