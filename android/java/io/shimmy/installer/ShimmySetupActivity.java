// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.Intent;
import android.database.Cursor;
import android.graphics.drawable.Drawable;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.OpenableColumns;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * Material 3 DayNight first run setup of a game APK, started by {@link ShimmyLaunchActivity} while
 * the game data folder is empty. It follows the five steps of the desktop wizard with the same Next
 * and Back buttons: Welcome with Browse, Parsing with a live log and one overall bar, Install
 * Options, the extraction, then Complete with Launch.
 *
 * <p>The player picks one or more ROMs or discs through the system file picker. The port's native
 * extractor validates and extracts them into app private storage through {@link ShimmyGameData}.
 * Nothing is installed and no permission is asked.
 */
public class ShimmySetupActivity extends Activity {
    private static final int REQ_PICK_MEDIA = 4101;
    private static final long PARSE_TICK_MS = 140;

    private ShimmyGameConfig config;
    private ShimmyMediaExtractor extractor;
    private ShimmyWizardState state;
    private ShimmyMediaSelection selection;
    private ShimmyUi ui;
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    /**
     * One worker for every instance. The system can recreate the Activity while the old one still
     * extracts, and in one queue the new one cleans up only after the old one has stopped.
     */
    private static final ExecutorService WORKER = Executors.newSingleThreadExecutor();
    private volatile boolean closed;
    private boolean validating;

    private LinearLayout railHolder;
    private View welcomePanel;
    private View parsingPanel;
    private View optionsPanel;
    private View installPanel;
    private View completePanel;

    private TextView mediaStatusView;
    private Button pickMediaButton;
    private Button clearMediaButton;
    private TextView parseHeadView;
    private TextView parseLogView;
    private ScrollView parseLogScroll;
    private TextView parsePercentView;
    private ProgressBar parseBar;
    private TextView optionsSummaryView;
    private TextView optionsErrorView;
    private TextView progressStageView;
    private ProgressBar progressBar;
    private TextView successView;
    private View supportBadge;
    private Button backButton;
    private Button nextButton;

