// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.content.res.ColorStateList;
import android.content.res.Configuration;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.graphics.PorterDuff;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Build;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.PointerIcon;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.widget.Button;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.IOException;
import java.io.InputStream;

/** Material 3 DayNight colors and widgets shared by the setup and crash report Activities. */
final class ShimmyUi {
    private final Activity activity;
    final boolean dark;

    ShimmyUi(Activity activity) {
        this.activity = activity;
        this.dark = (activity.getResources().getConfiguration().uiMode & Configuration.UI_MODE_NIGHT_MASK)
            == Configuration.UI_MODE_NIGHT_YES;
    }

    /** Hides the status and navigation bars of a game window. A swipe shows them for a moment. */
    @SuppressWarnings("deprecation")
    static void hideSystemBars(Window window) {
        View decor = window.getDecorView();
        if (Build.VERSION.SDK_INT >= 30) {
            WindowInsetsController controller = decor.getWindowInsetsController();
            if (controller != null) {
                controller.hide(WindowInsets.Type.statusBars() | WindowInsets.Type.navigationBars());
                controller.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            }
        } else {
            decor.setSystemUiVisibility(
                View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                | View.SYSTEM_UI_FLAG_FULLSCREEN
                | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
        }
    }

    int dp(int value) {
        return Math.round(TypedValue.applyDimension(
            TypedValue.COMPLEX_UNIT_DIP, value, activity.getResources().getDisplayMetrics()));
    }

    int surface() {
        return dark ? Color.rgb(15, 17, 23) : Color.rgb(248, 250, 252);
    }

    int card() {
        return dark ? Color.rgb(25, 29, 38) : Color.WHITE;
    }

    int stroke() {
        return dark ? Color.rgb(42, 49, 66) : Color.rgb(226, 232, 240);
    }

    int primaryText() {
        return dark ? Color.rgb(248, 250, 252) : Color.rgb(15, 23, 42);
    }

    int secondaryText() {
        return dark ? Color.rgb(148, 163, 184) : Color.rgb(71, 85, 105);
    }

    int errorText() {
        return dark ? Color.rgb(248, 113, 113) : Color.rgb(185, 28, 28);
    }

    int successText() {
        return dark ? Color.rgb(74, 222, 128) : Color.rgb(21, 128, 61);
    }

    /**
     * The clickable Ko-fi support badge from the APK assets, at its own size, that opens url in the
     * system browser. It darkens while pressed, hovered or focused and shows the hand pointer. Starts
     * hidden. The caller shows it when the screen has finished.
     */
    View supportBadge(String url) {
        ImageView badge = new ImageView(activity) {
            @Override
            protected void drawableStateChanged() {
                super.drawableStateChanged();
                if (isPressed() || isHovered() || isFocused()) {
                    setColorFilter(Color.argb(32, 0, 0, 0), PorterDuff.Mode.SRC_ATOP);
                } else {
                    clearColorFilter();
                }
            }
        };
        Bitmap bmp = loadIcon(ShimmyGameConfig.SUPPORT_BADGE_ASSET);
        if (bmp != null) {
            badge.setImageBitmap(bmp);
        }
        badge.setScaleType(ImageView.ScaleType.FIT_CENTER);
        badge.setAdjustViewBounds(true);
        badge.setLayoutParams(new LinearLayout.LayoutParams(dp(ShimmyGameConfig.SUPPORT_BADGE_WIDTH_DP),
            dp(ShimmyGameConfig.SUPPORT_BADGE_HEIGHT_DP)));
        badge.setClickable(true);
        badge.setFocusable(true);
        badge.setContentDescription(ShimmyGameConfig.SUPPORT_BADGE_LABEL);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
            badge.setPointerIcon(PointerIcon.getSystemIcon(activity, PointerIcon.TYPE_HAND));
        }
        badge.setOnClickListener(v -> openUrl(url));
        badge.setVisibility(View.GONE);
        return badge;
    }

    /** Opens url in the system browser, or names it in a toast when no browser answers. */
    void openUrl(String url) {
        try {
            Intent view = new Intent(Intent.ACTION_VIEW, Uri.parse(url));
            view.addCategory(Intent.CATEGORY_BROWSABLE);
            activity.startActivity(view);
        } catch (ActivityNotFoundException e) {
            Toast.makeText(activity, "No browser found. Visit " + url, Toast.LENGTH_LONG).show();
        }
    }

    GradientDrawable box(int fill, int strokeColor, int radiusDp) {
        GradientDrawable gd = new GradientDrawable();
        gd.setColor(fill);
        gd.setCornerRadius(dp(radiusDp));
        if (strokeColor != 0) {
            gd.setStroke(dp(1), strokeColor);
        }
        return gd;
    }

    LinearLayout cardLayout() {
        LinearLayout c = new LinearLayout(activity);
        c.setOrientation(LinearLayout.VERTICAL);
        c.setPadding(dp(18), dp(16), dp(18), dp(16));
        c.setBackground(box(card(), stroke(), 16));
        return c;
    }

    LinearLayout.LayoutParams cardParams() {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = dp(14);
        return lp;
    }

