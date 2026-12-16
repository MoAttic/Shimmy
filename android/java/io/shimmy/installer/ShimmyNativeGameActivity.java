// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import android.app.NativeActivity;
import android.graphics.Color;
import android.graphics.drawable.ColorDrawable;
import android.os.Build;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;

/**
 * NativeActivity of a game APK, configured by {@code assets/shimmy-game.properties}. The manifest
 * names the native library with the {@code android.app.lib_name} meta-data.
 *
 * <p>Installs the crash reporter, keeps the screen on over a black window, hides the system bars
 * from API 26 through 35, and with captureStderrLog copies native stderr to
 * {@code filesDir/runtime.log}, moved to {@code previous.log} every 16 KiB.
 */
public class ShimmyNativeGameActivity extends NativeActivity {
    static final int LOG_ROTATE_BYTES = 16384;
    private static boolean capturing;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        ShimmyGameConfig config = ShimmyGameConfig.fromAssets(this);
        if (config.isCaptureStderrLog()) {
            captureStderr(config.getTitle());
        }
        ShimmyCrash.install(this, ShimmyCrash.info(this, config));
        super.onCreate(savedInstanceState);
        Window window = getWindow();
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        window.setBackgroundDrawable(new ColorDrawable(Color.BLACK));
        applyFullscreen();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            applyFullscreen();
        }
    }

    @SuppressWarnings("deprecation")
    private void applyFullscreen() {
        Window window = getWindow();
        View decor = window == null ? null : window.getDecorView();
        if (decor == null) {
            return;
        }
        if (Build.VERSION.SDK_INT >= 30) {
            WindowInsetsController controller = decor.getWindowInsetsController();
            if (controller != null) {
                controller.hide(WindowInsets.Type.statusBars() | WindowInsets.Type.navigationBars());
                controller.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            }
        } else {
            decor.setSystemUiVisibility(
                View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                | View.SYSTEM_UI_FLAG_FULLSCREEN
                | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
        }
    }

    private void captureStderr(final String tag) {
        if (capturing) {
            return;
        }
        final File dir = getFilesDir();
        try {
            final ParcelFileDescriptor[] pipe = ParcelFileDescriptor.createPipe();
            try (ParcelFileDescriptor writer = pipe[1]) {
                Os.dup2(writer.getFileDescriptor(), 2);
            }
            capturing = true;
            new Thread(() -> {
                File log = new File(dir, "runtime.log");
                File previous = new File(dir, "previous.log");
                try (InputStream in = new ParcelFileDescriptor.AutoCloseInputStream(pipe[0])) {
                    Files.deleteIfExists(previous.toPath());
                    byte[] buffer = new byte[4096];
                    for (;;) {
                        try (FileOutputStream out = new FileOutputStream(log)) {
                            int length = 0;
                            while (length < LOG_ROTATE_BYTES) {
                                int count = in.read(buffer);
                                if (count < 0) {
                                    return;
                                }
                                out.write(buffer, 0, count);
                                length += count;
                            }
                        }
                        Files.move(log.toPath(), previous.toPath(), StandardCopyOption.REPLACE_EXISTING,
                            StandardCopyOption.ATOMIC_MOVE);
                    }
                } catch (IOException e) {
                    Log.e(tag, "Cannot save runtime log", e);
                }
            }, "Runtime log").start();
        } catch (IOException | ErrnoException e) {
            Log.e(tag, "Cannot capture runtime log", e);
        }
    }
}
