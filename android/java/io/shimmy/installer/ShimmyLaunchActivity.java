// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.util.Log;

import java.io.IOException;

/**
 * Launcher Activity of a game APK, configured by {@code assets/shimmy-game.properties}. It shows no
 * window of its own.
 *
 * <p>It installs the crash reporter and shows the last run's crash report when there is one. Then
 * it checks the game data folder in app private storage. When the first run setup has not filled it
 * yet, it starts {@link ShimmySetupActivity}. Otherwise it starts targetActivityClass.
 */
public class ShimmyLaunchActivity extends Activity {
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        ShimmyGameConfig config = ShimmyGameConfig.fromAssets(this);
        ShimmyCrash.Info info = ShimmyCrash.info(this, config);
        ShimmyCrash.install(this, info);
        if (ShimmyCrash.showPendingIfAny(this, info)) {
            finish();
            return;
        }
        if (!isDataReady(config)) {
            startActivity(new Intent(this, ShimmySetupActivity.class));
            finish();
            return;
        }
        Intent game = new Intent().setClassName(this, config.getTargetActivityClass());
        game.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        startActivity(game);
        finish();
    }

    /** Finishes a setup the system cut off, then checks the data. The setup names the cause of a failure. */
    private boolean isDataReady(ShimmyGameConfig config) {
        try {
            ShimmyGameData.recover(getFilesDir(), config);
        } catch (IOException e) {
            Log.e(config.getTitle(), "Cannot finish the last setup", e);
            return false;
        }
        return ShimmyGameData.isReady(getFilesDir(), config);
    }
}