    TextView text(String s, int sp, int color, boolean bold) {
        TextView tv = new TextView(activity);
        tv.setText(s);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        tv.setTextColor(color);
        if (bold) {
            tv.setTypeface(Typeface.DEFAULT_BOLD);
        }
        return tv;
    }

    Button button(String label, boolean primary, int accentArgb) {
        Button b = new Button(activity);
        b.setText(label);
        b.setAllCaps(false);
        if (primary) {
            b.setTextColor(Color.WHITE);
            b.setBackground(box(accentArgb, 0, 10));
        } else {
            b.setTextColor(primaryText());
            b.setBackground(box(card(), stroke(), 10));
        }
        b.setPadding(dp(16), dp(12), dp(16), dp(12));
        return b;
    }

    /**
     * The five step rail of the desktop wizard, laid across the top: a numbered circle and the step
     * title for each step. The current step takes the accent, finished steps turn green.
     */
    View stepRail(ShimmyWizardState.Step current, int accentArgb) {
        LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        ShimmyWizardState.Step[] steps = ShimmyWizardState.Step.values();
        for (int i = 0; i < steps.length; i++) {
            boolean active = steps[i] == current;
            boolean done = i < current.ordinal();
            LinearLayout cell = new LinearLayout(activity);
            cell.setOrientation(LinearLayout.VERTICAL);
            cell.setGravity(Gravity.CENTER_HORIZONTAL);
            int fill = active ? accentArgb : (done ? successText() : card());
            int line = (active || done) ? 0 : stroke();
            TextView dot = text(String.valueOf(i + 1), 13, (active || done) ? Color.WHITE : secondaryText(), true);
            dot.setGravity(Gravity.CENTER);
            dot.setBackground(box(fill, line, 14));
            cell.addView(dot, new LinearLayout.LayoutParams(dp(28), dp(28)));
            TextView label = text(steps[i].getTitle(), 10, active ? primaryText() : secondaryText(), active);
            label.setGravity(Gravity.CENTER);
            label.setSingleLine(true);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            lp.topMargin = dp(4);
            cell.addView(label, lp);
            row.addView(cell, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        }
        return row;
    }

    /** A horizontal progress bar in the accent color, 10 dp tall, from 0 to 100. */
    ProgressBar progressBar(int accentArgb) {
        ProgressBar bar = new ProgressBar(activity, null, android.R.attr.progressBarStyleHorizontal);
        bar.setMax(100);
        bar.setProgressTintList(ColorStateList.valueOf(accentArgb));
        bar.setProgressBackgroundTintList(ColorStateList.valueOf(stroke()));
        bar.setLayoutParams(new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(10)));
        return bar;
    }

    /** The scrolling log textarea of Parsing: monospace text in a bordered box, fixed height. */
    ScrollView logArea(TextView textView, int heightDp) {
        textView.setTypeface(Typeface.MONOSPACE);
        textView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        textView.setTextColor(primaryText());
        textView.setPadding(dp(12), dp(10), dp(12), dp(10));
        ScrollView scroll = new ScrollView(activity);
        scroll.setBackground(box(surface(), stroke(), 8));
        scroll.setFillViewport(true);
        scroll.addView(textView, new ViewGroup.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        scroll.setLayoutParams(new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(heightDp)));
        return scroll;
    }

    /** Decodes a PNG asset, or answers null when the asset is unset or does not decode. */
    Bitmap loadIcon(String asset) {
        if (asset == null || asset.isEmpty()) {
            return null;
        }
        try (InputStream in = activity.getAssets().open(asset)) {
            return BitmapFactory.decodeStream(in);
        } catch (IOException e) {
            return null;
        }
    }

    /**
     * Accent bar, the game's icon, title and version, as the setup header draws them. iconDrawable,
     * such as the game's launcher icon, comes first. A null iconDrawable falls back to iconAsset, and
     * an asset that does not decode leaves a plain accent square.
     */
    View header(String title, String version, int accentArgb, String caption, Drawable iconDrawable,
                String iconAsset) {
        LinearLayout c = cardLayout();
        View bar = new View(activity);
        bar.setBackground(box(accentArgb, 0, 3));
        LinearLayout.LayoutParams barLp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(4));
        barLp.bottomMargin = dp(14);
        c.addView(bar, barLp);
        LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        ImageView icon = new ImageView(activity);
        Bitmap bmp = iconDrawable == null ? loadIcon(iconAsset) : null;
        if (iconDrawable != null) {
            icon.setImageDrawable(iconDrawable);
            icon.setScaleType(ImageView.ScaleType.FIT_CENTER);
        } else if (bmp != null) {
            icon.setImageBitmap(bmp);
            icon.setScaleType(ImageView.ScaleType.FIT_CENTER);
        } else {
            icon.setBackground(box(accentArgb, 0, 12));
        }
        icon.setContentDescription(title);
        LinearLayout.LayoutParams iconLp = new LinearLayout.LayoutParams(dp(52), dp(52));
        iconLp.rightMargin = dp(14);
        row.addView(icon, iconLp);
        LinearLayout titles = new LinearLayout(activity);
        titles.setOrientation(LinearLayout.VERTICAL);
        titles.addView(text(title, 21, primaryText(), true));
        titles.addView(text("v" + version + "  " + caption, 13, secondaryText(), false));
        row.addView(titles);
        c.addView(row);
        return c;
    }
}
