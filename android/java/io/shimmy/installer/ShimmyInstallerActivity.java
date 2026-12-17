// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import android.app.Activity;
import android.content.ClipData;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.res.Configuration;
import android.database.Cursor;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.OpenableColumns;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * Pure Android SDK Material 3 DayNight installer Activity.
 *
 * <p>The manifest names this class directly. It reads {@code assets/shimmy-installer.properties}
 * through {@link ShimmyAndroidConfig#fromAssets}. A port that needs Java may still subclass it and
 * override {@link #createShimmyConfig()}.
 */
public class ShimmyInstallerActivity extends Activity {
    private static final int REQ_PICK_MEDIA = 4101;

    private ShimmyAndroidConfig config;
    private ShimmyWizardState state;
    private ShimmyMediaSelection selection;
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private final ExecutorService worker = Executors.newSingleThreadExecutor();

    private boolean darkMode;
    private boolean validating;

    private TextView versionBadgeView;
    private TextView mediaStatusView;
    private Button pickMediaButton;
    private Button clearMediaButton;
    private Button buildButton;
    private ProgressBar progressBar;
    private TextView progressStageView;
    private Button installApkButton;
    private Button launchGameButton;
    private Button uninstallGameButton;
    private TextView successView;
    private View supportBadge;

    /** The port's installer config. The default reads assets/shimmy-installer.properties. */
    protected ShimmyAndroidConfig createShimmyConfig() {
        return ShimmyAndroidConfig.fromAssets(this);
    }

    /**
     * Supplies launcher icon PNGs that replace the template APK's icons in the generated game APK.
     *
     * <p>Override this to patch in icons a port extracts from its ROM or disc. Keys are resource
     * paths relative to {@code res/}, such as {@code mipmap-xxhdpi/ic_launcher.png},
     * {@code mipmap-xxhdpi/ic_launcher_round.png} or the adaptive layers
     * {@code drawable-xxxhdpi/ic_launcher_foreground.png} and
     * {@code mipmap-xxxhdpi/ic_launcher_monochrome.png}. Each key must name an icon the template
     * already carries; {@link ShimmyApkZipBuilder#overrideLauncherIcons(Map)} replaces it in place
     * before signing and fails the build, naming the key, when the template lacks it.
     *
     * <p>Runs on the build worker thread after {@code extractMediaSet} has filled {@code stageDir}, so
     * an implementation may read files the extractor staged. These keys apply after the extractor's
     * own icon, which already replaces every {@code mipmap-*}{@code /ic_launcher*.png}. The default
     * supplies no icons.
     *
     * @param mediaFiles the validated media the player selected, in pick order
     * @param stageDir the directory the extractor filled, later packed under {@code assets/}
     * @return resource key to PNG bytes, or an empty map to keep the template icons
     * @throws IOException when the icons cannot be read
     */
    protected Map<String, byte[]> provideLauncherIcons(List<File> mediaFiles, File stageDir) throws IOException {
        return Collections.emptyMap();
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        this.config = createShimmyConfig();
        this.state = new ShimmyWizardState(config);
        this.selection = new ShimmyMediaSelection(config.isMultiMedia());
        this.darkMode = (getResources().getConfiguration().uiMode & Configuration.UI_MODE_NIGHT_MASK)
            == Configuration.UI_MODE_NIGHT_YES;

        setContentView(buildRootLayout());
        refreshInstalledVersion();
        refreshUi();
    }

    @Override
    protected void onResume() {
        super.onResume();
        refreshInstalledVersion();
        refreshUi();
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        worker.shutdownNow();
    }

    private int dp(int value) {
        return Math.round(TypedValue.applyDimension(
            TypedValue.COMPLEX_UNIT_DIP, value, getResources().getDisplayMetrics()));
    }

    private int surfaceColor() {
        return darkMode ? Color.rgb(15, 17, 23) : Color.rgb(248, 250, 252);
    }

    private int cardColor() {
        return darkMode ? Color.rgb(25, 29, 38) : Color.WHITE;
    }

    private int cardStrokeColor() {
        return darkMode ? Color.rgb(42, 49, 66) : Color.rgb(226, 232, 240);
    }

    private int primaryTextColor() {
        return darkMode ? Color.rgb(248, 250, 252) : Color.rgb(15, 23, 42);
    }

    private int secondaryTextColor() {
        return darkMode ? Color.rgb(148, 163, 184) : Color.rgb(71, 85, 105);
    }

    private GradientDrawable roundedBox(int fillColor, int strokeColor, int radiusDp) {
        GradientDrawable gd = new GradientDrawable();
        gd.setColor(fillColor);
        gd.setCornerRadius(dp(radiusDp));
        if (strokeColor != 0) {
            gd.setStroke(dp(1), strokeColor);
        }
        return gd;
    }

    private View buildRootLayout() {
        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(surfaceColor());
        scroll.setFillViewport(true);

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(20), dp(24), dp(20), dp(28));
        scroll.addView(root, new ViewGroup.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        root.addView(buildHeaderCard(), cardLayoutParams());
        root.addView(buildStep1MediaCard(), cardLayoutParams());
        root.addView(buildStep2BuildCard(), cardLayoutParams());
        root.addView(buildStep3InstallCard(), cardLayoutParams());

        return scroll;
    }

    private LinearLayout.LayoutParams cardLayoutParams() {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = dp(14);
        return lp;
    }

    private LinearLayout createCard() {
        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(dp(18), dp(16), dp(18), dp(16));
        card.setBackground(roundedBox(cardColor(), cardStrokeColor(), 16));
        return card;
    }

    private View buildHeaderCard() {
        LinearLayout card = createCard();

        View accentBar = new View(this);
        accentBar.setBackground(roundedBox(config.getAccentArgb(), 0, 3));
        LinearLayout.LayoutParams barLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(4));
        barLp.bottomMargin = dp(14);
        card.addView(accentBar, barLp);

        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);

        ImageView logoView = new ImageView(this);
        LinearLayout.LayoutParams logoLp = new LinearLayout.LayoutParams(dp(52), dp(52));
        logoLp.rightMargin = dp(14);
        Bitmap logoBmp = loadLogoAsset();
        if (logoBmp != null) {
            logoView.setImageBitmap(logoBmp);
            logoView.setScaleType(ImageView.ScaleType.FIT_CENTER);
        } else {
            logoView.setBackground(roundedBox(config.getAccentArgb(), 0, 12));
        }
        logoView.setContentDescription(config.getTitle());
        row.addView(logoView, logoLp);

        LinearLayout titles = new LinearLayout(this);
        titles.setOrientation(LinearLayout.VERTICAL);

        TextView titleTv = new TextView(this);
        titleTv.setText(config.getTitle());
        titleTv.setTextColor(primaryTextColor());
        titleTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 21);
        titleTv.setTypeface(Typeface.DEFAULT_BOLD);
        titles.addView(titleTv);

        TextView verTv = new TextView(this);
        verTv.setText("Target version " + config.getTargetVersion());
        verTv.setTextColor(secondaryTextColor());
        verTv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        titles.addView(verTv);

        row.addView(titles);
        card.addView(row);

        versionBadgeView = new TextView(this);
        versionBadgeView.setPadding(dp(12), dp(8), dp(12), dp(8));
        versionBadgeView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        versionBadgeView.setTypeface(Typeface.DEFAULT_BOLD);
        LinearLayout.LayoutParams badgeLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        badgeLp.topMargin = dp(12);
        card.addView(versionBadgeView, badgeLp);

        return card;
    }

    private View buildStep1MediaCard() {
        LinearLayout card = createCard();
        card.addView(sectionHeading("1. Select " + config.getMediaLabel()));

        mediaStatusView = new TextView(this);
        mediaStatusView.setTextColor(secondaryTextColor());
        mediaStatusView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        LinearLayout.LayoutParams stLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        stLp.topMargin = dp(6);
        stLp.bottomMargin = dp(12);
        card.addView(mediaStatusView, stLp);

        pickMediaButton = styledButton(config.isMultiMedia() ? "Add " + config.getMediaLabel() + " Files"
            : "Choose Media File", config.getAccentArgb(), Color.WHITE);
        pickMediaButton.setOnClickListener(v -> openMediaPicker());
        card.addView(pickMediaButton);

        clearMediaButton = styledButton("Clear",
            darkMode ? Color.rgb(38, 46, 64) : Color.rgb(226, 232, 240), primaryTextColor());
        clearMediaButton.setOnClickListener(v -> clearMedia());
        LinearLayout.LayoutParams clLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        clLp.topMargin = dp(10);
        card.addView(clearMediaButton, clLp);
        clearMediaButton.setVisibility(config.isMultiMedia() ? View.VISIBLE : View.GONE);
        return card;
    }

    private View buildStep2BuildCard() {
        LinearLayout card = createCard();
        card.addView(sectionHeading("2. Extract and Build Game APK"));

        progressStageView = new TextView(this);
        progressStageView.setText("Select verified media first.");
        progressStageView.setTextColor(secondaryTextColor());
        progressStageView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        LinearLayout.LayoutParams psLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        psLp.topMargin = dp(6);
        psLp.bottomMargin = dp(10);
        card.addView(progressStageView, psLp);

        progressBar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        progressBar.setMax(100);
        progressBar.setProgress(0);
        LinearLayout.LayoutParams pbLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, dp(10));
        pbLp.bottomMargin = dp(12);
        card.addView(progressBar, pbLp);

        buildButton = styledButton("Build Game APK", config.getAccentArgb(), Color.WHITE);
        buildButton.setOnClickListener(v -> startApkBuild());
        card.addView(buildButton);
        return card;
    }

    private View buildStep3InstallCard() {
        LinearLayout card = createCard();
        card.addView(sectionHeading("3. Install and Play"));

        installApkButton = styledButton("Install Game APK", config.getAccentArgb(), Color.WHITE);
        installApkButton.setOnClickListener(v -> promptInstallApk());
        LinearLayout.LayoutParams iLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        iLp.topMargin = dp(12);
        iLp.bottomMargin = dp(10);
        card.addView(installApkButton, iLp);

        // Finish: one plain sentence once the game is on the device, then Launch, then the badge.
        successView = new TextView(this);
        successView.setTextColor(primaryTextColor());
        successView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16);
        LinearLayout.LayoutParams sLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        sLp.topMargin = dp(4);
        sLp.bottomMargin = dp(12);
        card.addView(successView, sLp);
        successView.setVisibility(View.GONE);

        launchGameButton = styledButton("Launch " + config.getTitle(),
            darkMode ? Color.rgb(38, 46, 64) : Color.rgb(226, 232, 240), primaryTextColor());
        launchGameButton.setOnClickListener(v -> launchInstalledGame());
        card.addView(launchGameButton);

        uninstallGameButton = styledButton("Uninstall " + config.getTitle(), cardColor(),
            darkMode ? Color.rgb(248, 113, 113) : Color.rgb(185, 28, 28));
        uninstallGameButton.setBackground(roundedBox(cardColor(), cardStrokeColor(), 10));
        uninstallGameButton.setOnClickListener(v -> openUninstaller());
        LinearLayout.LayoutParams uLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        uLp.topMargin = dp(10);
        card.addView(uninstallGameButton, uLp);

        supportBadge = new ShimmyUi(this).supportBadge(config.getSupportUrl());
        ((LinearLayout.LayoutParams) supportBadge.getLayoutParams()).topMargin = dp(16);
        card.addView(supportBadge);
        return card;
    }

    private TextView sectionHeading(String text) {
        TextView tv = new TextView(this);
        tv.setText(text);
        tv.setTextColor(primaryTextColor());
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        return tv;
    }

    private Button styledButton(String text, int bgColor, int fgColor) {
        Button btn = new Button(this);
        btn.setText(text);
        btn.setAllCaps(false);
        btn.setTextColor(fgColor);
        btn.setBackground(roundedBox(bgColor, 0, 10));
        btn.setPadding(dp(16), dp(12), dp(16), dp(12));
        return btn;
    }

    private Bitmap loadLogoAsset() {
        String asset = config.headerIconAsset(false);
        if (asset == null || asset.isEmpty()) {
            return null;
        }
        try (InputStream in = getAssets().open(asset)) {
            return BitmapFactory.decodeStream(in);
        } catch (IOException e) {
            return null;
        }
    }

    private void refreshInstalledVersion() {
        try {
            PackageInfo pi = getPackageManager().getPackageInfo(config.getGamePackageId(), 0);
            state.setInstalledVersion(pi.versionName);
            state.setGameInstalled(true);
        } catch (PackageManager.NameNotFoundException e) {
            state.setInstalledVersion(null);
            state.setGameInstalled(false);
        }
    }

    private void refreshUi() {
        ShimmyVersion.Summary vs = state.getVersionSummary();
        int badgeBg;
        int badgeFg;
        if (vs.tone == ShimmyVersion.Tone.POSITIVE) {
            badgeBg = darkMode ? Color.rgb(20, 66, 40) : Color.rgb(231, 247, 238);
            badgeFg = darkMode ? Color.rgb(134, 239, 172) : Color.rgb(20, 83, 45);
        } else if (vs.tone == ShimmyVersion.Tone.WARNING) {
            badgeBg = darkMode ? Color.rgb(78, 45, 14) : Color.rgb(254, 243, 199);
            badgeFg = darkMode ? Color.rgb(252, 211, 77) : Color.rgb(120, 53, 15);
        } else {
            badgeBg = darkMode ? Color.rgb(34, 41, 56) : Color.rgb(238, 242, 246);
            badgeFg = darkMode ? Color.rgb(203, 213, 225) : Color.rgb(51, 65, 85);
        }
        versionBadgeView.setBackground(roundedBox(badgeBg, 0, 10));
        versionBadgeView.setTextColor(badgeFg);
        if (!state.getInstalledVersion().isEmpty()) {
            versionBadgeView.setText(vs.label + ": " + state.getInstalledVersion()
                + " -> " + config.getTargetVersion());
        } else {
            versionBadgeView.setText(vs.label + ": " + config.getTargetVersion());
        }

        if (validating) {
            mediaStatusView.setText("Validating " + config.getMediaLabel() + "...");
        } else if (selection.isEmpty()) {
            mediaStatusView.setText("Supported: " + String.join(", ", config.getMediaExtensions()));
        } else if (selection.isMulti()) {
            mediaStatusView.setText(selection.describe());
        } else {
            mediaStatusView.setText(state.getMediaDisplayName() + " - " + state.getMediaStatus());
        }

        boolean building = state.getStep() == ShimmyWizardState.Step.INSTALLING;
        pickMediaButton.setEnabled(!building && !validating);
        clearMediaButton.setEnabled(!building && !validating && !selection.isEmpty());
        buildButton.setEnabled(state.isMediaValid() && selection.isValid() && !building && !validating);
        progressBar.setProgress(state.getProgressPercent());
        if (!state.getErrorMessage().isEmpty()) {
            progressStageView.setText("Error: " + state.getErrorMessage());
        } else if (!state.getProgressStage().isEmpty()) {
            progressStageView.setText(state.getProgressStage());
        }

        installApkButton.setEnabled(state.isBuildSucceeded() && !state.getOutputApkPath().isEmpty());
        Intent launch = getPackageManager().getLaunchIntentForPackage(config.getGamePackageId());
        launchGameButton.setEnabled(launch != null);
        uninstallGameButton.setVisibility(state.isUninstallOffered() ? View.VISIBLE : View.GONE);
        uninstallGameButton.setEnabled(state.isUninstallEnabled());
        String success = state.getSuccessText();
        successView.setText(success == null ? "" : success);
        successView.setVisibility(success != null ? View.VISIBLE : View.GONE);
        supportBadge.setVisibility(state.getSupportLink() != null ? View.VISIBLE : View.GONE);
    }

    private void openMediaPicker() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        if (config.isMultiMedia()) {
            intent.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
        }
        startActivityForResult(intent, REQ_PICK_MEDIA);
    }

    private void clearMedia() {
        for (File f : selection.files()) {
            if (f != null) {
                f.delete();
            }
        }
        selection.clear();
        state.setMediaValidation("", selection.aggregate());
        refreshUi();
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode != REQ_PICK_MEDIA || resultCode != RESULT_OK || data == null) {
            return;
        }
        final List<Uri> uris = new ArrayList<>();
        ClipData clip = data.getClipData();
        if (clip != null) {
            for (int i = 0; i < clip.getItemCount(); i++) {
                Uri u = clip.getItemAt(i).getUri();
                if (u != null) {
                    uris.add(u);
                }
            }
        } else if (data.getData() != null) {
            uris.add(data.getData());
        }
        if (uris.isEmpty()) {
            return;
        }
        if (!config.isMultiMedia()) {
            uris.subList(1, uris.size()).clear();
        }
        validating = true;
        refreshUi();
        worker.execute(() -> {
            final List<Object[]> picked = new ArrayList<>();
            for (Uri uri : uris) {
                String name = queryDisplayName(uri);
                File cacheFile = new File(getCacheDir(), ShimmyUninstallPlan.INPUT_PREFIX
                    + Integer.toHexString(name.hashCode()) + "_" + sanitizeFileName(name));
                ShimmyMediaExtractor.ValidationResult res;
                try {
                    copyUriToFile(uri, cacheFile);
                    res = config.getExtractor().validateMedia(cacheFile);
                } catch (IOException | RuntimeException e) {
                    res = ShimmyMediaExtractor.ValidationResult.error(e.getMessage());
                }
                picked.add(new Object[] {name, cacheFile, res});
            }
            mainHandler.post(() -> {
                validating = false;
                for (Object[] p : picked) {
                    selection.add((String) p[0], (File) p[1], (ShimmyMediaExtractor.ValidationResult) p[2]);
                }
                state.setMediaValidation(selection.displayName(), selection.aggregate());
                refreshUi();
            });
        });
    }

    private void startApkBuild() {
        if (!state.isMediaValid() || !selection.isValid()) {
            return;
        }
        state.beginBuild();
        refreshUi();

        final List<File> mediaFiles = selection.files();
        final String editionKey = state.getEditionKey();
        worker.execute(() -> {
            File stageDir = new File(getCacheDir(), ShimmyUninstallPlan.STAGE_DIR);
            deleteRecursive(stageDir);
            stageDir.mkdirs();

            File unsignedApk = new File(getCacheDir(), config.getGameId() + "_unsigned.apk");
            File outDir = ShimmyApkFileProvider.getOutputDirectory(this);
            File signedApk = new File(outDir, config.getGeneratedApkName());

            try {
                postProgress(5, "Extracting game assets...");
                ShimmyMediaExtractor extractor = config.getExtractor();
                extractor.extractMediaSet(mediaFiles, stageDir, editionKey,
                    (pct, stage) -> postProgress(5 + (Math.max(0, Math.min(100, pct)) * 55) / 100, stage));

                postProgress(62, "Reading the game icon...");
                byte[] iconPng = extractor.extractIconPng(mediaFiles, stageDir);
                Map<String, byte[]> launcherIcons = provideLauncherIcons(mediaFiles, stageDir);

                postProgress(70, "Assembling and signing the game APK...");
                File keyDir = new File(getFilesDir(), ShimmyUninstallPlan.SIGNING_DIR);
                ShimmyLocalSigningKey key = ShimmyLocalSigningKey.loadOrCreate(keyDir, config.getSigningName());
                try (InputStream tpl = getAssets().open(config.getTemplateApkAsset())) {
                    ShimmyGameApk.build(tpl, stageDir, iconPng, launcherIcons, key, unsignedApk, signedApk);
                }

                deleteRecursive(stageDir);
                mainHandler.post(() -> {
                    state.finishBuildSuccess(signedApk.getAbsolutePath());
                    refreshUi();
                });
            } catch (Exception e) {
                deleteRecursive(stageDir);
                unsignedApk.delete();
                mainHandler.post(() -> {
                    state.finishBuildFailure(e.getMessage());
                    refreshUi();
                });
            }
        });
    }

    private void postProgress(int percent, String stage) {
        mainHandler.post(() -> {
            state.updateProgress(percent, stage);
            refreshUi();
        });
    }

    private void promptInstallApk() {
        if (!state.isBuildSucceeded() || state.getOutputApkPath().isEmpty()) {
            return;
        }
        File apk = new File(state.getOutputApkPath());
        Uri apkUri = ShimmyApkFileProvider.getUriForApk(config.getFileProviderAuthority(), apk.getName());
        Intent install = new Intent(Intent.ACTION_VIEW);
        install.setDataAndType(apkUri, ShimmyApkFileProvider.APK_MIME_TYPE);
        install.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
        startActivity(install);
    }

    private void launchInstalledGame() {
        Intent launch = getPackageManager().getLaunchIntentForPackage(config.getGamePackageId());
        if (launch != null) {
            startActivity(launch);
        }
    }

    /** Opens this installer's uninstall Activity, the one the manifest gives ACTION_OPEN. */
    private void openUninstaller() {
        Intent open = new Intent(ShimmyUninstallPlan.ACTION_OPEN);
        open.setPackage(getPackageName());
        startActivity(open);
    }

    private String queryDisplayName(Uri uri) {
        try (Cursor c = getContentResolver().query(uri, null, null, null, null)) {
            if (c != null && c.moveToFirst()) {
                int idx = c.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                if (idx >= 0) {
                    String s = c.getString(idx);
                    if (s != null && !s.isEmpty()) {
                        return s;
                    }
                }
            }
        } catch (Exception ignored) {
        }
        String last = uri.getLastPathSegment();
        return last == null ? "media.bin" : last;
    }

    private void copyUriToFile(Uri uri, File dst) throws IOException {
        try (InputStream in = getContentResolver().openInputStream(uri);
             FileOutputStream out = new FileOutputStream(dst)) {
            if (in == null) {
                throw new IOException("Unable to open selected file");
            }
            byte[] buf = new byte[32768];
            int n;
            while ((n = in.read(buf)) >= 0) {
                if (n > 0) {
                    out.write(buf, 0, n);
                }
            }
        }
    }

    private static String sanitizeFileName(String name) {
        return name.replaceAll("[^A-Za-z0-9._-]", "_");
    }

    private static void deleteRecursive(File f) {
        if (f == null || !f.exists()) {
            return;
        }
        if (f.isDirectory()) {
            File[] kids = f.listFiles();
            if (kids != null) {
                for (File k : kids) {
                    deleteRecursive(k);
                }
            }
        }
        f.delete();
    }
}
