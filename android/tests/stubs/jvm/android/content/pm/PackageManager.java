// SPDX-License-Identifier: MIT
package android.content.pm;

/** Pure-JVM test stand-in with only the members the config readers call. */
public abstract class PackageManager {
    public static class NameNotFoundException extends Exception {
        public NameNotFoundException(String name) {
            super(name);
        }
    }

    public abstract PackageInfo getPackageInfo(String packageName, int flags) throws NameNotFoundException;
}
