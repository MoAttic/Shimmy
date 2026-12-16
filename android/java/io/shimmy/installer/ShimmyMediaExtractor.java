// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import java.io.File;
import java.io.IOException;
import java.util.List;

/**
 * Pluggable media validation and asset extraction interface for Android ports.
 *
 * <p>A single file port implements {@link #extractMedia}. A port whose game reads several media
 * files at once, such as several ROM dumps, overrides {@link #extractMediaSet} and
 * {@link #extractIconPng(List, File)}. The installer always calls the set forms.
 */
public interface ShimmyMediaExtractor {
    final class ValidationResult {
        public final boolean valid;
        public final String editionKey;
        public final String editionLabel;
        public final String errorMessage;

        private ValidationResult(boolean valid, String editionKey, String editionLabel, String errorMessage) {
            this.valid = valid;
            this.editionKey = editionKey == null ? "" : editionKey;
            this.editionLabel = editionLabel == null ? "" : editionLabel;
            this.errorMessage = errorMessage == null ? "" : errorMessage;
        }

        public static ValidationResult ok(String editionKey, String editionLabel) {
            return new ValidationResult(true, editionKey, editionLabel, "");
        }

        public static ValidationResult ok() {
            return new ValidationResult(true, "", "", "");
        }

        public static ValidationResult error(String message) {
            return new ValidationResult(false, "", "", message);
        }
    }

    interface ProgressListener {
        void onProgress(int percent, String stage);
    }

    ValidationResult validateMedia(File sourceFile);

    void extractMedia(File sourceFile, File stageDir, String expectedEdition, ProgressListener progress)
        throws IOException;

    /**
     * Extracts every selected media file into one stage directory. The default runs
     * {@link #extractMedia} for each file in order and splits the progress evenly between them.
     *
     * @param sources the validated media, in the order the player picked them
     * @param expectedEdition the edition keys the validation reported, comma separated
     */
    default void extractMediaSet(List<File> sources, File stageDir, String expectedEdition,
                                 ProgressListener progress) throws IOException {
        if (sources == null || sources.isEmpty()) {
            throw new IOException("Select at least one media file.");
        }
        String[] editions = expectedEdition == null ? new String[0] : expectedEdition.split(",", -1);
        final int count = sources.size();
        for (int i = 0; i < count; i++) {
            final int index = i;
            String edition = editions.length == count ? editions[i] : (expectedEdition == null ? "" : expectedEdition);
            ProgressListener scaled = progress == null ? null
                : (pct, stage) -> progress.onProgress((index * 100 + Math.max(0, Math.min(100, pct))) / count, stage);
            extractMedia(sources.get(i), stageDir, edition, scaled);
        }
    }

    default byte[] extractAdaptiveIconPng(File sourceFile) {
        return null;
    }

    /**
     * The game icon PNG for a media set, read after {@link #extractMediaSet} filled stageDir. The
     * installer stores it as {@code assets/shimmy_game_icon.png} and puts it in place of every
     * {@code res/mipmap-*}{@code /ic_launcher*.png} of the game template. The default asks
     * {@link #extractAdaptiveIconPng(File)} for each file in turn and returns the first icon.
     *
     * @return PNG bytes, or null to keep the template icons
     */
    default byte[] extractIconPng(List<File> sources, File stageDir) throws IOException {
        if (sources == null) {
            return null;
        }
        for (File source : sources) {
            byte[] png = extractAdaptiveIconPng(source);
            if (png != null && png.length > 0) {
                return png;
            }
        }
        return null;
    }
}
