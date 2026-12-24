// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;

/**
 * Launcher Activity of a game APK, configured by {@code assets/shimmy-game.properties}. It shows no
 * window of its own.
 *
 * <p>It installs the crash reporter and shows the last run's crash report when there is one.
 * Otherwise it starts targetActivityClass. The game finds its own data.
 */
public class ShimmyLaunchActivity extends Activity {
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        ShimmyGameConfig config = ShimmyGameConfig.fromAssets(this);
        ShimmyCrash.Info info = ShimmyCrash.info(this, config);
        ShimmyCrash.install(this, info);
        if (!ShimmyCrash.showPendingIfAny(this, info)) {
            Intent game = new Intent().setClassName(this, config.getTargetActivityClass());
            game.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            startActivity(game);
        }
        finish();
    }
}
