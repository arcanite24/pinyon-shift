package studio.deimos.pinyonshift;

import android.content.Context;
import android.graphics.Typeface;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * Console-friendly Graphics & Driver configuration card that reads and writes
 * state/config/pinyon_shift.toml directly.
 */
final class ConsoleSettingsView extends LinearLayout {
    interface Listener {
        void onSettingsChanged();
        void onPickLosslessDll();
    }

    private static final class Option {
        final String label;
        final String[][] writes;

        Option(String label, String key, String literal) {
            this.label = label;
            this.writes = new String[][] {{key, literal}};
        }

        Option(String label, String[][] writes) {
            this.label = label;
            this.writes = writes;
        }
    }

    private static final class Stepper {
        final LinearLayout root;
        final TextView valueText;
        final List<Option> options;
        int index;

        Stepper(LinearLayout root, TextView valueText, List<Option> options) {
            this.root = root;
            this.valueText = valueText;
            this.options = options;
        }
    }

    private final LauncherConfig config;
    private final Listener listener;
    private final TextView summaryLine;
    private final TextView statusLine;
    private final Button recommendedButton;
    private final List<Stepper> steppers = new ArrayList<>();

    private Stepper rendererStepper;
    private Stepper qualityStepper;
    private Stepper resolutionStepper;
    private Stepper scaleStepper;
    private Stepper upscalerStepper;
    private Stepper msaaStepper;
    private Stepper frameGenStepper;
    private Stepper fpsStepper;
    private Stepper driverStepper;
    private Stepper turboStepper;
    private Stepper aspectStepper;
    private Stepper touchStepper;
    private LinearLayout losslessDllRow;
    private TextView losslessDllValue;

    ConsoleSettingsView(Context context, LauncherConfig config, Listener listener) {
        super(context);
        this.config = config;
        this.listener = listener;
        setOrientation(VERTICAL);
        setBackground(LauncherTheme.cardBackground(context));
        int padH = LauncherTheme.dp(context, 20);
        int padV = LauncherTheme.dp(context, 16);
        setPadding(padH, padV, padH, padV);

        // Two-column console grid (4 rows x 2 cols)
        LinearLayout row1 = makePairRow(context);
        rendererStepper = addStepper(row1, "Renderer", buildRendererOptions(), true);
        qualityStepper = addStepper(row1, "Quality Preset", buildQualityOptions(), false);
        addView(row1);

        LinearLayout row2 = makePairRow(context);
        resolutionStepper = addStepper(row2, "Target Resolution", buildResolutionOptions(), true);
        scaleStepper = addStepper(row2, "Render Scale", buildScaleOptions(), false);
        addView(row2);

        LinearLayout row3 = makePairRow(context);
        upscalerStepper = addStepper(row3, "Upscaler", buildUpscalerOptions(), true);
        msaaStepper = addStepper(row3, "MSAA", buildMsaaOptions(), false);
        addView(row3);

        LinearLayout row4 = makePairRow(context);
        frameGenStepper = addStepper(row4, "Frame Generation", buildFrameGenOptions(), true);
        fpsStepper = addStepper(row4, "FPS Limit", buildFpsOptions(), false);
        addView(row4);

        LinearLayout row5 = makePairRow(context);
        driverStepper = addStepper(row5, "GPU Driver", buildDriverOptions(), true);
        turboStepper = addStepper(row5, "GPU Turbo", buildGpuTurboOptions(), false);
        addView(row5);

        LinearLayout row6 = makePairRow(context);
        aspectStepper = addStepper(row6, "Aspect Ratio", buildAspectOptions(), true);
        touchStepper = addStepper(row6, "Touch Controls", buildTouchOptions(), false);
        addView(row6);

        LinearLayout row7 = makePairRow(context);
        addLosslessDllPicker(row7);
        addView(row7);

        addView(LauncherTheme.divider(context, 12, 10));

        LinearLayout footer = new LinearLayout(context);
        footer.setOrientation(HORIZONTAL);
        footer.setGravity(Gravity.CENTER_VERTICAL);
        addView(footer, new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT));

