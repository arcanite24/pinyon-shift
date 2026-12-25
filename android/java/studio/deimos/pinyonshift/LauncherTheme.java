package studio.deimos.pinyonshift;

import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.ClipDrawable;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.LayerDrawable;
import android.graphics.drawable.StateListDrawable;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.animation.DecelerateInterpolator;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * Avalonia desktop launcher design tokens and console-focused drawables for
 * the unified Android launcher.
 */
final class LauncherTheme {
    // Exact palette from launcher/PinyonShift.Launcher.Desktop/App.axaml
    static final int INK = 0xFF0A0F0C;
    static final int SURFACE = 0xFF101813;
    static final int SURFACE_TRANSLUCENT = 0xDC101813;
    static final int RAISED = 0xFF16211A;
    static final int HOVER = 0xFF1D2B22;
    static final int LINE = 0xFF243429;
    static final int LINE_STRONG = 0xFF34493B;
    static final int FOG = 0xFFEEF3EC;
    static final int MUTED = 0xFF93A597;
    static final int FAINT = 0xFF61736A;
    static final int ACCENT = 0xFF5CD08A;
    static final int ACCENT_HOVER = 0xFF7EE0A4;
    static final int ACCENT_DIM = 0x265CD08A;
    static final int AMBER = 0xFFF1AE36;
    static final int AMBER_BG = 0x22F1AE36;
    static final int RED = 0xFFE16E5F;
    static final int RED_BG = 0x26E16E5F;
    static final int BAR_BG = 0xE80A0F0C;

    private static final DecelerateInterpolator EASE_OUT = new DecelerateInterpolator(2.0f);

    private LauncherTheme() {}

    static int dp(Context ctx, float value) {
        return Math.round(TypedValue.applyDimension(
                TypedValue.COMPLEX_UNIT_DIP, value, ctx.getResources().getDisplayMetrics()));
    }

    static GradientDrawable roundRect(Context ctx, int fill, int stroke, float strokeDp, float radiusDp) {
        GradientDrawable d = new GradientDrawable();
        d.setShape(GradientDrawable.RECTANGLE);
        d.setCornerRadius(dp(ctx, radiusDp));
        d.setColor(fill);
        if (stroke != Color.TRANSPARENT && strokeDp > 0) {
            d.setStroke(dp(ctx, strokeDp), stroke);
        }
        return d;
    }

    static GradientDrawable cardBackground(Context ctx) {
        return roundRect(ctx, SURFACE_TRANSLUCENT, LINE, 1f, 14f);
    }

    static GradientDrawable warningBannerBackground(Context ctx) {
        return roundRect(ctx, AMBER_BG, AMBER, 1f, 10f);
    }

    static StateListDrawable primaryButtonBg(Context ctx) {
        StateListDrawable states = new StateListDrawable();
        states.addState(new int[] {-android.R.attr.state_enabled},
                roundRect(ctx, LINE_STRONG, LINE_STRONG, 1f, 10f));
        states.addState(new int[] {android.R.attr.state_pressed},
                roundRect(ctx, ACCENT_HOVER, FOG, 2f, 10f));
        states.addState(new int[] {android.R.attr.state_selected},
                roundRect(ctx, ACCENT_HOVER, FOG, 2.5f, 10f));
        states.addState(new int[] {android.R.attr.state_focused},
                roundRect(ctx, ACCENT_HOVER, FOG, 2.5f, 10f));
        states.addState(new int[] {},
                roundRect(ctx, ACCENT, ACCENT, 1f, 10f));
        return states;
    }

    static ColorStateList primaryButtonText() {
        return new ColorStateList(
                new int[][] {new int[] {-android.R.attr.state_enabled}, new int[] {}},
                new int[] {MUTED, INK});
    }

    static StateListDrawable quietButtonBg(Context ctx, int focusBorderColor) {
        StateListDrawable states = new StateListDrawable();
        states.addState(new int[] {-android.R.attr.state_enabled},
                roundRect(ctx, SURFACE, LINE, 1f, 10f));
        states.addState(new int[] {android.R.attr.state_pressed},
                roundRect(ctx, HOVER, focusBorderColor, 2f, 10f));
        states.addState(new int[] {android.R.attr.state_selected},
                roundRect(ctx, HOVER, focusBorderColor, 2.2f, 10f));
        states.addState(new int[] {android.R.attr.state_focused},
                roundRect(ctx, HOVER, focusBorderColor, 2.2f, 10f));
        states.addState(new int[] {},
                roundRect(ctx, SURFACE_TRANSLUCENT, LINE_STRONG, 1f, 10f));
        return states;
    }

