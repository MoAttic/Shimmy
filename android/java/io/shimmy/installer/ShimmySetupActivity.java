// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import android.app.Activity;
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
 * the game data folder is empty.
 *
 * <p>The player picks the ROM or disc through the system file picker. The port's native extractor
 * validates it and extracts it into app private storage through {@link ShimmyGameData}. Finish
 * shows one sentence, Play and the support badge. Nothing is installed and no permission is asked.
 */
public class ShimmySetupActivity extends Activity {
    private static final int REQ_PICK_MEDIA = 4101;

    private ShimmyGameConfig config;
    private ShimmyMediaExtractor extractor;
    private ShimmyWizardState state;
    private ShimmyMediaSelection selection;
    private ShimmyUi ui;
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private final ExecutorService worker = Executors.newSingleThreadExecutor();
    private volatile boolean closed;
    private boolean validating;

    private TextView mediaStatusView;
    private Button pickMediaButton;
    private Button clearMediaButton;
    private TextView progressStageView;
    private ProgressBar progressBar;
    private Button setupButton;
    private TextView successView;
    private Button playButton;
    private View supportBadge;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        config = ShimmyGameConfig.fromAssets(this);
        extractor = new ShimmyNativeExtractor(config.getExtractorLibrary());
        state = new ShimmyWizardState(config);
        selection = new ShimmyMediaSelection(config.isMultiMedia());
        ui = new ShimmyUi(this);
        // Leftovers of a setup the system ended. The worker runs tasks in order, so this ends first.
        final File cacheDir = getCacheDir();
        final File filesDir = getFilesDir();
        worker.execute(() -> {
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
        worker.shutdownNow();
    }

    private View buildRootLayout() {
        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(ui.surface());
        scroll.setFillViewport(true);
        scroll.setFitsSystemWindows(true);

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(ui.dp(20), ui.dp(24), ui.dp(20), ui.dp(28));
        scroll.addView(root, new ViewGroup.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        Drawable launcherIcon = config.getLogoAsset() == null
            ? getApplicationInfo().loadIcon(getPackageManager()) : null;
        root.addView(ui.header(config.getTitle(), ShimmyGameConfig.versionName(this), config.getAccentArgb(),
            "Setup", launcherIcon, config.getLogoAsset()), ui.cardParams());
        root.addView(buildMediaCard(), ui.cardParams());
        root.addView(buildSetupCard(), ui.cardParams());
        return scroll;
    }

    private LinearLayout.LayoutParams rowParams(int topDp, int bottomDp) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = ui.dp(topDp);
        lp.bottomMargin = ui.dp(bottomDp);
        return lp;
    }

    private View buildMediaCard() {
        LinearLayout card = ui.cardLayout();
        card.addView(ui.text("1. Select " + config.getMediaLabel(), 16, ui.primaryText(), true));

        mediaStatusView = ui.text("", 13, ui.secondaryText(), false);
        card.addView(mediaStatusView, rowParams(6, 12));

        pickMediaButton = ui.button(config.isMultiMedia() ? "Add " + config.getMediaLabel() + " Files"
            : "Choose " + config.getMediaLabel(), true, config.getAccentArgb());
        pickMediaButton.setOnClickListener(v -> openMediaPicker());
        card.addView(pickMediaButton);

        clearMediaButton = ui.button("Clear", false, config.getAccentArgb());
        clearMediaButton.setOnClickListener(v -> clearMedia());
        card.addView(clearMediaButton, rowParams(10, 0));
        clearMediaButton.setVisibility(config.isMultiMedia() ? View.VISIBLE : View.GONE);
        return card;
    }

    private View buildSetupCard() {
        LinearLayout card = ui.cardLayout();
        card.addView(ui.text("2. Set Up " + config.getTitle(), 16, ui.primaryText(), true));

        progressStageView = ui.text("Select verified media first.", 13, ui.secondaryText(), false);
        card.addView(progressStageView, rowParams(6, 10));

        progressBar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        progressBar.setMax(100);
        LinearLayout.LayoutParams pbLp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ui.dp(10));
        pbLp.bottomMargin = ui.dp(12);
        card.addView(progressBar, pbLp);

        setupButton = ui.button("Set Up", true, config.getAccentArgb());
        setupButton.setOnClickListener(v -> startSetup());
        card.addView(setupButton);

        // Finish: one plain sentence, then Play, then the badge.
        successView = ui.text("", 16, ui.primaryText(), false);
        card.addView(successView, rowParams(4, 12));
        successView.setVisibility(View.GONE);

        playButton = ui.button("Play " + config.getTitle(), true, config.getAccentArgb());
        playButton.setOnClickListener(v -> launchGame());
        card.addView(playButton);

        supportBadge = ui.supportBadge(config.getSupportUrl());
        ((LinearLayout.LayoutParams) supportBadge.getLayoutParams()).topMargin = ui.dp(16);
        card.addView(supportBadge);
        return card;
    }

