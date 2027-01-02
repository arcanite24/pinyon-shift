package studio.deimos.pinyonshift;

import android.os.Build;

import java.io.BufferedReader;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Lightweight TOML reader/writer for state/config/pinyon_shift.toml and
 * Android hardware/driver detection shared by the launcher's Play, Graphics,
 * and System screens.
 */
final class LauncherConfig {
    private final File baseDir;
    private final File configFile;

    LauncherConfig(File baseDir) {
        this.baseDir = baseDir;
        this.configFile = new File(baseDir, SetupActivity.CONFIG_FILE);
    }

    boolean exists() {
        return configFile.isFile();
    }

    String get(String key, String fallback) {
        String val = getRaw(key);
        return (val == null || val.isEmpty()) ? fallback : val;
    }

    String getOrDefault(String key, String fallback) {
        String val = getRaw(key);
        return val != null ? val : fallback;
    }

    private String getRaw(String key) {
        if (!configFile.isFile()) return null;
        String text = readFileText(configFile);
        if (text == null) return null;
        Pattern p = Pattern.compile("^[ \\t]*" + Pattern.quote(key) + "[ \\t]*=[ \\t]*([^#\\r\\n]+)",
                Pattern.MULTILINE);
        Matcher m = p.matcher(text);
        if (!m.find()) return null;
        String val = m.group(1).trim();
        if (val.length() >= 2 && val.startsWith("\"") && val.endsWith("\"")) {
            val = val.substring(1, val.length() - 1);
        }
        return val;
    }

    boolean set(String key, String rawLiteral) {
        if (!configFile.isFile()) return false;
        String text = readFileText(configFile);
        if (text == null) return false;
        String updated = setKeyInText(text, key, rawLiteral);
        return writeAtomically(configFile, updated);
    }

    boolean setBatch(String[][] keyLiterals) {
        if (!configFile.isFile()) return false;
        String text = readFileText(configFile);
        if (text == null) return false;
        for (String[] pair : keyLiterals) {
            text = setKeyInText(text, pair[0], pair[1]);
        }
        return writeAtomically(configFile, text);
    }

    static String quote(String s) {
        return "\"" + s.replace("\"", "").replace("\\", "") + "\"";
    }

    private static String setKeyInText(String text, String key, String rawLiteral) {
        String line = key + " = " + rawLiteral;
        Pattern p = Pattern.compile("^[ \\t]*" + Pattern.quote(key) + "[ \\t]*=[^\\r\\n]*$",
                Pattern.MULTILINE);
        Matcher m = p.matcher(text);
        if (m.find()) {
            return text.substring(0, m.start()) + line + text.substring(m.end());
        }
        String nl = text.contains("\r\n") ? "\r\n" : "\n";
        String trimmed = text.replaceAll("[\\r\\n]+$", "");
        return trimmed + (trimmed.isEmpty() ? "" : nl) + line + nl;
    }

    List<String> installedDrivers() {
        List<String> names = new ArrayList<>();
        File dir = new File(baseDir, "state/drivers");
        File[] entries = dir.listFiles();
        if (entries == null) return names;
        Arrays.sort(entries);
        for (File entry : entries) {
            if (!entry.isDirectory()) continue;
            File[] files = entry.listFiles();
            if (files == null) continue;
            for (File f : files) {
                if (f.isFile() && f.getName().endsWith(".so")) {
                    names.add(entry.getName());
                    break;
                }
            }
        }
        Collections.sort(names);
        return names;
    }

    File losslessDllFile() {
        String configured = get("present_lsfg_dll", "");
        if (!configured.isEmpty()) {
            File f = new File(configured);
            if (f.isFile() && f.length() >= 65536L) return f;
        }
        File local = new File(baseDir, "state/lsfg/Lossless.dll");
        if (local.isFile() && local.length() >= 65536L) return local;
        return null;
    }

    boolean hasLosslessDll() {
        return losslessDllFile() != null;
    }

    String losslessDllLabel() {
        File dll = losslessDllFile();
        if (dll == null) return "Not Selected (Tap to Pick)";
        return "Ready (" + dll.getName() + ")";
    }

    int enabledModCount() {
        String raw = get("enabled_mods", "");
        if (raw.isEmpty()) return 0;
        int count = 0;
        for (String part : raw.split(",")) {
            if (!part.trim().isEmpty()) count++;
        }
        return count;
    }