        LinearLayout infoCol = new LinearLayout(context);
        infoCol.setOrientation(VERTICAL);
        footer.addView(infoCol, new LayoutParams(0, LayoutParams.WRAP_CONTENT, 1f));

        summaryLine = new TextView(context);
        summaryLine.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        summaryLine.setTypeface(Typeface.DEFAULT_BOLD);
        summaryLine.setTextColor(LauncherTheme.FOG);
        infoCol.addView(summaryLine);

        statusLine = new TextView(context);
        statusLine.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        statusLine.setTextColor(LauncherTheme.MUTED);
        LayoutParams statusLp = new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT);
        statusLp.topMargin = LauncherTheme.dp(context, 2);
        infoCol.addView(statusLine, statusLp);

        recommendedButton = LauncherTheme.styleQuietButton(context, new Button(context), false);
        recommendedButton.setText("Use Recommended");
        recommendedButton.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                if (ConsoleSettingsView.this.config.applyRecommendedHardwareDefaults()) {
                    reload();
                    statusLine.setText("Recommended preset applied for " + LauncherConfig.gpuLabel() + ".");
                    statusLine.setTextColor(LauncherTheme.ACCENT);
                    if (ConsoleSettingsView.this.listener != null) {
                        ConsoleSettingsView.this.listener.onSettingsChanged();
                    }
                }
            }
        });
        LayoutParams recLp = new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT);
        recLp.leftMargin = LauncherTheme.dp(context, 14);
        footer.addView(recommendedButton, recLp);

        reload();
    }

    View primaryFocusable() {
        return rendererStepper.root;
    }

    List<View> focusableViews() {
        List<View> views = new ArrayList<>();
        for (Stepper s : steppers) {
            if (s.root.isShown() && s.root.isEnabled()) views.add(s.root);
        }
        if (losslessDllRow != null && losslessDllRow.isShown() && losslessDllRow.isEnabled()) {
            views.add(losslessDllRow);
        }
        if (recommendedButton.isShown() && recommendedButton.isEnabled()) {
            views.add(recommendedButton);
        }
        return views;
    }

    boolean cycleBackward(View view) {
        for (Stepper s : steppers) {
            if (s.root == view) {
                cycle(s, -1);
                return true;
            }
        }
        return false;
    }

    private LinearLayout makePairRow(Context ctx) {
        LinearLayout row = new LinearLayout(ctx);
        row.setOrientation(HORIZONTAL);
        LayoutParams lp = new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = LauncherTheme.dp(ctx, 8);
        row.setLayoutParams(lp);
        return row;
    }

    private Stepper addStepper(LinearLayout row, String title, List<Option> options, boolean leftCol) {
        Context ctx = getContext();
        LinearLayout tile = new LinearLayout(ctx);
        tile.setOrientation(HORIZONTAL);
        tile.setGravity(Gravity.CENTER_VERTICAL);
        tile.setBackground(LauncherTheme.stepperRowBg(ctx));
        tile.setPadding(LauncherTheme.dp(ctx, 14), LauncherTheme.dp(ctx, 10),
                LauncherTheme.dp(ctx, 14), LauncherTheme.dp(ctx, 10));
        tile.setFocusable(true);
        tile.setClickable(true);
        LauncherTheme.attachFocusMotion(tile, 1.015f);

        TextView label = new TextView(ctx);
        label.setText(title);
        label.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        label.setTextColor(LauncherTheme.MUTED);
        tile.addView(label, new LayoutParams(0, LayoutParams.WRAP_CONTENT, 1f));

        TextView value = new TextView(ctx);
        value.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        value.setTypeface(Typeface.DEFAULT_BOLD);
        value.setTextColor(LauncherTheme.FOG);
        value.setGravity(Gravity.END);
        tile.addView(value, new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT));

        LayoutParams lp = new LayoutParams(0, LauncherTheme.dp(ctx, 44), 1f);
        if (leftCol) lp.rightMargin = LauncherTheme.dp(ctx, 6);
        else lp.leftMargin = LauncherTheme.dp(ctx, 6);
        row.addView(tile, lp);

        final Stepper stepper = new Stepper(tile, value, options);
        tile.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                cycle(stepper, 1);
            }
        });
        tile.setOnKeyListener(new OnKeyListener() {
            @Override
            public boolean onKey(View v, int keyCode, KeyEvent event) {
                if (event.getAction() == KeyEvent.ACTION_DOWN
                        && (keyCode == KeyEvent.KEYCODE_BUTTON_X || keyCode == KeyEvent.KEYCODE_BUTTON_Y)) {
                    cycle(stepper, -1);
                    return true;
                }
                return false;
            }
        });
        steppers.add(stepper);
        return stepper;
    }

    private void addLosslessDllPicker(LinearLayout row) {
        Context ctx = getContext();
        LinearLayout tile = new LinearLayout(ctx);
        tile.setOrientation(HORIZONTAL);
        tile.setGravity(Gravity.CENTER_VERTICAL);
        tile.setBackground(LauncherTheme.stepperRowBg(ctx));
        tile.setPadding(LauncherTheme.dp(ctx, 14), LauncherTheme.dp(ctx, 10),
                LauncherTheme.dp(ctx, 14), LauncherTheme.dp(ctx, 10));
        tile.setFocusable(true);
        tile.setClickable(true);
        LauncherTheme.attachFocusMotion(tile, 1.015f);

        TextView label = new TextView(ctx);
        label.setText("Lossless.dll (LS1 / LSFG)");
        label.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        label.setTextColor(LauncherTheme.MUTED);
        tile.addView(label, new LayoutParams(0, LayoutParams.WRAP_CONTENT, 1f));

        TextView value = new TextView(ctx);
        value.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        value.setTypeface(Typeface.DEFAULT_BOLD);
        value.setTextColor(LauncherTheme.FOG);
        value.setGravity(Gravity.END);
        tile.addView(value, new LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT));

        LayoutParams lp = new LayoutParams(0, LauncherTheme.dp(ctx, 44), 1f);
        row.addView(tile, lp);

        tile.setOnClickListener(new OnClickListener() {
            @Override
            public void onClick(View v) {
                if (listener != null) listener.onPickLosslessDll();
            }
        });
        losslessDllRow = tile;
        losslessDllValue = value;
    }

    private void cycle(Stepper stepper, int delta) {
        if (!config.exists() || stepper.options.isEmpty()) return;
        int next = (stepper.index + delta + stepper.options.size()) % stepper.options.size();
        stepper.index = next;
        Option chosen = stepper.options.get(next);
        if (config.setBatch(chosen.writes)) {
            stepper.valueText.setText(chosen.label);
            updateSummary();
            statusLine.setText("Saved to pinyon_shift.toml");
            statusLine.setTextColor(LauncherTheme.ACCENT);
            if (listener != null) listener.onSettingsChanged();
        }
    }

    void reload() {
        boolean ready = config.exists();
        // Rebuild driver options in case new drivers appeared in state/drivers.
        driverStepper.options.clear();
        driverStepper.options.addAll(buildDriverOptions());

        selectMatching(rendererStepper, config.get("pinyon_shift_native_renderer", "native"));
        selectMatching(qualityStepper, config.get("pinyon_shift_native_renderer_quality", "2"));
        selectMatchingResolution(
                config.get("pinyon_shift_native_target_width", "1920"),
                config.get("pinyon_shift_native_target_height", "1080"));
        selectMatching(scaleStepper, config.get("pinyon_shift_native_render_scale_pct", "100"));
        String upscalerRaw = config.get("present_effect", "bilinear");
        if ("none".equalsIgnoreCase(upscalerRaw)) upscalerRaw = "bilinear";
        selectMatching(upscalerStepper, upscalerRaw);
        selectMatching(msaaStepper, config.get("pinyon_shift_native_renderer_msaa", "2"));
        selectMatching(frameGenStepper, config.get("present_frame_generation", "off"));
        selectMatching(fpsStepper, config.get("pinyon_shift_fh1_render_fps_limit", "60"));
        String driverRaw = config.getOrDefault("android_gpu_driver", "auto");
        if ("system".equalsIgnoreCase(driverRaw)) driverRaw = "";
        selectMatching(driverStepper, driverRaw);
        String defaultTurbo = LauncherConfig.isAirCooledDevice() ? "true" : "false";
        selectMatching(turboStepper, config.get("android_gpu_turbo", defaultTurbo));
        selectMatching(aspectStepper, config.get("pinyon_shift_native_aspect", "auto"));
        selectMatching(touchStepper, config.get("pinyon_shift_touch_controls_mode", "auto"));

        for (Stepper s : steppers) {
            s.root.setEnabled(ready);
            s.root.setAlpha(ready ? 1f : 0.6f);
        }
        if (losslessDllValue != null) {
            losslessDllValue.setText(config.losslessDllLabel());
            losslessDllValue.setTextColor(config.hasLosslessDll() ? LauncherTheme.ACCENT : LauncherTheme.FOG);
        }
        recommendedButton.setEnabled(ready);
        updateSummary();
        if (!ready) {
            statusLine.setText("Launch once to initialize default hardware settings, then customize here.");
            statusLine.setTextColor(LauncherTheme.AMBER);
        } else {
            statusLine.setText("Press A or tap any row to cycle. More options live in the in-game Settings menu.");
            statusLine.setTextColor(LauncherTheme.MUTED);
        }
    }

    private void updateSummary() {
        int outW = parseInt(config.get("pinyon_shift_native_target_width", "0"), 0);
        int outH = parseInt(config.get("pinyon_shift_native_target_height", "0"), 0);
        int pct = parseInt(config.get("pinyon_shift_native_render_scale_pct", "100"), 100);
        int msaa = parseInt(config.get("pinyon_shift_native_renderer_msaa", "2"), 2);
        String renderer = LauncherConfig.formatRenderer(config.get("pinyon_shift_native_renderer", "native"));
        String upscaler = LauncherConfig.formatUpscaler(config.get("present_effect", "bilinear"));
        String fg = LauncherConfig.formatFrameGen(config.get("present_frame_generation", "off"));
        String msaaLabel = msaa <= 1 ? "MSAA Off" : (msaa + "x MSAA");
        String resLabel;
        if (outW <= 0 || outH <= 0) {
            resLabel = String.format(Locale.ROOT, "Native Panel (%d%%)", pct);
        } else {
            int inW = Math.max(320, Math.round(outW * (pct / 100f) / 2f) * 2);
            int inH = Math.max(180, Math.round(outH * (pct / 100f) / 2f) * 2);
            resLabel = String.format(Locale.ROOT, "%d \u00D7 %d (%d%%)", inW, inH, pct);
        }
        if ("Xenos (Compat)".equals(renderer)) {
            summaryLine.setText("Xenos compatibility renderer · " + (outW > 0 && outH > 0 ? (outW + " \u00D7 " + outH) : "Native Panel"));
        } else {
            summaryLine.setText(String.format(Locale.ROOT,
                    "%s  ·  %s  ·  %s  ·  FG %s",
                    resLabel, msaaLabel, upscaler, fg));
        }
    }

    private static int parseInt(String value, int fallback) {
        try {
            return Integer.parseInt(value.trim());
        } catch (Exception e) {
            return fallback;
        }
    }

    private void selectMatching(Stepper stepper, String rawValue) {
        String needle = rawValue == null ? "" : rawValue.trim();
        for (int i = 0; i < stepper.options.size(); i++) {
            String lit = stepper.options.get(i).writes[0][1];
            String unquoted = lit.length() >= 2 && lit.startsWith("\"") && lit.endsWith("\"")
                    ? lit.substring(1, lit.length() - 1) : lit;
            if (unquoted.equalsIgnoreCase(needle)) {
                stepper.index = i;
                stepper.valueText.setText(stepper.options.get(i).label);
                return;
            }
        }
        stepper.index = 0;
        stepper.valueText.setText(stepper.options.isEmpty() ? "" : stepper.options.get(0).label);
    }

    private void selectMatchingResolution(String w, String h) {
        for (int i = 0; i < resolutionStepper.options.size(); i++) {
            Option opt = resolutionStepper.options.get(i);
            if (opt.writes.length >= 2
                    && opt.writes[0][1].equals(w.trim())
                    && opt.writes[1][1].equals(h.trim())) {
                resolutionStepper.index = i;
                resolutionStepper.valueText.setText(opt.label);
                return;
            }
        }
        resolutionStepper.index = 2; // 1080p default
        resolutionStepper.valueText.setText(w + " x " + h);
    }

    private static List<Option> buildRendererOptions() {
        List<Option> list = new ArrayList<>();
        list.add(new Option("Native ForzaTech", "pinyon_shift_native_renderer", "\"native\""));
        list.add(new Option("Xenos (Compat)", "pinyon_shift_native_renderer", "\"xenos\""));
        return list;
    }

    private static List<Option> buildQualityOptions() {
        List<Option> list = new ArrayList<>();
        list.add(new Option("Low", "pinyon_shift_native_renderer_quality", "0"));
        list.add(new Option("Medium", "pinyon_shift_native_renderer_quality", "1"));
        list.add(new Option("High", "pinyon_shift_native_renderer_quality", "2"));
        list.add(new Option("Ultra", "pinyon_shift_native_renderer_quality", "3"));
        list.add(new Option("Retail Pure", "pinyon_shift_native_renderer_quality", "4"));
        return list;
    }

    private static List<Option> buildResolutionOptions() {
        List<Option> list = new ArrayList<>();
        list.add(new Option("Native Panel", new String[][] {
                {"pinyon_shift_native_target_width", "0"},
                {"pinyon_shift_native_target_height", "0"}}));
        list.add(new Option("720p (1280\u00D7720)", new String[][] {
                {"pinyon_shift_native_target_width", "1280"},
                {"pinyon_shift_native_target_height", "720"}}));
        list.add(new Option("900p (1600\u00D7900)", new String[][] {
                {"pinyon_shift_native_target_width", "1600"},
                {"pinyon_shift_native_target_height", "900"}}));
        list.add(new Option("1080p (1920\u00D71080)", new String[][] {
                {"pinyon_shift_native_target_width", "1920"},
                {"pinyon_shift_native_target_height", "1080"}}));
        list.add(new Option("1440p (2560\u00D71440)", new String[][] {
                {"pinyon_shift_native_target_width", "2560"},
                {"pinyon_shift_native_target_height", "1440"}}));
        return list;
    }

    private static List<Option> buildAspectOptions() {
        List<Option> list = new ArrayList<>();
        list.add(new Option("Auto (Fill)", "pinyon_shift_native_aspect", "\"auto\""));
        list.add(new Option("16:9 (Letterbox)", "pinyon_shift_native_aspect", "\"16:9\""));
        list.add(new Option("16:10", "pinyon_shift_native_aspect", "\"16:10\""));
        list.add(new Option("21:9", "pinyon_shift_native_aspect", "\"21:9\""));
        list.add(new Option("32:9", "pinyon_shift_native_aspect", "\"32:9\""));
        return list;
    }

    private static List<Option> buildTouchOptions() {
        List<Option> list = new ArrayList<>();
        list.add(new Option("Auto", new String[][] {
                {"pinyon_shift_touch_controls_mode", "\"auto\""},
                {"pinyon_shift_touch_controls", "true"}}));
        list.add(new Option("Always On", new String[][] {
                {"pinyon_shift_touch_controls_mode", "\"on\""},
                {"pinyon_shift_touch_controls", "true"}}));
        list.add(new Option("Off", new String[][] {
                {"pinyon_shift_touch_controls_mode", "\"off\""},
                {"pinyon_shift_touch_controls", "false"}}));
        return list;
    }

    private static List<Option> buildScaleOptions() {
        List<Option> list = new ArrayList<>();
        list.add(new Option("65%", "pinyon_shift_native_render_scale_pct", "65"));
        list.add(new Option("75%", "pinyon_shift_native_render_scale_pct", "75"));
        list.add(new Option("80%", "pinyon_shift_native_render_scale_pct", "80"));
        list.add(new Option("85%", "pinyon_shift_native_render_scale_pct", "85"));
        list.add(new Option("100%", "pinyon_shift_native_render_scale_pct", "100"));
        return list;
    }

    private static List<Option> buildUpscalerOptions() {
        List<Option> list = new ArrayList<>();
        list.add(new Option("Off (Native)", "present_effect", "\"bilinear\""));
        list.add(new Option("Qualcomm SGSR 2", "present_effect", "\"sgsr2\""));
        list.add(new Option("Qualcomm NPU SR (HTP)", "present_effect", "\"qnn_sr\""));
        list.add(new Option("Adreno Neural Fusion SR", "present_effect", "\"anf_sr\""));
        list.add(new Option("Lossless Scaling (LS1)", "present_effect", "\"ls1\""));
        list.add(new Option("FSR 3", "present_effect", "\"fsr3\""));
        list.add(new Option("FSR 2", "present_effect", "\"fsr2\""));
        list.add(new Option("Native TAA", "present_effect", "\"taa\""));
        list.add(new Option("FSR 1", "present_effect", "\"fsr\""));
        return list;
    }

    private static List<Option> buildMsaaOptions() {
        List<Option> list = new ArrayList<>();
        list.add(new Option("Off (1x)", "pinyon_shift_native_renderer_msaa", "1"));
        list.add(new Option("2x MSAA", "pinyon_shift_native_renderer_msaa", "2"));
        list.add(new Option("4x MSAA", "pinyon_shift_native_renderer_msaa", "4"));
        return list;
    }

    private static List<Option> buildFrameGenOptions() {
        List<Option> list = new ArrayList<>();
        list.add(new Option("Off", "present_frame_generation", "\"off\""));
        list.add(new Option("MVFG (2x)", "present_frame_generation", "\"mvfg\""));
        list.add(new Option("Lossless Scaling (LSFG)", "present_frame_generation", "\"lsfg\""));
        list.add(new Option("Qualcomm NPU FG (2x)", "present_frame_generation", "\"qnn_fg\""));
        list.add(new Option("Adreno Neural Fusion FG", "present_frame_generation", "\"anf_fg\""));
        return list;
    }

    private static List<Option> buildFpsOptions() {
        List<Option> list = new ArrayList<>();
        list.add(new Option("Unlocked", "pinyon_shift_fh1_render_fps_limit", "0"));
        list.add(new Option("60 FPS", "pinyon_shift_fh1_render_fps_limit", "60"));
        list.add(new Option("90 FPS", "pinyon_shift_fh1_render_fps_limit", "90"));
        list.add(new Option("120 FPS", "pinyon_shift_fh1_render_fps_limit", "120"));
        return list;
    }

    private List<Option> buildDriverOptions() {
        List<Option> list = new ArrayList<>();
        String rec = LauncherConfig.recommendedDriver(LauncherConfig.detectAdrenoModel());
        list.add(new Option(rec != null ? "Auto (" + rec + ")" : "Auto",
                "android_gpu_driver", "\"auto\""));
        list.add(new Option("System Driver", "android_gpu_driver", "\"\""));
        for (String name : config.installedDrivers()) {
            list.add(new Option(name, "android_gpu_driver", LauncherConfig.quote(name)));
        }
        return list;
    }

    private static List<Option> buildGpuTurboOptions() {
        List<Option> list = new ArrayList<>();
        list.add(new Option("Off (DVFS)", "android_gpu_turbo", "false"));
        list.add(new Option("On (Max Clocks)", "android_gpu_turbo", "true"));
        return list;
    }
}
