// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import java.io.File;
import java.io.IOException;
import java.util.List;

/**
 * Pluggable media validation and asset extraction interface for Android ports.
 *
 * <p>A single file port implements {@link #extractMedia}. A port whose game reads several media
 * files at once, such as several ROM dumps, overrides {@link #extractMediaSet}. The setup always
 * calls the set form, with stageDir in the app private storage the game reads its data from.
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
}
