// SPDX-License-Identifier: MIT
package io.shimmy.installer;

/**
 * Pure-JVM 5-step wizard state machine for the Android Material 3 installer flow.
 */
public final class ShimmyWizardState {
    public enum Step {
        SELECT_MEDIA("Select Media"),
        OPTIONS("Install Summary"),
        READY("Ready to Build"),
        INSTALLING("Building APK"),
        FINISH("Install and Launch");

        private final String title;

        Step(String title) {
            this.title = title;
        }

        public String getTitle() {
            return title;
        }
    }

    private final ShimmyAndroidConfig config;
    private Step step = Step.SELECT_MEDIA;
    private String mediaDisplayName = "";
    private boolean mediaValid;
    private String editionKey = "";
    private String editionLabel = "";
    private String mediaStatus = "";

    private String installedVersion = "";
    private boolean gameInstalled;
    private ShimmyVersion.Summary versionSummary;

    private int progressPercent;
    private String progressStage = "";
    private boolean buildSucceeded;
    private String outputApkPath = "";
    private String errorMessage = "";

    public ShimmyWizardState(ShimmyAndroidConfig config) {
        if (config == null) {
            throw new IllegalArgumentException("config is required");
        }
        this.config = config;
        this.versionSummary = ShimmyVersion.compare(null, config.getTargetVersion());
    }

    public ShimmyAndroidConfig getConfig() {
        return config;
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

    public String getInstalledVersion() {
        return installedVersion;
    }

    public ShimmyVersion.Summary getVersionSummary() {
        return versionSummary;
    }

    public int getProgressPercent() {
        return progressPercent;
    }

    public String getProgressStage() {
        return progressStage;
    }

    public boolean isBuildSucceeded() {
        return buildSucceeded;
    }

    public String getOutputApkPath() {
        return outputApkPath;
    }

    public String getErrorMessage() {
        return errorMessage;
    }

    public void setInstalledVersion(String installedVersion) {
        this.installedVersion = installedVersion == null ? "" : installedVersion.trim();
        this.versionSummary = ShimmyVersion.compare(
            this.installedVersion.isEmpty() ? null : this.installedVersion,
            config.getTargetVersion()
        );
    }

    /**
     * Records whether the game package is on the device. A package with no versionName still
     * counts, so this is kept apart from {@link #setInstalledVersion(String)}.
     */
    public void setGameInstalled(boolean gameInstalled) {
        this.gameInstalled = gameInstalled;
    }

    public boolean isGameInstalled() {
        return gameInstalled;
    }

    /** Step 3 shows Uninstall only while the game package is on the device. */
    public boolean isUninstallOffered() {
        return gameInstalled;
    }

    /** Uninstall takes a tap while it is offered and no build is running. */
    public boolean isUninstallEnabled() {
        return gameInstalled && step != Step.INSTALLING;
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

    public boolean canGoBack() {
        return step == Step.OPTIONS || step == Step.READY;
    }

    public boolean canGoNext() {
        switch (step) {
            case SELECT_MEDIA:
                return mediaValid;
            case OPTIONS:
            case READY:
                return mediaValid;
            case INSTALLING:
                return false;
            case FINISH:
                return true;
            default:
                return false;
        }
    }

    public boolean goBack() {
        if (!canGoBack()) {
            return false;
        }
        step = Step.values()[step.ordinal() - 1];
        return true;
    }

    public boolean goNext() {
        if (!canGoNext()) {
            return false;
        }
        if (step.ordinal() + 1 < Step.values().length) {
            step = Step.values()[step.ordinal() + 1];
        }
        return true;
    }

    public void beginBuild() {
        this.step = Step.INSTALLING;
        this.progressPercent = 0;
        this.progressStage = "Preparing...";
        this.buildSucceeded = false;
        this.outputApkPath = "";
        this.errorMessage = "";
    }

    public void updateProgress(int percent, String stage) {
        this.progressPercent = Math.max(0, Math.min(100, percent));
        this.progressStage = stage == null ? "" : stage;
    }

    public void finishBuildSuccess(String apkPath) {
        this.progressPercent = 100;
        this.progressStage = "APK ready to install.";
        this.buildSucceeded = true;
        this.outputApkPath = apkPath == null ? "" : apkPath;
        this.errorMessage = "";
        this.step = Step.FINISH;
    }

    /** The support link the Finish step shows after a successful build, or null. */
    public String getSupportLink() {
        return (step == Step.FINISH && buildSucceeded) ? config.getSupportUrl() : null;
    }

    /**
     * The one sentence the Finish step shows once the built game is on the device, or null.
     * Steps carry no subtitle.
     */
    public String getSuccessText() {
        return (step == Step.FINISH && buildSucceeded && gameInstalled)
            ? config.getTitle() + " has been successfully installed." : null;
    }

    public void finishBuildFailure(String error) {
        this.buildSucceeded = false;
        this.outputApkPath = "";
        this.errorMessage = (error == null || error.isEmpty()) ? "APK build failed." : error;
        this.step = Step.FINISH;
    }
}
