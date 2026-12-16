// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.os.Build;
import android.os.Process;

import java.io.File;

/**
 * Android entry points of the shared crash reporter.
 *
 * <pre>
 * // Application.onCreate or the first Activity.onCreate:
 * ShimmyCrash.Info info = new ShimmyCrash.Info("example-game", "Example Game", "1.2.0", 0x2563EB,
 *     "https://example.org/owner/example-game/issues/new", false);
 * ShimmyCrash.install(this, info);
 * ShimmyCrash.showPendingIfAny(activity, info);
 * </pre>
 *
 * <p>Native code passes {@link #crashDir(Context)} to {@code ShimmyCrashConfig.crash_dir}, so a
 * native signal and a Java exception both land in one folder and one report Activity.
 */
public final class ShimmyCrash {
    public static final String CRASH_DIR = "shimmy_crashes";

    private ShimmyCrash() {
    }

    /** What the report Activity shows. headless suppresses the Activity and is never guessed. */
    public static final class Info {
        public final String gameId;
        public final String title;
        public final String version;
        public final int accentRgb;
        public final String issueUrl;
        public final boolean headless;

        public Info(String gameId, String title, String version, int accentRgb, String issueUrl, boolean headless) {
            this.gameId = gameId;
            this.title = title;
            this.version = version;
            this.accentRgb = accentRgb;
            this.issueUrl = issueUrl;
            this.headless = headless;
        }
    }

    /** The report brand of a game APK: its config and installed versionName, never headless. */
    public static Info info(Context context, ShimmyGameConfig config) {
        return new Info(config.getGameId(), config.getTitle(), ShimmyGameConfig.versionName(context),
            config.getAccentRgb(), config.getIssueUrl(), false);
    }

    public static File crashDir(Context context) {
        return new File(context.getFilesDir(), CRASH_DIR);
    }

    /** Chains a record writing handler in front of the current default uncaught exception handler. */
    public static void install(Context context, Info info) {
        String os = "Android " + Build.VERSION.RELEASE + " (API " + Build.VERSION.SDK_INT + ")";
        String arch = Build.SUPPORTED_ABIS.length > 0 ? Build.SUPPORTED_ABIS[0] : "unknown";
        ShimmyCrashReport.Header header =
            new ShimmyCrashReport.Header(info.gameId, info.title, info.version, os, arch, Process.myPid());
        Thread.setDefaultUncaughtExceptionHandler(
            ShimmyCrashStore.handler(crashDir(context), header, Thread.getDefaultUncaughtExceptionHandler()));
    }

    /**
     * Collects pending records from the last run. Starts the report Activity for the newest unless
     * info.headless. Returns true when a crash was found.
     */
    public static boolean showPendingIfAny(Activity activity, Info info) {
        ShimmyCrashStore.Bundle bundle = ShimmyCrashStore.collect(crashDir(activity), info.title, info.version);
        if (bundle == null) {
            return false;
        }
        if (!info.headless) {
            Intent intent = new Intent(activity, ShimmyCrashReportActivity.class);
            intent.putExtra(ShimmyCrashReportActivity.EXTRA_BUNDLE_DIR, bundle.dir.getAbsolutePath());
            intent.putExtra(ShimmyCrashReportActivity.EXTRA_TITLE, info.title);
            intent.putExtra(ShimmyCrashReportActivity.EXTRA_VERSION, info.version);
            intent.putExtra(ShimmyCrashReportActivity.EXTRA_ACCENT_RGB, info.accentRgb);
            intent.putExtra(ShimmyCrashReportActivity.EXTRA_ISSUE_URL, info.issueUrl);
            activity.startActivity(intent);
        }
        return true;
    }
}
