// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import android.app.Activity;
import android.content.res.Configuration;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.os.Build;
import android.util.TypedValue;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

/** Material 3 DayNight colors and widgets of the crash report, and the full screen mode of the game Activities. */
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
}
