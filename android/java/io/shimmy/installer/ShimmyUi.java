// SPDX-License-Identifier: MIT
package io.shimmy.installer;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Intent;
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
import android.widget.Button;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import java.io.IOException;
import java.io.InputStream;

/** Material 3 DayNight colors and widgets shared by the crash report and uninstall Activities. */
final class ShimmyUi {
    private final Activity activity;
    final boolean dark;

    ShimmyUi(Activity activity) {
        this.activity = activity;
        this.dark = (activity.getResources().getConfiguration().uiMode & Configuration.UI_MODE_NIGHT_MASK)
            == Configuration.UI_MODE_NIGHT_YES;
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
        Bitmap bmp = loadIcon(ShimmyAndroidConfig.SUPPORT_BADGE_ASSET);
        if (bmp != null) {
            badge.setImageBitmap(bmp);
        }
        badge.setScaleType(ImageView.ScaleType.FIT_CENTER);
        badge.setAdjustViewBounds(true);
        badge.setLayoutParams(new LinearLayout.LayoutParams(dp(ShimmyAndroidConfig.SUPPORT_BADGE_WIDTH_DP),
            dp(ShimmyAndroidConfig.SUPPORT_BADGE_HEIGHT_DP)));
        badge.setClickable(true);
        badge.setFocusable(true);
        badge.setContentDescription(ShimmyAndroidConfig.SUPPORT_BADGE_LABEL);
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
     * Accent bar, the game's icon, title and version, as the installer header draws them. An icon
     * that does not decode leaves a plain accent square.
     */
    View header(String title, String version, int accentArgb, String caption, String iconAsset) {
        return header(title, version, accentArgb, caption, null, iconAsset);
    }

    /**
     * The header with iconDrawable, such as the launcher icon of the game package on the device.
     * A null iconDrawable falls back to iconAsset.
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