    static ColorStateList quietButtonText() {
        return new ColorStateList(
                new int[][] {new int[] {-android.R.attr.state_enabled}, new int[] {}},
                new int[] {FAINT, FOG});
    }

    static StateListDrawable tabPillBg(Context ctx, boolean selected) {
        StateListDrawable states = new StateListDrawable();
        if (selected) {
            states.addState(new int[] {android.R.attr.state_focused},
                    roundRect(ctx, HOVER, ACCENT_HOVER, 2.2f, 20f));
            states.addState(new int[] {},
                    roundRect(ctx, RAISED, ACCENT, 1.5f, 20f));
        } else {
            states.addState(new int[] {android.R.attr.state_focused},
                    roundRect(ctx, HOVER, ACCENT, 2f, 20f));
            states.addState(new int[] {android.R.attr.state_pressed},
                    roundRect(ctx, HOVER, LINE_STRONG, 1f, 20f));
            states.addState(new int[] {},
                    roundRect(ctx, Color.TRANSPARENT, Color.TRANSPARENT, 0f, 20f));
        }
        return states;
    }

    static StateListDrawable stepperRowBg(Context ctx) {
        StateListDrawable states = new StateListDrawable();
        states.addState(new int[] {-android.R.attr.state_enabled},
                roundRect(ctx, 0x80101813, LINE, 1f, 10f));
        states.addState(new int[] {android.R.attr.state_selected},
                roundRect(ctx, HOVER, ACCENT, 2f, 10f));
        states.addState(new int[] {android.R.attr.state_focused},
                roundRect(ctx, HOVER, ACCENT, 2f, 10f));
        states.addState(new int[] {android.R.attr.state_pressed},
                roundRect(ctx, HOVER, ACCENT_HOVER, 2f, 10f));
        states.addState(new int[] {},
                roundRect(ctx, RAISED, LINE, 1f, 10f));
        return states;
    }

    static StateListDrawable inputFieldBg(Context ctx) {
        StateListDrawable states = new StateListDrawable();
        states.addState(new int[] {android.R.attr.state_selected},
                roundRect(ctx, INK, ACCENT, 2f, 10f));
        states.addState(new int[] {android.R.attr.state_focused},
                roundRect(ctx, INK, ACCENT, 2f, 10f));
        states.addState(new int[] {},
                roundRect(ctx, INK, LINE_STRONG, 1f, 10f));
        return states;
    }

    static LayerDrawable progressBarDrawable(Context ctx) {
        GradientDrawable track = roundRect(ctx, LINE, Color.TRANSPARENT, 0f, 4f);
        GradientDrawable fill = roundRect(ctx, ACCENT, Color.TRANSPARENT, 0f, 4f);
        ClipDrawable clip = new ClipDrawable(fill, Gravity.START, ClipDrawable.HORIZONTAL);
        LayerDrawable layers = new LayerDrawable(new Drawable[] {track, clip});
        layers.setId(0, android.R.id.background);
        layers.setId(1, android.R.id.progress);
        return layers;
    }

    static void animateHighlight(View view, boolean active, float scaleUp) {
        float target = active ? scaleUp : 1.0f;
        view.animate().scaleX(target).scaleY(target).setDuration(110).setInterpolator(EASE_OUT).start();
        view.setElevation(active ? dp(view.getContext(), 6) : 0f);
    }

    static void attachFocusMotion(final View view, final float scaleUp) {
        view.setTag(Float.valueOf(scaleUp));
        view.setOnFocusChangeListener(new View.OnFocusChangeListener() {
            @Override
            public void onFocusChange(View v, boolean hasFocus) {
                animateHighlight(v, hasFocus || v.isSelected(), scaleUp);
            }
        });
    }

