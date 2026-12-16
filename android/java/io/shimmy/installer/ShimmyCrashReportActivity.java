// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Bundle;
import android.util.TypedValue;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.IOException;

/**
 * Material 3 DayNight crash report shown on the next start, in a healthy process.
 *
 * <p>Buttons: Copy Report, Share Report, Report Issue (when an issue page is set) and Close.
 * Android keeps the crash folder in app private storage that no file manager can open, so the
 * desktop Open Folder button becomes Share Report here and hands report.txt to any app the player
 * picks. Declare it in the game manifest:
 * {@code <activity android:name="io.shimmy.installer.ShimmyCrashReportActivity" android:exported="false"
 * android:theme="@android:style/Theme.DeviceDefault.DayNight" />}
 */
public final class ShimmyCrashReportActivity extends Activity {
    public static final String EXTRA_BUNDLE_DIR = "io.shimmy.crash.BUNDLE_DIR";
    public static final String EXTRA_TITLE = "io.shimmy.crash.TITLE";
    public static final String EXTRA_VERSION = "io.shimmy.crash.VERSION";
    public static final String EXTRA_ACCENT_RGB = "io.shimmy.crash.ACCENT_RGB";
    public static final String EXTRA_ISSUE_URL = "io.shimmy.crash.ISSUE_URL";

    private static final int ISSUE_BODY_LIMIT = 1800;

    private ShimmyUi ui;
    private TextView status;
    private String report = "";
    private ShimmyCrashReport record;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        ui = new ShimmyUi(this);
        Intent in = getIntent();
        String dir = in.getStringExtra(EXTRA_BUNDLE_DIR);
        String title = orDefault(in.getStringExtra(EXTRA_TITLE), "The game");
        String version = orDefault(in.getStringExtra(EXTRA_VERSION), "");
        int accent = Color.rgb(0, 0, 0) | in.getIntExtra(EXTRA_ACCENT_RGB, 0x2563EB);
        final String issueUrl = in.getStringExtra(EXTRA_ISSUE_URL);
        if (dir != null) {
            try {
                report = ShimmyCrashStore.read(new File(dir, ShimmyCrashStore.REPORT_FILE));
                record = ShimmyCrashReport.parse(ShimmyCrashStore.read(new File(dir, ShimmyCrashStore.RAW_FILE)));
            } catch (IOException e) {
                report = "The crash report could not be read from " + dir;
            }
        }

        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(ui.surface());
        scroll.setFillViewport(true);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(ui.dp(20), ui.dp(24), ui.dp(20), ui.dp(28));
        scroll.addView(root, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT));

        root.addView(ui.header(title, version, accent, "Crash Report"), ui.cardParams());

        LinearLayout body = ui.cardLayout();
        body.addView(ui.text(title + " closed unexpectedly", 19, ui.primaryText(), true));
        TextView summary = ui.text("The game stopped with " + (record != null ? record.what() : "an error")
            + ". A report was saved on this device. Nothing is sent anywhere unless you choose Report Issue.",
            14, ui.secondaryText(), false);
        LinearLayout.LayoutParams sumLp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT);
        sumLp.topMargin = ui.dp(6);
        sumLp.bottomMargin = ui.dp(12);
        body.addView(summary, sumLp);

        TextView reportView = ui.text(report, 12, ui.primaryText(), false);
        reportView.setTypeface(Typeface.MONOSPACE);
        reportView.setTextIsSelectable(true);
        reportView.setPadding(ui.dp(12), ui.dp(10), ui.dp(12), ui.dp(10));
        HorizontalScrollView hs = new HorizontalScrollView(this);
        hs.setBackground(ui.box(ui.surface(), ui.stroke(), 8));
        hs.addView(reportView);
        body.addView(hs, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT));

        status = ui.text("", 13, ui.successText(), false);
        LinearLayout.LayoutParams stLp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT);
        stLp.topMargin = ui.dp(10);
        body.addView(status, stLp);
        root.addView(body, ui.cardParams());

        LinearLayout buttons = new LinearLayout(this);
        buttons.setOrientation(LinearLayout.VERTICAL);
        Button copy = ui.button("Copy Report", false, accent);
        copy.setOnClickListener(v -> copyReport());
        Button share = ui.button("Share Report", false, accent);
        share.setOnClickListener(v -> shareReport(title));
        boolean hasIssue = issueUrl != null && !issueUrl.isEmpty();
        Button close = ui.button("Close", !hasIssue, accent);
        close.setOnClickListener(v -> finish());
        if (hasIssue) {
            Button issue = ui.button("Report Issue", true, accent);
            issue.setOnClickListener(v -> reportIssue(issueUrl, title, version));
            buttons.addView(issue, buttonParams());
        }
        buttons.addView(copy, buttonParams());
        buttons.addView(share, buttonParams());
        buttons.addView(close, buttonParams());
        root.addView(buttons);
        setContentView(scroll);
    }

    private LinearLayout.LayoutParams buttonParams() {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = ui.dp(10);
        return lp;
    }

    private boolean copyReport() {
        ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
        if (cm == null) {
            showStatus("The clipboard is not available.", true);
            return false;
        }
        cm.setPrimaryClip(ClipData.newPlainText("Crash report", report));
        showStatus("Report copied to the clipboard.", false);
        return true;
    }

    private void shareReport(String title) {
        Intent send = new Intent(Intent.ACTION_SEND);
        send.setType("text/plain");
        send.putExtra(Intent.EXTRA_SUBJECT, title + " crash report");
        send.putExtra(Intent.EXTRA_TEXT, report);
        try {
            startActivity(Intent.createChooser(send, "Share crash report"));
        } catch (ActivityNotFoundException e) {
            showStatus("No app can receive the report.", true);
        }
    }

    private void reportIssue(String issueUrl, String title, String version) {
        String issueTitle = record != null ? record.issueTitle(title, version) : "Crash in " + title;
        String link = ShimmyCrashReport.issueLink(issueUrl, issueTitle, report, ISSUE_BODY_LIMIT);
        boolean copied = copyReport();
        try {
            startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(link)));
            showStatus(copied ? "Issue page opened. The full report is on the clipboard."
                : "Issue page opened.", false);
        } catch (ActivityNotFoundException e) {
            showStatus("No browser can open " + issueUrl, true);
        }
    }

    private void showStatus(String text, boolean error) {
        status.setText(text);
        status.setTextColor(error ? ui.errorText() : ui.successText());
        status.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
    }

    private static String orDefault(String s, String fallback) {
        return s == null || s.isEmpty() ? fallback : s;
    }
}
