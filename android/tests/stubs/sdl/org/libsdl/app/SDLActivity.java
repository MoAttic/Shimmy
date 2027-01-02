// SPDX-License-Identifier: MIT
package org.libsdl.app;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;

/**
 * Compile-only stand-in for SDL3's SDLActivity with the members ShimmySdlGameActivity uses, so
 * the tests compile it against android.jar without the SDL3 sources.
 */
public class SDLActivity extends Activity {
    public static boolean mFullscreenModeActive;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
    }

    @Override
    protected void onResume() {
        super.onResume();
    }

    protected String[] getArguments() {
        return new String[0];
    }

    public void setOrientationBis(int w, int h, boolean resizable, String hint) {
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
    }
}
