// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import android.app.Activity;
import android.content.Intent;
import android.content.res.AssetManager;
import android.os.Bundle;
import android.view.Gravity;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * Launcher Activity of a game APK, configured by {@code assets/shimmy-game.properties}.
 *
 * <p>Installs the crash reporter and shows the last run's crash report when there is one. When
 * unpackAssetDir is set it copies {@code assets/<unpackAssetDir>} to
 * {@code filesDir/<unpackAssetDir>} once per installed APK, stamped by a {@code .ready} file that
 * holds the APK path, and requires unpackMarkerFile there. Then it starts targetActivityClass.
 */
public class ShimmyLaunchActivity extends Activity {
    private static final ExecutorService WORKER = Executors.newSingleThreadExecutor();
    static final String READY_STAMP = ".ready";

    private TextView status;
    private ProgressBar bar;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        final ShimmyGameConfig config = ShimmyGameConfig.fromAssets(this);
        ShimmyCrash.Info info = ShimmyCrash.info(this, config);
        ShimmyCrash.install(this, info);
        if (ShimmyCrash.showPendingIfAny(this, info)) {
            finish();
            return;
        }
        if (config.getUnpackAssetDir() == null) {
            launch(config.getTargetActivityClass());
            return;
        }
        setContentView(buildScreen(config.getTitle()));
        WORKER.execute(() -> {
            try {
                unpack(config.getUnpackAssetDir(), config.getUnpackMarkerFile());
                runOnUiThread(() -> launch(config.getTargetActivityClass()));
            } catch (IOException e) {
                runOnUiThread(() -> status.setText("Cannot prepare the game. " + e.getMessage()));
            }
        });
    }

    private LinearLayout buildScreen(String title) {
        ShimmyUi ui = new ShimmyUi(this);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setGravity(Gravity.CENTER);
        root.setBackgroundColor(ui.surface());
        int pad = ui.dp(24);
        root.setPadding(pad, pad, pad, pad);
        root.setFitsSystemWindows(true);
        status = ui.text("Preparing " + title, 20, ui.primaryText(), true);
        status.setGravity(Gravity.CENTER);
        root.addView(status, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT));
        bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setMax(100);
        LinearLayout.LayoutParams barLp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ui.dp(10));
        barLp.topMargin = ui.dp(16);
        root.addView(bar, barLp);
        return root;
    }

    private void launch(String activityClass) {
        if (isFinishing() || isDestroyed()) {
            return;
        }
        Intent intent = new Intent().setClassName(this, activityClass);
        intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        startActivity(intent);
        finish();
    }

    private void unpack(String assetDir, String marker) throws IOException {
        File dir = new File(getFilesDir(), assetDir);
        Files.createDirectories(dir.toPath());
        File ready = new File(dir, READY_STAMP);
        String revision = getPackageCodePath();
        if (ready.isFile() && revision.equals(new String(Files.readAllBytes(ready.toPath()), StandardCharsets.UTF_8))) {
            return;
        }
        Files.deleteIfExists(ready.toPath());
        File[] old = dir.listFiles();
        if (old != null) {
            for (File f : old) {
                if (f.isFile()) {
                    Files.delete(f.toPath());
                }
            }
        }
        AssetManager assets = getAssets();
        List<String> files = new ArrayList<>();
        listAssets(assets, assetDir, "", files);
        byte[] buffer = new byte[256 * 1024];
        for (int i = 0; i < files.size(); i++) {
            String rel = files.get(i);
            File out = new File(dir, rel);
            File parent = out.getParentFile();
            if (parent != null) {
                Files.createDirectories(parent.toPath());
            }
            final int base = i * 100 / files.size();
            final int span = Math.max(1, 100 / files.size());
            try (InputStream in = assets.open(assetDir + "/" + rel);
                 FileOutputStream os = new FileOutputStream(out)) {
                long size = in.available();
                long copied = 0;
                int last = -1;
                for (int n; (n = in.read(buffer)) != -1;) {
                    os.write(buffer, 0, n);
                    copied += n;
                    int pct = size > 0 ? Math.min(100, base + (int) (span * copied / size)) : base;
                    if (pct != last) {
                        final int shown = pct;
                        runOnUiThread(() -> bar.setProgress(shown));
                        last = pct;
                    }
                }
                if (size > 0 && copied < size) {
                    throw new IOException("Incomplete game assets. Rebuild the APK.");
                }
            }
        }
        if (marker != null && !new File(dir, marker).isFile()) {
            throw new IOException("Missing " + marker + ". Rebuild the APK.");
        }
        Files.write(ready.toPath(), revision.getBytes(StandardCharsets.UTF_8));
    }

    /** Lists files under an asset folder, depth first. AssetManager lists a file as an empty folder. */
    private static void listAssets(AssetManager assets, String root, String rel, List<String> out)
        throws IOException {
        String path = rel.isEmpty() ? root : root + "/" + rel;
        String[] children = assets.list(path);
        if (children == null || children.length == 0) {
            if (!rel.isEmpty()) {
                out.add(rel);
            }
            return;
        }
        java.util.Arrays.sort(children);
        for (String child : children) {
            listAssets(assets, root, rel.isEmpty() ? child : rel + "/" + child, out);
        }
    }
}
