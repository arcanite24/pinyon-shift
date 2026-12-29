#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace rex::ui {
class GraphicsProvider;
}

namespace pinyon_shift::config {
class HostConfig;
}

namespace pinyon_shift::platform {

struct HardwareGpuInfo {
  std::string device_name;
  uint32_t vendor_id = 0;
  uint32_t device_id = 0;
  bool is_discrete = false;
  bool is_android = false;
  uint64_t vram_bytes = 0;
  bool has_dlss = false;
  bool has_fsr3 = false;
};

enum class HardwareTier {
  kAndroidFlagship8Elite,
  kAndroidHighEnd,
  kAndroidMidLow,
  kDesktopUltra,
  kDesktopHigh,
  kPcHandheld,
};

struct HardwarePreset {
  HardwareTier tier = HardwareTier::kDesktopHigh;
  const char* tier_id = "desktop_high";
  const char* tier_label = "DESKTOP HIGH";
  // Pairs of {cvar_name, toml_literal_value} (strings quoted with "").
  std::vector<std::pair<std::string, std::string>> settings;
};

// Returns true on Android devices with active air/fan cooling (gaming handhelds
// such as AYN Odin 2/Portal, Retroid Pocket, AYANEO Pocket, RedMagic, or any
// device exposing a readable thermal/hwmon fan cooling node). Returns false on
// passively cooled phones and non-Android platforms.
bool IsAirCooledAndroidDevice();

// Queries the active Vulkan device (or fallback defaults when non-Vulkan).
HardwareGpuInfo ProbeActiveGpu(const rex::ui::GraphicsProvider* provider);

// Classifies the probed GPU and builds its recommended Native ForzaTech preset.
HardwarePreset RecommendHardwarePreset(const HardwareGpuInfo& gpu);

// Applies recommended defaults for any setting not already specified on the
// command line or saved in the user's config (or all preset keys on a fresh
// config_created install). Returns the number of cvars updated.
size_t ApplyRecommendedDefaultsIfUnset(const HardwarePreset& preset,
                                       config::HostConfig& config,
                                       bool config_created);

// Applies the entire recommended preset immediately (live cvars + saved TOML).
void ApplyHardwarePresetNow(const HardwarePreset& preset,
                            config::HostConfig& config);

}  // namespace pinyon_shift::platform
