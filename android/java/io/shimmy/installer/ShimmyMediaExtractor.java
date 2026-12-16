// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import java.io.File;
import java.io.IOException;

/**
 * Pluggable media validation and asset extraction interface for Android ports.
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

    default byte[] extractAdaptiveIconPng(File sourceFile) {
        return null;
    }
}
