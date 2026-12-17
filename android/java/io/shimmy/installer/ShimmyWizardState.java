// SPDX-License-Identifier: MIT
package io.shimmy.installer;

/**
 * Pure JVM state of the first run setup: pick the media, extract it into app private storage, play.
 */
public final class ShimmyWizardState {
    public enum Step {
        SELECT_MEDIA("Select Media"),
        EXTRACTING("Setting Up"),
        FINISH("Ready to Play");

        private final String title;

        Step(String title) {
            this.title = title;
        }

        public String getTitle() {
            return title;
        }
    }

    private final ShimmyGameConfig config;
    private Step step = Step.SELECT_MEDIA;
    private String mediaDisplayName = "";
    private boolean mediaValid;
    private String editionKey = "";
    private String editionLabel = "";
    private String mediaStatus = "";

    private int progressPercent;
    private String progressStage = "";
    private String errorMessage = "";

    public ShimmyWizardState(ShimmyGameConfig config) {
        if (config == null) {
            throw new IllegalArgumentException("config is required");
        }
        this.config = config;
    }

    public Step getStep() {
        return step;
    }

    public String getMediaDisplayName() {
        return mediaDisplayName;
    }

    public boolean isMediaValid() {
        return mediaValid;
    }

    public String getEditionKey() {
        return editionKey;
    }

    public String getEditionLabel() {
        return editionLabel;
    }

    public String getMediaStatus() {
        return mediaStatus;
    }

    public int getProgressPercent() {
        return progressPercent;
    }

    public String getProgressStage() {
        return progressStage;
    }

    public String getErrorMessage() {
        return errorMessage;
    }

    public void setMediaValidation(String displayName, ShimmyMediaExtractor.ValidationResult result) {
        this.mediaDisplayName = displayName == null ? "" : displayName;
        if (result == null || !result.valid) {
            this.mediaValid = false;
            this.editionKey = "";
            this.editionLabel = "";
            this.mediaStatus = (result != null && result.errorMessage != null && !result.errorMessage.isEmpty())
                ? result.errorMessage
                : "Selected media could not be validated.";
            return;
        }
        this.mediaValid = true;
        this.editionKey = result.editionKey == null ? "" : result.editionKey;
        this.editionLabel = result.editionLabel == null ? "" : result.editionLabel;
        this.mediaStatus = this.editionLabel.isEmpty() ? "Media verified." : ("Verified: " + this.editionLabel);
    }

    /** The player may pick or clear media until the extraction starts. */
    public boolean isPickEnabled() {
        return step == Step.SELECT_MEDIA;
    }

    /** Set Up takes a tap once valid media is picked and no extraction runs or has finished. */
    public boolean canExtract() {
        return step == Step.SELECT_MEDIA && mediaValid;
    }

    public void beginExtract() {
        this.step = Step.EXTRACTING;
        this.progressPercent = 0;
        this.progressStage = "Preparing...";
        this.errorMessage = "";
    }

    public void updateProgress(int percent, String stage) {
        this.progressPercent = Math.max(0, Math.min(100, percent));
        this.progressStage = stage == null ? "" : stage;
    }

    public void finishSuccess() {
        this.progressPercent = 100;
        this.progressStage = "Game data is ready.";
        this.errorMessage = "";
        this.step = Step.FINISH;
    }

    /** A failed extraction returns to media selection with the error, so the player can retry. */
    public void finishFailure(String error) {
        this.progressPercent = 0;
        this.progressStage = "";
        this.errorMessage = (error == null || error.isEmpty()) ? "Setup failed." : error;
        this.step = Step.SELECT_MEDIA;
    }

    /** The support link the Finish step shows, or null before the setup succeeds. */
    public String getSupportLink() {
        return step == Step.FINISH ? config.getSupportUrl() : null;
    }

    /** The one sentence the Finish step shows, or null. Steps carry no subtitle. */
    public String getSuccessText() {
        return step == Step.FINISH ? config.getTitle() + " is ready to play." : null;
    }
}
