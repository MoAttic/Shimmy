// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.security.GeneralSecurityException;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;

/**
 * Builds the signed game APK on the device: the template APK, the extracted media under
 * {@code assets/}, the extracted game icon, then an APK Signature Scheme v2 signature that is
 * verified before the APK is published.
 */
public final class ShimmyGameApk {
    /** Asset name the extracted game icon is stored under. */
    public static final String ICON_ASSET = "assets/shimmy_game_icon.png";

    private ShimmyGameApk() {
    }

    /**
     * @param template the game template APK
     * @param stageDir the extracted media, packed under assets/
     * @param iconPng the extracted icon, or null to keep the template icons
     * @param launcherIcons per resource icon overrides, see
     *     {@link ShimmyApkZipBuilder#overrideLauncherIcons(Map)}, or null
     * @param key the local signing key
     * @param unsignedApk scratch file, deleted on return
     * @param signedApk the published APK
     * @return the template entries the icon replaced
     */
    public static List<String> build(InputStream template, File stageDir, byte[] iconPng,
                                     Map<String, byte[]> launcherIcons, ShimmyLocalSigningKey key,
                                     File unsignedApk, File signedApk)
        throws IOException, GeneralSecurityException {
        List<String> replaced = new ArrayList<>();
        File tmp = new File(signedApk.getAbsoluteFile().getParentFile(), signedApk.getName() + ".tmp");
        try {
            ShimmyApkZipBuilder builder = new ShimmyApkZipBuilder();
            builder.importTemplateApk(template);
            builder.addDirectory("assets", stageDir, true);
            if (iconPng != null && iconPng.length >= 8) {
                builder.addStoredEntry(ICON_ASSET, iconPng, ShimmyApkZipBuilder.ALIGN_16K);
                replaced.addAll(builder.replaceAllLauncherIcons(iconPng));
            }
            if (launcherIcons != null && !launcherIcons.isEmpty()) {
                replaced.addAll(builder.overrideLauncherIcons(launcherIcons));
            }
            builder.writeTo(unsignedApk);
            ShimmyApkV2Signer.sign(unsignedApk, tmp, key);
            if (!ShimmyApkV2Signer.verifyV2(tmp)) {
                throw new IOException("The game APK failed its signature check. Build it again.");
            }
            if (signedApk.exists() && !signedApk.delete()) {
                throw new IOException("Cannot replace " + signedApk);
            }
            if (!tmp.renameTo(signedApk)) {
                throw new IOException("Cannot write " + signedApk);
            }
            return replaced;
        } finally {
            unsignedApk.delete();
            tmp.delete();
        }
    }
}
