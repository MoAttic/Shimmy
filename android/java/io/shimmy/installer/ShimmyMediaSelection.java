// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import java.io.File;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

/**
 * The media files the player picked, each with its validation. A single media port holds at most
 * one file and a new pick replaces it. A multi media port appends picks until Clear.
 */
public final class ShimmyMediaSelection {
    /** One picked file and the extractor's verdict on it. */
    public static final class Item {
        public final String displayName;
        public final File file;
        public final ShimmyMediaExtractor.ValidationResult result;

        Item(String displayName, File file, ShimmyMediaExtractor.ValidationResult result) {
            this.displayName = displayName == null ? "" : displayName;
            this.file = file;
            this.result = result == null ? ShimmyMediaExtractor.ValidationResult.error("Not validated.") : result;
        }

        /** One list line: the name and its edition, or the name and why it was refused. */
        public String describe() {
            if (result.valid) {
                return displayName + " - " + (result.editionLabel.isEmpty() ? "verified" : result.editionLabel);
            }
            return displayName + " - " + (result.errorMessage.isEmpty() ? "not supported" : result.errorMessage);
        }
    }

    private final boolean multi;
    private final List<Item> items = new ArrayList<>();

    public ShimmyMediaSelection(boolean multi) {
        this.multi = multi;
    }

    public boolean isMulti() {
        return multi;
    }

    /**
     * Records one validated pick. Single media replaces the selection. Multi media replaces a pick
     * of the same name and appends any other.
     */
    public void add(String displayName, File file, ShimmyMediaExtractor.ValidationResult result) {
        Item item = new Item(displayName, file, result);
        if (!multi) {
            items.clear();
            items.add(item);
            return;
        }
        for (int i = 0; i < items.size(); i++) {
            if (items.get(i).displayName.equals(item.displayName)) {
                items.set(i, item);
                return;
            }
        }
        items.add(item);
    }

    public void clear() {
        items.clear();
    }

    public boolean isEmpty() {
        return items.isEmpty();
    }

    public List<Item> items() {
        return Collections.unmodifiableList(items);
    }

    /** True when at least one file is picked and every pick validated. */
    public boolean isValid() {
        if (items.isEmpty()) {
            return false;
        }
        for (Item item : items) {
            if (!item.result.valid || item.file == null) {
                return false;
            }
        }
        return true;
    }

    /** The validated files in pick order, for the extractor. */
    public List<File> files() {
        List<File> out = new ArrayList<>();
        for (Item item : items) {
            out.add(item.file);
        }
        return out;
    }

    /** The names of every pick, comma separated. */
    public String displayName() {
        StringBuilder sb = new StringBuilder();
        for (Item item : items) {
            if (sb.length() > 0) {
                sb.append(", ");
            }
            sb.append(item.displayName);
        }
        return sb.toString();
    }

    /** One line per pick, see {@link Item#describe()}. */
    public String describe() {
        StringBuilder sb = new StringBuilder();
        for (Item item : items) {
            if (sb.length() > 0) {
                sb.append('\n');
            }
            sb.append(item.describe());
        }
        return sb.toString();
    }

    /**
     * One verdict over every pick. Valid picks join their edition keys with commas and their
     * labels with ", ". The first refused pick names itself in the error.
     */
    public ShimmyMediaExtractor.ValidationResult aggregate() {
        if (items.isEmpty()) {
            return ShimmyMediaExtractor.ValidationResult.error("No media selected.");
        }
        if (items.size() == 1) {
            return items.get(0).result;
        }
        StringBuilder keys = new StringBuilder();
        StringBuilder labels = new StringBuilder();
        for (Item item : items) {
            if (!item.result.valid) {
                String why = item.result.errorMessage.isEmpty() ? "not supported" : item.result.errorMessage;
                return ShimmyMediaExtractor.ValidationResult.error(item.displayName + ": " + why);
            }
            if (keys.length() > 0) {
                keys.append(',');
            }
            keys.append(item.result.editionKey);
            String label = item.result.editionLabel.isEmpty() ? item.displayName : item.result.editionLabel;
            if (labels.length() > 0) {
                labels.append(", ");
            }
            labels.append(label);
        }
        return ShimmyMediaExtractor.ValidationResult.ok(keys.toString(), labels.toString());
    }
}
