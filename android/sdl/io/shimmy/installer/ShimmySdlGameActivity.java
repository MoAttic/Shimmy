// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import android.content.Intent;
import android.os.Build;
import android.os.Bundle;
import android.util.Log;
import android.view.Window;
import android.view.WindowManager;

import org.libsdl.app.SDLActivity;

/**
 * SDL3 game Activity of a game APK, configured by {@code assets/shimmy-game.properties}.
 *
 * <p>It lives in android/sdl so a build without the SDL3 Java sources never compiles it. It
 * installs the crash reporter, shows the last run's crash report when there is one, and keeps the
 * game immersive fullscreen into the display cutout.
 */
public class ShimmySdlGameActivity extends SDLActivity {
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        ShimmyGameConfig config = ShimmyGameConfig.fromAssets(this);
        ShimmyCrash.Info info = ShimmyCrash.info(this, config);
        ShimmyCrash.install(getApplicationContext(), info);
        super.onCreate(savedInstanceState);
        applyImmersiveFullscreen();
        ShimmyCrash.showPendingIfAny(this, info);
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        if (intent != null) {
            if (intent.hasExtra(ShimmyLaunchArguments.EXTRA)) {
                Log.e("Shimmy", "the game runs already, so it takes no launch arguments: stop it first (am start -S)");
            }
            setIntent(intent);
        }
    }

    /** SDL's main thread reads this once, as the game's command line. */
    @Override
    protected String[] getArguments() {
        Intent start = getIntent();
        return ShimmyLaunchArguments.of(start.hasExtra(ShimmyLaunchArguments.EXTRA),
            start.getStringArrayExtra(ShimmyLaunchArguments.EXTRA));
    }

    @Override
    protected void onResume() {
        super.onResume();
        applyImmersiveFullscreen();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            applyImmersiveFullscreen();
        }
    }

    /**
     * SDL calls this when it creates or changes its window, and would pick an orientation from the
     * window's shape. The manifest's, and then the game's own request, stand instead.
     */
    @Override
    public void setOrientationBis(int w, int h, boolean resizable, String hint) {
    }

    private void applyImmersiveFullscreen() {
        if (isFinishing()) {
            return;
        }
        Window window = getWindow();
        window.addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);
        window.clearFlags(WindowManager.LayoutParams.FLAG_FORCE_NOT_FULLSCREEN);
        if (Build.VERSION.SDK_INT >= 28) {
            WindowManager.LayoutParams attrs = window.getAttributes();
            attrs.layoutInDisplayCutoutMode = Build.VERSION.SDK_INT >= 30
                ? WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS
                : WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            window.setAttributes(attrs);
        }
        ShimmyUi.hideSystemBars(window);
        SDLActivity.mFullscreenModeActive = true;
    }
}
