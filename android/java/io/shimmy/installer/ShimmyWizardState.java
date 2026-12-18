// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

/**
 * Pure JVM state of the first run setup, the same five steps as the desktop wizard: Welcome with
 * Browse, Parsing with a live log, Install Options, the extraction, then Complete with Launch.
 */
public final class ShimmyWizardState {
    public enum Step {
        WELCOME("Welcome"),
        PARSING("Parsing"),
        OPTIONS("Install Options"),
        INSTALLING("Installing"),
        COMPLETE("Complete");

        private final String title;

        Step(String title) {
            this.title = title;
        }

        public String getTitle() {
            return title;
        }
    }

    /** Parsing inspects each ROM in four phases: load, find headers, match version, map blobs. */
    public static final int PARSE_PHASES = 4;

    /** One live log entry. rom is the zero based index of the ROM it belongs to. */
    public static final class LogEntry {
        public final int rom;
        public final String text;

        LogEntry(int rom, String text) {
            this.rom = rom;
            this.text = text;
        }
    }

    private final ShimmyGameConfig config;
    private Step step = Step.WELCOME;
    private String mediaDisplayName = "";
    private boolean mediaValid;
    private String editionKey = "";
    private String editionLabel = "";
    private String mediaStatus = "";

    private final List<String> romNames = new ArrayList<>();
    private final List<String> romEditions = new ArrayList<>();
    private final List<LogEntry> parseLog = new ArrayList<>();
    private int[] parsePhases = new int[0];
    private boolean parseComplete;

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

    /** Takes the ROMs Parsing will read, in pick order. */
    public void setRoms(ShimmyMediaSelection selection) {
        romNames.clear();
        romEditions.clear();
        if (selection != null) {
            for (ShimmyMediaSelection.Item item : selection.items()) {
                romNames.add(item.displayName);
                romEditions.add(item.result.editionLabel == null ? "" : item.result.editionLabel);
            }
        }
        parseReset();
    }

    public int getRomCount() {
        return romNames.size();
    }

    /** The player may pick or clear media until the parse starts. */
    public boolean isPickEnabled() {
        return step == Step.WELCOME;
    }

    /** Install takes a tap on Install Options once valid media is picked. */
    public boolean canInstall() {
        return step == Step.OPTIONS && mediaValid;
    }

    public boolean canBack() {
        return step == Step.PARSING || step == Step.OPTIONS;
    }

    public boolean canNext() {
        switch (step) {
            case WELCOME:
                return mediaValid;
            case PARSING:
                return parseComplete;
            case OPTIONS:
                return mediaValid;
            case COMPLETE:
                return true;
            default:
                return false;
        }
    }

    /** The label of the Next button on the current step. */
    public String nextLabel() {
        if (step == Step.OPTIONS) {
            return "Install";
        }
        if (step == Step.COMPLETE) {
            return "Launch";
        }
        return "Next";
    }

    /**
     * Moves one step on. Welcome starts a fresh parse and Install Options starts the extraction.
     * Answers false when the step holds Next, and on Complete where Launch is the last step.
     */
    public boolean next() {
        if (!canNext() || step == Step.COMPLETE) {
            return false;
        }
        if (step == Step.WELCOME) {
            parseReset();
            step = Step.PARSING;
        } else if (step == Step.PARSING) {
            step = Step.OPTIONS;
        } else if (step == Step.OPTIONS) {
            beginExtract();
        }
        return true;
    }

    public boolean back() {
        if (!canBack()) {
            return false;
        }
        if (step == Step.PARSING) {
            parseReset();
            step = Step.WELCOME;
        } else {
            step = Step.PARSING;
        }
        return true;
    }

    // ---- Parsing ----

    public void parseReset() {
        parseLog.clear();
        parsePhases = new int[romNames.size()];
        parseComplete = false;
    }

    public boolean isParseComplete() {
        return parseComplete;
    }

