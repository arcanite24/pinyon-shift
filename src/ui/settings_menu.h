#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <utility>
#include <memory>

#include <rex/ui/upscaler.h>
#include <rex/ui/window.h>

#include "config/host_config.h"
#include "platform/hardware_profile.h"
#include "save_backups.h"
#include "save_sync.h"
#include "ui/hostui/host_ui.h"
#include "ui/hostui/menu.h"

namespace pinyon_shift::ui {

// The in-game settings screen (NP-1.4): Display, Graphics, Audio, Controls
// and Profile pages over the host UI. Settings that apply live change their
// setting at once; the rest take effect at the next start and carry a
// RESTART badge. Every change is saved to `config` at once, with a backup
// before the first save of the session.
// What the settings screen can reach besides the settings file.
struct SettingsServices {
  // The presenter's frame generators (UP-8.2); no FRAME GENERATION row
  // without one available.
  std::function<std::vector<rex::ui::UpscalerInfo>()> frame_generators;
  // Builds the ACHIEVEMENTS page; no page without it.
  std::function<std::unique_ptr<hostui::MenuScreen>()> achievements;
  // Lists and restores save backups under PROFILE; no rows without it.
  SaveBackups* save_backups = nullptr;
  // Save sync (docs/SAVE_SYNC.md); no SAVE SYNC row without it.
  SaveSync* save_sync = nullptr;
  // <state>/mods: the MODS page lists its folders; no page when empty.
  std::filesystem::path mods_root;
  // The draw resolution scale the renderer uses (0 when unknown). With it,
  // RESOLUTION SCALE asks for a restart only when the renderer could not
  // switch.
  std::function<uint32_t()> draw_resolution_scale;
  // Where the latest frame reached the window, in pixels (after output
  // scaling and letterboxing); the display and graphics notes give it.
  std::function<std::optional<std::pair<uint32_t, uint32_t>>()> output_size;
  // The output scalers the presenter has (rex/ui/upscaler.h), temporal ones
  // with whether their runtime loaded; OUTPUT SCALING offers the available
  // ones.
  std::function<std::vector<rex::ui::UpscalerInfo>()> upscalers;
  // Connected displays, active display info, and supported Vulkan present modes.
  std::function<std::vector<rex::ui::Window::DisplayMonitorInfo>()> enumerate_displays;
  std::function<rex::ui::Window::DisplayMonitorInfo()> current_display;
  std::function<uint32_t()> supported_present_modes;
  // Hardware-aware recommended Native ForzaTech graphics defaults for the
  // active GPU (powers one-click RECOMMENDED DEFAULTS in F6 > GRAPHICS).
  std::function<platform::HardwarePreset()> recommended_preset;
  // SAVE PHOTO: the frame behind the menu as a PNG, as F8 saves it; no row
  // without it (AP-4.4).
  std::function<void()> save_photo;
  // RETURN TO LAUNCHER: flushes saves/photos/shutdown and opens the launcher
  // (Android SetupActivity in the same app task, or desktop launcher when
  // present); no row without it.
  std::function<void()> return_to_launcher;
  // QUIT GAME / EXIT APP: closes cleanly so photos, save backups and mods
  // finish first; no row without it.
  std::function<void()> quit;
};

std::unique_ptr<hostui::MenuScreen> CreateSettingsMenu(hostui::HostUi& host_ui,
                                                       config::HostConfig& config,
                                                       SettingsServices services = {});

// Unified Cheats menu (F7 / F10 or F6 > CHEATS): Player & Progression,
// Vehicle & Driving, Teleport & Travel, World & Weather, AI & Race, and
// Camera & Visuals. Applies live to the active profile with no restart.
std::unique_ptr<hostui::MenuScreen> CreateCheatsMenu(hostui::HostUi& host_ui,
                                                     config::HostConfig& config);

// Compatibility alias for CreateCheatsMenu.
std::unique_ptr<hostui::MenuScreen> CreateTrainerMenu(hostui::HostUi& host_ui,
                                                      config::HostConfig& config);

// Master volume, 0 to 100, applied to the output mix.
void ApplyMasterVolume();

}  // namespace pinyon_shift::ui