    static String detectAdrenoModel() {
        try (BufferedReader reader = new BufferedReader(
                new FileReader("/sys/class/kgsl/kgsl-3d0/gpu_model"))) {
            String line = reader.readLine();
            if (line != null) {
                Matcher match = Pattern.compile("Adreno(\\d{3})").matcher(line);
                if (match.find()) return match.group(1);
            }
        } catch (IOException ignored) {
            // Fall through to SoC model.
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

    static String recommendedDriver(String adreno) {
        if (adreno == null) return null;
        if (adreno.startsWith("8")) return "turnip-shift-gen8";
        return adreno.startsWith("7") ? "turnip-shift-v1" : null;
    }

    static String gpuLabel() {
        String adreno = detectAdrenoModel();
        if (adreno != null) return "Adreno " + adreno;
        return new File("/sys/class/kgsl/kgsl-3d0").exists() ? "Qualcomm Adreno" : "Non-Adreno GPU";
    }

    private static Boolean cachedAirCooled;

    static boolean isAirCooledDevice() {
        if (cachedAirCooled != null) return cachedAirCooled;
        boolean found = detectAirCooledDevice();
        cachedAirCooled = found;
        return found;
    }

    private static boolean detectAirCooledDevice() {
        for (int i = 0; i < 64; i++) {
            String type = readFirstLineLower(new File("/sys/class/thermal/cooling_device" + i + "/type"));
            if (type != null && type.contains("fan")) return true;
        }
        for (int i = 0; i < 16; i++) {
            File dir = new File("/sys/class/hwmon/hwmon" + i);
            if (new File(dir, "fan1_input").exists()) return true;
            String name = readFirstLineLower(new File(dir, "name"));
            if (name != null && name.contains("fan")) return true;
        }
        File[] leds = new File("/sys/class/leds").listFiles();
        if (leds != null) {
            for (File f : leds) {
                if (f.getName().toLowerCase(Locale.ROOT).contains("fan")) return true;
            }
        }
        String id = ((Build.MANUFACTURER != null ? Build.MANUFACTURER : "") + " "
                + (Build.BRAND != null ? Build.BRAND : "") + " "
                + (Build.MODEL != null ? Build.MODEL : "") + " "
                + (Build.DEVICE != null ? Build.DEVICE : "") + " "
                + (Build.BOARD != null ? Build.BOARD : "")).toLowerCase(Locale.ROOT);
        String[] fanDevices = new String[] {
                "ayn", "odin", "thor", "retroid", "rp4", "rp5", "pocket 4", "pocket 5",
                "pocket mini", "pocket flip", "ayaneo", "redmagic", "nx709", "nx719",
                "nx729", "nx769", "nx789", "np05j", "rg556", "rg557", "rg406", "rg cube",
                "rgcube", "razer edge", "pimax", "abxylute", "onexplayer", "duel 2", "l70081"
        };
        for (String needle : fanDevices) {
            if (id.contains(needle)) return true;
        }
        return id.contains("gpd") && (id.contains("xp") || id.contains("q9"));
    }

    private static String readFirstLineLower(File file) {
        if (!file.isFile()) return null;
        try (BufferedReader reader = new BufferedReader(new FileReader(file))) {
            String line = reader.readLine();
            return line != null ? line.toLowerCase(Locale.ROOT) : null;
        } catch (IOException ignored) {
            return null;
        }
    }

    boolean applyRecommendedHardwareDefaults() {
        String adreno = detectAdrenoModel();
        boolean isElite = adreno != null && adreno.startsWith("8");
        boolean isHigh = adreno != null && (adreno.startsWith("73") || adreno.startsWith("74") || adreno.startsWith("75"));
        String turboLit = isAirCooledDevice() ? "true" : "false";
        if (isElite) {
            return setBatch(new String[][] {
                    {"pinyon_shift_native_renderer", "\"native\""},
                    {"pinyon_shift_native_target_width", "0"},
                    {"pinyon_shift_native_target_height", "0"},
                    {"pinyon_shift_native_aspect", "\"auto\""},
                    {"pinyon_shift_native_render_scale_pct", "75"},
                    {"present_effect", "\"sgsr2\""},
                    {"present_fsr_quality_mode", "\"auto\""},
                    {"present_frame_generation", "\"off\""},
                    {"pinyon_shift_native_renderer_quality", "4"},
                    {"pinyon_shift_native_renderer_msaa", "2"},
                    {"pinyon_shift_native_anisotropy", "8"},
                    {"pinyon_shift_native_renderer_shadow_size", "2048"},
                    {"pinyon_shift_native_renderer_shadow_cascades", "2"},
                    {"pinyon_shift_native_vrs", "true"},
                    {"pinyon_shift_fh1_render_fps_limit", "60"},
                    {"android_gpu_driver", "\"auto\""},
                    {"android_gpu_turbo", turboLit}
            });
        } else if (isHigh) {
            return setBatch(new String[][] {
                    {"pinyon_shift_native_renderer", "\"native\""},
                    {"pinyon_shift_native_target_width", "1280"},
                    {"pinyon_shift_native_target_height", "720"},
                    {"pinyon_shift_native_aspect", "\"auto\""},
                    {"pinyon_shift_native_render_scale_pct", "100"},
                    {"present_effect", "\"bilinear\""},
                    {"present_fsr_quality_mode", "\"nativeaa\""},
                    {"present_frame_generation", "\"off\""},
                    {"pinyon_shift_native_renderer_quality", "4"},
                    {"pinyon_shift_native_renderer_msaa", "2"},
                    {"pinyon_shift_native_anisotropy", "8"},
                    {"pinyon_shift_native_renderer_shadow_size", "1024"},
                    {"pinyon_shift_native_renderer_shadow_cascades", "2"},
                    {"pinyon_shift_native_vrs", "true"},
                    {"pinyon_shift_fh1_render_fps_limit", "60"},
                    {"android_gpu_driver", "\"auto\""},
                    {"android_gpu_turbo", turboLit}
            });
        } else {
            return setBatch(new String[][] {
                    {"pinyon_shift_native_renderer", "\"native\""},
                    {"pinyon_shift_native_target_width", "1280"},
                    {"pinyon_shift_native_target_height", "720"},
                    {"pinyon_shift_native_aspect", "\"auto\""},
                    {"pinyon_shift_native_render_scale_pct", "85"},
                    {"present_effect", "\"sgsr2\""},
                    {"present_frame_generation", "\"off\""},
                    {"pinyon_shift_native_renderer_quality", "0"},
                    {"pinyon_shift_native_renderer_msaa", "1"},
                    {"pinyon_shift_native_anisotropy", "2"},
                    {"pinyon_shift_native_renderer_shadow_size", "1024"},
                    {"pinyon_shift_native_renderer_shadow_cascades", "2"},
                    {"pinyon_shift_native_vrs", "true"},
                    {"pinyon_shift_fh1_render_fps_limit", "60"},
                    {"android_gpu_driver", "\"auto\""},
                    {"android_gpu_turbo", turboLit}
            });
        }
    }

    static String formatRenderer(String val) {
        return "xenos".equalsIgnoreCase(val) ? "Xenos (Compat)" : "Native ForzaTech";
    }

    static String formatQuality(String val) {
        if ("0".equals(val)) return "Low";
        if ("1".equals(val)) return "Medium";
        if ("2".equals(val)) return "High";
        if ("3".equals(val)) return "Ultra";
        if ("4".equals(val)) return "Retail Pure";
        return "Medium";
    }

    static String formatUpscaler(String val) {
        if (val == null) return "Off (Native)";
        switch (val.toLowerCase(Locale.ROOT)) {
            case "sgsr2": return "Qualcomm SGSR 2";
            case "qnn_sr": return "Qualcomm NPU SR (HTP)";
            case "anf_sr": return "Adreno Neural Fusion SR";
            case "ls1": return "Lossless Scaling (LS1)";
            case "fsr3": return "FSR 3";
            case "fsr2": return "FSR 2";
            case "taa": return "Native TAA";
            case "fsr": return "FSR 1";
            case "cas": return "CAS";
            case "none": case "bilinear": return "Off (Native)";
            default: return val.toUpperCase(Locale.ROOT);
        }
    }

    static String formatFrameGen(String val) {
        if ("mvfg".equalsIgnoreCase(val)) return "MVFG (2x)";
        if ("lsfg".equalsIgnoreCase(val)) return "Lossless Scaling (LSFG)";
        if ("qnn_fg".equalsIgnoreCase(val)) return "Qualcomm NPU FG (2x)";
        if ("anf_fg".equalsIgnoreCase(val)) return "Adreno Neural Fusion FG";
        if ("fsr3".equalsIgnoreCase(val)) return "FSR 3 FG";
        return "Off";
    }

    static String formatFpsCap(String val) {
        if ("0".equals(val) || val == null || val.isEmpty()) return "Unlocked";
        return val + " FPS";
    }

    static String formatDriver(String val) {
        if (val == null || "auto".equalsIgnoreCase(val)) {
            String rec = recommendedDriver(detectAdrenoModel());
            return rec != null ? "Auto (" + rec + ")" : "Auto (System)";
        }
        if (val.isEmpty() || "system".equalsIgnoreCase(val)) return "System Driver";
        return val;
    }

    static String formatGpuTurboShort(String val) {
        boolean on = "true".equalsIgnoreCase(val);
        return on ? "GPU Turbo On" : "DVFS";
    }

    private static String readFileText(File file) {
        try (InputStream in = new FileInputStream(file)) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buf = new byte[16384];
            for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
            return new String(out.toByteArray(), StandardCharsets.UTF_8);
        } catch (IOException e) {
            return null;
        }
    }

    private static boolean writeAtomically(File file, String text) {
        try {
            File parent = file.getParentFile();
            if (parent != null) parent.mkdirs();
            File tmp = new File(file.getPath() + ".tmp");
            try (OutputStream out = new FileOutputStream(tmp)) {
                out.write(text.getBytes(StandardCharsets.UTF_8));
            }
            if (file.exists() && !file.delete()) return false;
            return tmp.renameTo(file);
        } catch (IOException e) {
            return false;
        }
    }
}
