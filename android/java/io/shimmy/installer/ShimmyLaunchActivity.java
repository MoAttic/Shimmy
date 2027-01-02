// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.util.Log;

/**
 * Launcher Activity of a game APK, configured by {@code assets/shimmy-game.properties}. It shows no
 * window of its own.
 *
 * <p>It installs the crash reporter and shows the last run's crash report when there is one.
 * Otherwise it starts targetActivityClass with the start intent's {@link ShimmyLaunchArguments}.
 * Arguments of the wrong type are logged and start nothing. The game finds its own data.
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
            Intent start = getIntent();
            try {
                String[] arguments = ShimmyLaunchArguments.of(start.hasExtra(ShimmyLaunchArguments.EXTRA),
                    start.getStringArrayExtra(ShimmyLaunchArguments.EXTRA));
                if (arguments.length > 0) {
                    game.putExtra(ShimmyLaunchArguments.EXTRA, arguments);
                }
                startActivity(game);
            } catch (IllegalArgumentException refused) {
                Log.e("Shimmy", refused.getMessage());
            }
        }
        finish();
    }
}