    private void refreshUi() {
        boolean finished = state.getStep() == ShimmyWizardState.Step.FINISH;
        if (validating) {
            mediaStatusView.setText("Validating " + config.getMediaLabel() + "...");
        } else if (selection.isEmpty()) {
            mediaStatusView.setText("Supported: " + String.join(", ", config.getMediaExtensions()));
        } else if (selection.isMulti()) {
            mediaStatusView.setText(selection.describe());
        } else {
            mediaStatusView.setText(state.getMediaDisplayName() + " - " + state.getMediaStatus());
        }
        boolean pick = state.isPickEnabled() && !validating;
        pickMediaButton.setEnabled(pick);
        clearMediaButton.setEnabled(pick && !selection.isEmpty());

        progressBar.setProgress(state.getProgressPercent());
        if (!state.getErrorMessage().isEmpty()) {
            progressStageView.setText("Error: " + state.getErrorMessage());
            progressStageView.setTextColor(ui.errorText());
        } else {
            progressStageView.setTextColor(ui.secondaryText());
            if (!state.getProgressStage().isEmpty()) {
                progressStageView.setText(state.getProgressStage());
            }
        }
        setupButton.setEnabled(state.canExtract() && selection.isValid() && !validating);
        setupButton.setVisibility(finished ? View.GONE : View.VISIBLE);

        String success = state.getSuccessText();
        successView.setText(success == null ? "" : success);
        successView.setVisibility(success != null ? View.VISIBLE : View.GONE);
        playButton.setVisibility(finished ? View.VISIBLE : View.GONE);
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
        worker.execute(() -> {
            final List<Object[]> picked = new ArrayList<>();
            for (Uri uri : uris) {
                String name = queryDisplayName(uri);
                File copy = ShimmyGameData.mediaCopy(getCacheDir(), name);
                ShimmyMediaExtractor.ValidationResult res;
                try {
                    copyUriToFile(uri, copy);
                    res = extractor.validateMedia(copy);
                } catch (IOException | RuntimeException e) {
                    res = ShimmyMediaExtractor.ValidationResult.error(e.getMessage());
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

    private void startSetup() {
        if (!state.canExtract() || !selection.isValid()) {
            return;
        }
        state.beginExtract();
        refreshUi();
        final List<File> mediaFiles = selection.files();
        final String editionKey = state.getEditionKey();
        final File filesDir = getFilesDir();
        final String version = ShimmyGameConfig.versionName(this);
        worker.execute(() -> {
            try {
                File stage = ShimmyGameData.begin(filesDir, config);
                postProgress(0, "Extracting game data...");
                extractor.extractMediaSet(mediaFiles, stage, editionKey, (pct, stageText) -> {
                    if (closed) {
                        throw new IllegalStateException("Setup was closed.");
                    }
                    postProgress(Math.max(0, Math.min(100, pct)) * 95 / 100, stageText);
                });
                postProgress(97, "Finishing...");
                ShimmyGameData.commit(filesDir, config, version);
                ShimmyGameData.clearMediaCopies(getCacheDir());
                mainHandler.post(() -> {
                    state.finishSuccess();
                    refreshUi();
                });
            } catch (Exception e) {
                ShimmyGameData.abandon(filesDir, config);
                final String message = e.getMessage();
                mainHandler.post(() -> {
                    state.finishFailure(message);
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
