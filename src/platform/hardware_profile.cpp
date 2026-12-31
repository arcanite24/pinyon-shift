#include "platform/hardware_profile.h"

#include <algorithm>
#include <cctype>
#include <string_view>

#if defined(__ANDROID__)
#include <filesystem>
#include <fstream>
#include <sys/system_properties.h>
#endif

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ui/graphics_provider.h>
#include <rex/ui/upscaler.h>

#include "config/host_config.h"

namespace pinyon_shift::platform {

namespace {

std::string ToLowerAscii(std::string_view s) {
  std::string out(s);
  std::transform(out.begin(), out.end(), out.begin(),
                 [](unsigned char c) { return char(std::tolower(c)); });
  return out;
}

bool ContainsAny(std::string_view hay, std::initializer_list<std::string_view> needles) {
  for (std::string_view n : needles) {
    if (hay.find(n) != std::string_view::npos) return true;
  }
  return false;
}

std::string UnquoteLiteral(std::string_view literal) {
  if (literal.size() >= 2 && literal.front() == '"' && literal.back() == '"') {
    return std::string(literal.substr(1, literal.size() - 2));
  }
  return std::string(literal);
}

HardwareTier ClassifyGpu(const HardwareGpuInfo& gpu) {
  const std::string name = ToLowerAscii(gpu.device_name);

  if (gpu.is_android) {
    // Snapdragon 8 Elite (Adreno 830 / 840 / 850)
    if (ContainsAny(name, {"adreno (tm) 8", "adreno 83", "adreno 84", "adreno 85", "a830",
                           "a840", "a850", "830", "840", "850"}) &&
        ContainsAny(name, {"adreno", "turnip", "freedreno", "qualcomm"})) {
      return HardwareTier::kAndroidFlagship8Elite;
    }
    // Snapdragon 8 Gen 2 / 8 Gen 3 / 8s Gen 3 (Adreno 730/735/740/750) or flagship Mali/Xclipse
    if (ContainsAny(name, {"adreno (tm) 74", "adreno (tm) 75", "adreno (tm) 73", "adreno 74",
                           "adreno 75", "adreno 73", "740", "750", "735", "730",
                           "immortalis-g720", "immortalis-g925", "xclipse 940", "xclipse 950"})) {
      return HardwareTier::kAndroidHighEnd;
    }
    return HardwareTier::kAndroidMidLow;
  }

  // Desktop / PC Handheld classification.
  constexpr uint64_t kGiB = 1024ull * 1024ull * 1024ull;
  if (gpu.is_discrete) {
    const bool flagship_name = ContainsAny(
        name, {"rtx 4070", "rtx 4080", "rtx 4090", "rtx 5070", "rtx 5080", "rtx 5090",
               "rx 7800", "rx 7900", "rx 9070", "rx 9080", "rx 6800", "rx 6900", "rx 6950",
               "rtx 3080", "rtx 3090"});
    if (flagship_name || gpu.vram_bytes >= 11ull * kGiB) {
      return HardwareTier::kDesktopUltra;
    }
    return HardwareTier::kDesktopHigh;
  }

  // Integrated GPU: ROG Ally / Ally X (780M/890M), Steam Deck (VanGogh), Intel Arc/Iris iGPU.
  return HardwareTier::kPcHandheld;
}

}  // namespace

bool IsAirCooledAndroidDevice() {
#if defined(__ANDROID__)
  static const bool detected = [] {
    auto read_small_lower = [](const std::string& path) -> std::string {
      std::ifstream in(path);
      if (!in) return {};
      std::string line;
      std::getline(in, line);
      return ToLowerAscii(line);
    };
    // 1. Direct sysfs active cooling / fan detection (works for built-in fans
    //    and attached active coolers whenever SELinux allows reading).
    for (int i = 0; i < 64; ++i) {
      const std::string type =
          read_small_lower("/sys/class/thermal/cooling_device" + std::to_string(i) + "/type");
      if (!type.empty() && type.find("fan") != std::string::npos) {
        return true;
      }
    }
    std::error_code ec;
    for (int i = 0; i < 16; ++i) {
      const std::string dir = "/sys/class/hwmon/hwmon" + std::to_string(i);
      if (std::filesystem::exists(dir + "/fan1_input", ec)) {
        return true;
      }
      const std::string name = read_small_lower(dir + "/name");
      if (!name.empty() && name.find("fan") != std::string::npos) {
        return true;
      }
    }
    if (std::filesystem::is_directory("/sys/class/leds", ec)) {
      for (const auto& entry : std::filesystem::directory_iterator("/sys/class/leds", ec)) {
        if (ec) break;
        const std::string name = ToLowerAscii(entry.path().filename().string());
        if (name.find("fan") != std::string::npos) {
          return true;
        }
      }
    }
    // 2. Android system properties for known active-fan gaming handhelds and
    //    fan-cooled gaming devices (SELinux may hide thermal/hwmon nodes).
    auto get_prop = [](const char* key) -> std::string {
      char buf[PROP_VALUE_MAX] = {};
      const int len = __system_property_get(key, buf);
      return len > 0 ? ToLowerAscii(std::string_view(buf, static_cast<size_t>(len))) : std::string{};
    };
    const std::string id = get_prop("ro.product.manufacturer") + " " + get_prop("ro.product.brand") +
                           " " + get_prop("ro.product.model") + " " + get_prop("ro.product.device") +
                           " " + get_prop("ro.product.board");
    if (ContainsAny(id, {"ayn", "odin", "thor", "retroid", "rp4", "rp5", "pocket 4", "pocket 5",
                         "pocket mini", "pocket flip", "ayaneo", "redmagic", "nx709", "nx719",
                         "nx729", "nx769", "nx789", "np05j", "rg556", "rg557", "rg406", "rg cube",
                         "rgcube", "razer edge", "pimax", "abxylute", "onexplayer", "duel 2",
                         "l70081"})) {
      return true;
    }
    if (id.find("gpd") != std::string::npos && ContainsAny(id, {"xp", "q9"})) {
      return true;
    }
    return false;
  }();
  return detected;
#else
  return false;
#endif
}

HardwareGpuInfo ProbeActiveGpu(const rex::ui::GraphicsProvider* provider) {
  HardwareGpuInfo info;
#if defined(__ANDROID__)
  info.is_android = true;
#endif
  info.has_dlss = rex::ui::IsUpscalerAvailable("dlss");
  info.has_fsr3 = rex::ui::IsUpscalerAvailable("fsr3");

  if (!provider) {
    return info;
  }
  const auto dev = provider->GetGpuDeviceInfo();
  info.device_name = dev.device_name;
  info.vendor_id = dev.vendor_id;
  info.device_id = dev.device_id;
  info.is_discrete = dev.is_discrete;
  info.vram_bytes = dev.vram_bytes;
  return info;
}

HardwarePreset RecommendHardwarePreset(const HardwareGpuInfo& gpu) {
  HardwarePreset p;
  p.tier = ClassifyGpu(gpu);

  switch (p.tier) {
    case HardwareTier::kAndroidFlagship8Elite:
      p.tier_id = "android_8elite";
      p.tier_label = "ANDROID FLAGSHIP (8 ELITE)";
      p.settings = {
          {"pinyon_shift_native_renderer", "\"native\""},
          {"pinyon_shift_native_target_width", "0"},
          {"pinyon_shift_native_target_height", "0"},
          {"pinyon_shift_native_aspect", "\"auto\""},
          {"present_effect", "\"sgsr2\""},
          {"present_fsr_quality_mode", "\"auto\""},
          {"pinyon_shift_native_render_scale_pct", "75"},
          {"present_fsr_sharpness_reduction", "0.5"},
          {"present_frame_generation", "\"off\""},
          {"pinyon_shift_native_renderer_quality", "3"},
          {"pinyon_shift_native_renderer_msaa", "2"},
          {"swap_post_effect", "\"none\""},
          {"pinyon_shift_native_anisotropy", "8"},
          {"pinyon_shift_native_renderer_shadow_size", "2048"},
          {"pinyon_shift_native_renderer_shadow_cascades", "2"},
          {"pinyon_shift_native_vrs", "false"},
          {"pinyon_shift_fh1_render_fps_limit", "60"},
          {"host_present_fps_limit", "0"},
          {"android_gpu_turbo", IsAirCooledAndroidDevice() ? "true" : "false"},
      };
      break;

    case HardwareTier::kAndroidHighEnd:
      p.tier_id = "android_high";
      p.tier_label = "ANDROID HIGH (8 GEN 2/3)";
      p.settings = {
          {"pinyon_shift_native_renderer", "\"native\""},
          {"pinyon_shift_native_target_width", "1920"},
          {"pinyon_shift_native_target_height", "1080"},
          {"pinyon_shift_native_aspect", "\"auto\""},
          {"present_effect", "\"bilinear\""},
          {"present_fsr_quality_mode", "\"nativeaa\""},
          {"pinyon_shift_native_render_scale_pct", "100"},
          {"present_fsr_sharpness_reduction", "0.5"},
          {"present_frame_generation", "\"off\""},
          {"pinyon_shift_native_renderer_quality", "2"},
          {"pinyon_shift_native_renderer_msaa", "2"},
          {"swap_post_effect", "\"none\""},
          {"pinyon_shift_native_anisotropy", "8"},
          {"pinyon_shift_native_renderer_shadow_size", "1024"},
          {"pinyon_shift_native_renderer_shadow_cascades", "2"},
          {"pinyon_shift_native_vrs", "true"},
          {"pinyon_shift_fh1_render_fps_limit", "60"},
          {"host_present_fps_limit", "0"},
          {"android_gpu_turbo", IsAirCooledAndroidDevice() ? "true" : "false"},
      };
      break;

    case HardwareTier::kAndroidMidLow:
      p.tier_id = "android_balanced";
      p.tier_label = "ANDROID BALANCED";
      p.settings = {
          {"pinyon_shift_native_renderer", "\"native\""},
          {"pinyon_shift_native_target_width", "1280"},
          {"pinyon_shift_native_target_height", "720"},
          {"pinyon_shift_native_aspect", "\"auto\""},
          {"present_effect", "\"sgsr2\""},
          {"present_fsr_quality_mode", "\"auto\""},
          {"pinyon_shift_native_render_scale_pct", "85"},
          {"present_fsr_sharpness_reduction", "0.5"},
          {"present_frame_generation", "\"off\""},
          {"pinyon_shift_native_renderer_quality", "0"},
          {"pinyon_shift_native_renderer_msaa", "1"},
          {"swap_post_effect", "\"none\""},
          {"pinyon_shift_native_anisotropy", "2"},
          {"pinyon_shift_native_renderer_shadow_size", "1024"},
          {"pinyon_shift_native_renderer_shadow_cascades", "2"},
          {"pinyon_shift_native_vrs", "true"},
          {"pinyon_shift_fh1_render_fps_limit", "60"},
          {"host_present_fps_limit", "0"},
          {"android_gpu_turbo", IsAirCooledAndroidDevice() ? "true" : "false"},
      };
      break;

    case HardwareTier::kDesktopUltra: {
      p.tier_id = "desktop_ultra";
      p.tier_label = "DESKTOP ULTRA";
      const char* upscaler = gpu.has_dlss ? "\"dlss\"" : (gpu.has_fsr3 ? "\"fsr3\"" : "\"taa\"");
      p.settings = {
          {"pinyon_shift_native_renderer", "\"native\""},
          {"pinyon_shift_native_target_width", "0"},
          {"pinyon_shift_native_target_height", "0"},
          {"pinyon_shift_native_aspect", "\"auto\""},
          {"present_effect", upscaler},
          {"present_fsr_quality_mode", "\"nativeaa\""},
          {"pinyon_shift_native_render_scale_pct", "100"},
          {"present_fsr_sharpness_reduction", "0.5"},
          {"present_frame_generation", "\"off\""},
          {"pinyon_shift_native_renderer_quality", "4"},
          {"pinyon_shift_native_renderer_msaa", "4"},
          {"swap_post_effect", "\"none\""},
          {"pinyon_shift_native_anisotropy", "16"},
          {"pinyon_shift_native_renderer_shadow_size", "2048"},
          {"pinyon_shift_native_renderer_shadow_cascades", "3"},
          {"pinyon_shift_native_vrs", "false"},
          {"pinyon_shift_fh1_render_fps_limit", "0"},
          {"host_present_fps_limit", "0"},
      };
      break;
    }

    case HardwareTier::kDesktopHigh: {
      p.tier_id = "desktop_high";
      p.tier_label = "DESKTOP HIGH";
      const char* upscaler = gpu.has_dlss ? "\"dlss\"" : (gpu.has_fsr3 ? "\"fsr3\"" : "\"taa\"");
      p.settings = {
          {"pinyon_shift_native_renderer", "\"native\""},
          {"pinyon_shift_native_target_width", "0"},
          {"pinyon_shift_native_target_height", "0"},
          {"pinyon_shift_native_aspect", "\"auto\""},
          {"present_effect", upscaler},
          {"present_fsr_quality_mode", "\"quality\""},
          {"pinyon_shift_native_render_scale_pct", "100"},
          {"present_fsr_sharpness_reduction", "0.5"},
          {"present_frame_generation", "\"off\""},
          {"pinyon_shift_native_renderer_quality", "2"},
          {"pinyon_shift_native_renderer_msaa", "1"},
          {"swap_post_effect", "\"none\""},
          {"pinyon_shift_native_anisotropy", "8"},
          {"pinyon_shift_native_renderer_shadow_size", "2048"},
          {"pinyon_shift_native_renderer_shadow_cascades", "3"},
          {"pinyon_shift_native_vrs", "false"},
          {"pinyon_shift_fh1_render_fps_limit", "0"},
          {"host_present_fps_limit", "0"},
      };
      break;
    }

    case HardwareTier::kPcHandheld: {
      p.tier_id = "pc_handheld";
      p.tier_label = "PC HANDHELD";
      const char* upscaler = gpu.has_fsr3 ? "\"fsr3\"" : "\"sgsr2\"";
      p.settings = {
          {"pinyon_shift_native_renderer", "\"native\""},
          {"pinyon_shift_native_target_width", "0"},
          {"pinyon_shift_native_target_height", "0"},
          {"pinyon_shift_native_aspect", "\"auto\""},
          {"present_effect", upscaler},
          {"present_fsr_quality_mode", "\"auto\""},
          {"pinyon_shift_native_render_scale_pct", "85"},
          {"present_fsr_sharpness_reduction", "0.5"},
          {"present_frame_generation", "\"off\""},
          {"pinyon_shift_native_renderer_quality", "1"},
          {"pinyon_shift_native_renderer_msaa", "1"},
          {"swap_post_effect", "\"none\""},
          {"pinyon_shift_native_anisotropy", "4"},
          {"pinyon_shift_native_renderer_shadow_size", "1024"},
          {"pinyon_shift_native_renderer_shadow_cascades", "2"},
          {"pinyon_shift_native_vrs", "true"},
          {"pinyon_shift_fh1_render_fps_limit", "0"},
          {"host_present_fps_limit", "0"},
      };
      break;
    }
  }

  return p;
}

size_t ApplyRecommendedDefaultsIfUnset(const HardwarePreset& preset,
                                       config::HostConfig& config,
                                       bool config_created) {
  config.Load();
  // Upgrading from a pre-Native config (e.g. 0.5.1) carries legacy Xenos
  // `present_effect = "bilinear"` from DefaultConfigText(). Upgrade that
  // default cleanly once when initializing Native ForzaTech settings, while
  // still preserving any explicit user-chosen upscaler.
  const bool native_uninitialized = !config.Get("pinyon_shift_native_renderer").has_value();
  size_t applied = 0;
  for (const auto& [name, literal] : preset.settings) {
    // Respect explicit CLI overrides (used by benchmarks, tests, and launch scripts).
    if (rex::cvar::GetFlagSource(name) == rex::cvar::Source::kCommandLine) {
      continue;
    }
    // On existing installs, never overwrite settings already present in pinyon_shift.toml,
    // except upgrading legacy Xenos `present_effect = "bilinear"` on first Native migration.
    const auto existing = config.Get(name);
    if (!config_created && existing.has_value()) {
      const bool upgrade_legacy_bilinear =
          native_uninitialized && name == "present_effect" &&
          ToLowerAscii(UnquoteLiteral(*existing)) == "bilinear";
      if (!upgrade_legacy_bilinear) {
        continue;
      }
    }
    const std::string unquoted = UnquoteLiteral(literal);
    rex::cvar::SetFlagByName(name, unquoted);
    config.Set(name, literal);
    ++applied;
  }
  if (applied > 0) {
    config.Save();
    REXLOG_INFO("HardwareProfile: applied {} recommended default(s) for tier '{}'", applied,
                preset.tier_id);
  }
  return applied;
}

void ApplyHardwarePresetNow(const HardwarePreset& preset, config::HostConfig& config) {
  config.Load();
  for (const auto& [name, literal] : preset.settings) {
    rex::cvar::SetFlagByName(name, UnquoteLiteral(literal));
    config.Set(name, literal);
  }
  // Reset Next-Gen granular overrides back to clean retail defaults so Recommended Defaults
  // clears any prior Custom/Next-Gen overrides cleanly in both live cvars and config.
  static constexpr std::pair<const char*, const char*> kNextGenReset[] = {
      {"pinyon_shift_native_ssao", "0"},
      {"pinyon_shift_native_weather", "0"},
      {"pinyon_shift_native_weather_preset", "1"},
      {"pinyon_shift_native_wetness_override", "-1.0"},
      {"pinyon_shift_native_atmosphere", "0"},
      {"pinyon_shift_native_cloud_shadows", "0"},
      {"pinyon_shift_native_pbr_ibl", "0"},
      {"pinyon_shift_native_foliage", "0"},
      {"pinyon_shift_native_hdr_aa", "0"},
      {"pinyon_shift_native_bloom_grading", "0"},
      {"pinyon_shift_native_headlight_shadows", "0"},
      {"pinyon_shift_native_water", "0"},
      {"pinyon_shift_native_xb1_sky_luts", "true"},
      {"pinyon_shift_native_xb1_car_pbr_vfx", "true"},
      {"pinyon_shift_native_xb1_world_textures", "true"},
      {"pinyon_shift_native_xb1_car_models", "true"},
      {"pinyon_shift_native_xb1_audio", "true"},
  };
  for (const auto& [name, literal] : kNextGenReset) {
    rex::cvar::SetFlagByName(name, literal);
    config.Set(name, literal);
  }
  config.Save();
  REXLOG_INFO("HardwareProfile: reset graphics settings to recommended tier '{}'", preset.tier_id);
}

}  // namespace pinyon_shift::platform
