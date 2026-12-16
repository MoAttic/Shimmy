// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.RadioButton;
import android.widget.RadioGroup;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * Material 3 DayNight uninstaller for the installer app. The installer manifest names this class
 * directly and it reads the same {@code assets/shimmy-installer.properties} as the installer. A
 * port may still subclass it and override {@link #createShimmyConfig()}.
 *
 * <p>Keep User Data keeps the local signing key so a later install upgrades in place, and asks the
 * player to tick Keep app data in the system dialog. Remove Everything clears every installer side
 * file and asks the player to leave that box clear. The game package itself is removed by the
 * system uninstaller through {@link Intent#ACTION_DELETE}.
 */
public class ShimmyUninstallActivity extends Activity {
    private final Handler main = new Handler(Looper.getMainLooper());
    private final ExecutorService worker = Executors.newSingleThreadExecutor();

    private ShimmyAndroidConfig config;
    private ShimmyUi ui;
    private ShimmyUninstallPlan.Choice choice = ShimmyUninstallPlan.Choice.KEEP_USER_DATA;
    private TextView planView;
    private TextView status;
    private Button uninstall;
    private View supportPanel;

    /** The port's installer config. The default reads assets/shimmy-installer.properties. */
    protected ShimmyAndroidConfig createShimmyConfig() {
        return ShimmyAndroidConfig.fromAssets(this);
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        config = createShimmyConfig();
        ui = new ShimmyUi(this);

        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(ui.surface());
        scroll.setFillViewport(true);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(ui.dp(20), ui.dp(24), ui.dp(20), ui.dp(28));
        scroll.addView(root, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT));
        root.addView(ui.header(config.getTitle(), config.getTargetVersion(), config.getAccentArgb(), "Uninstall",
            config.headerIconAsset(true)), ui.cardParams());

        LinearLayout card = ui.cardLayout();
        card.addView(ui.text("Uninstall " + config.getTitle(), 19, ui.primaryText(), true));
        card.addView(ui.text("Removes the game and the files this installer made.", 14, ui.secondaryText(), false));

        RadioGroup group = new RadioGroup(this);
        RadioButton keep = new RadioButton(this);
        keep.setId(1);
        keep.setText("Keep User Data (saves, settings, signing key)");
        keep.setTextColor(ui.primaryText());
        RadioButton everything = new RadioButton(this);
        everything.setId(2);
        everything.setText("Remove Everything, including user data");
        everything.setTextColor(ui.primaryText());
        group.addView(keep);
        group.addView(everything);
        group.check(1);
        group.setOnCheckedChangeListener((g, id) -> {
            choice = id == 2 ? ShimmyUninstallPlan.Choice.REMOVE_EVERYTHING : ShimmyUninstallPlan.Choice.KEEP_USER_DATA;
            refreshPlan();
        });
        LinearLayout.LayoutParams groupLp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT);
        groupLp.topMargin = ui.dp(12);
        groupLp.bottomMargin = ui.dp(12);
        card.addView(group, groupLp);

        planView = ui.text("", 12, ui.primaryText(), false);
        planView.setTypeface(Typeface.MONOSPACE);
        planView.setPadding(ui.dp(12), ui.dp(10), ui.dp(12), ui.dp(10));
        planView.setBackground(ui.box(ui.surface(), ui.stroke(), 8));
        card.addView(planView);
        status = ui.text("", 13, ui.secondaryText(), false);
        LinearLayout.LayoutParams stLp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT);
        stLp.topMargin = ui.dp(10);
        card.addView(status, stLp);
        supportPanel = ui.supportPanel(config.getSupportUrl(), config.getAccentArgb());
        LinearLayout.LayoutParams spLp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT);
        spLp.topMargin = ui.dp(14);
        card.addView(supportPanel, spLp);
        root.addView(card, ui.cardParams());

        uninstall = ui.button("Uninstall", true, config.getAccentArgb());
        uninstall.setOnClickListener(v -> runUninstall());
        Button cancel = ui.button("Cancel", false, config.getAccentArgb());
        cancel.setOnClickListener(v -> finish());
        LinearLayout.LayoutParams bLp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT);
        bLp.bottomMargin = ui.dp(10);
        root.addView(uninstall, bLp);
        root.addView(cancel, bLp);
        setContentView(scroll);
        refreshPlan();
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        worker.shutdownNow();
    }

    private ShimmyUninstallPlan plan() {
        return ShimmyUninstallPlan.build(choice, config.getGameId(), config.getGamePackageId(),
            config.getGeneratedApkName(), getFilesDir(),
            getCacheDir(), ShimmyApkFileProvider.getOutputDirectory(this));
    }

    private void refreshPlan() {
        ShimmyUninstallPlan p = plan();
        planView.setText(p.describe());
        status.setText(p.systemDialogHint());
        status.setTextColor(ui.secondaryText());
    }

    private void runUninstall() {
        final ShimmyUninstallPlan p = plan();
        uninstall.setEnabled(false);
        supportPanel.setVisibility(View.GONE);
        status.setText("Removing installer files...");
        worker.execute(() -> {
            final int failed = p.executeFiles();
            main.post(() -> {
                if (isFinishing() || isDestroyed()) {
                    return;
                }
                if (failed > 0) {
                    status.setText(failed + " installer files could not be removed.");
                    status.setTextColor(ui.errorText());
                }
                try {
                    startActivity(new Intent(Intent.ACTION_DELETE, Uri.parse(p.packageUri())));
                    status.setText(p.systemDialogHint());
                } catch (ActivityNotFoundException e) {
                    status.setText("The system uninstaller is not available.");
                    status.setTextColor(ui.errorText());
                }
                uninstall.setEnabled(true);
                refreshPlan();
                if (failed > 0) {
                    status.setText(failed + " installer files could not be removed.");
                    status.setTextColor(ui.errorText());
                }
                supportPanel.setVisibility(config.supportLinkAfterUninstall(failed) != null
                    ? View.VISIBLE : View.GONE);
            });
        });
    }
}
