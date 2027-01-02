package studio.deimos.pinyonshift;

import android.app.Activity;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.ClipData;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageInfo;
import android.content.pm.PackageInstaller;
import android.content.pm.PackageManager;
import android.content.res.ColorStateList;
import android.database.Cursor;
import android.graphics.Color;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.os.SystemClock;
import android.provider.DocumentsContract;
import android.provider.OpenableColumns;
import android.provider.Settings;
import android.text.InputFilter;
import android.text.InputType;
import android.util.Log;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.view.inputmethod.InputMethodManager;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.CompoundButton;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.HttpURLConnection;
import java.net.InetAddress;
import java.net.InterfaceAddress;
import java.net.NetworkInterface;
import java.net.SocketTimeoutException;
import java.net.URL;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Date;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Unified console-style Android launcher and setup entry point for Pinyon Shift.
 *
 * Matches the desktop Avalonia launcher's visual identity (emerald-to-obsidian
 * Colorado horizon backdrop, surface cards, emerald Play CTA) with handheld
 * controller-first navigation (D-pad, Left Stick, LB/RB tabs, A/B/Start) and
 * full support for Graphics pre-configuration, PC Wi-Fi pairing/transfer,
 * standalone folder import, mod mirroring, and in-app APK updates.
 */
public class SetupActivity extends Activity implements View.OnClickListener {
    private static final String TAG = "PinyonShiftSetup";
    private static final int HTTP_PORT = 47615;
    private static final int DISCOVERY_PORT = 47616;
    private static final int REQUEST_FOLDER = 0x5055;
    private static final int REQUEST_FILES = 0x5056;
    private static final int REQUEST_LOSSLESS_DLL = 0x5057;

    private static final int TAB_PLAY = 0;
    private static final int TAB_GRAPHICS = 1;
    private static final int TAB_FILES = 2;
    private static final int TAB_SYSTEM = 3;
    private static final String[] TAB_LABELS = {"Play", "Graphics", "Files & Wi-Fi", "System"};

    // Game / TU4 files being copied: the game does not start from a partial copy.
    private static final String INCOMPLETE = "game/.copy-incomplete";
    private static final String TU4_INCOMPLETE = "state/title-update-v4/.copy-incomplete";
    // Arguments the game activity adds at every start (1000 Club offline, the
    // experimental GPU fallback).
    static final String ARGUMENTS_FILE = "state/config/android-arguments.txt";
    private static final String[] VERTEX_STORES_FALLBACK = {
            "--vulkan_require_vertex_pipeline_stores_and_atomics=false"};
    // The app shortcut and in-game RETURN TO LAUNCHER action open this screen
    // with the game installed.
    static final String SETUP_ACTION = "studio.deimos.pinyonshift.SETUP";
    // The game's settings, where enabled_mods lives.
    static final String CONFIG_FILE = "state/config/pinyon_shift.toml";
    // enabled_mods to set once the game has written its settings file.
    static final String PENDING_MODS_FILE = "state/config/pending-enabled-mods.txt";
    private static final String MODS_INCOMPLETE = "state/cache/pc-share/mods-incomplete";
    private static final String MODS_INDEX = "state/cache/pc-share/mods-index.json";
    private static final String INSTALL_STATUS = "studio.deimos.pinyonshift.INSTALL_STATUS";

    private File base;
    private LauncherConfig config;
    private int currentTab = TAB_PLAY;
    private final TextView[] tabButtons = new TextView[TAB_LABELS.length];
    private final View[] tabPages = new View[TAB_LABELS.length];

    // Play tab views
    private TextView heroHeadline;
    private TextView heroSubhead;
    private LinearLayout pillBase;
    private LinearLayout pillTu4;
    private LinearLayout pillProfile;
    private Button playButton;
    private Button quickSetupButton;
    private Button quickGraphicsButton;
    private Button exitButton;
    private LinearLayout playUpdateBanner;
    private TextView playUpdateBannerText;
    private Button playUpdateButton;
    private TextView summaryRenderer;
    private TextView summaryDisplay;
    private TextView summaryDriver;
    private TextView summaryMods;
    private TextView summaryStorage;
    private TextView nonAdrenoWarning;

    // Graphics tab view
    private ConsoleSettingsView settingsView;

    // Files & Wi-Fi tab views
    private LinearLayout discoveryPill;
    private EditText addressField;
    private EditText codeField;
    private Button connectButton;
    private LinearLayout updateCard;
    private TextView updateText;
    private Button updateButton;
    private LinearLayout groupsBox;
    private TextView spaceText;
    private Button copyButton;
    private ProgressBar progress;
    private TextView progressText;
    private Button filesButton;
    private Button folderButton;
    private TextView fileCheckBase;
    private TextView fileCheckTu4Xexp;
    private TextView fileCheckTu4Media;

    // System tab views
    private CheckBox vertexStoresCheck;
    private Button refreshDiscoveryButton;
    private Button systemExitButton;

    // Bottom legend views
    private TextView footerStatusText;
    private LinearLayout footerLegendBox;

    // State
    private BroadcastReceiver installReceiver;
    private final Map<String, CheckBox> groupChecks = new LinkedHashMap<>();
    private final Map<String, String> groupSets = new HashMap<>();
    private boolean linking;
    private JSONObject manifest;
    private String server;
    private volatile boolean busy;
    private volatile boolean discovering;
    private String installedVersionName = "";
    private String installedBuildTime = "";

