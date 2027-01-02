package studio.deimos.pinyonshift;

import android.content.Intent;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.OpenableColumns;
import android.provider.Settings;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;
import android.graphics.Color;
import android.view.Display;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.Toast;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

import org.libsdl.app.SDLActivity;
import org.libsdl.app.SDLControllerManager;

/**
 * SDL's activity with the game's paths and arguments (AP-1.4, AP-3.3).
 *
 * The game reads its folders from the environment, as tools/pinyon.py sets
 * them on a PC: PINYON_SHIFT_GAME_ROOT holds the files extracted from the
 * player's disc and PINYON_SHIFT_STATE_ROOT the saves, settings, caches, logs
 * and mods. Both live in the app's external files folder, which needs no
 * permission and is reachable over adb and MTP, so a save copies between the
 * device and a PC as a folder. Process environment set here, before SDL
 * starts the native thread, is what the game's getenv sees.
 *
 * Tooling can override any variable with a string extra named env.NAME and
 * pass game arguments as a string-array extra named args:
 *
 *   adb shell am start -n studio.deimos.pinyonshift/.PinyonShiftActivity \
 *       --es env.PINYON_SHIFT_FH1_RENDER_TEST_SCRIPT /sdcard/.../route.fh1test \
 *       --esa args --gpu_backend=null
 */
