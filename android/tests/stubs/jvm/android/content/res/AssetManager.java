// SPDX-License-Identifier: MIT
package android.content.res;

import java.io.IOException;
import java.io.InputStream;

/** Pure-JVM test stand-in with only the members the config readers call. */
public abstract class AssetManager {
    public abstract InputStream open(String fileName) throws IOException;
}