    // Touch-mode-proof console focus cursor + left-stick throttling
    private View selectedView;
    private long lastStickMoveMs;
    private int lastStickDir;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        File external = getExternalFilesDir(null);
        base = external != null ? external : getFilesDir();
        config = new LauncherConfig(base);
        Intent intent = getIntent();
        if (gameReady() && intent != null && intent.getBooleanExtra("autostart", false)) {
            startGame();
            return;
        }
        if (intent != null && intent.getBooleanExtra("show_when_locked", false)) {
            setShowWhenLocked(true);
            setTurnScreenOn(true);
        }
        readPackageMetadata();
        buildLayout();
        int initialTab = intent != null ? intent.getIntExtra("tab", TAB_PLAY) : TAB_PLAY;
        selectTab(initialTab, false);
        refresh();
        startDiscovery();
        installReceiver = new BroadcastReceiver() {
            @Override
            public void onReceive(Context context, Intent status) {
                installStatus(status);
            }
        };
        registerReceiver(installReceiver, new IntentFilter(INSTALL_STATUS), Context.RECEIVER_NOT_EXPORTED);
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        if (playButton == null) {
            if (gameReady() && intent != null && intent.getBooleanExtra("autostart", false)) {
                startGame();
                return;
            }
            readPackageMetadata();
            buildLayout();
            startDiscovery();
        }
        int requestedTab = intent != null ? intent.getIntExtra("tab", -1) : -1;
        if (requestedTab >= 0 && requestedTab < TAB_LABELS.length) {
            selectTab(requestedTab, true);
        } else {
            selectTab(TAB_PLAY, true);
        }
        if (settingsView != null) settingsView.reload();
        refresh();
    }

    @Override
    protected void onResume() {
        super.onResume();
        applyImmersiveFullscreen();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) applyImmersiveFullscreen();
    }

    private void applyImmersiveFullscreen() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            getWindow().setDecorFitsSystemWindows(false);
            WindowInsetsController controller = getWindow().getInsetsController();
            if (controller != null) {
                controller.setSystemBarsBehavior(
                        WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                controller.hide(WindowInsets.Type.statusBars() | WindowInsets.Type.navigationBars());
            }
        }
    }

    @Override
    protected void onDestroy() {
        discovering = false;
        if (installReceiver != null) unregisterReceiver(installReceiver);
        super.onDestroy();
    }

    private void readPackageMetadata() {
        try {
            PackageInfo info = getPackageManager().getPackageInfo(
                    getPackageName(), PackageManager.PackageInfoFlags.of(0));
            installedVersionName = info.versionName != null ? info.versionName : "";
        } catch (PackageManager.NameNotFoundException ignored) {
            installedVersionName = "";
        }
        try (InputStream in = getAssets().open("pinyon_shift_build.json")) {
            JSONObject own = new JSONObject(readAll(in));
            installedBuildTime = own.optString("created_utc", "")
                    .replaceFirst("\\..*$", "").replace('T', ' ');
        } catch (IOException | JSONException ignored) {
            installedBuildTime = "";
        }
    }

    private boolean baseReady() {
        return new File(base, "game/base/default.xex").isFile() && !new File(base, INCOMPLETE).exists();
    }

    private boolean tu4Ready() {
        if (new File(base, TU4_INCOMPLETE).exists()) return false;
        for (String name : GameArchiveImporter.TU4_REQUIRED_FILES) {
            if (!new File(base, "state/title-update-v4/" + name).isFile()) return false;
        }
        return true;
    }

    private boolean tu4PatchesReady() {
        if (new File(base, TU4_INCOMPLETE).exists()) return false;
        return new File(base, "state/title-update-v4/default.xexp").isFile()
                && new File(base, "state/title-update-v4/SpeechFacade_default.xexp").isFile()
                && new File(base, "state/title-update-v4/XMediaFacade_default.xexp").isFile();
    }

    private boolean gameReady() {
        return baseReady() && tu4Ready();
    }

    private void startGame() {
        Intent game = new Intent(this, PinyonShiftActivity.class);
        Intent intent = getIntent();
        if (intent != null && intent.getExtras() != null) {
            game.putExtras(intent.getExtras());
            game.removeExtra("setup");
            game.removeExtra("tab");
        }
        startActivity(game);
        finish();
    }

    // ---- Gamepad & Left-Stick Console Navigation ------------------------

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        int code = event.getKeyCode();
        View focused = getCurrentFocus();
        boolean editingText = currentTab == TAB_FILES
                && focused instanceof EditText
                && focused.hasFocus()
                && focused.isShown();

        if (event.getAction() == KeyEvent.ACTION_DOWN) {
            if (code == KeyEvent.KEYCODE_BUTTON_L1) {
                clearTextFocus();
                selectTab((currentTab + TAB_LABELS.length - 1) % TAB_LABELS.length, true);
                return true;
            }
            if (code == KeyEvent.KEYCODE_BUTTON_R1) {
                clearTextFocus();
                selectTab((currentTab + 1) % TAB_LABELS.length, true);
                return true;
            }
            if (code == KeyEvent.KEYCODE_BUTTON_START && gameReady() && !busy) {
                startGame();
                return true;
            }
            if (code == KeyEvent.KEYCODE_BUTTON_B) {
                if (editingText) {
                    clearTextFocus();
                    return true;
                }
                if (currentTab != TAB_PLAY) {
                    selectTab(TAB_PLAY, true);
                    return true;
                }
                if (exitButton != null && selectedView != exitButton) {
                    setSelectedView(exitButton);
                    return true;
                }
                return super.dispatchKeyEvent(event);
            }
            if (!editingText) {
                if (code == KeyEvent.KEYCODE_DPAD_LEFT) {
                    moveSelection(View.FOCUS_LEFT);
                    return true;
                }
                if (code == KeyEvent.KEYCODE_DPAD_RIGHT) {
                    moveSelection(View.FOCUS_RIGHT);
                    return true;
                }
                if (code == KeyEvent.KEYCODE_DPAD_UP) {
                    moveSelection(View.FOCUS_UP);
                    return true;
                }
                if (code == KeyEvent.KEYCODE_DPAD_DOWN) {
                    moveSelection(View.FOCUS_DOWN);
                    return true;
                }
                if (code == KeyEvent.KEYCODE_BUTTON_A || code == KeyEvent.KEYCODE_DPAD_CENTER
                        || code == KeyEvent.KEYCODE_ENTER) {
                    activateSelection();
                    return true;
                }
                if (currentTab == TAB_GRAPHICS && settingsView != null
                        && (code == KeyEvent.KEYCODE_BUTTON_X || code == KeyEvent.KEYCODE_BUTTON_Y)) {
                    if (settingsView.cycleBackward(selectedView)) return true;
                }
            }
        } else if (event.getAction() == KeyEvent.ACTION_UP && !editingText) {
            if (code == KeyEvent.KEYCODE_DPAD_LEFT || code == KeyEvent.KEYCODE_DPAD_RIGHT
                    || code == KeyEvent.KEYCODE_DPAD_UP || code == KeyEvent.KEYCODE_DPAD_DOWN
                    || code == KeyEvent.KEYCODE_BUTTON_A || code == KeyEvent.KEYCODE_DPAD_CENTER
                    || code == KeyEvent.KEYCODE_BUTTON_L1 || code == KeyEvent.KEYCODE_BUTTON_R1
                    || code == KeyEvent.KEYCODE_BUTTON_X || code == KeyEvent.KEYCODE_BUTTON_Y) {
                return true;
            }
        }
        return super.dispatchKeyEvent(event);
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        int src = event.getSource();
        boolean isPadMotion = (src & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK
                || (src & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                || (src & InputDevice.SOURCE_DPAD) == InputDevice.SOURCE_DPAD;
        if (isPadMotion && event.getActionMasked() == MotionEvent.ACTION_MOVE) {
            float x = dominantAxis(event.getAxisValue(MotionEvent.AXIS_X),
                    event.getAxisValue(MotionEvent.AXIS_HAT_X));
            float y = dominantAxis(event.getAxisValue(MotionEvent.AXIS_Y),
                    event.getAxisValue(MotionEvent.AXIS_HAT_Y));
            int dir = 0;
            if (Math.abs(x) > Math.abs(y)) {
                if (x < -0.50f) dir = View.FOCUS_LEFT;
                else if (x > 0.50f) dir = View.FOCUS_RIGHT;
            } else {
                if (y < -0.50f) dir = View.FOCUS_UP;
                else if (y > 0.50f) dir = View.FOCUS_DOWN;
            }
            if (dir == 0) {
                if (Math.abs(x) < 0.22f && Math.abs(y) < 0.22f) {
                    lastStickDir = 0;
                }
                return true;
            }
            long now = SystemClock.uptimeMillis();
            if (dir != lastStickDir || now - lastStickMoveMs >= 180L) {
                lastStickDir = dir;
                lastStickMoveMs = now;
                clearTextFocus();
                moveSelection(dir);
            }
            return true;
        }
        return super.dispatchGenericMotionEvent(event);
    }

    private static float dominantAxis(float primary, float secondary) {
        return Math.abs(secondary) > Math.abs(primary) ? secondary : primary;
    }

    private void clearTextFocus() {
        View focused = getCurrentFocus();
        if (focused instanceof EditText) {
            focused.clearFocus();
            InputMethodManager imm = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
            if (imm != null) imm.hideSoftInputFromWindow(focused.getWindowToken(), 0);
        }
    }

    private List<View> navigableViewsForTab(int tab) {
        List<View> list = new ArrayList<>();
        if (tab == TAB_PLAY) {
            addIfNavigable(list, playButton);
            addIfNavigable(list, quickSetupButton);
            addIfNavigable(list, quickGraphicsButton);
            addIfNavigable(list, exitButton);
            addIfNavigable(list, playUpdateButton);
        } else if (tab == TAB_GRAPHICS && settingsView != null) {
            list.addAll(settingsView.focusableViews());
        } else if (tab == TAB_FILES) {
            addIfNavigable(list, addressField);
            addIfNavigable(list, codeField);
            addIfNavigable(list, connectButton);
            addIfNavigable(list, filesButton);
            addIfNavigable(list, folderButton);
            addIfNavigable(list, updateButton);
            for (CheckBox cb : groupChecks.values()) addIfNavigable(list, cb);
            addIfNavigable(list, copyButton);
        } else if (tab == TAB_SYSTEM) {
            addIfNavigable(list, vertexStoresCheck);
            addIfNavigable(list, refreshDiscoveryButton);
            addIfNavigable(list, systemExitButton);
        }
        return list;
    }

    private static void addIfNavigable(List<View> list, View view) {
        if (view != null && view.getVisibility() == View.VISIBLE && view.isEnabled()) {
            list.add(view);
        }
    }

    private void setSelectedView(View target) {
        if (selectedView == target) {
            if (selectedView != null) selectedView.setSelected(true);
            return;
        }
        if (selectedView != null) {
            selectedView.setSelected(false);
            float prevScale = selectedView.getTag() instanceof Float ? (Float) selectedView.getTag() : 1.025f;
            LauncherTheme.animateHighlight(selectedView, false, prevScale);
        }
        selectedView = target;
        if (selectedView != null) {
            selectedView.setSelected(true);
            float nextScale = selectedView.getTag() instanceof Float ? (Float) selectedView.getTag() : 1.025f;
            LauncherTheme.animateHighlight(selectedView, true, nextScale);
            selectedView.requestRectangleOnScreen(
                    new android.graphics.Rect(0, 0, selectedView.getWidth(), selectedView.getHeight()), false);
        }
    }

    private void moveSelection(int direction) {
        List<View> candidates = navigableViewsForTab(currentTab);
        if (candidates.isEmpty()) return;
        if (selectedView == null || !candidates.contains(selectedView)) {
            setSelectedView(candidates.get(0));
            return;
        }
        int[] curPos = new int[2];
        selectedView.getLocationOnScreen(curPos);
        float curX = curPos[0] + selectedView.getWidth() * 0.5f;
        float curY = curPos[1] + selectedView.getHeight() * 0.5f;

        View best = null;
        double bestScore = Double.MAX_VALUE;
        int[] candPos = new int[2];
        for (View cand : candidates) {
            if (cand == selectedView) continue;
            cand.getLocationOnScreen(candPos);
            float cx = candPos[0] + cand.getWidth() * 0.5f;
            float cy = candPos[1] + cand.getHeight() * 0.5f;
            float dx = cx - curX;
            float dy = cy - curY;
            boolean matches;
            double primary;
            double cross;
            if (direction == View.FOCUS_LEFT) {
                matches = dx < -8f;
                primary = -dx;
                cross = Math.abs(dy);
            } else if (direction == View.FOCUS_RIGHT) {
                matches = dx > 8f;
                primary = dx;
                cross = Math.abs(dy);
            } else if (direction == View.FOCUS_UP) {
                matches = dy < -8f;
                primary = -dy;
                cross = Math.abs(dx);
            } else {
                matches = dy > 8f;
                primary = dy;
                cross = Math.abs(dx);
            }
            if (!matches) continue;
            // Strongly favor candidates aligned on the same row/column.
            double score = primary + cross * 2.5;
            if (score < bestScore) {
                bestScore = score;
                best = cand;
            }
        }
        if (best != null) {
            setSelectedView(best);
        }
    }

    private void activateSelection() {
        List<View> candidates = navigableViewsForTab(currentTab);
        if (selectedView == null || !candidates.contains(selectedView)) {
            if (!candidates.isEmpty()) setSelectedView(candidates.get(0));
            return;
        }
        if (selectedView instanceof EditText) {
            selectedView.requestFocus();
            InputMethodManager imm = (InputMethodManager) getSystemService(Context.INPUT_METHOD_SERVICE);
            if (imm != null) imm.showSoftInput(selectedView, InputMethodManager.SHOW_IMPLICIT);
            return;
        }
        selectedView.performClick();
    }

    // ---- Layout ---------------------------------------------------------

    private int dp(float value) {
        return LauncherTheme.dp(this, value);
    }

    private void buildLayout() {
        getWindow().setStatusBarColor(LauncherTheme.INK);
        getWindow().setNavigationBarColor(LauncherTheme.INK);
        getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_HIDDEN);

        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(LauncherTheme.INK);
        root.setFocusable(true);
        root.setFocusableInTouchMode(true);

        // Layer 0: Avalonia atmospheric Colorado horizon backdrop
        HorizonBackdropView backdrop = new HorizonBackdropView(this);
        root.addView(backdrop, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        // Layer 1: Console 3-zone shell (Top Bar / Stage / Bottom Legend)
        LinearLayout shell = new LinearLayout(this);
        shell.setOrientation(LinearLayout.VERTICAL);
        shell.setClipChildren(false);
        root.addView(shell, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        shell.addView(buildTopBar());

        FrameLayout stage = new FrameLayout(this);
        stage.setClipChildren(false);
        LinearLayout.LayoutParams stageLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f);
        shell.addView(stage, stageLp);

        tabPages[TAB_PLAY] = buildPlayTab();
        tabPages[TAB_GRAPHICS] = buildGraphicsTab();
        tabPages[TAB_FILES] = buildFilesTab();
        tabPages[TAB_SYSTEM] = buildSystemTab();
        for (View page : tabPages) {
            page.setVisibility(View.GONE);
            stage.addView(page, new FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        }

        shell.addView(buildBottomBar());
        setContentView(root);
        root.requestFocus();
        applyImmersiveFullscreen();
    }

    private View buildTopBar() {
        LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setPadding(dp(28), dp(12), dp(28), dp(8));
        bar.setClipChildren(false);
        bar.setClipToPadding(false);

        // Left: Official Pinyon Shift light wordmark logo
        int logoId = getResources().getIdentifier("launcher_logo", "drawable", getPackageName());
        if (logoId != 0) {
            ImageView logo = new ImageView(this);
            logo.setImageResource(logoId);
            logo.setAdjustViewBounds(true);
            logo.setScaleType(ImageView.ScaleType.FIT_START);
            LinearLayout.LayoutParams logoLp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, dp(22));
            bar.addView(logo, logoLp);
        } else {
            TextView brand = new TextView(this);
            brand.setText("PINYON SHIFT");
            brand.setTextSize(TypedValue.COMPLEX_UNIT_SP, 18);
            brand.setTypeface(Typeface.DEFAULT_BOLD);
            brand.setTextColor(LauncherTheme.FOG);
            bar.addView(brand);
        }

        // Spacer
        View spacer = new View(this);
        bar.addView(spacer, new LinearLayout.LayoutParams(0, 1, 1f));

        // Right: [LB]  Play   Graphics   Files & Wi-Fi   System  [RB]
        LinearLayout nav = new LinearLayout(this);
        nav.setOrientation(LinearLayout.HORIZONTAL);
        nav.setGravity(Gravity.CENTER_VERTICAL);
        nav.setClipChildren(false);
        nav.setClipToPadding(false);

        TextView lb = LauncherTheme.makeKeycap(this, "LB");
        LinearLayout.LayoutParams lbLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lbLp.rightMargin = dp(8);
        nav.addView(lb, lbLp);

        for (int i = 0; i < TAB_LABELS.length; i++) {
            final int index = i;
            TextView tab = new TextView(this);
            tab.setText(TAB_LABELS[i]);
            tab.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
            tab.setTypeface(Typeface.DEFAULT_BOLD);
            tab.setPadding(dp(14), dp(7), dp(14), dp(7));
            tab.setGravity(Gravity.CENTER);
            tab.setFocusable(false);
            tab.setClickable(true);
            tab.setOnClickListener(new View.OnClickListener() {
                @Override
                public void onClick(View v) {
                    selectTab(index, true);
                }
            });
            LinearLayout.LayoutParams tabLp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            if (i > 0) tabLp.leftMargin = dp(6);
            nav.addView(tab, tabLp);
            tabButtons[i] = tab;
        }

        TextView rb = LauncherTheme.makeKeycap(this, "RB");
        LinearLayout.LayoutParams rbLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        rbLp.leftMargin = dp(8);
        nav.addView(rb, rbLp);

        bar.addView(nav);
        return bar;
    }

    private View buildPlayTab() {
        ScrollView scroll = makeStageScroll();
        LinearLayout columns = new LinearLayout(this);
        columns.setOrientation(LinearLayout.HORIZONTAL);
        columns.setGravity(Gravity.CENTER_VERTICAL);
        columns.setPadding(dp(32), dp(16), dp(32), dp(18));
        columns.setClipChildren(false);
        columns.setClipToPadding(false);
        scroll.addView(columns, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        // Left column: Hero headline, status pills, emerald Play CTA
        LinearLayout left = new LinearLayout(this);
        left.setOrientation(LinearLayout.VERTICAL);
        left.setClipChildren(false);
        left.setClipToPadding(false);
        LinearLayout.LayoutParams leftLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1.25f);
        leftLp.rightMargin = dp(28);
        columns.addView(left, leftLp);

        heroHeadline = new TextView(this);
        heroHeadline.setText("Forza Horizon");
        heroHeadline.setTextSize(TypedValue.COMPLEX_UNIT_SP, 36);
        heroHeadline.setTypeface(Typeface.DEFAULT_BOLD);
        heroHeadline.setLetterSpacing(-0.025f);
        heroHeadline.setTextColor(LauncherTheme.FOG);
        left.addView(heroHeadline);

        heroSubhead = new TextView(this);
        heroSubhead.setTextSize(TypedValue.COMPLEX_UNIT_SP, 14);
        heroSubhead.setTextColor(LauncherTheme.MUTED);
        heroSubhead.setLineSpacing(0, 1.25f);
        LinearLayout.LayoutParams subLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        subLp.topMargin = dp(8);
        left.addView(heroSubhead, subLp);

        // Readiness pills row
        LinearLayout pillsRow = new LinearLayout(this);
        pillsRow.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams pillsLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        pillsLp.topMargin = dp(16);
        left.addView(pillsRow, pillsLp);

        pillBase = LauncherTheme.makeStatusPill(this, "Base Disc", LauncherTheme.ACCENT);
        pillsRow.addView(pillBase);

        pillTu4 = LauncherTheme.makeStatusPill(this, "Title Update 4", LauncherTheme.ACCENT);
        LinearLayout.LayoutParams p2 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        p2.leftMargin = dp(8);
        pillsRow.addView(pillTu4, p2);

        pillProfile = LauncherTheme.makeStatusPill(this, "Native · 1080p", LauncherTheme.ACCENT);
        LinearLayout.LayoutParams p3 = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        p3.leftMargin = dp(8);
        pillsRow.addView(pillProfile, p3);

        // Primary action row
        LinearLayout actions = new LinearLayout(this);
        actions.setOrientation(LinearLayout.HORIZONTAL);
        actions.setGravity(Gravity.CENTER_VERTICAL);
        actions.setClipChildren(false);
        actions.setClipToPadding(false);
        LinearLayout.LayoutParams actLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        actLp.topMargin = dp(24);
        left.addView(actions, actLp);

        playButton = LauncherTheme.stylePrimaryButton(this, new Button(this));
        playButton.setText("Play");
        playButton.setMinimumWidth(dp(188));
        playButton.setOnClickListener(this);
        actions.addView(playButton);

        quickSetupButton = LauncherTheme.stylePrimaryButton(this, new Button(this));
        quickSetupButton.setText("Get Game Files");
        quickSetupButton.setMinimumWidth(dp(188));
        quickSetupButton.setVisibility(View.GONE);
        quickSetupButton.setOnClickListener(this);
        actions.addView(quickSetupButton);

        quickGraphicsButton = LauncherTheme.styleQuietButton(this, new Button(this), false);
        quickGraphicsButton.setText("Graphics");
        quickGraphicsButton.setOnClickListener(this);
        LinearLayout.LayoutParams gfxLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        gfxLp.leftMargin = dp(10);
        actions.addView(quickGraphicsButton, gfxLp);

        exitButton = LauncherTheme.styleQuietButton(this, new Button(this), true);
        exitButton.setText("Exit");
        exitButton.setOnClickListener(this);
        LinearLayout.LayoutParams exLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        exLp.leftMargin = dp(10);
        actions.addView(exitButton, exLp);

        // Dynamic APK update notice banner on Play tab (hidden unless PC offers newer build)
        playUpdateBanner = new LinearLayout(this);
        playUpdateBanner.setOrientation(LinearLayout.HORIZONTAL);
        playUpdateBanner.setGravity(Gravity.CENTER_VERTICAL);
        playUpdateBanner.setBackground(LauncherTheme.warningBannerBackground(this));
        playUpdateBanner.setPadding(dp(14), dp(10), dp(14), dp(10));
        playUpdateBanner.setVisibility(View.GONE);
        LinearLayout.LayoutParams updLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        updLp.topMargin = dp(16);
        left.addView(playUpdateBanner, updLp);

        playUpdateBannerText = new TextView(this);
        playUpdateBannerText.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        playUpdateBannerText.setTextColor(LauncherTheme.FOG);
        playUpdateBanner.addView(playUpdateBannerText, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        playUpdateButton = LauncherTheme.styleQuietButton(this, new Button(this), false);
        playUpdateButton.setText("Update");
        playUpdateButton.setOnClickListener(this);
        LinearLayout.LayoutParams pubLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        pubLp.leftMargin = dp(10);
        playUpdateBanner.addView(playUpdateButton, pubLp);

        // Right column: Clean Avalonia surface summary card
        LinearLayout summaryCard = new LinearLayout(this);
        summaryCard.setOrientation(LinearLayout.VERTICAL);
        summaryCard.setBackground(LauncherTheme.cardBackground(this));
        summaryCard.setPadding(dp(20), dp(16), dp(20), dp(16));
        LinearLayout.LayoutParams rightLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 0.92f);
        columns.addView(summaryCard, rightLp);

        summaryRenderer = addSummaryRow(summaryCard, "Renderer", false);
        summaryDisplay = addSummaryRow(summaryCard, "Display & Upscaling", true);
        summaryDriver = addSummaryRow(summaryCard, "GPU & Driver", true);
        summaryMods = addSummaryRow(summaryCard, "Mods", true);
        summaryStorage = addSummaryRow(summaryCard, "Free Storage", true);

        nonAdrenoWarning = new TextView(this);
        nonAdrenoWarning.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        nonAdrenoWarning.setTextColor(LauncherTheme.AMBER);
        nonAdrenoWarning.setLineSpacing(0, 1.2f);
        nonAdrenoWarning.setText("Non-Adreno GPU detected. If the game closes on launch, open System and enable the Mali vertex-stores fallback.");
        nonAdrenoWarning.setVisibility(View.GONE);
        LinearLayout.LayoutParams warnLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        warnLp.topMargin = dp(10);
        summaryCard.addView(nonAdrenoWarning, warnLp);

        return scroll;
    }

    private TextView addSummaryRow(LinearLayout parent, String label, boolean withDivider) {
        if (withDivider) {
            parent.addView(LauncherTheme.divider(this, 9, 9));
        }
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.VERTICAL);
        parent.addView(row);

        TextView k = new TextView(this);
        k.setText(label);
        k.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        k.setTextColor(LauncherTheme.MUTED);
        row.addView(k);

        TextView v = new TextView(this);
        v.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        v.setTypeface(Typeface.DEFAULT_BOLD);
        v.setTextColor(LauncherTheme.FOG);
        LinearLayout.LayoutParams vlp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        vlp.topMargin = dp(2);
        row.addView(v, vlp);
        return v;
    }

    private View buildGraphicsTab() {
        ScrollView scroll = makeStageScroll();
        LinearLayout wrap = new LinearLayout(this);
        wrap.setOrientation(LinearLayout.VERTICAL);
        wrap.setPadding(dp(32), dp(12), dp(32), dp(18));
        wrap.setClipChildren(false);
        wrap.setClipToPadding(false);
        scroll.addView(wrap, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        settingsView = new ConsoleSettingsView(this, config, new ConsoleSettingsView.Listener() {
            @Override
            public void onSettingsChanged() {
                refreshSummary();
            }

            @Override
            public void onPickLosslessDll() {
                chooseLosslessDll();
            }
        });
        wrap.addView(settingsView, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        return scroll;
    }

    private View buildFilesTab() {
        ScrollView scroll = makeStageScroll();
        LinearLayout columns = new LinearLayout(this);
        columns.setOrientation(LinearLayout.HORIZONTAL);
        columns.setPadding(dp(32), dp(12), dp(32), dp(22));
        columns.setClipChildren(false);
        columns.setClipToPadding(false);
        scroll.addView(columns, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        // Left card: PC over Wi-Fi
        LinearLayout wifiCard = new LinearLayout(this);
        wifiCard.setOrientation(LinearLayout.VERTICAL);
        wifiCard.setBackground(LauncherTheme.cardBackground(this));
        wifiCard.setPadding(dp(20), dp(16), dp(20), dp(16));
        wifiCard.setClipChildren(false);
        wifiCard.setClipToPadding(false);
        LinearLayout.LayoutParams leftLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1.35f);
        leftLp.rightMargin = dp(14);
        columns.addView(wifiCard, leftLp);

        TextView wifiTitle = new TextView(this);
        wifiTitle.setText("From your PC over Wi-Fi");
        wifiTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16);
        wifiTitle.setTypeface(Typeface.DEFAULT_BOLD);
        wifiTitle.setTextColor(LauncherTheme.FOG);
        wifiCard.addView(wifiTitle);

        TextView wifiHint = new TextView(this);
        wifiHint.setText("Open the PC launcher's Android panel and choose Share on Wi-Fi on the same network.");
        wifiHint.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        wifiHint.setTextColor(LauncherTheme.MUTED);
        LinearLayout.LayoutParams whLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        whLp.topMargin = dp(4);
        wifiCard.addView(wifiHint, whLp);

        discoveryPill = LauncherTheme.makeStatusPill(this, "Looking for PC on local network…", LauncherTheme.AMBER);
        LinearLayout.LayoutParams dpLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        dpLp.topMargin = dp(10);
        wifiCard.addView(discoveryPill, dpLp);

        // Input fields row (Address + 6-digit code + Connect)
        LinearLayout inputsRow = new LinearLayout(this);
        inputsRow.setOrientation(LinearLayout.HORIZONTAL);
        inputsRow.setGravity(Gravity.CENTER_VERTICAL);
        inputsRow.setClipChildren(false);
        LinearLayout.LayoutParams irLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        irLp.topMargin = dp(12);
        wifiCard.addView(inputsRow, irLp);

        addressField = LauncherTheme.styleInputField(this, new EditText(this));
        addressField.setHint("PC IP (192.168.x.x)");
        addressField.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        addressField.setPadding(dp(11), dp(9), dp(11), dp(9));
        addressField.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        addressField.setSingleLine(true);
        LinearLayout.LayoutParams afLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1.25f);
        afLp.rightMargin = dp(8);
        inputsRow.addView(addressField, afLp);

        codeField = LauncherTheme.styleInputField(this, new EditText(this));
        codeField.setHint("6-digit code");
        codeField.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        codeField.setPadding(dp(11), dp(9), dp(11), dp(9));
        codeField.setInputType(InputType.TYPE_CLASS_NUMBER);
        codeField.setSingleLine(true);
        codeField.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        codeField.setTextColor(LauncherTheme.AMBER);
        codeField.setFilters(new InputFilter[] {new InputFilter.LengthFilter(6)});
        LinearLayout.LayoutParams cfLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1.0f);
        cfLp.rightMargin = dp(8);
        inputsRow.addView(codeField, cfLp);

        connectButton = LauncherTheme.styleQuietButton(this, new Button(this), false);
        connectButton.setText("Connect");
        connectButton.setOnClickListener(this);
        inputsRow.addView(connectButton);

        // Update block inside Wi-Fi card
        updateCard = new LinearLayout(this);
        updateCard.setOrientation(LinearLayout.VERTICAL);
        updateCard.setBackground(LauncherTheme.warningBannerBackground(this));
        updateCard.setPadding(dp(12), dp(10), dp(12), dp(10));
        updateCard.setVisibility(View.GONE);
        LinearLayout.LayoutParams ucLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        ucLp.topMargin = dp(10);
        wifiCard.addView(updateCard, ucLp);

        updateText = new TextView(this);
        updateText.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        updateText.setTextColor(LauncherTheme.FOG);
        updateCard.addView(updateText);

        updateButton = LauncherTheme.stylePrimaryButton(this, new Button(this));
        updateButton.setText("Install Update");
        updateButton.setVisibility(View.GONE);
        updateButton.setOnClickListener(this);
        LinearLayout.LayoutParams ubLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        ubLp.topMargin = dp(8);
        updateCard.addView(updateButton, ubLp);

        // Transfer groups
        groupsBox = new LinearLayout(this);
        groupsBox.setOrientation(LinearLayout.VERTICAL);
        LinearLayout.LayoutParams gbLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        gbLp.topMargin = dp(8);
        wifiCard.addView(groupsBox, gbLp);

        spaceText = new TextView(this);
        spaceText.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        spaceText.setTextColor(LauncherTheme.MUTED);
        spaceText.setVisibility(View.GONE);
        LinearLayout.LayoutParams stLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        stLp.topMargin = dp(6);
        wifiCard.addView(spaceText, stLp);

        copyButton = LauncherTheme.stylePrimaryButton(this, new Button(this));
        copyButton.setText("Copy to this device");
        copyButton.setVisibility(View.GONE);
        copyButton.setOnClickListener(this);
        LinearLayout.LayoutParams cbLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        cbLp.topMargin = dp(10);
        wifiCard.addView(copyButton, cbLp);

        progress = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        progress.setMax(1000);
        progress.setProgressDrawable(LauncherTheme.progressBarDrawable(this));
        progress.setVisibility(View.GONE);
        LinearLayout.LayoutParams prLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(6));
        prLp.topMargin = dp(12);
        wifiCard.addView(progress, prLp);

        progressText = new TextView(this);
        progressText.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        progressText.setTextColor(LauncherTheme.FOG);
        LinearLayout.LayoutParams ptLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        ptLp.topMargin = dp(6);
        wifiCard.addView(progressText, ptLp);

        // Right card: Standalone Folder Import + File checklist
        LinearLayout folderCard = new LinearLayout(this);
        folderCard.setOrientation(LinearLayout.VERTICAL);
        folderCard.setBackground(LauncherTheme.cardBackground(this));
        folderCard.setPadding(dp(20), dp(16), dp(20), dp(16));
        folderCard.setClipChildren(false);
        folderCard.setClipToPadding(false);
        columns.addView(folderCard, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 0.9f));

        TextView folderTitle = new TextView(this);
        folderTitle.setText("Standalone Import (ISO / ZIP / Folder)");
        folderTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16);
        folderTitle.setTypeface(Typeface.DEFAULT_BOLD);
        folderTitle.setTextColor(LauncherTheme.FOG);
        folderCard.addView(folderTitle);

        TextView folderDesc = new TextView(this);
        folderDesc.setText("Import your USA disc (.iso or extracted folder) and Title Update 4 (.zip, tu00000001_00000000, or extracted folder). Select files directly or pick one folder holding both.");
        folderDesc.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        folderDesc.setTextColor(LauncherTheme.MUTED);
        folderDesc.setLineSpacing(0, 1.2f);
        LinearLayout.LayoutParams fdLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        fdLp.topMargin = dp(6);
        folderCard.addView(folderDesc, fdLp);

        LinearLayout importButtons = new LinearLayout(this);
        importButtons.setOrientation(LinearLayout.HORIZONTAL);
        importButtons.setClipChildren(false);
        importButtons.setClipToPadding(false);
        LinearLayout.LayoutParams ibLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        ibLp.topMargin = dp(12);
        folderCard.addView(importButtons, ibLp);

        filesButton = LauncherTheme.styleQuietButton(this, new Button(this), false);
        filesButton.setText("Choose file…");
        filesButton.setOnClickListener(this);
        importButtons.addView(filesButton);

        folderButton = LauncherTheme.styleQuietButton(this, new Button(this), false);
        folderButton.setText("Choose folder…");
        folderButton.setOnClickListener(this);
        LinearLayout.LayoutParams fbLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        fbLp.leftMargin = dp(10);
        importButtons.addView(folderButton, fbLp);

        folderCard.addView(LauncherTheme.divider(this, 14, 10));

        TextView checkHeader = new TextView(this);
        checkHeader.setText("Installed files");
        checkHeader.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        checkHeader.setTypeface(Typeface.DEFAULT_BOLD);
        checkHeader.setTextColor(LauncherTheme.MUTED);
        folderCard.addView(checkHeader);

        fileCheckBase = addChecklistLine(folderCard);
        fileCheckTu4Xexp = addChecklistLine(folderCard);
        fileCheckTu4Media = addChecklistLine(folderCard);

        return scroll;
    }

    private TextView addChecklistLine(LinearLayout parent) {
        TextView tv = new TextView(this);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        tv.setTypeface(Typeface.MONOSPACE);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.topMargin = dp(5);
        parent.addView(tv, lp);
        return tv;
    }

    private View buildSystemTab() {
        ScrollView scroll = makeStageScroll();
        LinearLayout columns = new LinearLayout(this);
        columns.setOrientation(LinearLayout.HORIZONTAL);
        columns.setPadding(dp(32), dp(12), dp(32), dp(22));
        columns.setClipChildren(false);
        columns.setClipToPadding(false);
        scroll.addView(columns, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        // Left card: Device & Build info
        LinearLayout infoCard = new LinearLayout(this);
        infoCard.setOrientation(LinearLayout.VERTICAL);
        infoCard.setBackground(LauncherTheme.cardBackground(this));
        infoCard.setPadding(dp(20), dp(16), dp(20), dp(16));
        LinearLayout.LayoutParams leftLp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1.05f);
        leftLp.rightMargin = dp(14);
        columns.addView(infoCard, leftLp);

        TextView devTitle = new TextView(this);
        devTitle.setText("Device & Build");
        devTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16);
        devTitle.setTypeface(Typeface.DEFAULT_BOLD);
        devTitle.setTextColor(LauncherTheme.FOG);
        infoCard.addView(devTitle);

        TextView r1 = addSummaryRow(infoCard, "Device", true);
        r1.setText(Build.MODEL + " · Android " + Build.VERSION.RELEASE);

        TextView r2 = addSummaryRow(infoCard, "GPU & Recommended Driver", true);
        String rec = LauncherConfig.recommendedDriver(LauncherConfig.detectAdrenoModel());
        r2.setText(LauncherConfig.gpuLabel() + " · " + (rec != null ? rec : "System Vulkan"));

        TextView r3 = addSummaryRow(infoCard, "Pinyon Shift Build", true);
        String verText = installedVersionName.isEmpty() ? "Android Build" : "v" + installedVersionName;
        if (!installedBuildTime.isEmpty()) verText += " · " + installedBuildTime + " UTC";
        r3.setText(verText);

        TextView r4 = addSummaryRow(infoCard, "Data Directory", true);
        r4.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        r4.setTypeface(Typeface.MONOSPACE);
        r4.setTextColor(LauncherTheme.MUTED);
        r4.setText(base.getAbsolutePath());

        // Right card: Compatibility & Launcher Actions
        LinearLayout compatCard = new LinearLayout(this);
        compatCard.setOrientation(LinearLayout.VERTICAL);
        compatCard.setBackground(LauncherTheme.cardBackground(this));
        compatCard.setPadding(dp(20), dp(16), dp(20), dp(16));
        compatCard.setClipChildren(false);
        compatCard.setClipToPadding(false);
        columns.addView(compatCard, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1.0f));

        TextView expTitle = new TextView(this);
        expTitle.setText("Compatibility & Experimental");
        expTitle.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16);
        expTitle.setTypeface(Typeface.DEFAULT_BOLD);
        expTitle.setTextColor(LauncherTheme.FOG);
        compatCard.addView(expTitle);

        TextView expDesc = new TextView(this);
        expDesc.setText("For Mali GPUs (Tensor, Exynos, Dimensity) where the game closes at start. Skips vertex shader memory writes. Leave off on Snapdragon / Adreno.");
        expDesc.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
        expDesc.setTextColor(LauncherTheme.MUTED);
        expDesc.setLineSpacing(0, 1.2f);
        LinearLayout.LayoutParams edLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        edLp.topMargin = dp(6);
        compatCard.addView(expDesc, edLp);

        vertexStoresCheck = new CheckBox(this);
        vertexStoresCheck.setText("Allow GPUs without vertex shader stores");
        vertexStoresCheck.setTextColor(LauncherTheme.FOG);
        vertexStoresCheck.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13.5f);
        vertexStoresCheck.setButtonTintList(ColorStateList.valueOf(LauncherTheme.ACCENT));
        vertexStoresCheck.setChecked(hasArguments(VERTEX_STORES_FALLBACK));
        vertexStoresCheck.setFocusable(true);
        vertexStoresCheck.setBackground(LauncherTheme.stepperRowBg(this));
        vertexStoresCheck.setPadding(dp(10), dp(10), dp(12), dp(10));
        vertexStoresCheck.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
            @Override
            public void onCheckedChanged(CompoundButton view, boolean checked) {
                try {
                    setArguments(VERTEX_STORES_FALLBACK, checked);
                    refreshSummary();
                } catch (IOException error) {
                    Log.w(TAG, "launch arguments not written", error);
                }
            }
        });
        LinearLayout.LayoutParams vcLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        vcLp.topMargin = dp(12);
        compatCard.addView(vertexStoresCheck, vcLp);

        compatCard.addView(LauncherTheme.divider(this, 16, 14));

        LinearLayout sysActions = new LinearLayout(this);
        sysActions.setOrientation(LinearLayout.HORIZONTAL);
        sysActions.setClipChildren(false);
        compatCard.addView(sysActions);

        refreshDiscoveryButton = LauncherTheme.styleQuietButton(this, new Button(this), false);
        refreshDiscoveryButton.setText("Retry PC Discovery");
        refreshDiscoveryButton.setOnClickListener(this);
        sysActions.addView(refreshDiscoveryButton);

        systemExitButton = LauncherTheme.styleQuietButton(this, new Button(this), true);
        systemExitButton.setText("Exit App");
        systemExitButton.setOnClickListener(this);
        LinearLayout.LayoutParams seLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        seLp.leftMargin = dp(10);
        sysActions.addView(systemExitButton, seLp);

        return scroll;
    }

    private View buildBottomBar() {
        LinearLayout container = new LinearLayout(this);
        container.setOrientation(LinearLayout.VERTICAL);

        View topHairline = new View(this);
        topHairline.setBackgroundColor(LauncherTheme.LINE);
        container.addView(topHairline, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(1)));

        LinearLayout bar = new LinearLayout(this);
        bar.setOrientation(LinearLayout.HORIZONTAL);
        bar.setGravity(Gravity.CENTER_VERTICAL);
        bar.setBackgroundColor(LauncherTheme.BAR_BG);
        bar.setPadding(dp(28), dp(7), dp(28), dp(7));
        container.addView(bar, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(38)));

        footerStatusText = new TextView(this);
        footerStatusText.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12);
        footerStatusText.setTextColor(LauncherTheme.MUTED);
        bar.addView(footerStatusText, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));

        footerLegendBox = new LinearLayout(this);
        footerLegendBox.setOrientation(LinearLayout.HORIZONTAL);
        footerLegendBox.setGravity(Gravity.CENTER_VERTICAL);
        bar.addView(footerLegendBox);

        return container;
    }

    private ScrollView makeStageScroll() {
        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        scroll.setVerticalScrollBarEnabled(false);
        scroll.setClipChildren(false);
        return scroll;
    }

    private void selectTab(int index, boolean focusContent) {
        if (index < 0 || index >= TAB_LABELS.length) index = TAB_PLAY;
        currentTab = index;
        for (int i = 0; i < TAB_LABELS.length; i++) {
            boolean selected = (i == currentTab);
            tabPages[i].setVisibility(selected ? View.VISIBLE : View.GONE);
            tabButtons[i].setBackground(LauncherTheme.tabPillBg(this, selected));
            tabButtons[i].setTextColor(selected ? LauncherTheme.FOG : LauncherTheme.MUTED);
        }
        if (currentTab == TAB_GRAPHICS && settingsView != null) {
            settingsView.reload();
        }
        updateFooterLegend();
        if (focusContent) {
            focusPrimaryForTab(currentTab);
        } else {
            tabPages[currentTab].post(new Runnable() {
                @Override
                public void run() {
                    focusPrimaryForTab(currentTab);
                }
            });
        }
    }

    private void focusPrimaryForTab(int tab) {
        View target = null;
        if (tab == TAB_PLAY) {
            target = gameReady() ? playButton : quickSetupButton;
        } else if (tab == TAB_GRAPHICS && settingsView != null) {
            target = settingsView.primaryFocusable();
        } else if (tab == TAB_FILES) {
            target = copyButton != null && copyButton.getVisibility() == View.VISIBLE
                    ? copyButton : connectButton;
        } else if (tab == TAB_SYSTEM) {
            target = vertexStoresCheck;
        }
        if (target != null && target.getVisibility() == View.VISIBLE) {
            setSelectedView(target);
        }
    }

    private void updateFooterLegend() {
        if (footerLegendBox == null) return;
        footerLegendBox.removeAllViews();
        addLegendItem("LB / RB", "Tabs");
        if (currentTab == TAB_GRAPHICS) {
            addLegendItem("A", "Cycle");
            addLegendItem("X", "Previous");
        } else {
            addLegendItem("A", "Select");
        }
        if (currentTab == TAB_PLAY && gameReady()) {
            addLegendItem("START", "Launch");
        }
        addLegendItem("B", currentTab == TAB_PLAY ? "Exit" : "Back");
    }

    private void addLegendItem(String key, String label) {
        LinearLayout item = new LinearLayout(this);
        item.setOrientation(LinearLayout.HORIZONTAL);
        item.setGravity(Gravity.CENTER_VERTICAL);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.leftMargin = dp(12);
        footerLegendBox.addView(item, lp);

        TextView cap = LauncherTheme.makeKeycap(this, key);
        item.addView(cap);

        TextView tv = new TextView(this);
        tv.setText(label);
        tv.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11.5f);
        tv.setTextColor(LauncherTheme.MUTED);
        LinearLayout.LayoutParams tlp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        tlp.leftMargin = dp(5);
        item.addView(tv, tlp);
    }

    @Override
    public void onClick(View view) {
        if (view == connectButton) connect();
        else if (view == copyButton) startCopy();
        else if (view == filesButton) chooseFiles();
        else if (view == folderButton) chooseFolder();
        else if (view == playButton) startGame();
        else if (view == quickSetupButton) selectTab(TAB_FILES, true);
        else if (view == quickGraphicsButton) selectTab(TAB_GRAPHICS, true);
        else if (view == exitButton || view == systemExitButton) finishAndRemoveTask();
        else if (view == updateButton || view == playUpdateButton) installUpdate();
        else if (view == refreshDiscoveryButton) {
            discovering = false;
            LauncherTheme.updateStatusPill(discoveryPill, "Looking for PC on local network…", LauncherTheme.AMBER);
            startDiscovery();
            selectTab(TAB_FILES, true);
        }
    }

    // UI changes from worker threads.
    private void later(final TextView view, final String text) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                view.setText(text);
            }
        });
    }

    private void refreshLater() {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                refresh();
            }
        });
    }

    private void refresh() {
        boolean haveBase = baseReady();
        boolean haveTu4 = tu4Ready();
        boolean ready = haveBase && haveTu4;

        if (ready) {
            heroHeadline.setText("Forza Horizon");
            heroSubhead.setText("USA disc and Title Update 4 are ready on this device. Launch straight into Colorado, or tune Graphics and PC Wi-Fi sync above.");
        } else if (haveBase) {
            heroHeadline.setText("Title Update 4 needed");
            heroSubhead.setText("Base disc is installed, but Title Update 4 (.zip, tu00000001_00000000, or extracted folder) is required before launching.");
        } else if (haveTu4) {
            heroHeadline.setText("Base disc needed");
            heroSubhead.setText("Title Update 4 is installed, but your Forza Horizon (USA) .iso or extracted disc folder is missing.");
        } else {
            heroHeadline.setText("Set up Forza Horizon");
            heroSubhead.setText("Import your USA disc (.iso or folder) and Title Update 4 (.zip / tu00000001_00000000) directly on this device, or copy from your PC over Wi-Fi (~8.5 GB).");
        }

        LauncherTheme.updateStatusPill(pillBase,
                haveBase ? "Base Disc Ready" : "Base Disc Missing",
                haveBase ? LauncherTheme.ACCENT : LauncherTheme.AMBER);
        LauncherTheme.updateStatusPill(pillTu4,
                haveTu4 ? "TU4 Ready" : "TU4 Missing",
                haveTu4 ? LauncherTheme.ACCENT : LauncherTheme.AMBER);

        playButton.setVisibility(ready ? View.VISIBLE : View.GONE);
        playButton.setEnabled(ready && !busy);
        quickSetupButton.setVisibility(ready ? View.GONE : View.VISIBLE);
        quickSetupButton.setEnabled(!busy);
        quickGraphicsButton.setEnabled(!busy);
        exitButton.setEnabled(!busy);
        if (systemExitButton != null) systemExitButton.setEnabled(!busy);
        connectButton.setEnabled(!busy);
        if (filesButton != null) filesButton.setEnabled(!busy);
        folderButton.setEnabled(!busy);
        copyButton.setEnabled(!busy);
        updateButton.setEnabled(!busy);
        playUpdateButton.setEnabled(!busy);

        updateFileCheck(fileCheckBase, "Base disc (default.xex)", baseReady());
        updateFileCheck(fileCheckTu4Xexp, "TU4 patches (3 .xexp files)", tu4PatchesReady());
        updateFileCheck(fileCheckTu4Media, "TU4 media (media.zip)",
                new File(base, "state/title-update-v4/media.zip").isFile() && !new File(base, TU4_INCOMPLETE).exists());

        refreshSummary();
        updateFooterLegend();
    }

    private void updateFileCheck(TextView tv, String path, boolean present) {
        if (tv == null) return;
        tv.setText((present ? "[OK] " : "[--] ") + path);
        tv.setTextColor(present ? LauncherTheme.ACCENT : LauncherTheme.MUTED);
    }

    private void refreshSummary() {
        String rendererRaw = config.get("pinyon_shift_native_renderer", "native");
        String qualityRaw = config.get("pinyon_shift_native_renderer_quality", "2");
        String outW = config.get("pinyon_shift_native_target_width", "1920");
        String outH = config.get("pinyon_shift_native_target_height", "1080");
        String scale = config.get("pinyon_shift_native_render_scale_pct", "100");
        String msaa = config.get("pinyon_shift_native_renderer_msaa", "2");
        String upscaler = LauncherConfig.formatUpscaler(config.get("present_effect", "bilinear"));
        String fg = LauncherConfig.formatFrameGen(config.get("present_frame_generation", "off"));
        String fps = LauncherConfig.formatFpsCap(config.get("pinyon_shift_fh1_render_fps_limit", "60"));
        String driver = LauncherConfig.formatDriver(config.getOrDefault("android_gpu_driver", "auto"));
        String turbo = LauncherConfig.formatGpuTurboShort(
                config.get("android_gpu_turbo", LauncherConfig.isAirCooledDevice() ? "true" : "false"));

        String shortRenderer = "xenos".equalsIgnoreCase(rendererRaw) ? "Xenos" : "Native";
        String aaTag = ("100".equals(scale) && !"1".equals(msaa)) ? (msaa + "x MSAA") : (scale + "%");
        LauncherTheme.updateStatusPill(pillProfile,
                shortRenderer + " · " + outH + "p · " + aaTag,
                LauncherTheme.ACCENT);

        String shortUpscaler = upscaler.replace("Qualcomm ", "");
        String msaaPart = "1".equals(msaa) ? "" : (" · " + msaa + "x MSAA");
        String fgPart = "Off".equalsIgnoreCase(fg) ? "" : " · " + fg;
        summaryRenderer.setText(LauncherConfig.formatRenderer(rendererRaw) + " · " + LauncherConfig.formatQuality(qualityRaw));
        summaryDisplay.setText(outW + " \u00D7 " + outH + " (" + scale + "%)" + msaaPart + " · " + shortUpscaler + fgPart + " · " + fps);
        summaryDriver.setText(LauncherConfig.gpuLabel() + " · " + driver + " · " + turbo);

        int mods = config.enabledModCount();
        summaryMods.setText(mods == 0 ? "None enabled" : mods + (mods == 1 ? " mod enabled" : " mods enabled"));
        summaryStorage.setText(size(base.getUsableSpace()) + " available");

        boolean nonAdreno = !new File("/sys/class/kgsl/kgsl-3d0").exists() && !hasArguments(VERTEX_STORES_FALLBACK);
        nonAdrenoWarning.setVisibility(nonAdreno ? View.VISIBLE : View.GONE);

        String ver = installedVersionName.isEmpty() ? "" : " · v" + installedVersionName;
        footerStatusText.setText(Build.MODEL + " · " + LauncherConfig.gpuLabel() + ver);
    }

    // ---- Discovery and pairing ------------------------------------------

    private void startDiscovery() {
        discovering = true;
        new Thread(new Runnable() {
            @Override
            public void run() {
                discover();
            }
        }, "PcDiscovery").start();
    }

    private void discover() {
        byte[] request = "PINYON-SHIFT-DISCOVER 1".getBytes(StandardCharsets.US_ASCII);
        try (DatagramSocket socket = new DatagramSocket()) {
            socket.setBroadcast(true);
            socket.setSoTimeout(1500);
            long until = System.currentTimeMillis() + 60_000;
            while (discovering && System.currentTimeMillis() < until) {
                for (InetAddress target : broadcastAddresses()) {
                    try {
                        socket.send(new DatagramPacket(request, request.length, target, DISCOVERY_PORT));
                    } catch (IOException ignored) {
                    }
                }
                try {
                    byte[] buffer = new byte[256];
                    DatagramPacket reply = new DatagramPacket(buffer, buffer.length);
                    socket.receive(reply);
                    String[] parts = new String(buffer, 0, reply.getLength(), StandardCharsets.US_ASCII)
                            .trim().split(" ", 4);
                    if (parts.length >= 3 && parts[0].equals("PINYON-SHIFT-HERE")) {
                        final String address = reply.getAddress().getHostAddress() + ":" + parts[2];
                        final String name = parts.length > 3 ? parts[3] : "PC";
                        runOnUiThread(new Runnable() {
                            @Override
                            public void run() {
                                LauncherTheme.updateStatusPill(discoveryPill,
                                        "Found " + name + " at " + address, LauncherTheme.ACCENT);
                                if (addressField.getText().length() == 0) addressField.setText(address);
                                if (currentTab == TAB_FILES) codeField.requestFocus();
                            }
                        });
                        return;
                    }
                } catch (SocketTimeoutException ignored) {
                }
            }
            runOnUiThread(new Runnable() {
                @Override
                public void run() {
                    LauncherTheme.updateStatusPill(discoveryPill,
                            "PC not found automatically — enter address manually", LauncherTheme.MUTED);
                }
            });
        } catch (IOException error) {
            Log.w(TAG, "discovery failed", error);
            runOnUiThread(new Runnable() {
                @Override
                public void run() {
                    LauncherTheme.updateStatusPill(discoveryPill,
                            "Enter the PC address shown in the launcher", LauncherTheme.MUTED);
                }
            });
        }
    }

    private static List<InetAddress> broadcastAddresses() {
        List<InetAddress> result = new ArrayList<>();
        try {
            for (NetworkInterface adapter : Collections.list(NetworkInterface.getNetworkInterfaces())) {
                if (!adapter.isUp() || adapter.isLoopback()) continue;
                for (InterfaceAddress address : adapter.getInterfaceAddresses()) {
                    if (address.getBroadcast() != null) result.add(address.getBroadcast());
                }
            }
            result.add(InetAddress.getByName("255.255.255.255"));
        } catch (IOException ignored) {
        }
        return result;
    }

    private void connect() {
        String address = addressField.getText().toString().trim()
                .replaceFirst("^https?://", "").replaceAll("/.*$", "");
        String code = codeField.getText().toString().trim();
        if (address.isEmpty() || code.length() != 6) {
            progressText.setText("Enter the PC's address and the six-digit code.");
            progressText.setTextColor(LauncherTheme.AMBER);
            return;
        }
        final String host = address.contains(":") ? address : address + ":" + HTTP_PORT;
        busy = true;
        refresh();
        progressText.setText("Connecting to " + host + "…");
        progressText.setTextColor(LauncherTheme.FOG);
        new Thread(new Runnable() {
            @Override
            public void run() {
                fetchManifest(host, code);
            }
        }, "PcConnect").start();
    }

    private void fetchManifest(final String host, String code) {
        try {
            HttpURLConnection connection = open("http://" + host + "/pinyon/v1/manifest", code, 0);
            int status = connection.getResponseCode();
            if (status == 403) throw new RefusedException(readError(connection));
            if (status != 200) throw new IOException("the PC answered " + status);
            final JSONObject result = new JSONObject(readAll(connection.getInputStream()));
            discovering = false;
            runOnUiThread(new Runnable() {
                @Override
                public void run() {
                    server = host;
                    manifest = result;
                    showGroups();
                    showUpdate();
                    LauncherTheme.updateStatusPill(discoveryPill,
                            "Connected to " + result.optString("name", host), LauncherTheme.ACCENT);
                    progressText.setText("Connected to " + result.optString("name", host) + ".");
                    progressText.setTextColor(LauncherTheme.ACCENT);
                }
            });
        } catch (IOException | JSONException error) {
            runOnUiThread(new Runnable() {
                @Override
                public void run() {
                    progressText.setText("Could not connect: " + error.getMessage()
                            + ". Check that the launcher is sharing and both are on the same network.");
                    progressText.setTextColor(LauncherTheme.RED);
                }
            });
        } finally {
            busy = false;
            refreshLater();
        }
    }

    private HttpURLConnection open(String url, String code, long offset) throws IOException {
        HttpURLConnection connection = (HttpURLConnection) new URL(url).openConnection();
        connection.setConnectTimeout(8000);
        connection.setReadTimeout(30000);
        connection.setRequestProperty("X-Pinyon-Code", code);
        if (offset > 0) connection.setRequestProperty("Range", "bytes=" + offset + "-");
        return connection;
    }

    private static String readError(HttpURLConnection connection) {
        try (InputStream in = connection.getErrorStream()) {
            return in != null ? readAll(in).trim() : "refused";
        } catch (IOException error) {
            return "refused";
        }
    }

    private static String readAll(InputStream in) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        copy(in, out, null);
        return new String(out.toByteArray(), StandardCharsets.UTF_8);
    }

    private void showGroups() {
        groupsBox.removeAllViews();
        groupChecks.clear();
        groupSets.clear();
        JSONArray groups = manifest.optJSONArray("groups");
        if (groups == null) return;
        boolean ready = gameReady();
        for (int i = 0; i < groups.length(); i++) {
            JSONObject group = groups.optJSONObject(i);
            if (group == null) continue;
            final String id = group.optString("id");
            CheckBox check = new CheckBox(this);
            check.setTextColor(LauncherTheme.FOG);
            check.setTextSize(TypedValue.COMPLEX_UNIT_SP, 12.5f);
            check.setButtonTintList(ColorStateList.valueOf(LauncherTheme.ACCENT));
            String label = group.optString("label") + " (" + size(group.optLong("bytes")) + ")";
            if (id.equals("save")) {
                label += " — replaces device save after backup";
            }
            String set = group.optString("set", "");
            if (!set.isEmpty()) {
                groupSets.put(id, set);
                label += " — synced with mod set";
            }
            check.setText(label);
            boolean selected = group.optBoolean("selected");
            if (id.equals("game")) {
                check.setChecked(!ready);
                check.setEnabled(ready);
            } else {
                check.setChecked(selected);
            }
            check.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
                @Override
                public void onCheckedChanged(CompoundButton view, boolean checked) {
                    String linked = groupSets.get(id);
                    if (linked != null && !linking) {
                        linking = true;
                        for (Map.Entry<String, CheckBox> entry : groupChecks.entrySet()) {
                            if (linked.equals(groupSets.get(entry.getKey()))) entry.getValue().setChecked(checked);
                        }
                        linking = false;
                    }
                    updateSpace();
                }
            });
            groupsBox.addView(check);
            groupChecks.put(id, check);
        }
        spaceText.setVisibility(View.VISIBLE);
        copyButton.setVisibility(View.VISIBLE);
        updateSpace();
    }

    private long selectedBytes() {
        long total = 0;
        JSONArray groups = manifest.optJSONArray("groups");
        for (int i = 0; groups != null && i < groups.length(); i++) {
            JSONObject group = groups.optJSONObject(i);
            CheckBox check = groupChecks.get(group.optString("id"));
            if (check != null && check.isChecked()) total += group.optLong("bytes");
        }
        return total;
    }

    private void updateSpace() {
        spaceText.setText("Selected: " + size(selectedBytes()) + " · Free on device: "
                + size(base.getUsableSpace()));
    }

    private static String size(long bytes) {
        if (bytes >= 1L << 30) return String.format(Locale.ROOT, "%.1f GB", bytes / (double) (1L << 30));
        if (bytes >= 1L << 20) return String.format(Locale.ROOT, "%.0f MB", bytes / (double) (1L << 20));
        return String.format(Locale.ROOT, "%.0f KB", Math.max(1, bytes / 1024.0));
    }

    // ---- Copy over the network --------------------------------------

    private void startCopy() {
        if (manifest == null || server == null) return;
        final String code = codeField.getText().toString().trim();
        final List<String> chosen = new ArrayList<>();
        for (Map.Entry<String, CheckBox> entry : groupChecks.entrySet()) {
            if (entry.getValue().isChecked()) chosen.add(entry.getKey());
        }
        if (chosen.isEmpty()) return;
        busy = true;
        refresh();
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        progress.setVisibility(View.VISIBLE);
        new Thread(new Runnable() {
            @Override
            public void run() {
                try {
                    copyFromPc(code, chosen);
                    finish("Done. Return to Play to launch.", true);
                } catch (IOException | JSONException error) {
                    Log.e(TAG, "copy failed", error);
                    finish("Copy stopped: " + error.getMessage()
                            + ". Press Copy again to resume where it stopped.", false);
                }
            }
        }, "PcCopy").start();
    }

    private void finish(final String message, final boolean success) {
        busy = false;
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
                if (success) progress.setProgress(progress.getMax());
                progressText.setText(message);
                progressText.setTextColor(success ? LauncherTheme.ACCENT : LauncherTheme.RED);
                refresh();
            }
        });
    }

    private void copyFromPc(String code, List<String> chosen) throws IOException, JSONException {
        List<JSONObject> files = new ArrayList<>();
        long total = 0;
        long needed = 0;
        JSONArray groups = manifest.getJSONArray("groups");
        boolean game = chosen.contains("game");
        boolean titleUpdate = chosen.contains("title_update_v4");
        Set<String> mods = new HashSet<>();
        Set<String> mirrored = new HashSet<>();
        JSONObject index = readModIndex();
        for (int i = 0; i < groups.length(); i++) {
            JSONObject group = groups.getJSONObject(i);
            if (!chosen.contains(group.getString("id"))) continue;
            boolean mirror = group.optBoolean("mirror");
            JSONArray names = group.optJSONArray("mods");
            for (int j = 0; names != null && j < names.length(); j++) {
                String name = names.getString(j);
                destination("state/mods/" + name + "/mod.toml");
                mods.add(name);
            }
            JSONArray list = group.getJSONArray("files");
            for (int j = 0; j < list.length(); j++) {
                JSONObject file = list.getJSONObject(j);
                File target = destination(file.getString("path"));
                long size = file.getLong("size");
                total += size;
                if (mirror) mirrored.add(file.getString("path"));
                if (!upToDate(file, target, mirror, index)) needed += size;
                files.add(file);
            }
        }
        if (needed > base.getUsableSpace() - (256L << 20)) {
            throw new IOException("not enough free space: " + size(needed) + " needed, "
                    + size(base.getUsableSpace()) + " free");
        }
        if (chosen.contains("save")) backUpSave();
        File incomplete = new File(base, INCOMPLETE);
        if (game) {
            incomplete.getParentFile().mkdirs();
            new FileOutputStream(incomplete).close();
        }
        if (!mods.isEmpty()) beginModSet(mods, mirrored);
        long[] done = {0};
        long started = System.currentTimeMillis();
        int sinceIndexWrite = 0;
        for (int i = 0; i < files.size(); i++) {
            JSONObject file = files.get(i);
            String path = file.getString("path");
            long size = file.getLong("size");
            File target = destination(path);
            boolean mirror = mirrored.contains(path);
            if (!upToDate(file, target, mirror, index)) {
                fetch(code, "/pinyon/v1/file/" + file.getInt("index"), target, size, done, total, i + 1,
                        files.size(), started);
                if (mirror) {
                    index.put(path, file.optLong("modified") + ":" + size);
                    if (++sinceIndexWrite >= 64) {
                        writeModIndex(index);
                        sinceIndexWrite = 0;
                    }
                }
            } else {
                done[0] += size;
            }
        }
        if (game) incomplete.delete();
        if (!mods.isEmpty()) {
            writeModIndex(index);
            finishModSet();
        }
        if (titleUpdate) {
            JSONObject extras = manifest.optJSONObject("extras");
            setClubArguments(extras != null && extras.optBoolean("club"));
        }
    }

    private static boolean upToDate(JSONObject file, File target, boolean mirror, JSONObject index)
            throws JSONException {
        long size = file.getLong("size");
        if (target.length() != size) return false;
        if (!mirror) return true;
        return target.isFile()
                && (file.optLong("modified") + ":" + size).equals(index.optString(file.getString("path")));
    }

    // ---- The PC's mods ------------------------------------------------

    private JSONObject readModIndex() {
        File file = new File(base, MODS_INDEX);
        if (!file.isFile()) return new JSONObject();
        try (InputStream in = new FileInputStream(file)) {
            return new JSONObject(readAll(in));
        } catch (IOException | JSONException error) {
            return new JSONObject();
        }
    }

    private void writeModIndex(JSONObject index) throws IOException {
        writeAtomically(new File(base, MODS_INDEX), index.toString());
    }

    private static void writeAtomically(File file, String text) throws IOException {
        file.getParentFile().mkdirs();
        File temp = new File(file.getPath() + ".tmp");
        try (OutputStream out = new FileOutputStream(temp)) {
            out.write(text.getBytes(StandardCharsets.UTF_8));
        }
        if (file.exists() && !file.delete()) throw new IOException("cannot replace " + file);
        if (!temp.renameTo(file)) throw new IOException("cannot write " + file);
    }

    private void beginModSet(Set<String> mods, Set<String> mirrored) throws IOException {
        File marker = new File(base, MODS_INCOMPLETE);
        File backup = null;
        if (marker.isFile()) {
            try (InputStream in = new FileInputStream(marker)) {
                String path = readAll(in).trim();
                if (!path.isEmpty()) backup = new File(path);
            }
        }
        if (backup == null) {
            String stamp = new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.ROOT).format(new Date());
            backup = new File(base, "state/backups/before-pc-mods-" + stamp);
            backup.mkdirs();
            String previous = enabledMods();
            writeAtomically(new File(backup, "enabled_mods.txt"), (previous != null ? previous : "") + "\n");
            writeAtomically(marker, backup.getAbsolutePath());
        }
        if (enabledMods() != null) setEnabledMods("");
        File root = new File(base, "state/mods");
        int moved = 0;
        for (String mod : mods) {
            moved += moveStale(new File(root, mod), "state/mods/" + mod, mirrored, new File(backup, "mods/" + mod));
        }
        if (moved > 0) later(progressText, moved + " file(s) moved to " + backup);
    }

    private static int moveStale(File directory, String path, Set<String> keep, File backup) throws IOException {
        File[] entries = directory.listFiles();
        if (entries == null) return 0;
        int moved = 0;
        for (File entry : entries) {
            String child = path + "/" + entry.getName();
            if (entry.isDirectory()) {
                moved += moveStale(entry, child, keep, new File(backup, entry.getName()));
                continue;
            }
            String listed = child.endsWith(".part") ? child.substring(0, child.length() - 5) : child;
            if (keep.contains(listed)) continue;
            File target = new File(backup, entry.getName());
            target.getParentFile().mkdirs();
            if (!entry.renameTo(target)) throw new IOException("cannot move " + entry + " to the backup");
            moved++;
        }
        return moved;
    }

    private void finishModSet() throws IOException {
        JSONObject extras = manifest.optJSONObject("extras");
        JSONArray order = extras != null ? extras.optJSONArray("mods_enabled") : null;
        List<String> enabled = new ArrayList<>();
        for (int i = 0; order != null && i < order.length(); i++) {
            String name = order.optString(i);
            if (!name.isEmpty() && new File(base, "state/mods/" + name + "/mod.toml").isFile()) enabled.add(name);
        }
        setEnabledMods(String.join(",", enabled));
        new File(base, MODS_INCOMPLETE).delete();
        later(progressText, "Mods enabled: " + (enabled.isEmpty() ? "none" : String.join(", ", enabled)));
    }

    private static final Pattern ENABLED_MODS =
            Pattern.compile("^enabled_mods[ \\t]*=[ \\t]*\"([^\"]*)\"[ \\t]*$", Pattern.MULTILINE);

    private String enabledMods() throws IOException {
        File configFile = new File(base, CONFIG_FILE);
        if (!configFile.isFile()) return null;
        try (InputStream in = new FileInputStream(configFile)) {
            Matcher match = ENABLED_MODS.matcher(readAll(in));
            return match.find() ? match.group(1) : "";
        }
    }

    private void setEnabledMods(String mods) throws IOException {
        File configFile = new File(base, CONFIG_FILE);
        File pending = new File(base, PENDING_MODS_FILE);
        if (!configFile.isFile()) {
            writeAtomically(pending, mods + "\n");
            return;
        }
        pending.delete();
        applyEnabledMods(configFile, mods);
    }

    // Also called by PinyonShiftActivity for a pending list.
    static void applyEnabledMods(File config, String mods) throws IOException {
        String text;
        try (InputStream in = new FileInputStream(config)) {
            text = readAll(in);
        }
        String line = "enabled_mods = \"" + mods + "\"";
        Matcher match = ENABLED_MODS.matcher(text);
        if (match.find()) {
            text = text.substring(0, match.start()) + line + text.substring(match.end());
        } else if (!mods.isEmpty()) {
            text = text.replaceAll("\n+$", "") + (text.isEmpty() ? "" : "\n") + line + "\n";
        } else {
            return;
        }
        writeAtomically(config, text);
    }

    // ---- App update -----------------------------------------------------

    private void showUpdate() {
        updateCard.setVisibility(View.GONE);
        updateButton.setVisibility(View.GONE);
        playUpdateBanner.setVisibility(View.GONE);
        JSONObject apk = manifest.optJSONObject("apk");
        if (apk == null) return;
        long offeredCode = apk.optLong("version_code");
        long installedCode;
        String installedVersion;
        try {
            PackageInfo info = getPackageManager().getPackageInfo(getPackageName(),
                    PackageManager.PackageInfoFlags.of(0));
            installedCode = info.getLongVersionCode();
            installedVersion = info.versionName;
        } catch (PackageManager.NameNotFoundException error) {
            return;
        }
        String installedCreated = "";
        try (InputStream in = getAssets().open("pinyon_shift_build.json")) {
            JSONObject own = new JSONObject(readAll(in));
            installedCreated = own.optString("created_utc");
        } catch (IOException | JSONException error) {
            Log.w(TAG, "no build manifest in the package", error);
        }
        String offeredCreated = apk.optString("created_utc");
        boolean newer = offeredCode > installedCode
                || (offeredCode == installedCode && !offeredCreated.isEmpty()
                    && offeredCreated.compareTo(installedCreated) > 0);
        if (!newer) return;
        JSONObject extras = manifest.optJSONObject("extras");
        boolean offeredV4 = extras != null && extras.optBoolean("title_update_v4");
        boolean deviceV4 = new File(base, "state/title-update-v4/default.xexp").isFile();
        String what = "Newer build on PC (" + apk.optString("version") + ", "
                + apk.optString("created_utc").replaceFirst("\\..*$", "").replace('T', ' ')
                + " UTC; installed " + installedVersion + "). ";
        if (deviceV4 && !offeredV4) {
            updateText.setText(what + "It is a base build, and this device plays TU4: build the v4 package on the PC to update.");
            updateCard.setVisibility(View.VISIBLE);
            return;
        }
        updateText.setText(what + (offeredV4 && !deviceV4
                ? "Includes TU4 support — copy the TU4 row too."
                : "Your save and settings stay intact."));
        updateCard.setVisibility(View.VISIBLE);
        updateButton.setVisibility(View.VISIBLE);
        playUpdateBannerText.setText("Newer APK available from PC (" + apk.optString("version") + ").");
        playUpdateBanner.setVisibility(View.VISIBLE);
    }

    private void installUpdate() {
        if (manifest == null || server == null) return;
        if (!getPackageManager().canRequestPackageInstalls()) {
            try {
                startActivity(new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
                        Uri.parse("package:" + getPackageName())));
            } catch (Exception error) {
                Log.w(TAG, "no install permission screen", error);
            }
            selectTab(TAB_FILES, false);
            progressText.setText("Allow Pinyon Shift to install apps, come back, and press Install Update again.");
            progressText.setTextColor(LauncherTheme.AMBER);
            return;
        }
        final JSONObject apk = manifest.optJSONObject("apk");
        if (apk == null) return;
        final String code = codeField.getText().toString().trim();
        selectTab(TAB_FILES, false);
        busy = true;
        refresh();
        progress.setVisibility(View.VISIBLE);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        new Thread(new Runnable() {
            @Override
            public void run() {
                try {
                    String build = (apk.optString("created_utc") + apk.optString("build"))
                            .replaceAll("[^0-9A-Fa-f]", "");
                    File file = new File(getCacheDir(), "pinyon-shift-update-"
                            + build.substring(0, Math.min(32, build.length())) + ".apk");
                    File[] old = getCacheDir().listFiles();
                    for (int i = 0; old != null && i < old.length; i++) {
                        String name = old[i].getName();
                        if (name.startsWith("pinyon-shift-update-") && !name.startsWith(file.getName())) {
                            old[i].delete();
                        }
                    }
                    long size = apk.optLong("bytes");
                    if (file.length() != size) {
                        fetch(code, "/pinyon/v1/apk", file, size, new long[] {0}, size, 1, 1,
                                System.currentTimeMillis());
                    }
                    commitUpdate(file);
                    finish("Confirm the system installer prompt to finish updating.", true);
                } catch (IOException error) {
                    Log.e(TAG, "update failed", error);
                    finish("Update stopped: " + error.getMessage() + ". Try Install Update again.", false);
                }
            }
        }, "AppUpdate").start();
    }

    private void commitUpdate(File file) throws IOException {
        PackageInstaller installer = getPackageManager().getPackageInstaller();
        PackageInstaller.SessionParams params =
                new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL);
        params.setAppPackageName(getPackageName());
        params.setSize(file.length());
        int id = installer.createSession(params);
        try (PackageInstaller.Session session = installer.openSession(id)) {
            try (InputStream in = new FileInputStream(file);
                 OutputStream out = session.openWrite("pinyon-shift.apk", 0, file.length())) {
                copy(in, out, null);
                session.fsync(out);
            }
            Intent status = new Intent(INSTALL_STATUS).setPackage(getPackageName());
            PendingIntent callback = PendingIntent.getBroadcast(this, id, status,
                    PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_MUTABLE);
            session.commit(callback.getIntentSender());
        } catch (IOException | RuntimeException error) {
            installer.abandonSession(id);
            throw error instanceof IOException ? (IOException) error : new IOException(error.getMessage());
        }
        file.delete();
    }

    private void installStatus(Intent status) {
        int result = status.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE);
        if (result == PackageInstaller.STATUS_PENDING_USER_ACTION) {
            Intent confirm = status.getParcelableExtra(Intent.EXTRA_INTENT, Intent.class);
            if (confirm != null) {
                try {
                    startActivity(confirm.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
                } catch (Exception error) {
                    progressText.setText("System installer did not open: " + error.getMessage());
                }
            }
            return;
        }
        if (result == PackageInstaller.STATUS_SUCCESS) {
            progressText.setText("Updated. Open Pinyon Shift again.");
            progressText.setTextColor(LauncherTheme.ACCENT);
            return;
        }
        String message = status.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE);
        progressText.setText(result == PackageInstaller.STATUS_FAILURE_ABORTED
                ? "Update cancelled."
                : "Update was not installed" + (message != null ? ": " + message : "") + ".");
        progressText.setTextColor(LauncherTheme.AMBER);
    }

    private File destination(String path) throws IOException {
        if (!(path.startsWith("game/base/") || path.startsWith("state/")) || path.contains("\\")) {
            throw new IOException("unexpected path " + path);
        }
        for (String part : path.split("/")) {
            if (part.isEmpty() || part.equals(".") || part.equals("..")) {
                throw new IOException("unexpected path " + path);
            }
        }
        File target = new File(base, path);
        if (!target.getCanonicalPath().startsWith(base.getCanonicalPath() + File.separator)) {
            throw new IOException("unexpected path " + path);
        }
        return target;
    }

    private void fetch(String code, String resource, File target, long size, final long[] done, final long total,
                       final int number, final int count, final long started) throws IOException {
        File part = new File(target.getPath() + ".part");
        target.getParentFile().mkdirs();
        final long before = done[0];
        IOException last = null;
        for (int attempt = 0; attempt < 6; attempt++) {
            if (attempt > 0) {
                try {
                    Thread.sleep(2000L * attempt);
                } catch (InterruptedException interrupted) {
                    throw new IOException("interrupted");
                }
            }
            long offset = part.length();
            if (offset > size) {
                part.delete();
                offset = 0;
            }
            try {
                HttpURLConnection connection = open("http://" + server + resource, code, offset);
                int status = connection.getResponseCode();
                if (status == 403) throw new RefusedException(readError(connection));
                if (status != 200 && status != 206) throw new IOException("the PC answered " + status);
                boolean append = status == 206;
                if (!append) offset = 0;
                final long startOffset = offset;
                try (InputStream in = connection.getInputStream();
                     OutputStream out = new FileOutputStream(part, append)) {
                    copy(in, out, new Progress() {
                        @Override
                        public void written(long bytes) {
                            done[0] = before + startOffset + bytes;
                            report(done[0], total, number, count, started);
                        }
                    });
                }
                if (part.length() != size) throw new IOException("incomplete download");
                if (target.exists() && !target.delete()) throw new IOException("cannot replace " + target);
                if (!part.renameTo(target)) throw new IOException("cannot write " + target);
                done[0] = before + size;
                return;
            } catch (RefusedException refused) {
                throw refused;
            } catch (IOException error) {
                last = error;
                Log.w(TAG, "retrying " + target, error);
            }
        }
        throw last;
    }

    private long lastReport;

    private void report(long done, long total, int number, int count, long started) {
        long now = System.currentTimeMillis();
        if (now - lastReport < 250) return;
        lastReport = now;
        double seconds = Math.max(1, (now - started) / 1000.0);
        final String line = size(done) + " of " + size(total) + " · file " + number + " of " + count
                + " · " + size((long) (done / seconds)) + "/s";
        final int value = total > 0 ? (int) (done * 1000 / total) : 0;
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                progress.setProgress(value);
                progressText.setText(line);
                progressText.setTextColor(LauncherTheme.FOG);
            }
        });
    }

    private void backUpSave() throws IOException {
        File user = new File(base, "state/user");
        File[] entries = user.listFiles();
        if (entries == null || entries.length == 0) return;
        String stamp = new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.ROOT).format(new Date());
        final File backup = new File(base, "state/backups/before-pc-save-" + stamp + "/user");
        for (File entry : entries) {
            if (entry.getName().equals("0000000000000000")) continue;
            copyTree(entry, new File(backup, entry.getName()));
        }
        later(progressText, "Device save backed up to " + backup.getParent());
    }

    private static void copyTree(File source, File target) throws IOException {
        if (source.isDirectory()) {
            target.mkdirs();
            File[] children = source.listFiles();
            if (children == null) return;
            for (File child : children) copyTree(child, new File(target, child.getName()));
            return;
        }
        target.getParentFile().mkdirs();
        try (InputStream in = new FileInputStream(source); OutputStream out = new FileOutputStream(target)) {
            copy(in, out, null);
        }
    }

    private void setClubArguments(boolean club) throws IOException {
        setArguments(new String[] {"--pinyon_shift_car_challenge_gate_probe=true",
                "--xam_report_live_signin=true"}, club);
    }

    private boolean hasArguments(String[] flags) {
        File file = new File(base, ARGUMENTS_FILE);
        if (!file.isFile()) return false;
        try (InputStream in = new FileInputStream(file)) {
            List<String> lines = new ArrayList<>();
            for (String line : readAll(in).split("\n")) lines.add(line.trim());
            for (String flag : flags) {
                if (!lines.contains(flag)) return false;
            }
            return true;
        } catch (IOException error) {
            return false;
        }
    }

    private void setArguments(String[] flags, boolean on) throws IOException {
        File file = new File(base, ARGUMENTS_FILE);
        file.getParentFile().mkdirs();
        List<String> lines = new ArrayList<>();
        if (file.isFile()) {
            try (InputStream in = new FileInputStream(file)) {
                for (String line : readAll(in).split("\n")) {
                    String trimmed = line.trim();
                    if (trimmed.isEmpty()) continue;
                    boolean flag = false;
                    for (String known : flags) flag |= trimmed.equals(known);
                    if (!flag) lines.add(trimmed);
                }
            }
        }
        if (on) Collections.addAll(lines, flags);
        try (OutputStream out = new FileOutputStream(file)) {
            out.write((String.join("\n", lines) + "\n").getBytes(StandardCharsets.UTF_8));
        }
    }

    private static final class RefusedException extends IOException {
        RefusedException(String message) {
            super(message);
        }
    }

    interface Progress {
        void written(long bytes);
    }

    private static void copy(InputStream in, OutputStream out, Progress progress) throws IOException {
        byte[] buffer = new byte[1 << 17];
        long written = 0;
        for (int read; (read = in.read(buffer)) > 0; ) {
            out.write(buffer, 0, read);
            written += read;
            if (progress != null) progress.written(written);
        }
    }

    // ---- Standalone import (ISO / TU4 ZIP / STFS / Folder) -----------

    private void chooseLosslessDll() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        try {
            startActivityForResult(intent, REQUEST_LOSSLESS_DLL);
        } catch (Exception error) {
            android.widget.Toast.makeText(this, "No file picker available on this device.",
                    android.widget.Toast.LENGTH_LONG).show();
        }
    }

    private void importLosslessDll(Uri uri) throws IOException {
        File dir = new File(base, "state/lsfg");
        if (!dir.isDirectory() && !dir.mkdirs()) {
            throw new IOException("Cannot create state/lsfg directory");
        }
        File staging = new File(dir, ".Lossless.dll.importing");
        long total = 0L;
        byte[] header = new byte[4096];
        int headerRead = 0;
        try (InputStream in = getContentResolver().openInputStream(uri);
             OutputStream out = new FileOutputStream(staging)) {
            if (in == null) throw new IOException("Cannot read selected file");
            byte[] buf = new byte[65536];
            for (int n; (n = in.read(buf)) > 0; ) {
                if (headerRead < header.length) {
                    int take = Math.min(n, header.length - headerRead);
                    System.arraycopy(buf, 0, header, headerRead, take);
                    headerRead += take;
                }
                out.write(buf, 0, n);
                total += n;
            }
        } catch (IOException e) {
            staging.delete();
            throw e;
        }
        boolean validPe = total >= 65536L && headerRead >= 64 && header[0] == 'M' && header[1] == 'Z';
        if (validPe) {
            int peOff = (header[0x3C] & 0xFF) | ((header[0x3D] & 0xFF) << 8)
                    | ((header[0x3E] & 0xFF) << 16) | ((header[0x3F] & 0xFF) << 24);
            validPe = peOff >= 0x40 && peOff + 4 <= headerRead
                    && header[peOff] == 'P' && header[peOff + 1] == 'E'
                    && header[peOff + 2] == 0 && header[peOff + 3] == 0;
        }
        if (!validPe) {
            staging.delete();
            throw new IOException("Selected file is not a valid Windows Lossless.dll");
        }
        File target = new File(dir, "Lossless.dll");
        if (target.exists() && !target.delete()) {
            staging.delete();
            throw new IOException("Cannot replace existing Lossless.dll");
        }
        if (!staging.renameTo(target)) {
            staging.delete();
            throw new IOException("Cannot finalize Lossless.dll import");
        }
        if (config.exists()) {
            config.set("present_lsfg_dll", LauncherConfig.quote(target.getAbsolutePath()));
        }
    }

    private void chooseFiles() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType("*/*");
        intent.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
        try {
            startActivityForResult(intent, REQUEST_FILES);
        } catch (Exception error) {
            progressText.setText("This device has no file picker.");
            progressText.setTextColor(LauncherTheme.AMBER);
        }
    }

    private void chooseFolder() {
        Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
        try {
            startActivityForResult(intent, REQUEST_FOLDER);
        } catch (Exception error) {
            progressText.setText("This device has no folder picker.");
            progressText.setTextColor(LauncherTheme.AMBER);
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (resultCode != RESULT_OK || data == null) return;

        if (requestCode == REQUEST_LOSSLESS_DLL && data.getData() != null) {
            final Uri dllUri = data.getData();
            new Thread(new Runnable() {
                @Override
                public void run() {
                    String msg;
                    try {
                        importLosslessDll(dllUri);
                        msg = "Lossless.dll imported — LS1 upscaler and LSFG frame generation are ready.";
                    } catch (IOException error) {
                        Log.e(TAG, "Lossless.dll import failed", error);
                        msg = "Lossless.dll import failed: " + error.getMessage();
                    }
                    final String toastMsg = msg;
                    runOnUiThread(new Runnable() {
                        @Override
                        public void run() {
                            if (settingsView != null) settingsView.reload();
                            refreshSummary();
                            android.widget.Toast.makeText(SetupActivity.this, toastMsg,
                                    android.widget.Toast.LENGTH_LONG).show();
                        }
                    });
                }
            }, "LosslessDllImport").start();
            return;
        }

        if (requestCode == REQUEST_FILES) {
            final List<Uri> uris = new ArrayList<>();
            ClipData clip = data.getClipData();
            if (clip != null && clip.getItemCount() > 0) {
                for (int i = 0; i < clip.getItemCount(); i++) {
                    Uri u = clip.getItemAt(i).getUri();
                    if (u != null) uris.add(u);
                }
            } else if (data.getData() != null) {
                uris.add(data.getData());
            }
            if (uris.isEmpty()) return;
            beginStandaloneImport("FileImport", new Runnable() {
                @Override
                public void run() {
                    try {
                        importSelectedFiles(uris);
                        String doneMsg = gameReady()
                                ? "Import complete. Return to Play to launch."
                                : (baseReady()
                                        ? "Base disc imported. Now import Title Update 4 (.zip or tu00000001_00000000)."
                                        : "Title Update 4 imported. Now import your Forza Horizon (USA) .iso or disc folder.");
                        finish(doneMsg, true);
                    } catch (IOException error) {
                        Log.e(TAG, "file import failed", error);
                        finish("Import stopped: " + error.getMessage(), false);
                    }
                }
            });
            return;
        }

        if (requestCode == REQUEST_FOLDER && data.getData() != null) {
            final Uri tree = data.getData();
            beginStandaloneImport("FolderImport", new Runnable() {
                @Override
                public void run() {
                    try {
                        importFolder(tree);
                        String doneMsg = gameReady()
                                ? "Import complete. Return to Play to launch."
                                : (baseReady()
                                        ? "Base disc imported. Now import Title Update 4 (.zip or tu00000001_00000000)."
                                        : "Title Update 4 imported. Now import your Forza Horizon (USA) .iso or disc folder.");
                        finish(doneMsg, true);
                    } catch (IOException error) {
                        Log.e(TAG, "folder import failed", error);
                        finish("Import stopped: " + error.getMessage() + ". Choose again to continue.",
                                false);
                    }
                }
            });
        }
    }

    private void beginStandaloneImport(String threadName, Runnable task) {
        busy = true;
        lastReport = 0;
        refresh();
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        progress.setVisibility(View.VISIBLE);
        progress.setProgress(0);
        new Thread(task, threadName).start();
    }

    private GameArchiveImporter.ProgressListener archiveProgressListener() {
        final long started = System.currentTimeMillis();
        return new GameArchiveImporter.ProgressListener() {
            @Override
            public void onStatus(final String message) {
                lastReport = 0;
                runOnUiThread(new Runnable() {
                    @Override
                    public void run() {
                        progressText.setText(message);
                        progressText.setTextColor(LauncherTheme.FOG);
                    }
                });
            }

            @Override
            public void onProgress(long doneBytes, long totalBytes, int fileNumber, int fileCount) {
                report(doneBytes, totalBytes, fileNumber, fileCount, started);
            }
        };
    }

    private void importSelectedFiles(List<Uri> uris) throws IOException {
        for (Uri uri : uris) {
            String name = queryDisplayName(uri);
            String lower = name.toLowerCase(Locale.ROOT);
            byte[] magic = readMagic4(uri);

            if (GameArchiveImporter.isZipMagic(magic) || lower.endsWith(".zip")) {
                importTitleUpdateZipUri(uri);
                continue;
            }
            if (GameArchiveImporter.isStfsMagic(magic)
                    || lower.equals(GameArchiveImporter.TU4_PACKAGE_NAME)) {
                importTitleUpdateStfsUri(uri);
                continue;
            }
            if (lower.endsWith(".iso") || isIsoUri(uri)) {
                importIsoUri(uri);
                continue;
            }
            throw new IOException("Unsupported file \"" + name
                    + "\". Choose an Xbox 360 .iso, a Title Update 4 .zip, or "
                    + GameArchiveImporter.TU4_PACKAGE_NAME + ".");
        }
    }

    private void importIsoUri(Uri uri) throws IOException {
        try (ParcelFileDescriptor pfd = getContentResolver().openFileDescriptor(uri, "r")) {
            if (pfd == null) {
                throw new IOException("cannot open ISO file (store it on local or SD storage)");
            }
            try (FileInputStream fis = new FileInputStream(pfd.getFileDescriptor());
                 FileChannel channel = fis.getChannel()) {
                GameArchiveImporter.extractIso(
                        channel,
                        new File(base, "game/base"),
                        new File(base, INCOMPLETE),
                        archiveProgressListener());
            }
        }
    }

    private void importTitleUpdateZipUri(Uri uri) throws IOException {
        try (InputStream in = getContentResolver().openInputStream(uri)) {
            if (in == null) throw new IOException("cannot open Title Update 4 ZIP");
            GameArchiveImporter.importTitleUpdateZip(
                    in,
                    new File(base, "state/title-update-v4"),
                    new File(base, "state/cache/import"),
                    new File(base, TU4_INCOMPLETE),
                    archiveProgressListener());
        }
    }

    private void importTitleUpdateStfsUri(Uri uri) throws IOException {
        try (InputStream in = getContentResolver().openInputStream(uri)) {
            if (in == null) throw new IOException("cannot open Title Update 4 package");
            GameArchiveImporter.importTitleUpdateStfsStream(
                    in,
                    new File(base, "state/title-update-v4"),
                    new File(base, "state/cache/import"),
                    new File(base, TU4_INCOMPLETE),
                    archiveProgressListener());
        }
    }

    private boolean isIsoUri(Uri uri) {
        try (ParcelFileDescriptor pfd = getContentResolver().openFileDescriptor(uri, "r")) {
            if (pfd == null) return false;
            try (FileInputStream fis = new FileInputStream(pfd.getFileDescriptor());
                 FileChannel channel = fis.getChannel()) {
                return GameArchiveImporter.isXdvdfsIso(channel);
            }
        } catch (IOException error) {
            return false;
        }
    }

    private boolean isTitleUpdateZipUri(Uri uri) {
        try (InputStream in = getContentResolver().openInputStream(uri)) {
            return in != null && GameArchiveImporter.zipLooksLikeTitleUpdate(in);
        } catch (IOException error) {
            return false;
        }
    }

    private byte[] readMagic4(Uri uri) {
        byte[] buf = new byte[4];
        try (InputStream in = getContentResolver().openInputStream(uri)) {
            if (in == null) return null;
            int offset = 0;
            while (offset < 4) {
                int r = in.read(buf, offset, 4 - offset);
                if (r <= 0) return null;
                offset += r;
            }
            return buf;
        } catch (IOException error) {
            return null;
        }
    }

    private String queryDisplayName(Uri uri) {
        try (Cursor cursor = getContentResolver().query(
                uri, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (cursor != null && cursor.moveToFirst()) {
                String name = cursor.getString(0);
                if (name != null && !name.isEmpty()) return name;
            }
        } catch (Exception ignored) {
        }
        String last = uri.getLastPathSegment();
        return last != null ? last : "selected file";
    }

    private static final class Entry {
        final Uri uri;
        final String path;
        final long size;

        Entry(Uri uri, String path, long size) {
            this.uri = uri;
            this.path = path;
            this.size = size;
        }
    }

    private static String findPrefixForFile(List<Entry> files, String fileName) {
        for (Entry entry : files) {
            if (entry.path.equalsIgnoreCase(fileName)) return "";
        }
        for (Entry entry : files) {
            int slash = entry.path.lastIndexOf('/');
            if (slash >= 0 && entry.path.substring(slash + 1).equalsIgnoreCase(fileName)) {
                return entry.path.substring(0, slash + 1);
            }
        }
        return null;
    }

    private static String entryBaseName(String path) {
        int slash = path.lastIndexOf('/');
        return slash >= 0 ? path.substring(slash + 1) : path;
    }

    private void importFolder(Uri tree) throws IOException {
        later(progressText, "Scanning folder for disc and Title Update 4…");
        String root = DocumentsContract.getTreeDocumentId(tree);
        List<Entry> files = new ArrayList<>();
        list(tree, root, "", files);

        String basePrefix = findPrefixForFile(files, "default.xex");
        String tu4Prefix = findPrefixForFile(files, "default.xexp");

        Entry isoEntry = null;
        if (basePrefix == null) {
            for (Entry entry : files) {
                if (entry.path.toLowerCase(Locale.ROOT).endsWith(".iso") && isIsoUri(entry.uri)) {
                    isoEntry = entry;
                    break;
                }
            }
        }

        Entry tu4StfsEntry = null;
        Entry tu4ZipEntry = null;
        if (tu4Prefix == null) {
            for (Entry entry : files) {
                String name = entryBaseName(entry.path);
                if (name.equalsIgnoreCase(GameArchiveImporter.TU4_PACKAGE_NAME)
                        && entry.size == GameArchiveImporter.TU4_PACKAGE_SIZE) {
                    tu4StfsEntry = entry;
                    break;
                }
            }
            if (tu4StfsEntry == null) {
                for (Entry entry : files) {
                    if (entry.path.toLowerCase(Locale.ROOT).endsWith(".zip")
                            && isTitleUpdateZipUri(entry.uri)) {
                        tu4ZipEntry = entry;
                        break;
                    }
                }
            }
        }

        boolean foundAnyBase = (basePrefix != null) || (isoEntry != null);
        boolean foundAnyTu4 = (tu4Prefix != null) || (tu4StfsEntry != null) || (tu4ZipEntry != null);
        if (!foundAnyBase && !foundAnyTu4) {
            throw new IOException(
                    "that folder holds no Forza Horizon .iso, extracted disc (default.xex), "
                            + "or Title Update 4 (.zip / " + GameArchiveImporter.TU4_PACKAGE_NAME
                            + " / default.xexp)");
        }

        if (basePrefix != null || tu4Prefix != null) {
            importExtractedEntries(files, basePrefix, tu4Prefix);
        }
        if (isoEntry != null) {
            importIsoUri(isoEntry.uri);
        }
        if (tu4StfsEntry != null) {
            importTitleUpdateStfsUri(tu4StfsEntry.uri);
        } else if (tu4ZipEntry != null) {
            importTitleUpdateZipUri(tu4ZipEntry.uri);
        }
    }

    private void importExtractedEntries(List<Entry> files, String basePrefix, String tu4Prefix)
            throws IOException {
        List<Entry> planned = new ArrayList<>();
        List<String> targets = new ArrayList<>();
        long total = 0;
        for (Entry entry : files) {
            if (basePrefix != null && entry.path.startsWith(basePrefix)) {
                String rel = entry.path.substring(basePrefix.length());
                if (!rel.isEmpty() && (tu4Prefix == null || !entry.path.startsWith(tu4Prefix)
                        || tu4Prefix.length() < basePrefix.length())) {
                    planned.add(entry);
                    targets.add("game/base/" + rel);
                    total += entry.size;
                    continue;
                }
            }
            if (tu4Prefix != null && entry.path.startsWith(tu4Prefix)) {
                String rel = entry.path.substring(tu4Prefix.length());
                if (!rel.isEmpty()) {
                    planned.add(entry);
                    targets.add("state/title-update-v4/" + rel);
                    total += entry.size;
                }
            }
        }
        if (total > base.getUsableSpace() - (256L << 20)) {
            throw new IOException("not enough free space: " + size(total) + " needed");
        }
        File incomplete = new File(base, INCOMPLETE);
        File tu4Incomplete = new File(base, TU4_INCOMPLETE);
        if (basePrefix != null) {
            incomplete.getParentFile().mkdirs();
            new FileOutputStream(incomplete).close();
        }
        if (tu4Prefix != null) {
            tu4Incomplete.getParentFile().mkdirs();
            new FileOutputStream(tu4Incomplete).close();
        }
        long done = 0;
        final long started = System.currentTimeMillis();
        final int count = planned.size();
        for (int i = 0; i < planned.size(); i++) {
            Entry entry = planned.get(i);
            File target = destination(targets.get(i));
            if (target.length() != entry.size) {
                File part = new File(target.getPath() + ".part");
                target.getParentFile().mkdirs();
                final long before = done;
                final int number = i + 1;
                final long sum = total;
                try (InputStream in = getContentResolver().openInputStream(entry.uri);
                     OutputStream out = new FileOutputStream(part)) {
                    if (in == null) throw new IOException("cannot read " + entry.path);
                    copy(in, out, new Progress() {
                        @Override
                        public void written(long bytes) {
                            report(before + bytes, sum, number, count, started);
                        }
                    });
                }
                if (part.length() != entry.size) throw new IOException("incomplete copy of " + entry.path);
                if (target.exists() && !target.delete()) throw new IOException("cannot replace " + target);
                if (!part.renameTo(target)) throw new IOException("cannot write " + target);
            }
            done += entry.size;
        }
        if (basePrefix != null) incomplete.delete();
        if (tu4Prefix != null) tu4Incomplete.delete();
    }

    private void list(Uri tree, String document, String prefix, List<Entry> out) throws IOException {
        Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, document);
        try (Cursor cursor = getContentResolver().query(children, new String[] {
                DocumentsContract.Document.COLUMN_DOCUMENT_ID,
                DocumentsContract.Document.COLUMN_DISPLAY_NAME,
                DocumentsContract.Document.COLUMN_MIME_TYPE,
                DocumentsContract.Document.COLUMN_SIZE}, null, null, null)) {
            if (cursor == null) throw new IOException("cannot list the folder");
            while (cursor.moveToNext()) {
                String id = cursor.getString(0);
                String name = cursor.getString(1);
                if (name == null || name.isEmpty() || name.equals(".") || name.equals("..")
                        || name.contains("/")) {
                    continue;
                }
                if (DocumentsContract.Document.MIME_TYPE_DIR.equals(cursor.getString(2))) {
                    if (name.equalsIgnoreCase("$SystemUpdate")) continue;
                    list(tree, id, prefix + name + "/", out);
                } else {
                    out.add(new Entry(DocumentsContract.buildDocumentUriUsingTree(tree, id), prefix + name,
                            cursor.getLong(3)));
                }
            }
        }
    }
}