    private final Runnable parseTick = new Runnable() {
        @Override
        public void run() {
            if (closed || state.getStep() != ShimmyWizardState.Step.PARSING) {
                return;
            }
            if (state.parseStep()) {
                refreshUi();
            }
            if (!state.isParseComplete()) {
                mainHandler.postDelayed(this, PARSE_TICK_MS);
            }
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        config = ShimmyGameConfig.fromAssets(this);
        extractor = new ShimmyNativeExtractor(config.getExtractorLibrary());
        state = new ShimmyWizardState(config);
        selection = new ShimmyMediaSelection(config.isMultiMedia());
        ui = new ShimmyUi(this);
        // Leftovers of a setup the system ended.
        final File cacheDir = getCacheDir();
        final File filesDir = getFilesDir();
        WORKER.execute(() -> {
            ShimmyGameData.clearMediaCopies(cacheDir);
            ShimmyGameData.abandon(filesDir, config);
        });
        setContentView(buildRootLayout());
        refreshUi();
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        closed = true;
        mainHandler.removeCallbacks(parseTick);
    }

    private View buildRootLayout() {
        LinearLayout frame = new LinearLayout(this);
        frame.setOrientation(LinearLayout.VERTICAL);
        frame.setBackgroundColor(ui.surface());
        frame.setFitsSystemWindows(true);

        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(ui.dp(20), ui.dp(24), ui.dp(20), ui.dp(12));
        scroll.addView(root, new ViewGroup.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        Drawable launcherIcon = config.getLogoAsset() == null
            ? getApplicationInfo().loadIcon(getPackageManager()) : null;
        root.addView(ui.header(config.getTitle(), ShimmyGameConfig.versionName(this), config.getAccentArgb(),
            "Setup", launcherIcon, config.getLogoAsset()), ui.cardParams());

        railHolder = new LinearLayout(this);
        railHolder.setOrientation(LinearLayout.VERTICAL);
        root.addView(railHolder, ui.cardParams());

        welcomePanel = buildWelcomePanel();
        parsingPanel = buildParsingPanel();
        optionsPanel = buildOptionsPanel();
        installPanel = buildInstallPanel();
        completePanel = buildCompletePanel();
        root.addView(welcomePanel, ui.cardParams());
        root.addView(parsingPanel, ui.cardParams());
        root.addView(optionsPanel, ui.cardParams());
        root.addView(installPanel, ui.cardParams());
        root.addView(completePanel, ui.cardParams());

        frame.addView(scroll, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        frame.addView(buildButtonBar(), new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        return frame;
    }

    private LinearLayout.LayoutParams rowParams(int topDp, int bottomDp) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = ui.dp(topDp);
        lp.bottomMargin = ui.dp(bottomDp);
        return lp;
    }

    /** Back and Next at the bottom edge on every step, as on the desktop wizard. */
    private View buildButtonBar() {
        LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setPadding(ui.dp(20), ui.dp(12), ui.dp(20), ui.dp(16));
        bar.setBackgroundColor(ui.card());

        backButton = ui.button("Back", false, config.getAccentArgb());
        backButton.setOnClickListener(v -> goBack());
        LinearLayout.LayoutParams backLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        backLp.rightMargin = ui.dp(12);
        bar.addView(backButton, backLp);

        nextButton = ui.button("Next", true, config.getAccentArgb());
        nextButton.setOnClickListener(v -> goNext());
        bar.addView(nextButton, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        return bar;
    }

    private View buildWelcomePanel() {
        LinearLayout card = ui.cardLayout();
        card.addView(ui.text("Welcome to the " + config.getTitle() + " setup", 16, ui.primaryText(), true));
        card.addView(ui.text("Browse for your " + config.getMediaLabel()
            + (config.isMultiMedia() ? ". You can pick more than one." : "."), 13, ui.secondaryText(), false),
            rowParams(6, 4));

        mediaStatusView = ui.text("", 13, ui.secondaryText(), false);
        card.addView(mediaStatusView, rowParams(6, 12));

        pickMediaButton = ui.button("Browse", true, config.getAccentArgb());
        pickMediaButton.setOnClickListener(v -> openMediaPicker());
        card.addView(pickMediaButton);

        clearMediaButton = ui.button("Clear", false, config.getAccentArgb());
        clearMediaButton.setOnClickListener(v -> clearMedia());
        card.addView(clearMediaButton, rowParams(10, 0));
        clearMediaButton.setVisibility(config.isMultiMedia() ? View.VISIBLE : View.GONE);
        return card;
    }

    private View buildParsingPanel() {
        LinearLayout card = ui.cardLayout();
        parseHeadView = ui.text("", 16, ui.primaryText(), true);
        card.addView(parseHeadView);

        parseLogView = ui.text("", 12, ui.primaryText(), false);
        parseLogScroll = ui.logArea(parseLogView, 240);
        card.addView(parseLogScroll, rowParams(10, 12));

        parsePercentView = ui.text("0%", 13, ui.secondaryText(), false);
        card.addView(parsePercentView, rowParams(0, 6));
        // One bar for every ROM, at the bottom of the step.
        parseBar = ui.progressBar(config.getAccentArgb());
        card.addView(parseBar);
        return card;
    }

    private View buildOptionsPanel() {
        LinearLayout card = ui.cardLayout();
        card.addView(ui.text("Ready to install " + config.getTitle(), 16, ui.primaryText(), true));
        optionsSummaryView = ui.text("", 13, ui.secondaryText(), false);
        card.addView(optionsSummaryView, rowParams(8, 8));
        optionsErrorView = ui.text("", 13, ui.errorText(), false);
        card.addView(optionsErrorView, rowParams(4, 0));
        return card;
    }

    private View buildInstallPanel() {
        LinearLayout card = ui.cardLayout();
        card.addView(ui.text("Installing " + config.getTitle(), 16, ui.primaryText(), true));
        progressStageView = ui.text("", 13, ui.secondaryText(), false);
        card.addView(progressStageView, rowParams(6, 10));
        progressBar = ui.progressBar(config.getAccentArgb());
        card.addView(progressBar);
        return card;
    }

    private View buildCompletePanel() {
        LinearLayout card = ui.cardLayout();
        successView = ui.text("", 16, ui.primaryText(), false);
        card.addView(successView, rowParams(4, 12));
        supportBadge = ui.supportBadge(config.getSupportUrl());
        card.addView(supportBadge);
        return card;
    }

    private void refreshUi() {
        ShimmyWizardState.Step step = state.getStep();
        railHolder.removeAllViews();
        railHolder.addView(ui.stepRail(step, config.getAccentArgb()));

        welcomePanel.setVisibility(step == ShimmyWizardState.Step.WELCOME ? View.VISIBLE : View.GONE);
        parsingPanel.setVisibility(step == ShimmyWizardState.Step.PARSING ? View.VISIBLE : View.GONE);
        optionsPanel.setVisibility(step == ShimmyWizardState.Step.OPTIONS ? View.VISIBLE : View.GONE);
        installPanel.setVisibility(step == ShimmyWizardState.Step.INSTALLING ? View.VISIBLE : View.GONE);
        completePanel.setVisibility(step == ShimmyWizardState.Step.COMPLETE ? View.VISIBLE : View.GONE);

        if (validating) {
            mediaStatusView.setText("Validating " + config.getMediaLabel() + "...");
        } else if (selection.isEmpty()) {
            mediaStatusView.setText(config.getMediaExtensions().isEmpty() ? "No file selected."
                : "Supported: " + String.join(", ", config.getMediaExtensions()));
        } else if (selection.isMulti()) {
            mediaStatusView.setText(selection.describe());
        } else {
            mediaStatusView.setText(state.getMediaDisplayName() + " - " + state.getMediaStatus());
        }
        boolean pick = state.isPickEnabled() && !validating;
        pickMediaButton.setEnabled(pick);
        clearMediaButton.setEnabled(pick && !selection.isEmpty());

        int roms = state.getRomCount();
        parseHeadView.setText("Reading " + roms + (roms == 1 ? " ROM or disc" : " ROMs or discs"));
        parseLogView.setText(state.parseLogText());
        parseLogScroll.post(() -> parseLogScroll.fullScroll(View.FOCUS_DOWN));
        parsePercentView.setText(state.getParsePercent() + "%");
        parseBar.setProgress(state.getParsePercent());

        optionsSummaryView.setText(selection.describe() + "\nThe game data is stored privately on this device.");
        optionsErrorView.setText(state.getErrorMessage().isEmpty() ? "" : "Error: " + state.getErrorMessage());
        optionsErrorView.setVisibility(state.getErrorMessage().isEmpty() ? View.GONE : View.VISIBLE);

        progressBar.setProgress(state.getProgressPercent());
        progressStageView.setText(state.getProgressStage());

        String success = state.getSuccessText();
        successView.setText(success == null ? "" : success);
        supportBadge.setVisibility(state.getSupportLink() != null ? View.VISIBLE : View.GONE);

        backButton.setEnabled(state.canBack());
        nextButton.setEnabled(state.canNext() && !validating);
        nextButton.setText(state.nextLabel());
        backButton.setVisibility(step == ShimmyWizardState.Step.COMPLETE ? View.GONE : View.VISIBLE);
        nextButton.setVisibility(step == ShimmyWizardState.Step.INSTALLING ? View.INVISIBLE : View.VISIBLE);
    }

    private void goBack() {
        mainHandler.removeCallbacks(parseTick);
        if (state.back()) {
            refreshUi();
        }
    }

    private void goNext() {
        ShimmyWizardState.Step from = state.getStep();
        if (from == ShimmyWizardState.Step.WELCOME && state.canNext()) {
            state.setRoms(selection);
            state.next();
            refreshUi();
            mainHandler.postDelayed(parseTick, PARSE_TICK_MS);
        } else if (from == ShimmyWizardState.Step.OPTIONS && state.canInstall() && selection.isValid()) {
            state.next();
            refreshUi();
            startSetup();
        } else if (from == ShimmyWizardState.Step.COMPLETE) {
            launchGame();
        } else if (state.next()) {
            refreshUi();
        }
    }

    private void openMediaPicker() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        if (config.isMultiMedia()) {
            intent.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
        }
        try {
            startActivityForResult(intent, REQ_PICK_MEDIA);
        } catch (ActivityNotFoundException e) {
            Toast.makeText(this, "This device has no file picker.", Toast.LENGTH_LONG).show();
        }
    }

    private void clearMedia() {
        ShimmyGameData.clearMediaCopies(getCacheDir());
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
            ShimmyGameData.clearMediaCopies(getCacheDir());
        }
        validating = true;
        refreshUi();
        WORKER.execute(() -> {
            final List<Object[]> picked = new ArrayList<>();
            for (Uri uri : uris) {
                String name = queryDisplayName(uri);
                File copy = ShimmyGameData.mediaCopy(getCacheDir(), name);
                ShimmyMediaExtractor.ValidationResult res;
                try {
                    copyUriToFile(uri, copy);
                    res = extractor.validateMedia(copy);
                } catch (IOException | RuntimeException e) {
                    res = ShimmyMediaExtractor.ValidationResult.error(ShimmyWizardState.cause(e));
                }
                picked.add(new Object[] {name, copy, res});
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

    /** Extracts the picked media. The state is on Installing and moves itself to Complete or back. */
    private void startSetup() {
        final List<File> mediaFiles = selection.files();
        final String editionKey = state.getEditionKey();
        final File filesDir = getFilesDir();
        final String version = ShimmyGameConfig.versionName(this);
        WORKER.execute(() -> {
            try {
                File stage = ShimmyGameData.begin(filesDir, config);
                postProgress(0, "Extracting game data...");
                extractor.extractMediaSet(mediaFiles, stage, editionKey, (pct, stageText) -> {
                    requireOpen();
                    postProgress(Math.max(0, Math.min(100, pct)) * 95 / 100, stageText);
                });
                requireOpen();
                postProgress(97, "Finishing...");
                ShimmyGameData.commit(filesDir, config, version);
                ShimmyGameData.clearMediaCopies(getCacheDir());
                mainHandler.post(() -> {
                    state.finishSuccess();
                    refreshUi();
                });
            } catch (Exception e) {
                ShimmyGameData.abandon(filesDir, config);
                mainHandler.post(() -> {
                    state.finishFailure(ShimmyWizardState.cause(e));
                    refreshUi();
                });
            }
        });
    }

    /** Stops the worker once the Activity is gone, so a closed setup never publishes its folder. */
    private void requireOpen() {
        if (closed) {
            throw new IllegalStateException("Setup was closed.");
        }
    }

    private void postProgress(int percent, String stage) {
        mainHandler.post(() -> {
            state.updateProgress(percent, stage);
            refreshUi();
        });
    }

    private void launchGame() {
        Intent game = new Intent().setClassName(this, config.getTargetActivityClass());
        game.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        startActivity(game);
        finish();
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
        } catch (RuntimeException ignored) {
            // A provider without a display name falls back to the URI path.
        }
        String last = uri.getLastPathSegment();
        return last == null ? "media.bin" : last;
    }

    private void copyUriToFile(Uri uri, File dst) throws IOException {
        try (InputStream in = getContentResolver().openInputStream(uri);
             FileOutputStream out = new FileOutputStream(dst)) {
            if (in == null) {
                throw new IOException("Unable to open the selected file.");
            }
            byte[] buf = new byte[256 * 1024];
            int n;
            while ((n = in.read(buf)) >= 0) {
                if (closed) {
                    throw new IOException("Setup was closed.");
                }
                if (n > 0) {
                    out.write(buf, 0, n);
                }
            }
        }
    }
}
