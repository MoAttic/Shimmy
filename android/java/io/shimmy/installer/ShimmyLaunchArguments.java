// SPDX-License-Identifier: MIT
package io.shimmy.installer;

/**
 * The launch arguments of a game APK: one string array extra of the start intent, handed to the
 * game's command line as it is. The game judges the words.
 *
 * <p>{@code am start -S -n <package>/io.shimmy.installer.ShimmyLaunchActivity
 * --esa io.shimmy.installer.ARGUMENTS +demo,2}
 */
public final class ShimmyLaunchArguments {
    /** The intent extra that holds the arguments. */
    public static final String EXTRA = "io.shimmy.installer.ARGUMENTS";

    private ShimmyLaunchArguments() {
    }

    /**
     * Reads the extra. A start that carries none asks for no arguments.
     *
     * @param present whether the intent carries {@link #EXTRA}
     * @param value the extra's value
     * @return a copy of the arguments
     * @throws IllegalArgumentException when the extra is not an array of whole C strings
     */
    public static String[] of(boolean present, Object value) {
        if (!present) {
            return new String[0];
        }
        if (!(value instanceof String[])) {
            throw new IllegalArgumentException(EXTRA + " takes a string array (am start --esa)");
        }
        String[] arguments = ((String[]) value).clone();
        for (String argument : arguments) {
            if (argument == null || argument.indexOf('\0') >= 0) {
                throw new IllegalArgumentException(EXTRA + " holds a missing argument or a NUL");
            }
        }
        return arguments;
    }
}