    static Button stylePrimaryButton(Context ctx, Button button) {
        button.setAllCaps(false);
        button.setTypeface(Typeface.DEFAULT_BOLD);
        button.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16);
        button.setTextColor(primaryButtonText());
        button.setBackground(primaryButtonBg(ctx));
        button.setPadding(dp(ctx, 28), dp(ctx, 12), dp(ctx, 28), dp(ctx, 12));
        button.setMinHeight(dp(ctx, 48));
        button.setMinimumHeight(dp(ctx, 48));
        button.setStateListAnimator(null);
        button.setFocusable(true);
        attachFocusMotion(button, 1.03f);
        return button;
    }

    static Button styleQuietButton(Context ctx, Button button, boolean dangerFocus) {
        button.setAllCaps(false);
        button.setTypeface(Typeface.DEFAULT_BOLD);
        button.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
        button.setTextColor(quietButtonText());
        button.setBackground(quietButtonBg(ctx, dangerFocus ? RED : ACCENT));
        button.setPadding(dp(ctx, 20), dp(ctx, 11), dp(ctx, 20), dp(ctx, 11));
        button.setMinHeight(dp(ctx, 44));
        button.setMinimumHeight(dp(ctx, 44));
        button.setStateListAnimator(null);
        button.setFocusable(true);
        attachFocusMotion(button, 1.025f);
        return button;
    }

    static EditText styleInputField(Context ctx, EditText field) {
        field.setTextColor(FOG);
        field.setHintTextColor(FAINT);
        field.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
        field.setBackground(inputFieldBg(ctx));
        field.setPadding(dp(ctx, 14), dp(ctx, 10), dp(ctx, 14), dp(ctx, 10));
        field.setMinHeight(dp(ctx, 42));
        return field;
    }

    static TextView makeKeycap(Context ctx, String text) {
        TextView cap = new TextView(ctx);
        cap.setText(text);
        cap.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        cap.setTypeface(Typeface.DEFAULT_BOLD);
        cap.setTextColor(FOG);
        cap.setGravity(Gravity.CENTER);
        cap.setBackground(roundRect(ctx, RAISED, LINE_STRONG, 1f, 6f));
        cap.setPadding(dp(ctx, 7), dp(ctx, 2), dp(ctx, 7), dp(ctx, 2));
        return cap;
    }

    static LinearLayout makeStatusPill(Context ctx, String label, int dotColor) {
        LinearLayout pill = new LinearLayout(ctx);
        pill.setOrientation(LinearLayout.HORIZONTAL);
        pill.setGravity(Gravity.CENTER_VERTICAL);
        pill.setBackground(roundRect(ctx, SURFACE_TRANSLUCENT, LINE, 1f, 16f));
        pill.setPadding(dp(ctx, 10), dp(ctx, 5), dp(ctx, 12), dp(ctx, 5));

        View dot = new View(ctx);
        GradientDrawable circle = new GradientDrawable();
        circle.setShape(GradientDrawable.OVAL);
        circle.setColor(dotColor);
        dot.setBackground(circle);
        LinearLayout.LayoutParams dotLp = new LinearLayout.LayoutParams(dp(ctx, 7), dp(ctx, 7));
        dotLp.rightMargin = dp(ctx, 7);
        pill.addView(dot, dotLp);

        TextView tv = new TextView(ctx);
        tv.setText(label);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        tv.setTypeface(Typeface.DEFAULT_BOLD);
        tv.setTextColor(FOG);
        tv.setTag("label");
        pill.addView(tv);
        pill.setTag(dot);
        return pill;
    }

    static void updateStatusPill(LinearLayout pill, String label, int dotColor) {
        View dot = (View) pill.getTag();
        if (dot != null) {
            GradientDrawable circle = new GradientDrawable();
            circle.setShape(GradientDrawable.OVAL);
            circle.setColor(dotColor);
            dot.setBackground(circle);
        }
        TextView tv = pill.findViewWithTag("label");
        if (tv != null) {
            tv.setText(label);
        }
    }

    static View divider(Context ctx, int topDp, int bottomDp) {
        View line = new View(ctx);
        line.setBackgroundColor(LINE);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, dp(ctx, 1));
        lp.topMargin = dp(ctx, topDp);
        lp.bottomMargin = dp(ctx, bottomDp);
        line.setLayoutParams(lp);
        return line;
    }
}