    public List<LogEntry> getParseLog() {
        return Collections.unmodifiableList(parseLog);
    }

    /**
     * Runs the next phase of the next unfinished ROM and logs one entry for it. Answers false when
     * every ROM is done. The last phase completes Parsing.
     */
    public boolean parseStep() {
        int rom = 0;
        while (rom < parsePhases.length && parsePhases[rom] >= PARSE_PHASES) {
            rom++;
        }
        if (rom >= parsePhases.length) {
            parseComplete = parsePhases.length > 0;
            return false;
        }
        String name = romNames.get(rom);
        String edition = romEditions.get(rom);
        String text;
        switch (parsePhases[rom]) {
            case 0:
                text = name + ": Loading ROM";
                break;
            case 1:
                text = name + ": Finding headers";
                break;
            case 2:
                text = name + ": Matching version (" + (edition.isEmpty() ? config.getTitle() : edition) + ")";
                break;
            default:
                text = name + ": Mapping blobs (" + config.getTitle() + " assets)";
                break;
        }
        parseLog.add(new LogEntry(rom, text));
        parsePhases[rom]++;
        boolean all = true;
        for (int phases : parsePhases) {
            if (phases < PARSE_PHASES) {
                all = false;
            }
        }
        parseComplete = all;
        return true;
    }

    /** Runs every remaining phase. */
    public void parseRun() {
        while (parseStep()) {
            // Each pass logs one entry.
        }
    }

    /** The one overall percent across every ROM: finished phases over four phases per ROM. */
    public int getParsePercent() {
        if (parsePhases.length == 0) {
            return 0;
        }
        int done = 0;
        for (int phases : parsePhases) {
            done += phases;
        }
        return done * 100 / (parsePhases.length * PARSE_PHASES);
    }

    public int romLogCount(int rom) {
        int n = 0;
        for (LogEntry e : parseLog) {
            if (e.rom == rom) {
                n++;
            }
        }
        return n;
    }

    /** The entries of one ROM, one per line. */
    public String romLogText(int rom) {
        StringBuilder sb = new StringBuilder();
        for (LogEntry e : parseLog) {
            if (e.rom == rom) {
                if (sb.length() > 0) {
                    sb.append('\n');
                }
                sb.append(e.text);
            }
        }
        return sb.toString();
    }

    /** Every entry in run order, one per line, for the log textarea. */
    public String parseLogText() {
        StringBuilder sb = new StringBuilder();
        for (LogEntry e : parseLog) {
            if (sb.length() > 0) {
                sb.append('\n');
            }
            sb.append(e.text);
        }
        return sb.toString();
    }

    // ---- Install ----

    public void beginExtract() {
        this.step = Step.INSTALLING;
        this.progressPercent = 0;
        this.progressStage = "Preparing...";
        this.errorMessage = "";
    }

    public void updateProgress(int percent, String stage) {
        this.progressPercent = Math.max(0, Math.min(100, percent));
        this.progressStage = stage == null ? "" : stage;
    }

    /** A finished extraction moves on to Complete by itself. */
    public void finishSuccess() {
        this.progressPercent = 100;
        this.progressStage = "Game data is ready.";
        this.errorMessage = "";
        this.step = Step.COMPLETE;
    }

    /** A failed extraction returns to Install Options with the error, so the player can retry. */
    public void finishFailure(String error) {
        this.progressPercent = 0;
        this.progressStage = "";
        this.errorMessage = (error == null || error.isEmpty()) ? "Setup failed." : error;
        this.step = Step.OPTIONS;
    }

    /** The support link the Complete step shows, or null before the setup succeeds. */
    public String getSupportLink() {
        return step == Step.COMPLETE ? config.getSupportUrl() : null;
    }

    /** The one sentence the Complete step shows, or null. Steps carry no subtitle. */
    public String getSuccessText() {
        return step == Step.COMPLETE ? config.getTitle() + " is ready to play." : null;
    }
}