public class PinyonShiftActivity extends SDLActivity {
    private static final String TAG = "PinyonShift";
    private static final int REQUEST_GPU_DRIVER_ZIP = 0x5053;
    private static final int REQUEST_LOSSLESS_DLL = 0x5054;
    private File driversDir;
    private File baseDir;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        File external = getExternalFilesDir(null);
        File base = external != null ? external : getFilesDir();
        setDefaultEnvironment("HOME", getFilesDir().getAbsolutePath());
        setDefaultEnvironment("PINYON_SHIFT_STATE_ROOT",
                new File(base, "state").getAbsolutePath());
        setDefaultEnvironment("PINYON_SHIFT_GAME_ROOT",
                new File(base, "game/base").getAbsolutePath());
        String nativeLibDir = getApplicationInfo().nativeLibraryDir;
        if (nativeLibDir != null && !nativeLibDir.isEmpty()) {
            setDefaultEnvironment("PINYON_SHIFT_NATIVE_LIB_DIR", nativeLibDir);
        }
        // Custom GPU drivers (Mesa Turnip) the player copied in, chosen with
        // android_gpu_driver; the runtime copies the chosen one inside.
        baseDir = base;
        driversDir = new File(base, "state/drivers");
        setDefaultEnvironment("REX_ANDROID_DRIVERS_DIR", driversDir.getAbsolutePath());
        // Drivers packaged with the game (Mesa Turnip builds known to work),
        // and the one recommended for this GPU, which android_gpu_driver
        // "auto" (the default) loads.
        installBundledDrivers();
        String adreno = adrenoModel();
        if (adreno != null) {
            setDefaultEnvironment("PINYON_SHIFT_ADRENO_MODEL", adreno);
            String recommended = recommendedDriver(adreno);
            if (recommended != null) {
                setDefaultEnvironment("REX_ANDROID_RECOMMENDED_DRIVER", recommended);
            }
        }
        ensureNpuSkelAsync(base, adreno);
        // Rally, once tools/prepare-fh1-rally.py's overlay was copied into
        // state/cache (the PC launcher verifies it before the same flag);
        // the game still checks the enabled package and the stage mapping.
        if (new File(base, "state/cache/rally_adapter/rally-stage.toml").isFile()) {
            setDefaultEnvironment("PINYON_SHIFT_RALLY_PREPARED", "1");
        }
        applyPendingMods(base);
        // The build's provenance, packaged as an asset, for logs and crash
        // reports (the game reads it beside the executable elsewhere).
        File manifest = new File(getFilesDir(), "pinyon_shift_build.json");
        try (InputStream in = getAssets().open("pinyon_shift_build.json");
             OutputStream out = new FileOutputStream(manifest)) {
            byte[] buffer = new byte[8192];
            for (int read; (read = in.read(buffer)) > 0; ) {
                out.write(buffer, 0, read);
            }
            setEnvironment("PINYON_SHIFT_BUILD_MANIFEST", manifest.getAbsolutePath());
        } catch (IOException error) {
            Log.w(TAG, "no build manifest in the package", error);
        }
        Intent intent = getIntent();
        Bundle extras = intent != null ? intent.getExtras() : null;
        if (extras != null) {
            for (String key : extras.keySet()) {
                if (key.startsWith("env.")) {
                    Object value = extras.get(key);
                    if (value != null) {
                        setEnvironment(key.substring(4), value.toString());
                    }
                }
            }
        }
        installBundledNpuModels(base, adreno);
        applyPreferredSurfaceFrameRate();
        recordDisplayEnvironment();
        super.onCreate(savedInstanceState);
        // Override SDLActivity.onCreate()'s setWindowStyle(false) so Android
        // never lays opaque status/navigation bar scrims over the 16:9 game.
        SDLActivity.setWindowStyle(true);
        if (mSurface != null && mSurface.getHolder() != null) {
            mSurface.getHolder().addCallback(new android.view.SurfaceHolder.Callback() {
                @Override
                public void surfaceCreated(android.view.SurfaceHolder holder) {
                    applyPreferredSurfaceFrameRate();
                }

                @Override
                public void surfaceChanged(android.view.SurfaceHolder holder, int format, int w, int h) {
                    applyPreferredSurfaceFrameRate();
                }

                @Override
                public void surfaceDestroyed(android.view.SurfaceHolder holder) {
                }
            });
        }
        applyImmersiveFullscreen();
        applyPreferredSurfaceFrameRate();
        getWindow().getDecorView().post(new Runnable() {
            @Override
            public void run() {
                applyImmersiveFullscreen();
                applyPreferredSurfaceFrameRate();
            }
        });
        // A race played on a controller touches nothing, and a screen that
        // times out sends the game to the background, where it pauses (a
        // scripted route stalls the same way). Only while this window shows.
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        // Scripted routes started from the PC: over the lock screen, with the
        // screen on, so a device that slept between runs does not hold the
        // game behind the lock. A launch from the home screen never asks.
        if (getIntent().getBooleanExtra("show_when_locked", false)) {
            setShowWhenLocked(true);
            setTurnScreenOn(true);
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        SDLActivity.setWindowStyle(true);
        applyImmersiveFullscreen();
        applyPreferredSurfaceFrameRate();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) {
            applyImmersiveFullscreen();
            applyPreferredSurfaceFrameRate();
            if (mSurface != null) {
                mSurface.requestFocus();
            }
        }
    }

    private float preferredDisplayRefreshHz = 0.0f;

    // Hint SurfaceFlinger AND WindowManager preferredDisplayModeId to lock
    // display refresh to an exact integer multiple of our configured frame rate
    // (preferring 120 Hz over 60 Hz on 120/165 Hz panels like RedMagic Astra so
    // VSync miss penalty is halved to 8.33 ms AND 2x MVFG runs full 60->120 fps).
    private void applyPreferredSurfaceFrameRate() {
        float targetFps = 60.0f;
        String fg = "off";
        int fgMult = 2;
        try {
            File external = getExternalFilesDir(null);
            File base = external != null ? external : getFilesDir();
            LauncherConfig cfg = new LauncherConfig(base);
            if (cfg.exists()) {
                String raw = cfg.get("pinyon_shift_fh1_render_fps_limit", "60");
                float parsed = Float.parseFloat(raw.trim());
                if (parsed >= 24.0f && parsed <= 240.0f) {
                    targetFps = parsed;
                } else if (parsed == 0.0f) {
                    targetFps = 0.0f;  // Uncapped: let SurfaceFlinger use panel max refresh.
                }
                fg = cfg.get("present_frame_generation", "off").trim().replace("\"", "");
                try {
                    fgMult = Math.max(2, Math.min(4, Integer.parseInt(
                            cfg.get("present_frame_generation_multiplier", "2").trim())));
                } catch (Exception ignoredMult) {
                }
            }
        } catch (Exception ignored) {
            // Keep default 60 fps hint.
        }
        // Launch Intent args (--pinyon_shift_fh1_render_fps_limit=...,
        // --present_frame_generation=..., --present_frame_generation_multiplier=...)
        // override LauncherConfig just as cvar parsing does in native code.
        try {
            Intent intent = getIntent();
            String[] launchArgs = intent != null ? intent.getStringArrayExtra("args") : null;
            if (launchArgs != null) {
                for (String arg : launchArgs) {
                    if (arg == null) continue;
                    if (arg.startsWith("--pinyon_shift_fh1_render_fps_limit=")) {
                        float parsed = Float.parseFloat(arg.substring(36).trim());
                        if (parsed == 0.0f || (parsed >= 24.0f && parsed <= 240.0f)) {
                            targetFps = parsed;
                        }
                    } else if (arg.startsWith("--present_frame_generation=")) {
                        fg = arg.substring(27).trim().replace("\"", "");
                    } else if (arg.startsWith("--present_frame_generation_multiplier=")) {
                        fgMult = Math.max(2, Math.min(4, Integer.parseInt(arg.substring(38).trim())));
                    }
                }
            }
        } catch (Exception ignoredArgs) {
        }
        float effectiveFps = targetFps;
        if (targetFps > 0.0f && !fg.isEmpty() && !fg.equalsIgnoreCase("off")) {
            effectiveFps = targetFps * fgMult;
        }
        float chosenRefreshHz = 0.0f;
        Display display = getDisplay();
        if (display != null && getWindow() != null) {
            Display.Mode current = display.getMode();
            chosenRefreshHz = current != null ? current.getRefreshRate() : 0.0f;
            if (current != null && effectiveFps > 0.0f) {
                Display.Mode bestMode = null;
                float bestHz = 0.0f;
                for (Display.Mode m : display.getSupportedModes()) {
                    if (m.getPhysicalWidth() != current.getPhysicalWidth()
                            || m.getPhysicalHeight() != current.getPhysicalHeight()) {
                        continue;
                    }
                    float hz = m.getRefreshRate();
                    if (hz < effectiveFps - 0.5f) {
                        continue;
                    }
                    float ratio = hz / effectiveFps;
                    float nearestInt = Math.round(ratio);
                    if (nearestInt < 1.0f || Math.abs(ratio - nearestInt) > 0.015f) {
                        continue;
                    }
                    // Prefer 120 Hz (highest exact integer multiple <= 120.5 Hz) over 60 Hz
                    // so 60 fps has 8.33 ms vsync granularity AND 2x MVFG runs full 60->120 fps.
                    if (bestMode == null) {
                        bestMode = m;
                        bestHz = hz;
                    } else {
                        boolean bestUnder120 = bestHz <= 120.5f;
                        boolean curUnder120 = hz <= 120.5f;
                        if (curUnder120 && (!bestUnder120 || hz > bestHz)) {
                            bestMode = m;
                            bestHz = hz;
                        } else if (!bestUnder120 && !curUnder120 && hz < bestHz) {
                            bestMode = m;
                            bestHz = hz;
                        }
                    }
                }
                if (bestMode != null) {
                    WindowManager.LayoutParams lp = getWindow().getAttributes();
                    if (lp.preferredDisplayModeId != bestMode.getModeId()
                            || Math.abs(lp.preferredRefreshRate - bestHz) > 0.5f) {
                        lp.preferredDisplayModeId = bestMode.getModeId();
                        lp.preferredRefreshRate = bestHz;
                        getWindow().setAttributes(lp);
                    }
                    chosenRefreshHz = bestHz;
                }
            } else if (current != null && effectiveFps == 0.0f) {
                WindowManager.LayoutParams lp = getWindow().getAttributes();
                if (lp.preferredDisplayModeId != 0) {
                    lp.preferredDisplayModeId = 0;
                    getWindow().setAttributes(lp);
                }
            }
        }
        if (chosenRefreshHz >= 24.0f) {
            preferredDisplayRefreshHz = chosenRefreshHz;
            setEnvironment("REX_ANDROID_DISPLAY_REFRESH_HZ",
                    String.format(Locale.ROOT, "%.3f", chosenRefreshHz));
        }
        if (Build.VERSION.SDK_INT < 30 || mSurface == null || mSurface.getHolder() == null) {
            return;
        }
        Surface surface = mSurface.getHolder().getSurface();
        if (surface == null || !surface.isValid()) {
            return;
        }
        try {
            // Pass chosenRefreshHz (e.g. 120 Hz when preferredDisplayModeId selected
            // 120 Hz) rather than 60 Hz so SurfaceFlinger locks the panel to 120 Hz
            // instead of overriding preferredDisplayModeId down to 60 Hz!
            float surfaceRate = (effectiveFps > 0.0f && chosenRefreshHz >= effectiveFps - 0.5f)
                    ? chosenRefreshHz
                    : effectiveFps;
            int compat = surfaceRate > 0.0f
                    ? Surface.FRAME_RATE_COMPATIBILITY_FIXED_SOURCE
                    : Surface.FRAME_RATE_COMPATIBILITY_DEFAULT;
            if (Build.VERSION.SDK_INT >= 31) {
                surface.setFrameRate(surfaceRate, compat,
                        surfaceRate > 0.0f
                                ? Surface.CHANGE_FRAME_RATE_ALWAYS
                                : Surface.CHANGE_FRAME_RATE_ONLY_IF_SEAMLESS);
            } else {
                surface.setFrameRate(surfaceRate, compat);
            }
            Log.i(TAG, "applyPreferredSurfaceFrameRate: targetFps=" + targetFps
                    + " fg=" + fg + " effectiveFps=" + effectiveFps
                    + " chosenHz=" + chosenRefreshHz + " surfaceRate=" + surfaceRate);
        } catch (Exception error) {
            Log.w(TAG, "Surface.setFrameRate(" + effectiveFps + ") failed", error);
        }
    }

    // Called from native Settings UI when FPS limit or frame generation changes
    // live so WindowManager preferredDisplayModeId and Surface.setFrameRate
    // update immediately without restarting the activity.
    public void refreshDisplayFrameRate() {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                applyPreferredSurfaceFrameRate();
            }
        });
    }

    private void applyImmersiveFullscreen() {
        if (getWindow() == null) return;
        getWindow().clearFlags(WindowManager.LayoutParams.FLAG_FORCE_NOT_FULLSCREEN);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);
        getWindow().setStatusBarColor(Color.TRANSPARENT);
        getWindow().setNavigationBarColor(Color.TRANSPARENT);
        if (Build.VERSION.SDK_INT >= 30) {
            getWindow().setDecorFitsSystemWindows(false);
            WindowManager.LayoutParams lp = getWindow().getAttributes();
            lp.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS;
            getWindow().setAttributes(lp);
            WindowInsetsController controller = getWindow().getInsetsController();
            if (controller != null) {
                controller.setSystemBarsBehavior(
                        WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
                controller.hide(WindowInsets.Type.statusBars() | WindowInsets.Type.navigationBars());
            }
        } else {
            getWindow().getDecorView().setSystemUiVisibility(
                    View.SYSTEM_UI_FLAG_FULLSCREEN
                            | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                            | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                            | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                            | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                            | View.SYSTEM_UI_FLAG_LAYOUT_STABLE);
        }
    }

    // Native logging survives ROMs which silence logcat. This is a launch
    // snapshot, not a measurement of the panel's HDR output.
    private void recordDisplayEnvironment() {
        Display display = getDisplay();
        if (display == null) return;
        Display.Mode mode = display.getMode();
        float envHz = preferredDisplayRefreshHz >= 24.0f
                ? preferredDisplayRefreshHz
                : (mode != null ? mode.getRefreshRate() : 0.0f);
        if (envHz >= 24.0f) {
            setEnvironment("REX_ANDROID_DISPLAY_REFRESH_HZ",
                    String.format(Locale.ROOT, "%.3f", envHz));
        }
        int prefModeId = getWindow() != null ? getWindow().getAttributes().preferredDisplayModeId : 0;
        setEnvironment("REX_ANDROID_DISPLAY_DIAGNOSTICS", String.format(Locale.ROOT,
                "%s / Android %s; display=%d mode=%d (pref=%d targetHz=%.2f) %dx%d@%.2f rotation=%d; "
                        + "brightness=%d brightness_mode=%d window_brightness=%.3f color_mode=%d",
                Build.MODEL, Build.VERSION.RELEASE, display.getDisplayId(), mode.getModeId(),
                prefModeId, envHz,
                mode.getPhysicalWidth(), mode.getPhysicalHeight(), mode.getRefreshRate(),
                display.getRotation(),
                Settings.System.getInt(getContentResolver(), Settings.System.SCREEN_BRIGHTNESS, -1),
                Settings.System.getInt(getContentResolver(), Settings.System.SCREEN_BRIGHTNESS_MODE, -1),
                getWindow().getAttributes().screenBrightness, getWindow().getColorMode()));
    }

    // The C++ runtime first, then the ReXGlue runtime, which holds SDL and
    // registers its Java natives when loaded, then the game (libmain.so),
    // whose SDL_main SDL calls.
    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        if ((event.getSource() & InputDevice.SOURCE_CLASS_JOYSTICK) != 0
                && event.getActionMasked() == MotionEvent.ACTION_MOVE) {
            if (SDLControllerManager.handleJoystickMotionEvent(event)) {
                return true;
            }
        }
        return super.dispatchGenericMotionEvent(event);
    }

    @Override
    protected String[] getLibraries() {
        return new String[] {"c++_shared", "rexruntime", "main"};
    }

    // The native libraries are built for ARMv8.2-A (NN-1.11): an older core
    // would crash on the first LSE atomic, possibly in a library's static
    // initializer. SDL shows a link error from here as a dialog instead.
    @Override
    public void loadLibraries() {
        if (!cpuHasFeatures("atomics", "asimdrdm")) {
            throw new UnsatisfiedLinkError("Pinyon Shift needs an ARMv8.2 CPU "
                    + "(Cortex-A55, Cortex-A75 or newer); this device's CPU is older.");
        }
        super.loadLibraries();
    }

    // Whether the kernel lists every given feature for the CPU. True when
    // /proc/cpuinfo cannot be read, so an unusual kernel does not lock out a
    // CPU that would run the game.
    private static boolean cpuHasFeatures(String... features) {
        try (BufferedReader reader = new BufferedReader(new FileReader("/proc/cpuinfo"))) {
            for (String line; (line = reader.readLine()) != null; ) {
                if (!line.startsWith("Features")) continue;
                List<String> listed = java.util.Arrays.asList(line.substring(line.indexOf(':') + 1).trim().split("\\s+"));
                for (String feature : features) {
                    if (!listed.contains(feature)) return false;
                }
                return true;
            }
        } catch (IOException ignored) {
            // Unreadable: let the libraries load.
        }
        return true;
    }

    // The save sync folder in the app's media folder on internal storage,
    // made when missing; null when there is none.
    @SuppressWarnings("deprecation")
    private File syncFolder() {
        File[] media = getExternalMediaDirs();
        if (media == null || media.length == 0 || media[0] == null) return null;
        File sync = new File(media[0], "sync");
        if (!sync.isDirectory() && !sync.mkdirs()) {
            Log.w(TAG, "Cannot create the save sync folder " + sync);
            return null;
        }
        return sync;
    }

    // The intent's args, then the lines of state/config/android-arguments.txt,
    // which the setup screen writes (1000 Club offline with title update v4).
    @Override
    protected String[] getArguments() {
        Intent intent = getIntent();
        String[] given = intent != null ? intent.getStringArrayExtra("args") : null;
        List<String> arguments = new ArrayList<>();
        // Save sync (docs/SAVE_SYNC.md): Android/media/<package>/sync, unlike
        // the files folder under Android/data, is open to a sync app with
        // all-files access (Syncthing-Fork), so pointing one at it shares the
        // save. First, so the intent's args or a --pinyon_shift_sync_folder=
        // line in the arguments file override it (an empty value turns sync
        // off); scripted routes turn it off in the game.
        File sync = syncFolder();
        if (sync != null) arguments.add("--pinyon_shift_sync_folder=" + sync.getAbsolutePath());
        arguments.add("--pinyon_shift_device_name=" + Build.MODEL);
        if (given != null) Collections.addAll(arguments, given);
        File external = getExternalFilesDir(null);
        File file = new File(external != null ? external : getFilesDir(), SetupActivity.ARGUMENTS_FILE);
        if (file.isFile()) {
            try (BufferedReader reader = new BufferedReader(new FileReader(file))) {
                for (String line; (line = reader.readLine()) != null; ) {
                    if (line.trim().startsWith("--")) arguments.add(line.trim());
                }
            } catch (IOException error) {
                Log.w(TAG, "launch arguments not read", error);
            }
        }
        return arguments.toArray(new String[0]);
    }

    // enabled_mods from a mod set the setup screen copied before the game had
    // written its settings file; the game reads the list at start.
    private static void applyPendingMods(File base) {
        File pending = new File(base, SetupActivity.PENDING_MODS_FILE);
        File config = new File(base, SetupActivity.CONFIG_FILE);
        if (!pending.isFile() || !config.isFile()) return;
        try (BufferedReader reader = new BufferedReader(new FileReader(pending))) {
            String mods = reader.readLine();
            SetupActivity.applyEnabledMods(config, mods != null ? mods.trim() : "");
            if (!pending.delete()) Log.w(TAG, "pending mods not removed");
        } catch (IOException error) {
            Log.w(TAG, "pending mods not applied", error);
        }
    }

    // The Adreno GPU's model number ("740"), from the kernel driver, or from
    // the SoC where that is not readable; null when not an Adreno.
    private static String adrenoModel() {
        try (BufferedReader reader = new BufferedReader(
                new FileReader("/sys/class/kgsl/kgsl-3d0/gpu_model"))) {
            String line = reader.readLine();
            Matcher match = line != null ? Pattern.compile("Adreno(\\d{3})").matcher(line) : null;
            if (match != null && match.find()) {
                return match.group(1);
            }
        } catch (IOException ignored) {
            // Not readable here: the SoC below.
        }
        if (Build.VERSION.SDK_INT >= 31) {
            switch (Build.SOC_MODEL) {
                case "SM8450": case "SM8475": return "730";
                case "SM8550": case "QCS8550": return "740";
                case "SM8635": return "735";
                case "SM8650": return "750";
                case "SM7475": return "725";
                case "SM7550": return "720";
                case "SM7675": return "732";
                case "SM8735": return "825";
                case "SM8750": return "830";
                case "SM8850": return "840";
                default: break;
            }
        }
        return null;
    }

    // Bundled Mesa Turnip driver recommendations:
    // - Adreno 8xx (825/830/840 / SM8750): Turnip Shift Gen8 (custom Mesa 27.0-devel
    //   a8xx with Android 16 AIMapper5/UBWC swapchain fix + fast-locking PROFILED
    //   TUNE_SMALL autotuner, ~33% faster GPU time than Turnip Gen8 V37).
    // - Adreno 7xx (730/740/750): Turnip Shift v1 (Odin 2 Portal & AYN Thor
    //   verified on Native ForzaTech with 0 GPU wedges across 28k+ frames).
    private static String recommendedDriver(String adreno) {
        if (adreno == null) return null;
        if (adreno.startsWith("8")) return "turnip-shift-gen8";
        return adreno.startsWith("7") ? "turnip-shift-v1" : null;
    }

    // Copies each driver folder under the package's assets/drivers into
    // state/drivers. Stamps state/drivers/.installed with the APK version code
    // and lastUpdateTime so subsequent launches verify installed files in <1 ms
    // without decompressing 22+ MB of bundled .so assets on the UI thread.
    private void installBundledDrivers() {
        try {
            String[] names = getAssets().list("drivers");
            if (names == null || names.length == 0) return;

            String stamp = "";
            try {
                PackageInfo pi = getPackageManager().getPackageInfo(getPackageName(), 0);
                long vcode = Build.VERSION.SDK_INT >= 28 ? pi.getLongVersionCode() : pi.versionCode;
                stamp = vcode + ":" + pi.lastUpdateTime;
            } catch (PackageManager.NameNotFoundException ignored) {
            }

            File stampFile = new File(driversDir, ".installed");
            if (!stamp.isEmpty() && stampFile.isFile()) {
                String existing = readTrimmedText(stampFile);
                if (stamp.equals(existing) && bundledDriversPresent(names)) {
                    return;
                }
            }

            for (String name : names) {
                String[] files = getAssets().list("drivers/" + name);
                if (files == null || files.length == 0) continue;
                File folder = new File(driversDir, name);
                folder.mkdirs();
                for (String file : files) {
                    File target = new File(folder, file);
                    long size;
                    try (InputStream in = getAssets().open("drivers/" + name + "/" + file)) {
                        size = 0;
                        byte[] buffer = new byte[65536];
                        for (int read; (read = in.read(buffer)) > 0; ) size += read;
                    }
                    if (target.length() == size) continue;
                    try (InputStream in = getAssets().open("drivers/" + name + "/" + file);
                         OutputStream out = new FileOutputStream(target)) {
                        copy(in, out);
                    }
                    Log.i(TAG, "bundled GPU driver " + name + ": " + file + " installed");
                }
            }
            if (!stamp.isEmpty()) {
                driversDir.mkdirs();
                try (OutputStream out = new FileOutputStream(stampFile)) {
                    out.write(stamp.getBytes("UTF-8"));
                }
            }
        } catch (IOException error) {
            Log.w(TAG, "bundled GPU drivers not installed", error);
        }
    }

    private boolean bundledDriversPresent(String[] names) throws IOException {
        for (String name : names) {
            String[] files = getAssets().list("drivers/" + name);
            if (files == null || files.length == 0) continue;
            File folder = new File(driversDir, name);
            for (String file : files) {
                File target = new File(folder, file);
                if (!target.isFile() || target.length() <= 0) return false;
            }
        }
        return true;
    }

    private static String readTrimmedText(File file) {
        try (BufferedReader reader = new BufferedReader(new FileReader(file))) {
            String line = reader.readLine();
            return line != null ? line.trim() : "";
        } catch (IOException ignored) {
            return "";
        }
    }

    private static void copy(InputStream in, OutputStream out) throws IOException {
        byte[] buffer = new byte[65536];
        for (int read; (read = in.read(buffer)) > 0; ) {
            out.write(buffer, 0, read);
        }
    }

    // SETTINGS > RETURN TO LAUNCHER: opens the unified SetupActivity launcher in
    // the same app task and ends the :game process cleanly so the next Play
    // starts with a fresh Vulkan/ReXGlue runtime and picks up any updated files.
    public void returnToLauncher() {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                Intent launcher = new Intent(PinyonShiftActivity.this, SetupActivity.class);
                launcher.setAction(SetupActivity.SETUP_ACTION);
                launcher.putExtra("setup", true);
                launcher.addFlags(Intent.FLAG_ACTIVITY_CLEAR_TOP | Intent.FLAG_ACTIVITY_SINGLE_TOP);
                startActivity(launcher);
                finish();
                getWindow().getDecorView().postDelayed(new Runnable() {
                    @Override
                    public void run() {
                        android.os.Process.killProcess(android.os.Process.myPid());
                    }
                }, 250);
            }
        });
    }

    // SETTINGS > EXIT APP: closes the game cleanly and removes the task from Recents.
    public void exitApp() {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                finishAndRemoveTask();
                getWindow().getDecorView().postDelayed(new Runnable() {
                    @Override
                    public void run() {
                        android.os.Process.killProcess(android.os.Process.myPid());
                    }
                }, 250);
            }
        });
    }

    // SETTINGS > GRAPHICS > IMPORT DRIVER (.ZIP): the system document picker,
    // then the chosen adrenotools package unpacked into state/drivers.
    // Called from the game's native thread.
    public void importGpuDriver() {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                intent.addCategory(Intent.CATEGORY_OPENABLE);
                intent.setType("*/*");
                intent.putExtra(Intent.EXTRA_MIME_TYPES, new String[] {"application/zip",
                        "application/x-zip-compressed", "application/octet-stream"});
                try {
                    startActivityForResult(intent, REQUEST_GPU_DRIVER_ZIP);
                } catch (Exception error) {
                    Log.e(TAG, "no document picker", error);
                    toast("No file picker available on this device");
                }
            }
        });
    }

    // SETTINGS > GRAPHICS > SELECT LOSSLESS.DLL: system document picker that
    // validates and copies the player's Lossless.dll into state/lsfg/Lossless.dll
    // so LS1 upscaler and LSFG frame generation become available immediately.
    public void importLosslessDll() {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                intent.addCategory(Intent.CATEGORY_OPENABLE);
                intent.setType("*/*");
                try {
                    startActivityForResult(intent, REQUEST_LOSSLESS_DLL);
                } catch (Exception error) {
                    Log.e(TAG, "no document picker for Lossless.dll", error);
                    toast("No file picker available on this device");
                }
            }
        });
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        if (requestCode == REQUEST_LOSSLESS_DLL) {
            if (resultCode != RESULT_OK || data == null || data.getData() == null) {
                return;
            }
            final Uri uri = data.getData();
            new Thread(new Runnable() {
                @Override
                public void run() {
                    String result;
                    try {
                        File installed = copyLosslessDll(uri);
                        if (baseDir != null) {
                            LauncherConfig cfg = new LauncherConfig(baseDir);
                            if (cfg.exists()) {
                                cfg.set("present_lsfg_dll",
                                        LauncherConfig.quote(installed.getAbsolutePath()));
                            }
                        }
                        result = "Lossless.dll imported — LS1 upscaler & LSFG frame generation are ready!";
                    } catch (IOException error) {
                        Log.e(TAG, "Lossless.dll import failed", error);
                        result = "Lossless.dll not imported: " + error.getMessage();
                    }
                    toast(result);
                }
            }, "LosslessDllImport").start();
            return;
        }
        if (requestCode != REQUEST_GPU_DRIVER_ZIP) {
            super.onActivityResult(requestCode, resultCode, data);
            return;
        }
        if (resultCode != RESULT_OK || data == null || data.getData() == null) {
            return;
        }
        final Uri uri = data.getData();
        new Thread(new Runnable() {
            @Override
            public void run() {
                String result;
                try {
                    result = "GPU driver " + unpackDriver(uri)
                            + " imported: choose it in SETTINGS > GRAPHICS > GPU DRIVER and restart";
                } catch (IOException error) {
                    Log.e(TAG, "GPU driver import failed", error);
                    result = "GPU driver not imported: " + error.getMessage();
                }
                toast(result);
            }
        }, "GpuDriverImport").start();
    }

    private File copyLosslessDll(Uri uri) throws IOException {
        File dir = new File(baseDir != null ? baseDir : driversDir.getParentFile().getParentFile(),
                "state/lsfg");
        if (!dir.isDirectory() && !dir.mkdirs()) {
            throw new IOException("cannot create state/lsfg");
        }
        File staging = new File(dir, ".Lossless.dll.importing");
        long total = 0L;
        byte[] header = new byte[4096];
        int headerRead = 0;
        try (InputStream in = getContentResolver().openInputStream(uri);
             OutputStream out = new FileOutputStream(staging)) {
            if (in == null) throw new IOException("cannot open selected file");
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
            throw new IOException("selected file is not a valid Windows Lossless.dll");
        }
        File target = new File(dir, "Lossless.dll");
        if (target.exists() && !target.delete()) {
            staging.delete();
            throw new IOException("cannot replace existing Lossless.dll");
        }
        if (!staging.renameTo(target)) {
            staging.delete();
            throw new IOException("cannot finalize Lossless.dll import");
        }
        return target;
    }

    // Unpacks an adrenotools driver zip (meta.json and the driver .so, the
    // files at any depth) into state/drivers/<the zip's name>.
    private String unpackDriver(Uri uri) throws IOException {
        String display = "driver";
        try (Cursor cursor = getContentResolver().query(uri,
                new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (cursor != null && cursor.moveToFirst() && !cursor.isNull(0)) {
                display = cursor.getString(0);
            }
        }
        String name = display.replaceAll("(?i)\\.zip$", "")
                .replaceAll("[^A-Za-z0-9._-]+", "-").toLowerCase(Locale.ROOT);
        if (name.isEmpty() || name.startsWith(".")) name = "driver";
        File folder = new File(driversDir, name);
        File staging = new File(driversDir, "." + name + ".importing");
        deleteTree(staging);
        staging.mkdirs();
        boolean library = false;
        try (InputStream in = getContentResolver().openInputStream(uri);
             ZipInputStream zip = new ZipInputStream(in)) {
            for (ZipEntry entry; (entry = zip.getNextEntry()) != null; ) {
                if (entry.isDirectory()) continue;
                String file = new File(entry.getName()).getName();
                if (file.isEmpty() || file.startsWith(".")) continue;
                library |= file.endsWith(".so");
                try (OutputStream out = new FileOutputStream(new File(staging, file))) {
                    copy(zip, out);
                }
            }
        }
        if (!library) {
            deleteTree(staging);
            throw new IOException("the zip holds no driver library (.so)");
        }
        deleteTree(folder);
        if (!staging.renameTo(folder)) {
            throw new IOException("cannot create " + folder);
        }
        return name;
    }

    private static void deleteTree(File file) {
        File[] children = file.listFiles();
        if (children != null) {
            for (File child : children) deleteTree(child);
        }
        file.delete();
    }

    private void toast(final String text) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                Toast.makeText(PinyonShiftActivity.this, text, Toast.LENGTH_LONG).show();
            }
        });
    }

    private static String resolveHexagonSkelName(String adrenoModel) {
        String soc = "";
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S && Build.SOC_MODEL != null) {
            soc = Build.SOC_MODEL.toUpperCase(Locale.ROOT);
        }
        String gpu = adrenoModel != null ? adrenoModel.toUpperCase(Locale.ROOT) : "";
        if (soc.contains("SM8950") || gpu.contains("850") || gpu.contains("845")) {
            return "libQnnHtpV85Skel.so";
        }
        if (soc.contains("SM8850") || gpu.contains("840")) {
            return "libQnnHtpV81Skel.so";
        }
        if (soc.contains("SM8750") || soc.contains("QCS8750") || gpu.contains("830")
                || gpu.contains("ADRENO (TM) 8")) {
            return "libQnnHtpV79Skel.so";
        }
        if (soc.contains("SM8650") || soc.contains("QCS8650") || gpu.contains("750")) {
            return "libQnnHtpV75Skel.so";
        }
        if (soc.contains("SM8550") || soc.contains("QCS8550") || soc.contains("SM8635")
                || gpu.contains("740")) {
            return "libQnnHtpV73Skel.so";
        }
        return null;
    }

    // Fetches the SoC-matched Hexagon DSP Skel binary on demand from Maven
    // Central's public Qualcomm qnn-runtime AAR into internal files/npu/runtime/
    // (real f2fs storage so FastRPC CDSP can open/map it cleanly without FUSE).
    private void ensureNpuSkelAsync(final File base, final String adrenoModel) {
        final String skelName = resolveHexagonSkelName(adrenoModel);
        if (skelName == null) return;
        final File runtimeDir = new File(getFilesDir(), "npu/runtime");
        runtimeDir.mkdirs();
        runtimeDir.setReadable(true, false);
        runtimeDir.setExecutable(true, false);
        setDefaultEnvironment("PINYON_SHIFT_NPU_RUNTIME_DIR", runtimeDir.getAbsolutePath());
        final boolean needPrepare = !skelName.contains("V79");
        final File target = new File(runtimeDir, skelName);
        final File prepareTarget = new File(runtimeDir, "libQnnHtpPrepare.so");
        final boolean haveSkel = (target.isFile() && target.length() > 0)
                || new File("/vendor/dsp/cdsp", skelName).isFile();
        final boolean havePrepare = !needPrepare
                || (prepareTarget.isFile() && prepareTarget.length() > 0);
        if (haveSkel && havePrepare) {
            if (target.isFile()) target.setReadable(true, false);
            if (prepareTarget.isFile()) prepareTarget.setReadable(true, false);
            return;
        }
        // Migrate any existing copy from external state/npu/runtime/ synchronously
        // so we avoid re-downloading when already fetched.
        if (!haveSkel) {
            final File extCopy = new File(base, "state/npu/runtime/" + skelName);
            if (extCopy.isFile() && extCopy.length() > 0) {
                File tmp = new File(runtimeDir, skelName + ".tmp");
                try (InputStream in = new java.io.FileInputStream(extCopy);
                     OutputStream out = new FileOutputStream(tmp)) {
                    copy(in, out);
                    if (tmp.length() > 0 && tmp.renameTo(target)) {
                        target.setReadable(true, false);
                        Log.i(TAG, "Staged Hexagon DSP runtime " + skelName + " on internal storage");
                        if (havePrepare) return;
                    }
                } catch (IOException error) {
                    tmp.delete();
                    Log.w(TAG, "Failed staging external Skel copy: " + error.getMessage());
                }
            }
        }
        new Thread(new Runnable() {
            @Override
            public void run() {
                final String aarUrl =
                        "https://repo1.maven.org/maven2/com/qualcomm/qti/qnn-runtime/2.53.0/qnn-runtime-2.53.0.aar";
                final String wantedSkel = "jni/arm64-v8a/" + skelName;
                final String wantedPrepare = "jni/arm64-v8a/libQnnHtpPrepare.so";
                boolean gotSkel = target.isFile() && target.length() > 0;
                boolean gotPrepare = !needPrepare
                        || (prepareTarget.isFile() && prepareTarget.length() > 0);
                try {
                    runtimeDir.mkdirs();
                    java.net.HttpURLConnection conn =
                            (java.net.HttpURLConnection) new java.net.URL(aarUrl).openConnection();
                    conn.setConnectTimeout(8000);
                    conn.setReadTimeout(30000);
                    conn.setInstanceFollowRedirects(true);
                    if (conn.getResponseCode() != 200) {
                        conn.disconnect();
                        return;
                    }
                    try (InputStream in = conn.getInputStream();
                         ZipInputStream zip = new ZipInputStream(in)) {
                        for (ZipEntry entry; (entry = zip.getNextEntry()) != null; ) {
                            File dst = null;
                            if (!gotSkel && wantedSkel.equals(entry.getName())) {
                                dst = target;
                            } else if (!gotPrepare && wantedPrepare.equals(entry.getName())) {
                                dst = prepareTarget;
                            }
                            if (dst != null) {
                                File tmp = new File(runtimeDir, dst.getName() + ".tmp");
                                try (OutputStream out = new FileOutputStream(tmp)) {
                                    copy(zip, out);
                                }
                                if (tmp.length() > 0 && tmp.renameTo(dst)) {
                                    dst.setReadable(true, false);
                                    Log.i(TAG, "Fetched Hexagon DSP runtime " + dst.getName()
                                            + " (" + dst.length() + " bytes)");
                                    if (dst == target) gotSkel = true;
                                    if (dst == prepareTarget) gotPrepare = true;
                                } else {
                                    tmp.delete();
                                }
                                if (gotSkel && gotPrepare) break;
                            }
                        }
                    } finally {
                        conn.disconnect();
                    }
                } catch (Exception error) {
                    Log.w(TAG, "Optional NPU Skel/Prepare fetch skipped: " + error.getMessage());
                }
            }
        }, "NpuRuntimeFetch").start();
    }

    // Installs bundled QNN model packs from APK assets/npu/models/ into
    // state/npu/models/: pre-compiled O:3+VTCM V79 .qnn.bin on Snapdragon 8
    // Elite (instant load) plus portable .npuw weight packs for on-device
    // compilation on all Hexagon V73/V75/V79/V81/V85 devices.
    private void installBundledNpuModels(final File base, final String adrenoModel) {
        final String skel = resolveHexagonSkelName(adrenoModel);
        if (skel == null) return;
        final boolean isV79 = skel.contains("V79");
        File stateRoot = new File(base, "state");
        String envState = Os.getenv("PINYON_SHIFT_STATE_ROOT");
        if (envState != null && !envState.isEmpty()) {
            stateRoot = new File(envState);
        }
        File modelsDir = new File(stateRoot, "npu/models");
        try {
            String[] bundled = getAssets().list("npu/models");
            if (bundled == null || bundled.length == 0) return;
            modelsDir.mkdirs();
            // Track APK lastUpdateTime so installing an updated APK (or fixing
            // any corrupt/zeroed model file on disk) always refreshes bundled
            // models, even though APK assets are DEFLATE-compressed (where
            // openFd() throws and cannot return asset length).
            String apkStamp = "";
            try {
                android.content.pm.PackageInfo pi =
                        getPackageManager().getPackageInfo(getPackageName(), 0);
                apkStamp = pi.lastUpdateTime + ":" + pi.versionName;
            } catch (Exception ignoredPkg) {
            }
            File stampFile = new File(modelsDir, ".bundled_models.stamp");
            String prevStamp = "";
            if (stampFile.isFile()) {
                try (InputStream sIn = new java.io.FileInputStream(stampFile)) {
                    byte[] sb = new byte[128];
                    int sn = sIn.read(sb);
                    if (sn > 0) prevStamp = new String(sb, 0, sn, "UTF-8").trim();
                } catch (IOException ignoredRead) {
                }
            }
            final boolean apkUpdated = apkStamp.isEmpty() || !apkStamp.equals(prevStamp);
            boolean allOk = true;
            for (String name : bundled) {
                final boolean isPortable = name.endsWith(".npuw");
                final boolean isV79Bin = name.contains("v79") && name.endsWith(".qnn.bin");
                if (!isPortable && !(isV79 && isV79Bin)) continue;
                File dst = new File(modelsDir, name);
                boolean dstHeaderOk = false;
                if (!apkUpdated && dst.isFile() && dst.length() >= 32) {
                    try (InputStream hIn = new java.io.FileInputStream(dst)) {
                        byte[] hdr = new byte[4];
                        if (hIn.read(hdr) == 4) {
                            String m = new String(hdr, "ISO-8859-1");
                            dstHeaderOk = "QNNB".equals(m) || "QNNC".equals(m)
                                    || "QSR2".equals(m) || "QFG2".equals(m);
                        }
                    } catch (IOException ignoredHdr) {
                    }
                }
                if (dstHeaderOk) {
                    continue;
                }
                File tmp = new File(modelsDir, name + ".tmp");
                try (InputStream in = getAssets().open("npu/models/" + name);
                     FileOutputStream out = new FileOutputStream(tmp)) {
                    copy(in, out);
                    out.getFD().sync();
                } catch (IOException err) {
                    tmp.delete();
                    allOk = false;
                    continue;
                }
                if (tmp.length() > 0) {
                    if (dst.exists()) dst.delete();
                    if (!tmp.renameTo(dst)) {
                        tmp.delete();
                        allOk = false;
                    }
                } else {
                    tmp.delete();
                    allOk = false;
                }
            }
            if (allOk && !apkStamp.isEmpty()) {
                try (FileOutputStream sOut = new FileOutputStream(stampFile)) {
                    sOut.write(apkStamp.getBytes("UTF-8"));
                } catch (IOException ignoredStamp) {
                }
            }
        } catch (IOException err) {
            Log.w(TAG, "No bundled NPU model assets: " + err.getMessage());
        }
    }

    private static void setDefaultEnvironment(String name, String value) {
        if (Os.getenv(name) == null) {
            setEnvironment(name, value);
        }
    }

    private static void setEnvironment(String name, String value) {
        try {
            Os.setenv(name, value, true);
        } catch (ErrnoException error) {
            Log.e(TAG, "setenv " + name + " failed", error);
        }
    }
}
