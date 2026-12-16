// SPDX-License-Identifier: MIT
package android.content;

import android.content.pm.PackageManager;
import android.content.res.AssetManager;

/** Pure-JVM test stand-in with only the members the config readers call. */
public abstract class Context {
    public abstract AssetManager getAssets();

    public abstract String getPackageName();

    public abstract PackageManager getPackageManager();
}
