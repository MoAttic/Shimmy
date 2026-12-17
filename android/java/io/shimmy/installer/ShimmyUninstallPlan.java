// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import java.io.File;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

/**
 * Android uninstall plan. Pure JVM.
 *
 * <p>Android always runs the Standard mode: the game is its own package and its saves live in that
 * package's private storage, which only the system uninstaller can remove. The plan therefore has
 * two parts:
 * <ul>
 *   <li>Installer side files Shimmy owns (staged media, built APKs, signing cache), which the plan
 *       removes directly. Keep User Data keeps the signing key so a reinstall can upgrade in place.</li>
 *   <li>The game package, which the system uninstaller removes. The game manifest template sets
 *       {@code android:hasFragileUserData="true"}, so the system dialog offers to keep the game's
 *       data. Keep User Data tells the player to tick it, Remove Everything to leave it clear.</li>
 * </ul>
 */
public final class ShimmyUninstallPlan {
    public enum Choice { KEEP_USER_DATA, REMOVE_EVERYTHING }

    /**
     * The action the installer manifest gives the uninstall Activity. The installer starts it with
     * this action scoped to its own package, so a port that subclasses the Activity still resolves
     * while the Activity stays unexported.
     */
    public static final String ACTION_OPEN = "io.shimmy.installer.action.UNINSTALL";

    /**
     * Installer side names under getFilesDir() and getCacheDir() that the installer creates. The
     * uninstall preview prints them, so they name the installer and never the library.
     */
    public static final String OUTPUT_DIR = "installer_out";
    public static final String SIGNING_DIR = "installer_signing";
    public static final String STAGE_DIR = "installer_stage";
    public static final String INPUT_PREFIX = "installer_input_";

    private final Choice choice;
    private final String gamePackageId;
    private final List<File> remove;
    private final List<File> keep;

    private ShimmyUninstallPlan(Choice choice, String gamePackageId, List<File> remove, List<File> keep) {
        this.choice = choice;
        this.gamePackageId = gamePackageId;
        this.remove = remove;
        this.keep = keep;
    }

    /**
     * Builds the plan from the installer's files and cache folders. Paths that do not exist are
     * left out.
     *
     * @param generatedApkName the game APK file name, see {@link ShimmyAndroidConfig#getGeneratedApkName()}
     */
    public static ShimmyUninstallPlan build(Choice choice, String gameId, String gamePackageId,
                                            String generatedApkName, File filesDir, File cacheDir,
                                            File apkOutDir) {
        List<File> remove = new ArrayList<>();
        List<File> keep = new ArrayList<>();
        addIfExists(remove, new File(cacheDir, STAGE_DIR));
        File[] cached = cacheDir == null ? null : cacheDir.listFiles();
        if (cached != null) {
            for (File f : cached) {
                String n = f.getName();
                if (n.startsWith(INPUT_PREFIX) || n.equals(gameId + "_unsigned.apk")) {
                    remove.add(f);
                }
            }
        }
        if (apkOutDir != null) {
            addIfExists(remove, new File(apkOutDir, generatedApkName));
            addIfExists(remove, new File(apkOutDir, generatedApkName + ".tmp"));
        }
        File signing = new File(filesDir, SIGNING_DIR);
        if (choice == Choice.REMOVE_EVERYTHING) {
            addIfExists(remove, signing);
        } else {
            addIfExists(keep, signing);
        }
        return new ShimmyUninstallPlan(choice, gamePackageId, remove, keep);
    }

    private static void addIfExists(List<File> list, File f) {
        if (f != null && f.exists()) {
            list.add(f);
        }
    }

    public Choice getChoice() {
        return choice;
    }

    public String getGamePackageId() {
        return gamePackageId;
    }

    public List<File> getRemove() {
        return Collections.unmodifiableList(remove);
    }

    public List<File> getKeep() {
        return Collections.unmodifiableList(keep);
    }

    /** The data:package URI the system uninstaller takes. */
    public String packageUri() {
        return "package:" + gamePackageId;
    }

    /** What the player must do in the system dialog that follows. */
    public String systemDialogHint() {
        return choice == Choice.KEEP_USER_DATA
            ? "In the next system dialog, tick Keep app data to keep saves and settings."
            : "In the next system dialog, leave Keep app data clear to remove saves and settings.";
    }

    /** Readable plan lines, "Remove  <path>" and "Keep    <path>". */
    public String describe() {
        StringBuilder sb = new StringBuilder();
        for (File f : remove) {
            sb.append("Remove  ").append(f.getPath()).append('\n');
        }
        for (File f : keep) {
            sb.append("Keep    ").append(f.getPath()).append('\n');
        }
        sb.append("Uninstall ").append(gamePackageId).append(" with the system uninstaller\n");
        return sb.toString();
    }

    /** Removes the installer side files. Returns how many could not be removed. */
    public int executeFiles() {
        int failed = 0;
        for (File f : remove) {
            if (!deleteTree(f)) {
                failed++;
            }
        }
        return failed;
    }

    /** Deletes f and everything under it. Symbolic links are removed, never followed. */
    static boolean deleteTree(File f) {
        if (f == null || !f.exists()) {
            return true;
        }
        boolean link = java.nio.file.Files.isSymbolicLink(f.toPath());
        if (f.isDirectory() && !link) {
            File[] children = f.listFiles();
            if (children != null) {
                for (File c : children) {
                    deleteTree(c);
                }
            }
        }
        return f.delete() || !f.exists();
    }
}
