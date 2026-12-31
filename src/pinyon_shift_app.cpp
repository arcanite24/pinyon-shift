#include <rex/cs_scheduler.h>
#include "pinyon_shift_app.h"
#include "auto_start.h"
#include "pinyon_shift_init.h"
#include "fh1_render_test.h"
#include "fh1_guest_address.h"
#include "audio_mix.h"
#include "guest_native/retire_code.h"
#include "native_renderer/graphics_hooks.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>
#include <toml++/toml.hpp>

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/kernel/xboxkrnl/io.h>
#include <rex/logging.h>
#include <rex/perf/counter.h>
#include <rex/runtime.h>
#include <rex/system/gpu_plugin.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xam/content_manager.h>
#include <rex/system/xthread.h>
#include <rex/thread.h>
#include <rex/input/input_system.h>
#include <rex/input/sdl/joystick_mapping.h>
#include <rex/ui/flags.h>
#include <rex/ui/keybinds.h>
#include <rex/ui/overlay/debug_overlay.h>
#include <rex/ui/presenter.h>
#if REX_HAS_VULKAN
#include <rex/ui/vulkan/provider.h>
#endif
#if defined(__ANDROID__)
#include <rex/ui/vulkan/android_gpu_driver.h>
#endif
#include <rex/ui/windowed_app_context.h>
#include <rex/ui/window.h>

#if !defined(__ANDROID__)
#include <SDL3/SDL_video.h>
#endif

#include "native_audio/forzatech_audio_bridge.h"
#include "native_renderer/forzatech_bridge/forzatech_bridge.h"
#include "native_renderer/guest_output_renderer.h"
#include "native_renderer/shader_capture.h"
#include "native_renderer/ui4_bridge/ui4_passive_hooks.h"
#include "pinyon_shift_diagnostics.h"
#include "platform/display_hdr.h"
#include "platform/graphics_probe.h"
#include "platform/hardware_profile.h"
#include "platform/host_platform.h"
#include "guest_native/loading_screen.h"
#include "pinyon_shift_runtime_hooks.h"
#include "config/default_keys.h"
#include "config/host_config.h"
#include "ui/host_style.h"
#include "ui/hostui/host_ui.h"
#include "cheats.h"
#include "hud_toggle.h"
#include "mod/mod_host.h"
#include "mod/overlay_device.h"
#include "save/car_cards.h"
#include "save_backups.h"
#include "cvar_cycle.h"
#include "achievements/achievement_progress.h"
#include "achievements/achievement_strings.h"
#include "ui/achievement_icons.h"
#include "ui/achievements_menu.h"
#include "ui/photo_export.h"
#include "ui/bug_report_capture.h"
#include "ui/cpu_profiler_overlay.h"
#include "ui/debug_hud_panel.h"
#include "ui/session_overlay.h"
#include "diagnostics/cpu_profiler.h"
#include "diagnostics/session_recorder.h"
#if !defined(__ANDROID__)
#include "ui/frame_inspector.h"
#endif
#include "ui/xam_dialogs.h"
#include "ui/settings_menu.h"
#include "ui/touch_pad.h"
#include "ui/music.h"

#include <cstdio>

#ifdef PINYON_SHIFT_PGO_GENERATE
extern "C" int __llvm_profile_dump(void);
#endif

#if !defined(__ANDROID__)
REXCVAR_DEFINE_BOOL(fh1_frame_inspector, false, "GPU",
                    "Open the desktop frame inspector on startup (Ctrl+F8 toggles it)")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(fh1_frame_inspector_replay, false, "GPU",
                    "Start a desktop frame-dump workspace with the title suspended")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_INT32(fh1_frame_inspector_view, 0, "GPU",
                     "Initial replay inspector view: 0 color, 1 wireframe, 2 overdraw")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
#endif

REXCVAR_DEFINE_BOOL(pinyon_shift_touch_controls, REX_PLATFORM_ANDROID, "Pinyon Shift",
                    "On-screen controls for touch screens: a steering stick, throttle, brake "
                    "and buttons, shown on a touch and hidden after a while without one")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_STRING(pinyon_shift_touch_controls_mode, "auto", "Pinyon Shift",
                      "On-screen touch controls visibility mode: auto (hide immediately on "
                      "physical gamepad input), on (always visible), or off")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_config_schema, 31, "Pinyon Shift",
                      "Pinyon Shift host configuration schema version");
REXCVAR_DEFINE_STRING(enabled_mods, "", "Mods",
                      "Mods to load from <state>/mods, in order, separated by commas. With any "
                      "enabled the title plays a separate profile (<state>/user-modded)")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(pinyon_shift_hor_plus, false, "Display",
                    "Ultrawide: widen the horizontal field of view to the window's aspect "
                    "(Hor+), shown stretched from the 16:9 image; the HUD stretches with it")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pinyon_shift_precompile_aot_shaders, false, "Pinyon Shift",
                    "Compile <title>.fbo.aot.xpso ahead-of-time into the Vulkan driver "
                    "pipeline cache and exit cleanly without booting the game")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_BOOL(pinyon_shift_windows_hdr, false, "Display",
                    "Windows: turn HDR on for the game's display while the game runs, and "
                    "back off when it closes (a display already in HDR is left on)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pinyon_shift_disable_eco_qos, true, "Pinyon Shift",
                    "Windows 11: disable EcoQoS power throttling so GPU recorder and worker "
                    "threads are not relegated to throttled efficiency states")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(pinyon_shift_save_backups, true, "Pinyon Shift",
                    "Copy the save files to <state>/backups/saves after the title writes them "
                    "(restore from SETTINGS > PROFILE > SAVE BACKUPS)")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(pinyon_shift_repair_car_cards, true, "Pinyon Shift",
                    "At start, move car cards that older builds saved striped to "
                    "<state>/backups/car-cards, so the title shows an empty card until the car "
                    "is saved again")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_INT32(pinyon_shift_save_backup_slots, 10, "Pinyon Shift",
                     "Save backups to keep; older ones are deleted")
    .range(1, 100)
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_STRING(pinyon_shift_sync_folder, "", "Pinyon Shift",
                      "A folder a sync app (Syncthing, Dropbox, OneDrive...) keeps in step "
                      "between devices; the save and achievements are shared through it "
                      "(docs/SAVE_SYNC.md). Empty: off")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_STRING(pinyon_shift_device_name, "", "Pinyon Shift",
                      "This device's name as other devices show it in SAVE SYNC; empty uses "
                      "the computer's name")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(pinyon_shift_achievement_sound, true, "Pinyon Shift",
                    "Play the game's own HUD reward sound when an achievement unlocks");
REXCVAR_DEFINE_BOOL(pinyon_shift_achievement_milestones, false, "Pinyon Shift",
                    "Notify at a quarter, half and three quarters of the way to an achievement "
                    "that counts something (the tracked one always notifies)");
REXCVAR_DEFINE_BOOL(pinyon_shift_host_xam_dialogs, true, "Pinyon Shift",
                    "Draw the title's message boxes and keyboard with the host UI (the game's "
                    "fonts, pad navigation) instead of the built-in ImGui dialogs")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(pinyon_shift_prepare_all_scales, false, "Pinyon Shift",
                    "Graphics preparation also prepares the shader packs of the other "
                    "resolution scales, so RESOLUTION SCALE changes in game without a restart")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(pinyon_shift_capture_performance, true, "Pinyon Shift",
                    "Capture lightweight per-frame performance counters to a session CSV");
namespace {

// The host UI draws names in the title's capitals.
std::string UpperText(std::string_view text) { return pinyon_shift::hostui::UpperCase(text); }

std::filesystem::path LongHostPath(std::filesystem::path path) {
#if REX_PLATFORM_WIN32
  // DLC localized assets exceed MAX_PATH in installed state roots.
  path = std::filesystem::absolute(path).make_preferred();
  if (!path.native().starts_with(L"\\\\?\\"))
    path = path.native().starts_with(L"\\\\")
        ? L"\\\\?\\UNC\\" + path.native().substr(2) : L"\\\\?\\" + path.native();
#endif
  return path;
}

// Schema 22 added the renderer choice (fh1_renderer) and schema 23 made the
// native renderer its default. Schema 24 retires the choice: the native
// renderer is the only renderer, so migration drops fh1_renderer and the other
// renderer-era settings the runtime no longer registers. Schema 25 drops the
// occlusion-query mode and ZPD classification settings: the host-query path
// is the only occlusion path. Schema 26 turns clear_memory_page_state off: it
// made every frame upload again every page the CPU had uploaded, about 20 MB
// of vertex data per race frame, and the race window runs 12 % faster
// without it with no rendering difference on the race, photo, dealership and
// FMV routes. Schema 27 makes Vulkan the renderer's graphics API, with the
// GPU commands thread split into a decoder and a recorder: the 1x race runs
// at 120 fps there against about 55 on Direct3D 12 (docs/PERFORMANCE_BACKLOG.md).
// Schema 28 retires Direct3D 12 from player settings and moves its saved
// selections to Vulkan. The legacy backend remains available to developers.
// Schema 29 writes every keyboard bind into the file: new files get the
// driving-first keys (#432), older ones the keys they already had.
// Schema 30 turns the host presentation limit off again: the menu's one
// FRAME RATE row now sets only the game's render limit, so a limit saved
// from the retired FRAME RATE LIMIT row would drop rendered frames unseen.
constexpr uint32_t kConfigSchema = 31;

// For START IN SINGLE PLAYER, armed once the settings are loaded.
std::filesystem::path g_user_data_root;

// Shared by first start and schema-less repair so their defaults stay in sync.
std::string DefaultConfigText() {
  std::ostringstream output;
  output << "# Pinyon Shift host configuration.\n"
            "# Increment this only with an explicit migration.\n"
            "# Controller support with keyboard emulation as a fallback.\n"
            "pinyon_shift_config_schema = "
         << kConfigSchema << "\n"
            "input_backend = \"sdl\"\n"
            "hid_mappings_file = \"gamecontrollerdb.txt\"\n"
            "mnk_mode = true\n";
  for (const auto& key : pinyon_shift::config::kDefaultKeys) {
    output << key.name << " = " << pinyon_shift::config::Quote(key.keys) << "\n";
  }
  output <<
            "d3d12_allow_variable_refresh_rate_and_tearing = false\n"
            "gpu_backend = \"vulkan\"\n"
            "gpu_record_thread = true\n"
            "vsync = true\n"
            "host_present_fps_limit = 0\n"
            "host_present_sleep_spin = true\n"
            "pinyon_shift_capture_performance = true\n"
            "xma_relaxed_padding_admission = false\n"
            "pinyon_shift_stabilize_vehicle_presentation = false\n"
            "pinyon_shift_skip_opening_movies = false\n"
            "pinyon_shift_skip_copyright_screen = true\n"
            // LOW-SPEC 60 (LS-1.5): never the display's rate, which on a
            // 144-240 Hz display renders and simulates that many frames.
            // A capable machine moves to PERFORMANCE 120 once its GPU is
            // known (ApplyFirstRunHardwareDefaults).
            "pinyon_shift_fh1_render_fps_limit = 60\n"
            "pinyon_shift_fh1_source_presentation = true\n"
            "anisotropic_override = -1\n"
            "present_effect = \"bilinear\"\n"
            "swap_post_effect = \"none\"\n"
            "disable_bloom = true\n"
            "disable_motion_blur = false\n"
            "disable_depth_of_field = true\n"
            "fh1_msaa_single_sample = true\n"
            "draw_resolution_scale_x = 1\n"
            "draw_resolution_scale_y = 1\n"
            "clear_memory_page_state = false\n"
#if defined(_WIN32)
            // LOW-SPEC 60's shader translation (settings_menu.cpp, GRAPHICS
            // PRESET); PERFORMANCE 120 machines are set back below.
            "spirv_specialize_texture_signs = true\n"
            "spirv_fast_pixel_math = true\n"
            "spirv_implicit_lod_2d = true\n"
#endif
            ;
  return output.str();
}

bool EnsureSupportedConfig(const std::filesystem::path& path, bool& created,
                           bool& migrated) {
  created = false;
  migrated = false;
  if (!std::filesystem::exists(path)) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) {
      return false;
    }
    output << DefaultConfigText();
    created = true;
    return output.good();
  }

  const auto config_contents = pinyon_shift::config::ReadFile(path);
  if (!config_contents) {
    return false;
  }
  std::string config_text = *config_contents;
  // The DualSense page on dev for a few hours of 2026-10-13 wrote its two
  // string settings unquoted, which makes the whole file invalid TOML and
  // drops every setting at startup; quote them.
  {
    const std::regex bare_dualsense(
        R"((^|\n)(\s*pad_ds_(?:triggers|lightbar)\s*=\s*)([A-Za-z]+)(?=\s*(?:#[^\n]*)?(?:\r?\n|$)))");
    if (std::regex_search(config_text, bare_dualsense)) {
      std::filesystem::path backup = path;
      backup += ".dualsense.bak";
      std::error_code backup_error;
      std::filesystem::copy_file(path, backup, std::filesystem::copy_options::overwrite_existing,
                                 backup_error);
      const std::string repaired =
          std::regex_replace(config_text, bare_dualsense, "$1$2\"$3\"");
      if (backup_error || !pinyon_shift::config::WriteAtomically(path, repaired)) {
        return false;
      }
      config_text = repaired;
      migrated = true;
    }
  }
  // Clearing a one-shot trainer setting (a GPS or teleport destination, a
  // profile field edit) wrote `name = ` with no value until 2026-10-19, which
  // is invalid TOML in the same way; give such lines an empty string.
  {
    const std::regex empty_value(R"((^|\n)(\s*[A-Za-z0-9_]+\s*=)[ \t]*(?=\r?\n|$))");
    if (std::regex_search(config_text, empty_value)) {
      std::filesystem::path backup = path;
      backup += ".emptyvalue.bak";
      std::error_code backup_error;
      std::filesystem::copy_file(path, backup, std::filesystem::copy_options::overwrite_existing,
                                 backup_error);
      const std::string repaired = std::regex_replace(config_text, empty_value, "$1$2 \"\"");
      if (backup_error || !pinyon_shift::config::WriteAtomically(path, repaired)) {
        return false;
      }
      config_text = repaired;
      migrated = true;
    }
  }
  // SET WRISTBAND wrote its profile-field edit unquoted
  // (`cheat_set_profile_fields = Main/WristbandLevel=3`) until 0.6.2, which
  // is invalid TOML too; quote the value.
  {
    const std::regex bare_profile_fields(
        R"((^|\n)(\s*cheat_set_profile_fields\s*=\s*)([^"\s#][^\r\n#]*?)(?=\s*(?:#[^\n]*)?(?:\r?\n|$)))");
    if (std::regex_search(config_text, bare_profile_fields)) {
      std::filesystem::path backup = path;
      backup += ".profilefields.bak";
      std::error_code backup_error;
      std::filesystem::copy_file(path, backup, std::filesystem::copy_options::overwrite_existing,
                                 backup_error);
      const std::string repaired =
          std::regex_replace(config_text, bare_profile_fields, "$1$2\"$3\"");
      if (backup_error || !pinyon_shift::config::WriteAtomically(path, repaired)) {
        return false;
      }
      config_text = repaired;
      migrated = true;
    }
  }
  // FRAME GENERATION wrote its choice unquoted (`present_frame_generation =
  // off`) in the 2026-11-16 builds. toml++ then rejects the whole file and
  // the SDK starts on its defaults: no FRAME RATE limit, the 60 fps present
  // cap, 1x scale. Quote the value.
  {
    const std::regex bare_frame_generation(
        R"((^|\n)(\s*present_frame_generation\s*=\s*)([A-Za-z0-9_]+)(?=\s*(?:#[^\n]*)?(?:\r?\n|$)))");
    if (std::regex_search(config_text, bare_frame_generation)) {
      std::filesystem::path backup = path;
      backup += ".framegeneration.bak";
      std::error_code backup_error;
      std::filesystem::copy_file(path, backup, std::filesystem::copy_options::overwrite_existing,
                                 backup_error);
      const std::string repaired =
          std::regex_replace(config_text, bare_frame_generation, "$1$2\"$3\"");
      if (backup_error || !pinyon_shift::config::WriteAtomically(path, repaired)) {
        return false;
      }
      config_text = repaired;
      migrated = true;
    }
  }
  const std::regex schema_pattern(
      R"((?:^|\n)\s*pinyon_shift_config_schema\s*=\s*([0-9]+)\s*(?:#.*)?(?:\r?\n|$))");
  std::smatch match;
  if (!std::regex_search(config_text, match, schema_pattern) || match.size() != 2) {
    // A file without a schema line was rewritten by something that keeps
    // only the settings it knows, such as the F4 settings overlay's save
    // before it merged into the file (#345, #364). Its settings are current,
    // so keep them under the current schema rather than refuse to start.
    if (std::regex_search(config_text, std::regex(R"((?:^|\n)\s*pinyon_shift_config_schema\s*=)"))) {
      return false;
    }
    toml::table saved;
    try {
      saved = toml::parse(config_text);
    } catch (const toml::parse_error&) {
      return false;
    }
    if (saved.contains("pinyon_shift_config_schema")) {
      return false;
    }
    std::filesystem::path backup = path;
    backup += ".noschema.bak";
    std::error_code backup_error;
    std::filesystem::copy_file(path, backup, std::filesystem::copy_options::overwrite_existing,
                               backup_error);
    if (backup_error) {
      return false;
    }
    // The file can also be the first one in a new state folder: the mod
    // builders (tools/build-mod-patches.py, build-mod-archives.py) write
    // enabled_mods before the game has ever started. Prepend only missing
    // defaults, keeping saved syntax and comments. Defaults must precede
    // any tables in the original text.
    // A file with settings besides enabled_mods belongs to a player from
    // before schema 29, so its missing pad keys are the ones it had then, as
    // the schema 29 migration writes them; a mod builder's file is a new
    // player's and gets the driving-first keys (#432).
    bool earlier_player = false;
    for (const auto& [key, value] : saved) {
      if (key.str() != "enabled_mods") earlier_player = true;
    }
    std::string repaired;
    const std::string newline = config_text.find("\r\n") != std::string::npos ? "\r\n" : "\n";
    std::istringstream lines(DefaultConfigText());
    for (std::string line; std::getline(lines, line);) {
      const auto separator = line.find(" = ");
      if (separator != std::string::npos && saved.contains(line.substr(0, separator))) {
        continue;
      }
      if (earlier_player && separator != std::string::npos) {
        const std::string name = line.substr(0, separator);
        for (const auto& key : pinyon_shift::config::kSchema28Keys) {
          if (name == key.name) line = name + " = " + pinyon_shift::config::Quote(key.keys);
        }
      }
      repaired += line + newline;
    }
    repaired += config_text;
    if (!pinyon_shift::config::WriteAtomically(path, repaired)) {
      return false;
    }
    migrated = true;
    return true;
  }
  try {
    const uint32_t schema = std::stoul(match[1].str());
    if (schema == kConfigSchema) {
      return true;
    }
    if (schema > kConfigSchema) {
      // A newer launcher or game wrote it: an update whose build did not
      // finish, or a downgrade (#536). Its settings are a superset of this
      // build's, so keep the file unchanged; unknown settings are ignored.
      return true;
    }
    if (schema < 1 || schema >= kConfigSchema) {
      return false;
    }

    std::filesystem::path backup = path;
    backup += ".schema" + std::to_string(schema) + ".bak";
    std::error_code backup_error;
    std::filesystem::copy_file(path, backup,
                               std::filesystem::copy_options::skip_existing,
                               backup_error);
    if (backup_error && backup_error != std::errc::file_exists) {
      return false;
    }

    std::string migrated_text = config_text;
    migrated_text.replace(static_cast<size_t>(match.position(1)),
                          static_cast<size_t>(match.length(1)),
                          std::to_string(kConfigSchema));
    const std::regex rejected_interpolation_pattern(
        R"((?:^|\n)\s*pinyon_shift_fh1_frame_interpolation\s*=\s*(?:true|false)\s*(?:#.*)?(?:\r?\n|$))",
        std::regex::icase);
    migrated_text = std::regex_replace(migrated_text,
                                       rejected_interpolation_pattern, "\n");
    if (schema < 30) {
      migrated_text = std::regex_replace(
          migrated_text,
          std::regex(R"((host_present_fps_limit\s*=\s*)\d+)",
                     std::regex::icase),
          "$1 0");
    }
    if (schema < 31 &&
        !std::regex_search(migrated_text, std::regex(R"((?:^|\n)\s*display_mode\s*=)"))) {
      std::smatch fs_match;
      const bool was_fs =
          !std::regex_search(migrated_text, fs_match,
                             std::regex(R"((?:^|\n)\s*fullscreen\s*=\s*(true|false))",
                                        std::regex::icase)) ||
          (fs_match[1].str() == "true" || fs_match[1].str() == "TRUE");
      if (!migrated_text.empty() && migrated_text.back() != '\n') migrated_text += '\n';
      migrated_text += was_fs ? "display_mode = \"borderless\"\n"
                              : "display_mode = \"windowed\"\n";
    }
    migrated_text = std::regex_replace(
        migrated_text,
        std::regex(
            R"((?:^|\n)\s*pinyon_shift_fh1_guest_vblank_hz\s*=\s*\d+\s*(?:#.*)?(?:\r?\n|$))",
            std::regex::icase),
        "\n");
    migrated_text = std::regex_replace(
        migrated_text,
        std::regex(
            R"((?:^|\n)\s*pinyon_shift_native_renderer_texture_bridge\s*=\s*(?:true|false)\s*(?:#.*)?(?:\r?\n|$))",
            std::regex::icase),
        "\n");
    for (const char* retired_setting : {
             "pinyon_shift_native_renderer_sky_horizon_suppression",
             "pinyon_shift_fh1_native_v4",
             "readback_resolve_half_pixel_offset",
             "readback_memexport",
             "readback_memexport_fast",
             "pinyon_shift_native_renderer_census",
             // Schema 24: renderer-selection, native-shadow and Xenos-era
             // renderer settings that no longer exist.
             "fh1_renderer",
             "fh1_native_shadow",
             "fh1_native_shadow_dump_dir",
             "fh1_native_shadow_dump_frames",
             "fh1_native_shadow_verify",
             "fh1_native_shadow_verify_draws",
             "fh1_discovery_sampling",
             "fh1_owned_depth_clear",
             "fh1_owned_depth_tile_clear",
             "fh1_native_reflection_mips",
             "fh1_mip_decode_probe",
             "fh1_native_ui_boundary_probe",
             "fh1_glow_probe",
             "fh1_recycle_geometry_buffers",
             "fh1_contain_geometry_windows",
             "fh1_cache_geometry_rejections",
             "fh1_geometry_cache_mb",
             "native_stencil_value_output",
             "native_stencil_value_output_d3d12_intel",
             "pinyon_shift_native_race",
             "pinyon_shift_native_race_capture_start_frame",
             "pinyon_shift_native_ui_live",
             "pinyon_shift_native_ui_replay_source_frame",
             "pinyon_shift_native_ui_scene_probe",
             "pinyon_shift_native_ui_shadow_start_frame",
             "pinyon_shift_native_ui_clear_probe",
             "pinyon_shift_native_output_clear_probe",
             "pinyon_shift_native_scene_clear_probe",
             "pinyon_shift_native_scene_triangle_probe",
             "pinyon_shift_native_small_target_probe",
             "pinyon_shift_native_track_probe",
             "pinyon_shift_native_ordered_live_probe",
             "pinyon_shift_fh1_clear_producer_trace",
             "pinyon_shift_fh1_scene_dump",
             "pinyon_shift_snr01_trace_following_frame",
             "pinyon_shift_snr01_trace_resident_packet_writers",
             "pinyon_shift_snr01_trace_source_frame",
             "pinyon_shift_snr01_watch_packet_pages",
             "pinyon_shift_snr02_item_payload_probe",
             "pinyon_shift_snr02_trace_first_rebuild_after_frame",
             "pinyon_shift_snr02_trace_view_call",
             "pinyon_shift_snr02_track_payload_probe",
             "pinyon_shift_snr03_probe_following_frame",
             "pinyon_shift_snr03_probe_frame",
             "pinyon_shift_snr04_live_continuous",
             "pinyon_shift_snr04_live_handoff",
             "pinyon_shift_snr04_live_source_frame",
             "pinyon_shift_snr04_live_worker",
             "pinyon_shift_snr_m02_trace_source_frame",
             // Schema 25: one occlusion-query path.
             "occlusion_query",
             "zpd_end_policy",
             "zpd_end_fallback"}) {
      migrated_text = std::regex_replace(
          migrated_text,
          std::regex("(?:^|\\n)\\s*" + std::string(retired_setting) +
                         "\\s*=.*(?:\\r?\\n|$)",
                     std::regex::icase),
          "\n");
    }
    // readback_resolve stays a developer setting (none, fast, some, full), but
    // launchers before schema 24 wrote it for players, and `fast` never
    // reaches free roam: drop those values only.
    if (schema < 24) {
      migrated_text = std::regex_replace(
          migrated_text,
          std::regex(R"((?:^|\n)\s*readback_resolve\s*=.*(?:\r?\n|$))", std::regex::icase),
          "\n");
    }
    if (schema < 26) {
      migrated_text = std::regex_replace(
          migrated_text,
          std::regex(R"((^|\n)(\s*clear_memory_page_state\s*=\s*)true)", std::regex::icase),
          "$1$2false");
    }
    if (schema < 28) {
      // Vulkan is the supported backend. Replace old Direct3D 12 selections,
      // including "any"; the settings list below appends both when absent.
      migrated_text = std::regex_replace(
          migrated_text,
          std::regex(R"re((^|\n)(\s*gpu_backend\s*=\s*)"[^"]*")re", std::regex::icase),
          "$1$2\"vulkan\"");
      migrated_text = std::regex_replace(
          migrated_text,
          std::regex(R"((^|\n)(\s*gpu_record_thread\s*=\s*)false)", std::regex::icase),
          "$1$2true");
      // Depth of field turns cutscenes and garages green, pink and white on
      // current AMD and NVIDIA drivers (#356, #375, #363). Schema 27 files
      // carry the old default `false`, which few players chose, so turn it
      // off once here; the setting stays available.
      migrated_text = std::regex_replace(
          migrated_text,
          std::regex(R"((^|\n)(\s*disable_depth_of_field\s*=\s*)false)", std::regex::icase),
          "$1$2true");
    }
    if (schema < 29) {
      // Keep the keys the player had: until now only A and Start were
      // written, and the rest came from defaults that change here.
      for (const auto& key : pinyon_shift::config::kSchema28Keys) {
        if (!pinyon_shift::config::GetValue(migrated_text, key.name)) {
          migrated_text = pinyon_shift::config::SetValue(
              migrated_text, key.name, pinyon_shift::config::Quote(key.keys));
        }
      }
    }
    if (schema == 1) {
      const std::regex stabilization_pattern(
          R"((?:^|\n)\s*pinyon_shift_stabilize_vehicle_presentation\s*=\s*(true|false)\s*(?:#.*)?(?:\r?\n|$))");
      std::smatch stabilization_match;
      if (std::regex_search(migrated_text, stabilization_match,
                            stabilization_pattern)) {
        migrated_text.replace(
            static_cast<size_t>(stabilization_match.position(1)),
            static_cast<size_t>(stabilization_match.length(1)), "false");
      } else {
        if (!migrated_text.empty() && migrated_text.back() != '\n') {
          migrated_text.push_back('\n');
        }
        migrated_text +=
            "pinyon_shift_stabilize_vehicle_presentation = false\n";
      }
    }

    const std::regex accept_binding_pattern(
        R"((?:^|\n)\s*keybind_a\s*=\s*\"[^\"]*\"\s*(?:#.*)?(?:\r?\n|$))");
    if (!std::regex_search(migrated_text, accept_binding_pattern)) {
      if (!migrated_text.empty() && migrated_text.back() != '\n') {
        migrated_text.push_back('\n');
      }
      migrated_text += "keybind_a = \"LMB,Space\"\n";
    }

    const std::pair<const char*, const char*> graphics_settings[] = {
        {"xma_relaxed_padding_admission",
         "xma_relaxed_padding_admission = false\n"},
        {"anisotropic_override", "anisotropic_override = -1\n"},
        {"swap_post_effect", "swap_post_effect = \"none\"\n"},
        {"disable_bloom", "disable_bloom = true\n"},
        {"disable_motion_blur", "disable_motion_blur = false\n"},
        {"disable_depth_of_field", "disable_depth_of_field = true\n"},
        {"fh1_msaa_single_sample", "fh1_msaa_single_sample = true\n"},
        {"draw_resolution_scale_x", "draw_resolution_scale_x = 1\n"},
        {"draw_resolution_scale_y", "draw_resolution_scale_y = 1\n"},
        {"gpu_backend", "gpu_backend = \"vulkan\"\n"},
        {"gpu_record_thread", "gpu_record_thread = true\n"},
        {"vsync", "vsync = true\n"},
        {"host_present_fps_limit", "host_present_fps_limit = 0\n"},
        {"host_present_sleep_spin", "host_present_sleep_spin = true\n"},
        {"clear_memory_page_state", "clear_memory_page_state = false\n"},
        {"pinyon_shift_fh1_render_fps_limit",
         "pinyon_shift_fh1_render_fps_limit = 60\n"},
        {"pinyon_shift_fh1_source_presentation",
         "pinyon_shift_fh1_source_presentation = true\n"},
    };
    for (const auto& [name, line] : graphics_settings) {
      const std::regex setting_pattern("(?:^|\\n)\\s*" + std::string(name) +
                                       "\\s*=", std::regex::icase);
      if (!std::regex_search(migrated_text, setting_pattern)) {
        if (!migrated_text.empty() && migrated_text.back() != '\n') {
          migrated_text.push_back('\n');
        }
        migrated_text += line;
      }
    }

    std::filesystem::path temporary = path;
    temporary += ".migrating";
    {
      std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
      if (!output) {
        return false;
      }
      output << migrated_text;
      if (!output.good()) {
        return false;
      }
    }
    if (!pinyon_shift::platform::ReplaceFileAtomically(temporary, path)) {
      return false;
    }
    migrated = true;
    return true;
  } catch (const std::exception&) {
    return false;
  }
}

// The GPU stopped answering: usually a driver reset after a frame took too
// long (TDR) on a weak or integrated GPU, or a driver fault. The SDK used to
// abort without a word (0xC0000409); say what happened and exit 1309 so the
// launcher can advise instead of filing a crash.
void OnHostGpuLoss() {
  pinyon_shift::diagnostics::RecordEvent("graphics.device_lost",
                                         {{"gpu_backend", rex::cvar::GetFlagByName("gpu_backend")}});
  pinyon_shift::platform::RestoreDisplayHdr();
  if (!pinyon_shift::fh1_render_test::Enabled()) {
    pinyon_shift::platform::ShowFatalError(
        "Graphics driver stopped responding",
        "The graphics driver stopped responding, so Pinyon Shift has to close. Your "
        "progress up to the last save is kept. Install the newest graphics driver; on "
        "integrated or older graphics, choose the Low-spec 60 preset or a lower "
        "resolution scale in the launcher's settings.");
  }
  pinyon_shift::platform::ExitImmediately(1309);
}

// WINDOWS HDR: HDR on for the game's display, the window's once it exists,
// else the one SDL opens it on (the MONITOR setting, else the primary).
void TurnOnWindowsHdr(void* native_window) {
  using pinyon_shift::platform::DisplayHdrResult;
  DisplayHdrResult result = DisplayHdrResult::kUnsupported;
#if defined(_WIN32)
  if (native_window) {
    result = pinyon_shift::platform::TurnOnDisplayHdr(native_window);
  } else {
    SDL_DisplayID display = SDL_GetPrimaryDisplay();
    if (const int32_t index = REXCVAR_GET(monitor); index > 0) {
      int count = 0;
      if (SDL_DisplayID* displays = SDL_GetDisplays(&count)) {
        if (index <= count) display = displays[index - 1];
        SDL_free(displays);
      }
    }
    SDL_Rect bounds{};
    result = display && SDL_GetDisplayBounds(display, &bounds)
                 ? pinyon_shift::platform::TurnOnDisplayHdrAt(bounds.x + bounds.w / 2,
                                                              bounds.y + bounds.h / 2)
                 : pinyon_shift::platform::TurnOnDisplayHdrAt(0, 0);
  }
#else
  (void)native_window;
#endif
  pinyon_shift::diagnostics::RecordEvent(
      "display.windows_hdr", {{"result", pinyon_shift::platform::DisplayHdrResultName(result)}});
}

}  // namespace

std::unique_ptr<rex::ui::WindowedApp> PinyonShiftApp::Create(
    rex::ui::WindowedAppContext& context) {
  if (!pinyon_shift::diagnostics::InitializeEarly()) {
#if REX_PLATFORM_WIN32
    ExitProcess(ERROR_NOT_SUPPORTED);
#else
    std::_Exit(EXIT_FAILURE);
#endif
  }
  return std::unique_ptr<PinyonShiftApp>(
      new PinyonShiftApp(context, "pinyon_shift", PPCImageConfig));
}

void PinyonShiftApp::OnConfigurePaths(rex::PathConfig& paths) {
  namespace diagnostics = pinyon_shift::diagnostics;
  const auto& state_root = diagnostics::StateRoot();
  if (auto game_root = diagnostics::EnvironmentPath("PINYON_SHIFT_GAME_ROOT")) {
    paths.game_data_root = *game_root;
  }
  paths.user_data_root = LongHostPath(state_root / "user");
#if defined(PINYON_SHIFT_TITLE_UPDATE_V4) && PINYON_SHIFT_TITLE_UPDATE_V4
  // The v4 build's code was generated from the patched executables: load the
  // player's verified title update (its .xexp files and media.zip) from a
  // folder the base build never mounts, and apply the patches while loading.
  paths.update_data_root = state_root / "title-update-v4";
  rex::cvar::SetFlagByName("xex_apply_patches", "true");
#else
  paths.update_data_root = state_root / "update";
#endif
  paths.cache_root = state_root / "cache";
  paths.config_path = state_root / "config" / "pinyon_shift.toml";
  host_config_ = std::make_unique<pinyon_shift::config::HostConfig>(paths.config_path);
  // A restore the player scheduled in the settings screen, before the title
  // can open the files.
  const bool aot_precompile_only = REXCVAR_GET(pinyon_shift_precompile_aot_shaders);
  if (!aot_precompile_only) {
    pinyon_shift::SaveBackups::ApplyPendingRestore(paths.user_data_root,
                                                   state_root / "backups" / "saves");
  }
  // Save sync, also before the title reads its saves and the runtime its
  // achievement unlocks: a save another device continued from this one's
  // is put in place, and every device's unlocks are merged. It works on the
  // player's own save (<state>/user), never a modded profile. The settings
  // file is loaded only after this, so its values are read here when the
  // command line did not set them.
  if (!aot_precompile_only) {
    const auto setting = [&](const char* name, std::string value) {
      if (rex::cvar::GetFlagSource(name) == rex::cvar::Source::kDefault) {
        if (auto text = pinyon_shift::config::ReadFile(paths.config_path)) {
          if (auto saved = pinyon_shift::config::GetValue(*text, name)) {
            value = *saved;
            if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
              value = value.substr(1, value.size() - 2);
            }
          }
        }
      }
      return value;
    };
    const std::string sync_folder =
        setting("pinyon_shift_sync_folder", REXCVAR_GET(pinyon_shift_sync_folder));
    // A scripted route plays a seed's copy of a save (tools/create-render-seed.py
    // copies the settings too): it must never publish that save or load one.
    const bool scripted_route =
        pinyon_shift::diagnostics::EnvironmentPath("PINYON_SHIFT_FH1_RENDER_TEST_SCRIPT")
            .has_value();
    if (!sync_folder.empty() && scripted_route) {
      REXLOG_INFO("Save sync: off for this scripted route");
    } else if (!sync_folder.empty()) {
      save_sync_ = std::make_unique<pinyon_shift::SaveSync>(
          paths.user_data_root, state_root, rex::to_path(sync_folder),
          setting("pinyon_shift_device_name", REXCVAR_GET(pinyon_shift_device_name)));
      sync_startup_ = save_sync_->Startup();
    }
  }
  if (!aot_precompile_only && REXCVAR_GET(pinyon_shift_repair_car_cards)) {
    std::error_code car_card_ec;
    const auto car_card_backup = state_root / "backups" / "car-cards";
    const auto car_card_stamp = car_card_backup / ".quarantine_checked_v1";
    const bool already_checked = std::filesystem::is_regular_file(car_card_stamp, car_card_ec);
    if (!already_checked) {
      const size_t repaired = pinyon_shift::save::QuarantineStripedCarCards(
          paths.user_data_root, car_card_backup);
      if (repaired) {
        REXLOG_INFO("Moved {} striped car card(s) to backups/car-cards", repaired);
        pinyon_shift::diagnostics::RecordEvent("save.car_cards.repaired",
                                               {{"cards", std::to_string(repaired)}});
      }
      std::filesystem::create_directories(car_card_backup, car_card_ec);
      if (!car_card_ec) {
        std::ofstream stamp_out(car_card_stamp, std::ios::binary | std::ios::trunc);
        if (stamp_out) stamp_out << "1\n";
      }
    }
  }
  // Mods play a separate profile (NP-7.5), started from a copy of the
  // player's own the first time, so the unmodded save is never touched.
  // Explicit car recovery while cheats are off still isolates the profile.
  // Cheats themselves apply live to the active profile (protected by Save Backups).
  bool isolated_profile = pinyon_shift::cheats::CarRecoveryRequested();
  if (host_config_->Load()) {
    enabled_mods_ = host_config_->Get("enabled_mods").value_or("");
    isolated_profile = isolated_profile ||
        host_config_->Get("cheat_set_profile_fields").value_or("") ==
            pinyon_shift::cheats::kCarRecoveryFields;
  }
  // Mods that only change how the game looks (shares_save) keep it.
  if ((!enabled_mods_.empty() &&
       !pinyon_shift::mod::ModsShareSave(state_root, enabled_mods_)) ||
      isolated_profile) {
    // A mod that cannot share a save (the XE mod) plays its own profile,
    // which starts new instead of as a copy of the player's.
    const std::string own_profile =
        pinyon_shift::mod::RequestedProfile(state_root, enabled_mods_);
    const auto modded = LongHostPath(
        state_root / (own_profile.empty() ? "user-modded" : "user-" + own_profile));
    std::error_code error;
    if (!own_profile.empty()) {
      if (!std::filesystem::exists(modded, error)) {
        std::filesystem::create_directories(modded, error);
        diagnostics::RecordEvent("mod.profile.created",
                                 {{"path", rex::path_to_utf8(modded)}, {"profile", own_profile}});
      }
    } else if (!std::filesystem::exists(modded, error) &&
               std::filesystem::exists(paths.user_data_root, error)) {
      if (!pinyon_shift::SaveBackups::CopyProfile(paths.user_data_root, modded)) {
        pinyon_shift::platform::ShowFatalError(
            "Could not create the modded profile", "The player profile could not be copied.");
        pinyon_shift::platform::ExitImmediately(1);
      }
      diagnostics::RecordEvent("mod.profile.created", {{"path", rex::path_to_utf8(modded)}});
    }
    paths.user_data_root = modded;
    pinyon_shift::mod::SetModdedProfile(modded);
    pinyon_shift::cheats::SetProfileIsolated();
  }

  bool config_created = false;
  bool config_migrated = false;
  if (!EnsureSupportedConfig(paths.config_path, config_created,
                             config_migrated)) {
    diagnostics::RecordEvent("config.unsupported",
                             {{"path", rex::path_to_utf8(paths.config_path)},
                              {"required_schema", std::to_string(kConfigSchema)}});
    pinyon_shift::platform::ShowFatalError(
        "Unsupported configuration",
        "Pinyon Shift could not create the host configuration, or its schema is "
        "unsupported. Remove or migrate pinyon_shift.toml before retrying.");
    // ERROR_REVISION_MISMATCH, the code this exit has always had.
    pinyon_shift::platform::ExitImmediately(1306);
  }

  config_created_ = config_created;
  g_user_data_root = paths.user_data_root;
  pinyon_shift::native_renderer::ui4_bridge::Ui4PassiveBridge::Instance().SetUserDataRoot(
      paths.user_data_root);
  if (REXCVAR_GET(log_file).empty()) {
    REXCVAR_SET(log_file, rex::path_to_utf8(state_root / "logs" / "runtime.log"));
  }
  // Controllers the player mapped in CONTROLS > MAP CONTROLLER (#432).
  if (REXCVAR_GET(hid_user_mappings_file).empty()) {
    REXCVAR_SET(hid_user_mappings_file,
                rex::path_to_utf8(paths.config_path.parent_path() / "controller_mappings.txt"));
  }

  diagnostics::RecordEvent(
      "paths.configured",
      {{"game", rex::path_to_utf8(paths.game_data_root)},
       {"user", rex::path_to_utf8(paths.user_data_root)},
       {"update", rex::path_to_utf8(paths.update_data_root)},
       {"cache", rex::path_to_utf8(paths.cache_root)},
       {"config", rex::path_to_utf8(paths.config_path)},
       {"config_schema", std::to_string(kConfigSchema)},
       {"config_created", config_created ? "1" : "0"},
       {"config_migrated", config_migrated ? "1" : "0"},
       {"log", REXCVAR_GET(log_file)}});
}

std::optional<rex::PathConfig> PinyonShiftApp::OnFinalizePaths(
    const rex::PathConfig& defaults,
    std::function<void(rex::PathConfig)> resume) {
  (void)resume;
  auto refresh = pinyon_shift::platform::DisplayRefreshRate(
      window() ? window()->GetNativeWindowHandle() : nullptr);
#if !defined(_WIN32) && !defined(__ANDROID__)
  // LX-5.5: no native handle off Windows; SDL knows the display's mode (under
  // gamescope, its output's). Android keeps the guest's own 60 Hz.
  if (!refresh) {
    const SDL_DisplayID display = SDL_GetPrimaryDisplay();
    if (const SDL_DisplayMode* mode = display ? SDL_GetCurrentDisplayMode(display) : nullptr;
        mode && mode->refresh_rate > 1.0f) {
      refresh = uint32_t(std::lround(mode->refresh_rate));
    }
  }
#endif
  if (refresh && *refresh >= 24 && *refresh <= 240) {
    REXCVAR_SET(video_mode_refresh_rate, double(*refresh));
    pinyon_shift::diagnostics::RecordEvent("display.refresh.detected",
                                           {{"hz", std::to_string(*refresh)}});
  }
  return defaults;
}

void PinyonShiftApp::OnConfigureFonts(ImFontAtlas* atlas) {
  float dpi_scale = 1.0f;
  if (const rex::ui::Window* host_window = window()) {
    dpi_scale = float(host_window->GetDpi()) / float(host_window->GetMediumDpi());
  }
  pinyon_shift::ui::ConfigureHostFonts(atlas, dpi_scale);
}

void PinyonShiftApp::OnConfigureStyle(ImGuiStyle& imgui_style, rex::ui::Style& ui_style) {
  pinyon_shift::ui::ConfigureHostStyle(imgui_style, ui_style);
}

void PinyonShiftApp::OnPostInitLogging() {
  std::string perf_csv = rex::cvar::GetFlagByName("perf_log_csv");
  if (perf_csv.empty() && REXCVAR_GET(pinyon_shift_capture_performance)) {
    // UTF-8, as the SDK reads it; string() would use the ANSI code page and
    // a profile path with an accent made the SDK throw at startup (#436).
    perf_csv = rex::path_to_utf8(pinyon_shift::diagnostics::StateRoot() / "logs" /
                                 (pinyon_shift::diagnostics::SessionId() + ".perf.csv"));
  }
  if (!perf_csv.empty()) {
    rex::perf::SetCsvLogPath(perf_csv);
  }
  pinyon_shift::diagnostics::RecordEvent(
      "logging.ready", {{"config_schema", std::to_string(REXCVAR_GET(pinyon_shift_config_schema))},
                        {"d3d12_tearing_allowed",
                         rex::cvar::GetFlagByName(
                             "d3d12_allow_variable_refresh_rate_and_tearing")},
                        {"vehicle_presentation_stabilization",
                         rex::cvar::GetFlagByName(
                             "pinyon_shift_stabilize_vehicle_presentation")},
                        {"renderer", rex::cvar::GetFlagByName("gpu_backend")},
                        {"resolution", rex::cvar::GetFlagByName("resolution")},
                        {"vsync", rex::cvar::GetFlagByName("vsync")},
                        {"host_present_fps_limit",
                         rex::cvar::GetFlagByName("host_present_fps_limit")},
                        {"host_present_sleep_spin",
                         rex::cvar::GetFlagByName("host_present_sleep_spin")},
                        {"draw_resolution_scale_x",
                         rex::cvar::GetFlagByName("draw_resolution_scale_x")},
                        {"draw_resolution_scale_y",
                         rex::cvar::GetFlagByName("draw_resolution_scale_y")},
                        {"clear_memory_page_state",
                         rex::cvar::GetFlagByName("clear_memory_page_state")},
                        {"anisotropic_override",
                         rex::cvar::GetFlagByName("anisotropic_override")},
                        {"swap_post_effect", rex::cvar::GetFlagByName("swap_post_effect")},
                        {"disable_bloom", rex::cvar::GetFlagByName("disable_bloom")},
                        {"disable_motion_blur",
                         rex::cvar::GetFlagByName("disable_motion_blur")},
                        {"disable_depth_of_field",
                         rex::cvar::GetFlagByName("disable_depth_of_field")},
                        {"fh1_gpu_corpus",
                         rex::cvar::GetFlagByName(
                             "pinyon_shift_fh1_gpu_corpus")},
                        {"fh1_render_fps_limit",
                         rex::cvar::GetFlagByName(
                             "pinyon_shift_fh1_render_fps_limit")},
                        {"fh1_source_presentation",
                         rex::cvar::GetFlagByName(
                             "pinyon_shift_fh1_source_presentation")},
                        {"xma_relaxed_padding_admission",
                         rex::cvar::GetFlagByName(
                             "xma_relaxed_padding_admission")},
                        {"perf_csv_enabled", perf_csv.empty() ? "0" : "1"},
                        {"perf_csv", perf_csv}});
}

void PinyonShiftApp::OnPreSetup(rex::RuntimeConfig& config) {
  pinyon_shift::platform::ApplyProcessPerformancePolicy(
      REXCVAR_GET(pinyon_shift_disable_eco_qos));
  pinyon_shift::platform::ApplyAndroidThreadQoS(true);
  rex::system::SetHostGpuLossHandler(&OnHostGpuLoss);
  // The window title and the F3 overlay name this release and its commits.
  rex::ui::SetBuildLabel(pinyon_shift::diagnostics::BuildLabel());
  config.gpu_plugin =
      pinyon_shift::platform::EnvironmentVariable("PINYON_SHIFT_FH1_DISC_SHADER_CORPUS_DIR")
          ? "fh1-producer"
          : "fh1";
  // A config without a gpu_backend line (rewritten by something that keeps
  // only the settings it knows) leaves the SDK default "any", which is
  // Direct3D 12 on Windows. Players have no Direct3D 12 shader catalog, so
  // every draw failed and the window stayed white (#613, #627, #382).
  if (config.gpu_plugin == "fh1" && rex::cvar::GetFlagByName("gpu_backend") == "any") {
    rex::cvar::SetFlagByName("gpu_backend", "vulkan");
    pinyon_shift::diagnostics::RecordEvent("config.gpu_backend_defaulted",
                                           {{"from", "any"}, {"to", "vulkan"}});
  }
#if defined(__ANDROID__)
  // Native ForzaTech benefits from Adreno GMEM tile memory; ShiftGlue's legacy
  // Xenos-oriented default (TU_DEBUG=sysmem) disabled tiling and tripled FH1's
  // scene pass GPU time on Odin 2 Portal (Adreno 740: ~20 ms -> ~7 ms,
  // 17-28 fps -> locked 60.0 fps, eliminating VK_SUBOPTIMAL_KHR stalls). Keep
  // TU_DEBUG=sysmem available for explicit xenos mode or user TOML overrides.
  if (config.gpu_plugin == "fh1" &&
      rex::cvar::GetFlagByName("pinyon_shift_native_renderer") != "xenos") {
    if (!host_config_ || !host_config_->Get("android_gpu_driver_sysmem").has_value()) {
      rex::cvar::SetFlagByName("android_gpu_driver_sysmem", "false");
      REXLOG_INFO("Native ForzaTech Android: android_gpu_driver_sysmem=false (GMEM tiling enabled)");
    }
    // Native ForzaTech runs with 0 Xenos draws; skip Xenos's 256 MB upfront texture prealloc
    // on unified-RAM Android devices unless explicitly configured by the player.
    if (!host_config_ || !host_config_->Get("vulkan_texture_memory_prealloc_mb").has_value()) {
      rex::cvar::SetFlagByName("vulkan_texture_memory_prealloc_mb", "0");
      REXLOG_INFO("Native ForzaTech Android: vulkan_texture_memory_prealloc_mb=0 (Xenos prealloc disabled)");
    }
    // Native ForzaTech + Zero-Xenos UI4 elision executes 0 Xenos draws; skip compiling 5,000+
    // unused Xenos AOT pipelines on background CPU cores (45 s of 500% CPU thermal soak on phones).
    if (!REXCVAR_GET(pinyon_shift_precompile_aot_shaders) &&
        (!host_config_ || !host_config_->Get("vulkan_aot_pipelines").has_value())) {
      rex::cvar::SetFlagByName("vulkan_aot_pipelines", "false");
      REXLOG_INFO("Native ForzaTech Android: vulkan_aot_pipelines=false (Xenos AOT disabled)");
    }
    // Pin max GPU turbo clocks by default on air-/fan-cooled handhelds (Odin 2/Portal,
    // Retroid, AYANEO, RedMagic, etc.), while letting KGSL DVFS scale clocks naturally on
    // passively cooled phones so they avoid a thermal cliff after ~2 minutes.
    if (!host_config_ || !host_config_->Get("android_gpu_turbo").has_value()) {
      const bool air_cooled = pinyon_shift::platform::IsAirCooledAndroidDevice();
      rex::cvar::SetFlagByName("android_gpu_turbo", air_cooled ? "true" : "false");
      REXLOG_INFO("Native ForzaTech Android: android_gpu_turbo={} ({})",
                  air_cooled ? "true" : "false",
                  air_cooled ? "air-cooled device detected"
                             : "passively cooled device, KGSL DVFS enabled");
    }
  }
#endif
  if (REXCVAR_GET(pinyon_shift_precompile_aot_shaders)) {
    rex::cvar::SetFlagByName("vulkan_aot_pipelines", "true");
    rex::cvar::SetFlagByName("vulkan_aot_prewarm_threads", "-1");
    rex::cvar::SetFlagByName("store_shaders", "true");
  }
#if defined(_WIN32)
  // D11-2.1: a PC whose GPU has no Vulkan 1.3 driver but does have Direct3D
  // feature level 11_0 (AMD TeraScale, Intel Ivy Bridge to Broadwell, NVIDIA Fermi and Kepler)
  // starts on the experimental Direct3D 11 backend for this run instead of
  // failing. The settings file keeps "vulkan", so a later driver update goes
  // back to Vulkan by itself.
  if (config.gpu_plugin == "fh1" && rex::cvar::GetFlagByName("gpu_backend") == "vulkan" &&
      !pinyon_shift::fh1_render_test::Enabled()) {
    const uint32_t vulkan = pinyon_shift::platform::BestVulkanDeviceApiVersion();
    const bool vulkan13 = (vulkan >> 22) > 1 || ((vulkan >> 22) == 1 && ((vulkan >> 12) & 0x3FF) >= 3);
    if (!vulkan13 && pinyon_shift::platform::HasDirect3D11FeatureLevel11()) {
      rex::cvar::SetFlagByName("gpu_backend", "d3d11");
      REXLOG_INFO("No Vulkan 1.3 device (best {}.{}); using the Direct3D 11 backend", vulkan >> 22,
                  (vulkan >> 12) & 0x3FF);
      pinyon_shift::diagnostics::RecordEvent(
          "config.gpu_backend_fallback",
          {{"from", "vulkan"},
           {"to", "d3d11"},
           {"vulkan_version",
            std::to_string(vulkan >> 22) + "." + std::to_string((vulkan >> 12) & 0x3FF)}});
    }
  }
#endif
  pinyon_shift::fh1_render_test::Configure(config);
  // WINDOWS HDR: before the swapchain is made, so the presenter is offered
  // scRGB. A display a crashed run left in HDR is turned back off first.
  pinyon_shift::platform::SetDisplayHdrRestoreFile(pinyon_shift::diagnostics::StateRoot() /
                                                   "windows_hdr_restore.txt");
  if (REXCVAR_GET(pinyon_shift_windows_hdr) && !pinyon_shift::fh1_render_test::Enabled()) {
    TurnOnWindowsHdr(nullptr);
  } else if (const int restored = pinyon_shift::platform::RestoreDisplayHdr()) {
    pinyon_shift::diagnostics::RecordEvent("display.windows_hdr",
                                           {{"result", "restored_after_crash"},
                                            {"displays", std::to_string(restored)}});
  }
  // The on-screen controls feed user 0 beside any controller (AP-4.2);
  // routes keep their scripted pad alone.
  if (REXCVAR_GET(pinyon_shift_touch_controls) && !pinyon_shift::fh1_render_test::Enabled() &&
      config.input_factory) {
    config.input_factory = [base = config.input_factory](bool tool_mode) {
      auto input = base(tool_mode);
      if (!tool_mode) {
        if (auto* system = dynamic_cast<rex::input::InputSystem*>(input.get())) {
          system->AddDriver(pinyon_shift::ui::TouchPad::Get().CreateDriver());
        }
      }
      return input;
    };
  }
  // START IN SINGLE PLAYER (#617) presses A through its own synthetic pad.
  if (pinyon_shift::auto_start::Configure(g_user_data_root) && config.input_factory) {
    config.input_factory = [base = config.input_factory](bool tool_mode) {
      auto input = base(tool_mode);
      if (!tool_mode) {
        if (auto* system = dynamic_cast<rex::input::InputSystem*>(input.get())) {
          system->AddDriver(pinyon_shift::auto_start::CreateDriver());
        }
      }
      return input;
    };
  }
  // FH1 has no split screen and only user 0 is signed in, so every pad plays
  // as user 0. With slot assignment a pad in XInput slot 2+ (behind a virtual
  // Steam Input or ViGEm pad, or a wheel) pressed Start as user 1 and hit NO
  // GAMER PROFILES (#553). Routes keep their own slot assignment.
  if (!pinyon_shift::fh1_render_test::Enabled() && config.input_factory) {
    config.input_factory = [base = config.input_factory](bool tool_mode) {
      auto input = base(tool_mode);
      if (auto* system = dynamic_cast<rex::input::InputSystem*>(input.get())) {
        system->SetDeviceAssignment(std::make_unique<rex::input::SharedAssignment>());
      }
      return input;
    };
  }
  pinyon_shift::diagnostics::RecordEvent(
      "runtime.setup.begin",
      {{"graphics_requested", (config.graphics || !config.gpu_plugin.empty()) ? "1" : "0"},
       {"gpu_plugin", config.gpu_plugin},
       {"audio_requested", config.audio_factory ? "1" : "0"},
       {"input_requested", config.input_factory ? "1" : "0"}});
}

bool PinyonShiftApp::SetupPresentation() {
  if (ReXApp::SetupPresentation()) {
    // Self-test of the GPU-loss report, like PINYON_SHIFT_CRASH_SELF_TEST.
    if (pinyon_shift::platform::EnvironmentFlag("PINYON_SHIFT_GPU_LOSS_SELF_TEST")) {
      rex::system::ReportHostGpuLoss();
    }
    return true;
  }
  pinyon_shift::diagnostics::RecordEvent("graphics.unavailable",
                                         {{"gpu_backend", rex::cvar::GetFlagByName("gpu_backend")}});
  if (!pinyon_shift::fh1_render_test::Enabled() &&
      rex::cvar::GetFlagByName("gpu_backend") == "d3d11") {
    pinyon_shift::platform::ShowFatalError(
        "Graphics unavailable",
        "Pinyon Shift could not start the experimental Direct3D 11 backend, which it "
        "uses when the GPU has no Vulkan 1.3 driver. Install the newest graphics "
        "driver, then retry; the runtime log (logs/runtime.log) names the step that failed.");
  } else if (!pinyon_shift::fh1_render_test::Enabled()) {
    pinyon_shift::platform::ShowFatalError(
        "Graphics unavailable",
        "Pinyon Shift could not start the graphics device. It needs a GPU whose "
        "driver supports Vulkan 1.3. Install the newest driver from AMD, Intel or "
        "NVIDIA, then retry. Older integrated graphics, such as Intel HD Graphics "
        "before the 6th generation, cannot run the game.");
  }
  pinyon_shift::platform::ExitImmediately(1308);
}

void PinyonShiftApp::OnPostLoadXexImage() {
  const auto title_id = runtime() && runtime()->kernel_state()
                            ? runtime()->kernel_state()->title_id()
                            : 0;
  char title[16]{};
  std::snprintf(title, sizeof(title), "%08X", title_id);
  pinyon_shift::diagnostics::RecordEvent("xex.loaded", {{"title_id", title}});

  // Probe the live GPU now that runtime() and graphics_system() are initialized,
  // and apply hardware-tier Native ForzaTech defaults for any unset settings.
  auto* graphics = runtime() ? runtime()->graphics_system() : nullptr;
  auto* provider = graphics ? graphics->provider() : nullptr;
  const auto gpu = pinyon_shift::platform::ProbeActiveGpu(provider);
  const auto preset = pinyon_shift::platform::RecommendHardwarePreset(gpu);
  const bool render_test = pinyon_shift::fh1_render_test::Enabled();
  size_t applied = 0;
  if (host_config_ && !render_test) {
    applied = pinyon_shift::platform::ApplyRecommendedDefaultsIfUnset(
        preset, *host_config_, config_created_);
    if (applied > 0 && graphics && graphics->presenter()) {
      graphics->presenter()->RefreshGuestOutputPaintConfigFromUIThread();
    }
  }
  pinyon_shift::diagnostics::RecordEvent(
      "hardware.profile.detected",
      {{"gpu", gpu.device_name},
       {"tier", preset.tier_id},
       {"vram_mb", std::to_string(gpu.vram_bytes / (1024ull * 1024ull))},
       {"config_created", config_created_ ? "1" : "0"},
       {"render_test", render_test ? "1" : "0"},
       {"applied_defaults", std::to_string(applied)},
       {"present_effect", rex::cvar::GetFlagByName("present_effect")},
       {"present_fsr_quality_mode", rex::cvar::GetFlagByName("present_fsr_quality_mode")},
       {"render_scale_pct", rex::cvar::GetFlagByName("pinyon_shift_native_render_scale_pct")}});
}

PinyonShiftApp::~PinyonShiftApp() = default;

void PinyonShiftApp::ToggleGameMenu() {
  if (host_ui_ && host_ui_->is_open()) {
    host_ui_->Close();
    return;
  }
  OpenSettingsMenu();
}

bool PinyonShiftApp::EnsureHostUi() {
  if (host_ui_) {
    return true;
  }
  rex::ui::Presenter* presenter =
      runtime() && runtime()->graphics_system() ? runtime()->graphics_system()->presenter()
                                                : nullptr;
  if (!presenter || !immediate_drawer() || !window()) {
    REXLOG_WARN("Host UI: presentation is not ready");
    return false;
  }
  host_ui_ = std::make_unique<pinyon_shift::hostui::HostUi>(
      *this, *presenter, *immediate_drawer(), *window(),
      static_cast<rex::input::InputSystem*>(runtime()->input_system()), game_data_root());
  // Mods' HUD labels (NP-11), drawn by the host UI over the title.
  host_ui_->SetHudSource([] {
    std::vector<pinyon_shift::hostui::HostUi::HudText> texts;
    for (const auto& label : pinyon_shift::mod::HudLabels()) {
      texts.push_back({label.text, label.x, label.y, label.size});
    }
    return texts;
  });
  pinyon_shift::mod::SetHudChangedCallback([this] {
    if (window()) {
      window()->app_context().CallInUIThreadDeferred([this] {
        if (host_ui_) host_ui_->HudChanged();
      });
    }
  });
  if (REXCVAR_GET(pinyon_shift_touch_controls)) {
    auto& pad = pinyon_shift::ui::TouchPad::Get();
    pad.SetMode(pinyon_shift::ui::TouchPad::ParseMode(
        REXCVAR_GET(pinyon_shift_touch_controls_mode), true));
    window()->AddInputListener(&pad, 0);
    pad.SetChangedCallback([this] {
      if (window()) {
        window()->app_context().CallInUIThreadDeferred([this] {
          if (host_ui_) host_ui_->HudChanged();
        });
      }
    });
    host_ui_->SetOverlaySource([this] {
      std::vector<pinyon_shift::hostui::HostUi::OverlayDisc> discs;
      auto& pad = pinyon_shift::ui::TouchPad::Get();
      if (!window() || !pad.Visible() || (host_ui_ && host_ui_->is_open())) {
        return discs;
      }
      for (const auto& shape : pad.Shapes(float(window()->GetActualPhysicalWidth()),
                                          float(window()->GetActualPhysicalHeight()))) {
        discs.push_back({shape.x, shape.y, shape.radius, shape.stick ? "" : shape.label,
                         shape.pressed && !shape.stick});
        if (shape.stick) {
          discs.push_back({shape.stick_x, shape.stick_y, shape.radius * 0.45f, "",
                           shape.pressed});
        }
      }
      return discs;
    });
  }
  // The tracked achievement's chip (AC-4.4), in free roam only.
  host_ui_->SetTrackSource([this] {
    pinyon_shift::hostui::HostUi::TrackChip chip;
    const auto tracked = achievement_ui_state_ ? achievement_ui_state_->tracked() : std::nullopt;
    // Gameplay only: not over the pause map, menus or loading screens.
    if (!tracked || map_view_open_ || !pinyon_shift::achievements::InFreeRoam() || !runtime() ||
        !runtime()->kernel_state() || achievements().IsUnlocked(*tracked)) {
      return chip;
    }
    const auto info = achievements().FindAchievement(*tracked);
    if (!info) return chip;
    chip.title = UpperText(info->label);
    if (const auto progress = pinyon_shift::achievements::ProgressFor(*tracked)) {
      chip.progress = std::to_string(progress->current) + " / " + std::to_string(progress->target);
      chip.fraction = progress->fraction();
    }
    chip.icon = EnsureAchievementUi() ? achievement_icons_->Get(*info, false) : nullptr;
    return chip;
  });
  host_ui_->HudChanged();
  if (REXCVAR_GET(pinyon_shift_host_xam_dialogs)) {
    xam_dialogs_ = pinyon_shift::ui::CreateXamDialogs(*host_ui_,
                                                      [this] { return CreateAchievementsMenu(); });
    rex::kernel::xam::SetXamUiProvider(xam_dialogs_.get());
  }
  return true;
}

void PinyonShiftApp::OpenSettingsMenu() {
  if (host_ui_ && host_ui_->is_open()) {
    return;
  }
  if (!EnsureHostUi()) {
    return;
  }
  if (!host_config_) {
    REXLOG_WARN("Host UI: the settings file is not known yet");
    return;
  }
  pinyon_shift::ui::SettingsServices services;
  services.achievements = [this] { return CreateAchievementsMenu(); };
  services.save_backups = save_backups_.get();
  services.save_sync = save_sync_.get();
#if defined(__ANDROID__)
  services.return_to_launcher = [this] { ReturnToLauncherFromMenu(); };
#endif
  services.quit = [this] { QuitFromMenu(); };
  services.mods_root = pinyon_shift::diagnostics::StateRoot() / "mods";
  services.draw_resolution_scale = [this]() -> uint32_t {
    auto* graphics = runtime() ? runtime()->graphics_system() : nullptr;
    return graphics ? graphics->draw_resolution_scale() : 0;
  };
  services.output_size = [this]() -> std::optional<std::pair<uint32_t, uint32_t>> {
    // The window, letterboxed to the title's 16:9 unless the image is
    // stretched to fill it (the FH1 source presentation paints no guest
    // output rectangle to read back).
    const uint32_t width = window() ? window()->GetActualPhysicalWidth() : 0;
    const uint32_t height = window() ? window()->GetActualPhysicalHeight() : 0;
    if (!width || !height) {
      return std::nullopt;
    }
    if (!REXCVAR_GET(present_letterbox) || REXCVAR_GET(pinyon_shift_hor_plus)) {
      return std::pair{width, height};
    }
    return uint64_t(width) * 9 > uint64_t(height) * 16
               ? std::pair{height * 16 / 9, height}
               : std::pair{width, width * 9 / 16};
  };
  services.upscalers = [this]() -> std::vector<rex::ui::UpscalerInfo> {
    auto* graphics = runtime() ? runtime()->graphics_system() : nullptr;
    auto* presenter = graphics ? graphics->presenter() : nullptr;
    return presenter ? presenter->GetUpscalers() : rex::ui::GetSpatialUpscalerInfos();
  };
  services.enumerate_displays = [this]() -> std::vector<rex::ui::Window::DisplayMonitorInfo> {
    return window() ? window()->EnumerateDisplays()
                    : std::vector<rex::ui::Window::DisplayMonitorInfo>{};
  };
  services.current_display = [this]() -> rex::ui::Window::DisplayMonitorInfo {
    return window() ? window()->GetCurrentDisplayInfo() : rex::ui::Window::DisplayMonitorInfo{};
  };
  services.supported_present_modes = [this]() -> uint32_t {
    auto* graphics = runtime() ? runtime()->graphics_system() : nullptr;
    auto* presenter = graphics ? graphics->presenter() : nullptr;
    return presenter ? presenter->GetSupportedPresentModeMask()
                     : uint32_t(rex::ui::Presenter::kPresentModeFifo);
  };
  services.frame_generators = [this]() -> std::vector<rex::ui::UpscalerInfo> {
    auto* graphics = runtime() ? runtime()->graphics_system() : nullptr;
    auto* presenter = graphics ? graphics->presenter() : nullptr;
    return presenter ? presenter->GetFrameGenerators() : std::vector<rex::ui::UpscalerInfo>{};
  };
  services.recommended_preset = [this]() -> pinyon_shift::platform::HardwarePreset {
    auto* graphics = runtime() ? runtime()->graphics_system() : nullptr;
    auto* provider = graphics ? graphics->provider() : nullptr;
    return pinyon_shift::platform::RecommendHardwarePreset(
        pinyon_shift::platform::ProbeActiveGpu(provider));
  };
  services.save_photo = [this] {
    pinyon_shift::ui::SavePhoto(runtime() && runtime()->graphics_system()
                                    ? runtime()->graphics_system()->presenter()
                                    : nullptr);
  };
  host_ui_->Open(pinyon_shift::ui::CreateSettingsMenu(*host_ui_, *host_config_, services));
}

void PinyonShiftApp::UpdateHorPlus() {
  float scale = 1.0f;
  if (REXCVAR_GET(pinyon_shift_hor_plus) && window()) {
    const uint32_t width = window()->GetActualPhysicalWidth();
    const uint32_t height = window()->GetActualPhysicalHeight();
    if (width && height) {
      scale = std::max(1.0f, (float(width) / float(height)) / (16.0f / 9.0f));
    }
  }
  PinyonShiftSetViewportAspectScale(scale);
  // The HUD keeps 16:9 proportions in the stretched image; 16:9 screens do not squeeze.
  rex::cvar::SetFlagByName("fh1_hud_squeeze",
                           fmt::format("{:.6f}", map_view_open_ ? 1.0f : scale));
  pinyon_shift::diagnostics::RecordEvent("display.hor_plus",
                                         {{"scale", fmt::format("{:.4f}", scale)}});
}

void PinyonShiftApp::ApplyMapView(bool open) {
  map_view_open_ = open;
  if (auto* graphics = runtime() ? runtime()->graphics_system() : nullptr) {
    if (auto* presenter = graphics->presenter()) {
      const bool xenos_mode =
          (rex::cvar::GetFlagByName("pinyon_shift_native_renderer") == "xenos");
      presenter->SetGuestOutputForceLetterbox(xenos_mode && open);
    }
  }
  if (host_ui_) host_ui_->HudChanged();  // the tracked achievement's chip
  // The HUD scale (#520) is for the gameplay HUD; the map's and the menus'
  // screens are drawn through the same HUD view and keep their size.
  rex::cvar::SetFlagByName("fh1_hud_scale_suspended", open ? "true" : "false");
  if (!REXCVAR_GET(pinyon_shift_hor_plus)) return;
  // Wider View stretches the widened gameplay frame over the window; the
  // title's 16:9 screens (menus, Autoshow, map) are letterboxed (#363).
  rex::cvar::SetFlagByName("present_letterbox", open ? "true" : "false");
  UpdateHorPlus();
  pinyon_shift::diagnostics::RecordEvent("display.hor_plus_view", {{"wide", open ? "0" : "1"}});
}

#if !defined(__ANDROID__)
void PinyonShiftApp::ToggleFrameInspector() {
  if (frame_inspector_ && frame_inspector_->is_open()) {
    frame_inspector_.reset();
    return;
  }
  auto* graphics = runtime() ? runtime()->graphics_system() : nullptr;
  if (!graphics || !imgui_drawer() || !immediate_drawer()) return;
  frame_inspector_ = std::make_unique<pinyon_shift::ui::FrameInspector>(
      *imgui_drawer(), *immediate_drawer(), *graphics,
      REXCVAR_GET(fh1_frame_inspector_replay));
}
#endif

void PinyonShiftApp::OnPostSetup() {
#if !defined(__ANDROID__)
  rex::ui::RegisterBind("bind_frame_inspector", "Ctrl+F8", "Toggle the desktop frame inspector",
                        [this] { ToggleFrameInspector(); });
  if (REXCVAR_GET(fh1_frame_inspector) || REXCVAR_GET(fh1_frame_inspector_replay))
    ToggleFrameInspector();
#endif
  // Launcher DLC selection is shared by normal and isolated modded profiles.
  // Saved games still use the active user root chosen in OnConfigurePaths.
  runtime()->kernel_state()->content_manager()->SetMarketplaceRoot(
      LongHostPath(pinyon_shift::diagnostics::StateRoot() / "user"));
  if (window() && !resize_listener_added_) {
    window()->AddListener(&resize_listener_);
    resize_listener_added_ = true;
  }
#if !defined(__ANDROID__)
  // The pointer hides over the game window after a few idle seconds and
  // comes back when the mouse moves (#1076). Mouse capture hides it and
  // then restores this.
  if (window()) {
    window()->app_context().CallInUIThreadDeferred([this] {
      if (window()) window()->SetCursorVisibility(rex::ui::Window::CursorVisibility::kAutoHidden);
    });
  }
#endif
  rex::cvar::RegisterChangeCallback("pinyon_shift_hor_plus",
                                    [this](std::string_view, std::string_view) {
                                      if (window()) {
                                        window()->app_context().CallInUIThreadDeferred(
                                            [this] { ApplyMapView(map_view_open_); UpdateHorPlus(); });
                                      }
                                    });
  PinyonShiftSetForceLetterboxCallback([this](bool force) {
    if (auto* graphics = runtime() ? runtime()->graphics_system() : nullptr) {
      if (auto* presenter = graphics->presenter()) {
        const bool xenos_mode =
            (rex::cvar::GetFlagByName("pinyon_shift_native_renderer") == "xenos");
        presenter->SetGuestOutputForceLetterbox(xenos_mode && force);
      }
    }
  });
  pinyon_shift::guest_native::SetLoadingScreenShownCallback([this]() {
    if (auto* graphics = runtime() ? runtime()->graphics_system() : nullptr) {
      if (auto* presenter = graphics->presenter()) {
        const bool xenos_mode =
            (rex::cvar::GetFlagByName("pinyon_shift_native_renderer") == "xenos");
        presenter->SetGuestOutputForceLetterbox(xenos_mode);
      }
    }
  });
  rex::cvar::RegisterChangeCallback(
      "pinyon_shift_native_renderer", [this](std::string_view, std::string_view) {
        if (window()) {
          window()->app_context().CallInUIThreadDeferred([this] { ApplyMapView(map_view_open_); });
        }
      });
  rex::cvar::RegisterChangeCallback(
      "pinyon_shift_touch_controls_mode", [](std::string_view, std::string_view val) {
        pinyon_shift::ui::TouchPad::Get().SetMode(pinyon_shift::ui::TouchPad::ParseMode(
            val, REXCVAR_GET(pinyon_shift_touch_controls)));
      });
  ApplyMapView(true);
  // WINDOWS HDR switched in the menu applies at once.
  rex::cvar::RegisterChangeCallback("pinyon_shift_windows_hdr",
                                    [this](std::string_view, std::string_view value) {
                                      if (!window()) return;
                                      const bool on = value == "true";
                                      window()->app_context().CallInUIThreadDeferred([this, on] {
                                        if (on) {
                                          TurnOnWindowsHdr(window() ? window()->GetNativeWindowHandle()
                                                                    : nullptr);
                                        } else {
                                          pinyon_shift::platform::RestoreDisplayHdr();
                                        }
                                      });
                                    });
  // Until the player has a car, DualSense trigger effects stay slack.
  if (auto* input = runtime() ? dynamic_cast<rex::input::InputSystem*>(runtime()->input_system())
                              : nullptr) {
    input->SetFeedbackDriving(false);
    input->SetPhysicalGamepadActivityCallback(
        [] { pinyon_shift::ui::TouchPad::Get().OnGamepadInput(); });
  }
  // The title-frame hook then sets it each frame from the player's car and
  // this same gameplay-view switch.
  PinyonShiftSetMapViewCallback([this](bool open) {
    if (window()) {
      window()->app_context().CallInUIThreadDeferred([this, open] { ApplyMapView(open); });
    }
  });
  rex::ui::RegisterBind("bind_game_menu", pinyon_shift::config::kGameMenuKeys,
                        "Open the in-game settings menu",
                        [this] { ToggleGameMenu(); });
#if defined(__ANDROID__)
  // Android's Back (the button or gesture; a key to the app) opens SETTINGS
  // when no host menu is up, so a player with only a touch screen reaches
  // them; inside the menus the host UI takes it first and steps back.
  rex::ui::RegisterBind("bind_android_back", "Escape", "Android Back: open the settings menu",
                        [this] {
                          if (!host_ui_ || !host_ui_->is_open()) {
                            OpenSettingsMenu();
                          }
                        });
#endif
  pinyon_shift::cheats::InstallChangeLog();
  // A one-shot save edit or a live credits set applied: clear its setting so
  // the next start (and, for the credits, the next profile load) keeps the
  // player's own progress.
  pinyon_shift::cheats::SetAppliedCallback([this](std::string_view setting) {
    if (!window()) return;
    window()->app_context().CallInUIThreadDeferred([this, name = std::string(setting)] {
      if (name == "cheat_set_credits") {
        rex::cvar::SetFlagByName(name, "-1");
      }
      if (host_config_ && host_config_->Load()) {
        // The credits take -1 for "leave them", the string settings "" (a
        // quoted empty string: a bare `name = ` is invalid TOML, and the SDK
        // then loads none of the file's settings).
        host_config_->Set(name, name == "cheat_set_credits" ? "-1" : "\"\"");
        if (!host_config_->Save()) {
          REXLOG_ERROR("Cheats: could not clear {} in {}", name, rex::path_to_utf8(host_config_->path()));
        }
      }
    });
  });
  // Reclaim F7 from the SDK's ImGui achievements overlay for the unified
  // Cheats menu, and keep Achievements reachable on Shift+F7 (as well as
  // F6 > ACHIEVEMENTS). Use a distinct bind name ("bind_achievements_menu")
  // so rex::cvar::RegisterFlag does not mirror the SDK's already-registered
  // "bind_achievements" = "F7" value back onto our Shift+F7 entry.
  rex::ui::UnregisterBind("bind_achievements");
  rex::ui::RegisterBind("bind_achievements_menu", "Shift+F7",
                        "Open the Achievements menu", [this] {
    if (host_ui_ && host_ui_->is_open()) {
      host_ui_->Close();
    } else if (EnsureHostUi()) {
      host_ui_->Open(CreateAchievementsMenu());
    }
  });
  rex::ui::RegisterBind("bind_cheats", pinyon_shift::config::kCheatsKeys,
                        "Open the unified Cheats menu", [this] {
    if (host_ui_ && host_ui_->is_open()) {
      host_ui_->Close();
    } else if (EnsureHostUi() && host_config_) {
      host_ui_->Open(pinyon_shift::ui::CreateCheatsMenu(*host_ui_, *host_config_));
    }
  });
  rex::ui::RegisterBind("bind_photo", pinyon_shift::config::kPhotoKeys,
                        "Save the current frame as a PNG photo", [this] {
    pinyon_shift::ui::SavePhoto(runtime() && runtime()->graphics_system()
                                    ? runtime()->graphics_system()->presenter()
                                    : nullptr);
  });
  rex::ui::RegisterBind("bind_hud", pinyon_shift::config::kHudKeys,
                        "Hide or show the HUD (for screenshots)", [] { pinyon_shift::hud::Toggle(); });
  rex::ui::RegisterBind("bind_music_next", pinyon_shift::config::kMusicNextKeys,
                        "Your music: next track", [] { pinyon_shift::music::Next(); });
  rex::ui::RegisterBind("bind_music_previous", pinyon_shift::config::kMusicPreviousKeys,
                        "Your music: previous track", [] { pinyon_shift::music::Previous(); });
  rex::ui::RegisterBind("bind_quit", pinyon_shift::config::kQuitKeys, "Quit the game",
                        [this] { QuitFromMenu(); });
  auto toggle_fullscreen = [this] {
    const bool fullscreen = !REXCVAR_GET(fullscreen);
    rex::cvar::SetFlagByName("fullscreen", fullscreen ? "true" : "false");
    if (host_config_ && host_config_->Load()) {
      host_config_->Set("fullscreen", fullscreen ? "true" : "false");
      host_config_->Save();
    }
  };
  const bool session_rec_enabled =
      (rex::cvar::GetFlagByName("pinyon_shift_session_record") == "true");
  rex::ui::RegisterBind("bind_fullscreen",
                        session_rec_enabled ? "Alt+Return" : pinyon_shift::config::kFullscreenKeys,
                        "Toggle fullscreen", toggle_fullscreen);
  auto toggle_renderer = [this] {
    if (pinyon_shift::native_renderer::forzatech_bridge::IsDualCaptureActive()) {
      PostToast("3D RENDERER", "Capture in progress", "Wait for dual capture to finish");
      return;
    }
    const auto cur = rex::cvar::GetFlagByName("pinyon_shift_native_renderer");
    const bool to_native = (cur != "native");
    const std::string next = to_native ? "native" : "xenos";
    rex::cvar::SetFlagByName("pinyon_shift_native_renderer", next);
    if (host_config_ && host_config_->Load()) {
      host_config_->Set("pinyon_shift_native_renderer", pinyon_shift::config::Quote(next));
      host_config_->Save();
    }
    PostToast("3D RENDERER", to_native ? "Native ForzaTech" : "Xenos (Xbox 360)",
              to_native && !pinyon_shift::native_renderer::forzatech_bridge::IsNativeActive()
                  ? "Priming native scene..."
                  : "Switched live");
  };
  auto capture_dual_pair = [this] {
    if (host_ui_ && host_ui_->is_open()) {
      host_ui_->Close();
    }
    auto* presenter = (runtime() && runtime()->graphics_system())
                          ? runtime()->graphics_system()->presenter()
                          : nullptr;
    bool deep = false;
#if defined(_WIN32)
    deep = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
#endif
    pinyon_shift::ui::SaveSessionBookmark(
        presenter, deep, false,
        [this](std::string heading, std::string title, std::string detail) {
          PostToast(std::move(heading), std::move(title), std::move(detail));
        });
  };
  auto capture_deep_pair = [this] {
    if (host_ui_ && host_ui_->is_open()) {
      host_ui_->Close();
    }
    auto* presenter = (runtime() && runtime()->graphics_system())
                          ? runtime()->graphics_system()->presenter()
                          : nullptr;
    pinyon_shift::ui::SaveSessionBookmark(
        presenter, true, false,
        [this](std::string heading, std::string title, std::string detail) {
          PostToast(std::move(heading), std::move(title), std::move(detail));
        });
  };
  auto capture_audio_clip = [this] {
    pinyon_shift::ui::SaveSessionBookmark(
        nullptr, false, true,
        [this](std::string heading, std::string title, std::string detail) {
          PostToast(std::move(heading), std::move(title), std::move(detail));
        });
  };
  rex::ui::RegisterBind("bind_renderer_toggle", pinyon_shift::config::kRendererToggleKeys,
                        "Toggle live between Xenos and Native ForzaTech renderers",
                        toggle_renderer);
  // Register Shift+F12 BEFORE F12 so modifier chords are never shadowed by bare F12.
  rex::ui::RegisterBind("bind_session_capture_deep", "Shift+F12",
                        "Capture deep RE bookmark (depth + manifest + paired 10 s audio)",
                        capture_deep_pair);
  rex::ui::RegisterBind("bind_renderer_capture", pinyon_shift::config::kRendererCaptureKeys,
                        "Capture paired Xenos + Native bug-report screenshots",
                        capture_dual_pair);
  pinyon_shift::ui::InstallDebugHudPanel(
      {toggle_renderer, capture_dual_pair, capture_deep_pair, capture_audio_clip});
  rex::ui::RegisterBind(
      "bind_cpu_profiler_dump", pinyon_shift::config::kCpuProfilerDumpKeys,
      "Dump CPU Profiler Mode JSON/CSV spike report", [this] {
        if (!pinyon_shift::diagnostics::IsCpuProfilerEnabled()) {
          PostToast("CPU PROFILER", "Profiler is OFF", "Press Shift+F3 to enable first");
          return;
        }
        pinyon_shift::diagnostics::RequestCpuProfilerDump("hotkey");
        PostToast("CPU PROFILER", "Spike report queued", "Writing JSON/CSV to logs/");
      });
  rex::ui::RegisterBind(
      "bind_cpu_profiler", pinyon_shift::config::kCpuProfilerKeys,
      "Toggle live CPU Profiler Mode (zero overhead when off)", [this] {
        const bool next = !pinyon_shift::diagnostics::IsCpuProfilerEnabled();
        pinyon_shift::diagnostics::SetCpuProfilerEnabled(next);
        if (next) {
          PostToast("CPU PROFILER", "ON (Shift+F3)", "Tracking per-stage CPU + world spikes");
        } else {
          const std::string dumped = pinyon_shift::diagnostics::LastCpuProfilerDumpPath();
          const std::string fname =
              dumped.empty() ? "No frames captured"
                             : std::filesystem::path(dumped).filename().string();
          PostToast("CPU PROFILER", "OFF — Report Saved", fname);
        }
      });
  if (window()) {
    window()->app_context().CallInUIThreadDeferred([this] {
      if (!cpu_profiler_overlay_ && imgui_drawer()) {
        cpu_profiler_overlay_ = pinyon_shift::ui::CreateCpuProfilerOverlay(imgui_drawer());
      }
    });
  }
  if (session_rec_enabled) {
    // Route F11 to audio-only 10 s paired clip while recording (Alt+Return stays fullscreen).
    rex::ui::RegisterBind("bind_session_audio_clip", "F11",
                          "Capture paired 10 s audio-only clip when session recording is active",
                          capture_audio_clip);
    pinyon_shift::diagnostics::StartPlaytestSession();
    if (window()) {
      window()->app_context().CallInUIThreadDeferred(
          [this, capture_dual_pair, capture_deep_pair, capture_audio_clip] {
            if (!session_overlay_ && imgui_drawer()) {
              session_overlay_ = pinyon_shift::ui::CreateSessionOverlay(
                  imgui_drawer(),
                  runtime() ? static_cast<rex::input::InputSystem*>(runtime()->input_system())
                            : nullptr,
                  {capture_dual_pair, capture_deep_pair, capture_audio_clip});
            }
          });
    }
  }
  // ResizeBuffers cannot toggle tearing: a changed preference makes the
  // presenter recreate its swap chain on the next surface update, which is
  // requested outside any drawing.
  rex::cvar::RegisterChangeCallback(
      "d3d12_allow_variable_refresh_rate_and_tearing", [this](std::string_view, std::string_view) {
        if (!window()) {
          return;
        }
        window()->app_context().CallInUIThreadDeferred([this] {
          if (runtime() && runtime()->graphics_system() &&
              runtime()->graphics_system()->presenter()) {
            runtime()->graphics_system()->presenter()->OnSurfaceResizeFromUIThread();
          }
        });
      });
  // The Vulkan presenter picks its present mode from vsync (#539) when it
  // creates the swapchain, which the surface update does.
  rex::cvar::RegisterChangeCallback("vsync", [this](std::string_view, std::string_view) {
    if (!window()) {
      return;
    }
    window()->app_context().CallInUIThreadDeferred([this] {
      if (runtime() && runtime()->graphics_system() &&
          runtime()->graphics_system()->presenter()) {
        runtime()->graphics_system()->presenter()->OnSurfaceResizeFromUIThread();
      }
    });
  });
  // SETTINGS in the pause menu (NP-1.5): the hook runs on the guest thread.
  PinyonShiftSetPauseSettingsHandler([this] {
    if (window()) {
      window()->app_context().CallInUIThreadDeferred([this] { OpenSettingsMenu(); });
    }
  });
  if (!enabled_mods_.empty()) {
    pinyon_shift::mod::HostServices services;
    services.config = host_config_.get();
    services.post_to_ui = [this](std::function<void()> task) {
      if (window()) {
        window()->app_context().CallInUIThreadDeferred(std::move(task));
      }
    };
    pinyon_shift::mod::LoadMods(pinyon_shift::diagnostics::StateRoot(), enabled_mods_,
                                std::move(services));
    // DLC a loaded mod cannot run with (the XE mod and Rally) stays installed
    // but hidden from the title.
    if (auto hidden = pinyon_shift::mod::HiddenDlc(); !hidden.empty()) {
      std::string packages;
      for (const auto& package : hidden) packages += (packages.empty() ? "" : ",") + package;
      runtime()->kernel_state()->content_manager()->SetHiddenMarketplacePackages(
          std::move(hidden));
      pinyon_shift::diagnostics::RecordEvent("mod.dlc.hidden", {{"packages", packages}});
    }
    if (auto shaders = pinyon_shift::mod::ShaderRoots(); !shaders.empty()) {
      std::string dirs;
      for (const auto& root : shaders) dirs += (dirs.empty() ? "" : ";") + rex::path_to_utf8(root);
      if (const auto configured = rex::cvar::GetFlagByName("vulkan_shader_override_dirs");
          !configured.empty()) dirs += ";" + configured;
      rex::cvar::SetFlagByName("vulkan_shader_override_dirs", dirs);
      pinyon_shift::diagnostics::RecordEvent("mod.shaders", {{"dirs", dirs}});
    }
    // Mods' texture replacements, ahead of any folders already configured.
    if (auto textures = pinyon_shift::mod::TextureRoots(); !textures.empty()) {
      std::string dirs;
      for (const auto& root : textures) dirs += (dirs.empty() ? "" : ";") + rex::path_to_utf8(root);
      // Defined in the GPU module, so read by name.
      if (const std::string configured = rex::cvar::GetFlagByName("texture_replacement_dirs");
          !configured.empty()) {
        dirs += ";" + configured;
      }
      rex::cvar::SetFlagByName("texture_replacement_dirs", dirs);
      pinyon_shift::diagnostics::RecordEvent("mod.textures", {{"dirs", dirs}});
    }
  }
  // Owned DLC overlays do not activate mods or select the modded save tree.
  // Explicit mods remain ahead of the built-in assets in the overlay order.
  auto overlays = pinyon_shift::mod::OverlayRoots();
  if constexpr (pinyon_shift::fh1::kTitleUpdateV4) {
    auto updates = pinyon_shift::mod::OverlayRoots("update");
    if (!updates.empty()) {
      auto overlay = std::make_unique<pinyon_shift::mod::OverlayDevice>(
          "\\Device\\Harddisk0\\PartitionUpdate",
          pinyon_shift::diagnostics::StateRoot() / "title-update-v4", std::move(updates));
      if (!overlay->Initialize() || !runtime()->file_system()->ReplaceDevice(std::move(overlay))) {
        REXLOG_ERROR("Could not mount the title-update mod overlays");
        pinyon_shift::diagnostics::RecordEvent("mod.update.overlay_error");
      } else {
        pinyon_shift::diagnostics::RecordEvent("mod.update.overlay_mounted");
      }
    }
  }
  // Snapshot disc/mod overlays for Shift Engine native audio BEFORE audio_mix::Prepare
  // injects generated/audio-mix (native audio applies live pinyon_shift_mix_* bus gains directly).
  std::vector<std::filesystem::path> forzatech_overlays = overlays;
  // The audio mixer's copy of the levels, made from the mods' or the disc's.
  {
    auto sources = overlays;
    sources.push_back(game_data_root());
    if (auto mix = pinyon_shift::audio_mix::Prepare(pinyon_shift::diagnostics::StateRoot(),
                                                    sources)) {
      overlays.insert(overlays.begin(), std::move(*mix));
    }
  }
  if (!overlays.empty()) {
    for (auto& root : overlays) root = LongHostPath(root);
    constexpr const char* kGameMount = "\\Device\\Harddisk0\\Partition1";
    auto overlay = std::make_unique<pinyon_shift::mod::OverlayDevice>(
        kGameMount, game_data_root(), std::move(overlays));
    if (overlay->Initialize() && runtime()->file_system()->ReplaceDevice(std::move(overlay))) {
      pinyon_shift::diagnostics::RecordEvent("mod.overlay.mounted");
    } else {
      REXLOG_ERROR("Could not mount the game file overlays");
    }
  }
  if (REXCVAR_GET(pinyon_shift_save_backups)) {
    save_backups_ = std::make_unique<pinyon_shift::SaveBackups>(
        pinyon_shift::diagnostics::StateRoot() / "user",
        pinyon_shift::diagnostics::StateRoot() / "backups" / "saves",
        size_t(std::max(1, REXCVAR_GET(pinyon_shift_save_backup_slots))));
    // Each snapshot is a copy of the saves taken while they were still, so
    // sync publishes from it, never from files the title may be writing.
    if (save_sync_) {
      save_backups_->SetOnSnapshot(
          [sync = save_sync_.get()](const std::filesystem::path& copy) { sync->Export(copy); });
    }
    save_backups_->Start();
  }
  if (save_sync_) {
    save_sync_->Watch([this](const std::vector<pinyon_shift::SaveSync::Remote>& news,
                             bool first_poll) {
      if (first_poll) {
        if (sync_startup_.folder_unavailable) {
          PostToast("SAVE SYNC", "THE SYNC FOLDER IS NOT REACHABLE",
                    "This session's progress stays on this device");
          return;
        }
        if (!sync_startup_.imported_from.empty()) {
          PostToast("SAVE SYNC", "LOADED THE SAVE FROM " + sync_startup_.imported_from,
                    "This device's previous save is in SAVE BACKUPS");
        }
      }
      for (const auto& remote : news) {
        if (remote.relation == pinyon_shift::SaveSync::Relation::kDiverged) {
          PostToast("SAVE SYNC", "YOUR SAVE ALSO CHANGED ON " + remote.device_name,
                    "Choose which to keep: SETTINGS > PROFILE > SAVE SYNC");
        } else {
          PostToast("SAVE SYNC", "A NEWER SAVE FROM " + remote.device_name + " IS WAITING",
                    "It loads when the game next starts");
        }
      }
    });
  }
  // Now, not on first use, so the title's first message box already gets
  // the host dialogs.
  if (window()) {
    window()->app_context().CallInUIThreadDeferred([this] {
      EnsureHostUi();
      pinyon_shift::mod::NotifyCreateDialogs();
    });
  }
  pinyon_shift::music::Install([this](std::function<void()> task) {
    if (window()) window()->app_context().CallInUIThreadDeferred(std::move(task));
  });
  pinyon_shift::cvar_cycle::Start();
  pinyon_shift::ui::ApplyMasterVolume();
  rex::cvar::RegisterChangeCallback(
      "pinyon_shift_master_volume",
      [](std::string_view, std::string_view) { pinyon_shift::ui::ApplyMasterVolume(); });
  pinyon_shift::diagnostics::RefreshCrashReporter();
  rex::kernel::xboxkrnl::SetGuestFileOpenObserver(&PinyonShiftObserveGuestFileOpen);
  pinyon_shift::native_renderer::InstallGuestOutputRenderer(
      runtime() ? runtime()->graphics_system() : nullptr);
  pinyon_shift::native_renderer::InstallShaderCapture(
      runtime() ? runtime()->graphics_system() : nullptr);
  if (!REXCVAR_GET(pinyon_shift_precompile_aot_shaders)) {
    pinyon_shift::native_renderer::forzatech_bridge::MountConfig ft_mount;
    ft_mount.game_root = game_data_root();
    const auto& state_root = pinyon_shift::diagnostics::StateRoot();
    std::error_code ec;
    const auto tu_dir = pinyon_shift::fh1::kTitleUpdateV4 ? (state_root / "title-update-v4")
                                                          : (state_root / "update");
    if (std::filesystem::exists(tu_dir, ec)) ft_mount.tu_path = tu_dir;
    const auto dlc_dir = state_root / "dlc";
    if (std::filesystem::exists(dlc_dir, ec)) ft_mount.dlc_dir = dlc_dir;
    ft_mount.mod_roots = std::move(forzatech_overlays);
    pinyon_shift::native_renderer::forzatech_bridge::Install(
        runtime() ? runtime()->graphics_system() : nullptr, ft_mount);
    pinyon_shift::native_audio::forzatech_audio_bridge::MountConfig ft_audio_mount;
    ft_audio_mount.game_root = ft_mount.game_root;
    ft_audio_mount.tu_path = ft_mount.tu_path;
    ft_audio_mount.dlc_dir = ft_mount.dlc_dir;
    ft_audio_mount.cache_dir = state_root / "cache" / "shift-audio";
    ft_audio_mount.mod_roots = ft_mount.mod_roots;
    ft_audio_mount.input_system =
        runtime() ? static_cast<rex::input::InputSystem*>(runtime()->input_system()) : nullptr;
    pinyon_shift::native_audio::forzatech_audio_bridge::Install(ft_audio_mount);
  }
#if REX_HAS_VULKAN
  if (auto* graphics = runtime() ? runtime()->graphics_system() : nullptr) {
    if (auto* provider = dynamic_cast<rex::ui::vulkan::VulkanProvider*>(
            graphics->provider())) {
      if (auto* device = provider->vulkan_device()) {
        const auto& properties = device->properties();
        pinyon_shift::diagnostics::RecordEvent(
            "graphics.device.selected",
            {{"backend", "vulkan"},
             {"name", properties.deviceName},
             {"vendor_id", std::to_string(properties.vendorID)},
             {"device_id", std::to_string(properties.deviceID)},
             {"api_version", std::to_string(properties.apiVersion)},
             {"driver_version", std::to_string(properties.driverVersion)}});
        if (config_created_) {
          ApplyFirstRunHardwareDefaults(*device);
        }
      }
    }
  }
#endif
  pinyon_shift::guest_native::RetireGuestCode(runtime() ? runtime()->memory() : nullptr);
  pinyon_shift::diagnostics::RecordEvent(
      "runtime.setup.complete",
      {{"memory", runtime() && runtime()->memory() ? "1" : "0"},
       {"vfs", runtime() && runtime()->file_system() ? "1" : "0"},
       {"kernel", runtime() && runtime()->kernel_state() ? "1" : "0"},
       {"graphics", runtime() && runtime()->graphics_system() ? "1" : "0"},
       {"audio", runtime() && runtime()->audio_system() ? "1" : "0"},
       {"input", runtime() && runtime()->input_system() ? "1" : "0"}});
}

#if REX_HAS_VULKAN
void PinyonShiftApp::ApplyFirstRunHardwareDefaults(const rex::ui::vulkan::VulkanDevice& device) {
  // LS-1.5: a new config starts at LOW-SPEC 60. A discrete GPU with 6 GB or
  // more of its own memory, 6 or more logical cores and a display of 120 Hz
  // or faster start at PERFORMANCE 120 instead. Only on the launch that
  // created the config, so a player's own choices are never changed.
  const auto& functions = device.vulkan_instance()->functions();
  VkPhysicalDeviceProperties properties = {};
  functions.vkGetPhysicalDeviceProperties(device.physical_device(), &properties);
  VkPhysicalDeviceMemoryProperties memory = {};
  functions.vkGetPhysicalDeviceMemoryProperties(device.physical_device(), &memory);
  uint64_t device_local = 0;
  for (uint32_t i = 0; i < memory.memoryHeapCount; ++i) {
    if (memory.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
      device_local = std::max(device_local, uint64_t(memory.memoryHeaps[i].size));
    }
  }
  const bool discrete = properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
  const unsigned cores = rex::thread::logical_processor_count();
  const double refresh = REXCVAR_GET(video_mode_refresh_rate);
  const bool capable = discrete && device_local >= (uint64_t(6) << 30) && cores >= 6 &&
                       refresh >= 119.0;
  std::vector<std::pair<const char*, const char*>> settings;
  // Only apply legacy Xenos FSR 1 / 120 Hz first-run overrides when running
  // Xenos; Native ForzaTech already applied its tier preset in
  // OnPostLoadXexImage() via ApplyRecommendedDefaultsIfUnset().
  const bool native_active = rex::cvar::GetFlagByName("pinyon_shift_native_renderer") != "xenos";
  if (capable && !native_active) {
    settings = {{"present_effect", "\"fsr\""}, {"pinyon_shift_fh1_render_fps_limit", "120"}};
  }
  // Written to the config only: settings that need a restart, because the
  // shader translator and pipeline cache have read them by now.
  std::vector<std::pair<const char*, const char*>> next_launch;
#if defined(_WIN32)
  // The new config has LOW-SPEC 60's shader translation settings; PERFORMANCE
  // 120 sets the SDK's desktop defaults (settings_menu.cpp, GRAPHICS PRESET),
  // from the second launch.
  if (capable) {
    next_launch = {{"spirv_specialize_texture_signs", "false"},
                   {"spirv_fast_pixel_math", "false"},
                   {"spirv_implicit_lod_2d", "false"}};
  }
#endif
  // MALI_BACKLOG MT-1.6: an Arm Mali GPU starts at SCENE SHADING > COARSE.
  // Its frame is decided by fragment work in the scene; coarse shading saved
  // 2.0-2.5 ms of a 20-23 ms frame on a Mali-G720 (Galaxy Tab S10 Ultra).
  const bool mali_coarse = REX_PLATFORM_ANDROID && properties.vendorID == 0x13B5 &&
                           device.properties().pipelineFragmentShadingRate;
  if (mali_coarse) {
    settings.push_back(
        {"fh1_coarse_shading",
         "\"1024/32/4x/d1+0/32/4x/c3=2x2,0/16/1x/d1+720/16/1x/c0=2x2\""});
    settings.push_back({"fh1_coarse_shading_alpha_test", "true"});
  }
  if ((!settings.empty() || !next_launch.empty()) && host_config_ && host_config_->Load()) {
    for (const auto& [name, literal] : settings) {
      host_config_->Set(name, literal);
      std::string value = literal;
      std::erase(value, '"');
      rex::cvar::SetFlagByName(name, value);
    }
    for (const auto& [name, literal] : next_launch) {
      host_config_->Set(name, literal);
    }
    if (!host_config_->Save()) {
      REXLOG_ERROR("Settings: could not write {}", rex::path_to_utf8(host_config_->path()));
    }
  }
  pinyon_shift::diagnostics::RecordEvent(
      "config.first_run.preset",
      {{"preset", capable ? "performance_120" : "low_spec_60"},
       {"discrete", discrete ? "1" : "0"},
       {"device_local_mb", std::to_string(device_local >> 20)},
       {"logical_cores", std::to_string(cores)},
       {"refresh_hz", fmt::format("{:.0f}", refresh)},
       {"coarse_shading", mali_coarse ? "1" : "0"}});
}
#endif

std::unique_ptr<rex::ui::ImGuiDialog> PinyonShiftApp::CreateAchievementsOverlay() {
  if (host_ui_ && host_ui_->is_open()) {
    host_ui_->Close();
  } else if (EnsureHostUi()) {
    host_ui_->Open(CreateAchievementsMenu());
  }
  return nullptr;
}

bool PinyonShiftApp::EnsureAchievementUi() {
  if (!achievement_ui_state_ || !runtime() || !runtime()->kernel_state()) {
    return false;
  }
  if (!achievement_icons_) {
    if (!immediate_drawer()) return false;
    // Installed packages sit under the user tree by title (spa.bin there
    // carries 1000 Club's icons).
    char title[16]{};
    std::snprintf(title, sizeof(title), "%08X", runtime()->kernel_state()->title_id());
    achievement_icons_ = std::make_unique<pinyon_shift::ui::AchievementIcons>(
        *immediate_drawer(),
        runtime()->user_data_root() / "0000000000000000" / title / "00000002");
  }
  return true;
}

std::unique_ptr<pinyon_shift::hostui::MenuScreen> PinyonShiftApp::CreateAchievementsMenu() {
  if (!EnsureAchievementUi()) {
    return nullptr;
  }
  return pinyon_shift::ui::CreateAchievementsScreen(achievements(), achievement_icons_.get(),
                                                    *achievement_ui_state_);
}

void PinyonShiftApp::ShowUnlock(const rex::system::AchievementInfo& achievement) {
  namespace ach = pinyon_shift::achievements;
  using Spec = pinyon_shift::hostui::HostUi::ToastSpec;
  if (!EnsureHostUi() || !EnsureAchievementUi()) {
    return;
  }
  const auto meta = ach::FindAchievementMeta(achievement.id);
  uint32_t earned = 0, available = 0;
  size_t category_count = 0, category_done = 0;
  for (const auto& info : achievements().ListAchievements()) {
    const bool unlocked = achievements().IsUnlocked(info.id);
    const auto info_meta = ach::FindAchievementMeta(info.id);
    const bool can_earn = unlocked || !info_meta ||
                          info_meta->availability == ach::Availability::kAvailable;
    if (can_earn) available += info.gamerscore;
    if (unlocked) earned += info.gamerscore;
    if (meta && info_meta && info_meta->category == meta->category && can_earn) {
      ++category_count;
      category_done += unlocked ? 1 : 0;
    }
  }
  Spec spec;
  const bool large = achievement.gamerscore >= 50;
  spec.style = large ? Spec::Style::kLarge : Spec::Style::kAchievement;
  spec.heading = ach::Tr(ach::Text::kToastUnlocked);
  spec.title = UpperText(achievement.label);
  spec.gamerscore = achievement.gamerscore;
  spec.detail = ach::Format(ach::Text::kToastTotal, {std::to_string(earned)});
  spec.icon = achievement_icons_->Get(achievement, false);
  if (large) {
    spec.badge = std::string(ach::StickerFor(achievement.gamerscore));
  }
  host_ui_->ShowToast(std::move(spec));
  if (REXCVAR_GET(pinyon_shift_achievement_sound)) {
    PinyonShiftPlayNotificationSound();
  }
  if (meta && category_count && category_done == category_count) {
    Spec banner;
    banner.style = Spec::Style::kBanner;
    banner.heading = ach::Tr(ach::Text::kToastCategory);
    banner.title = std::string(ach::CategoryName(meta->category));
    banner.detail = ach::Format(ach::Text::kToastCategoryDetail,
                                {std::to_string(category_done), std::to_string(category_count)});
    banner.badge = "Wristbands/HeadlineEvent.xds";
    host_ui_->ShowToast(std::move(banner));
  }
  const int before = ach::CompletionTier(earned - std::min(earned, achievement.gamerscore), available);
  const int after = ach::CompletionTier(earned, available);
  if (after > before && after >= 0) {
    const auto bands = ach::Wristbands();
    const auto& band = bands[size_t(std::min(after, int(bands.size()) - 1))];
    Spec banner;
    banner.style = Spec::Style::kBanner;
    banner.heading = ach::Tr(after == 7 ? ach::Text::kToastEverything : ach::Text::kToastTier);
    banner.title = after == 7 ? std::string(ach::Tr(ach::Text::kToastAllOffline))
                              : ach::Format(ach::Text::kToastWristband,
                                            {ach::BandName(std::min(after, 6))});
    banner.detail =
        ach::Format(ach::Text::kToastGOf, {std::to_string(earned), std::to_string(available)});
    banner.badge = std::string(band.texture);
    banner.badge_uv = ach::kWristbandUv;
    banner.badge_aspect = ach::kWristbandAspect;
    host_ui_->ShowToast(std::move(banner));
  }
  if (achievement_ui_state_->tracked() == achievement.id) {
    achievement_ui_state_->SetTracked(std::nullopt);
    host_ui_->HudChanged();
  }
}

void PinyonShiftApp::ShowProgress(pinyon_shift::achievements::ProgressSource source,
                                  uint32_t previous, uint32_t current) {
  namespace ach = pinyon_shift::achievements;
  using Spec = pinyon_shift::hostui::HostUi::ToastSpec;
  if (!host_ui_ || !runtime() || !runtime()->kernel_state()) {
    return;
  }
  host_ui_->HudChanged();
  if (previous == 0 || current <= previous || !EnsureAchievementUi()) {
    return;  // the first read of a value is not progress
  }
  // At most one milestone a minute, unless it is the tracked achievement's.
  static std::chrono::steady_clock::time_point last_shown{};
  const auto now = std::chrono::steady_clock::now();
  const auto tracked = achievement_ui_state_->tracked();
  for (const auto& meta : ach::AllAchievementMeta()) {
    if (meta.progress != source || meta.target == 0 || current >= meta.target ||
        achievements().IsUnlocked(meta.id)) {
      continue;
    }
    const bool is_tracked = tracked == meta.id;
    if (!is_tracked && (!REXCVAR_GET(pinyon_shift_achievement_milestones) ||
                        now - last_shown < std::chrono::minutes(1))) {
      continue;
    }
    // The highest quarter crossed by this change.
    int crossed = 0;
    for (int quarter = 1; quarter <= 3; ++quarter) {
      const uint32_t mark = (meta.target * uint32_t(quarter) + 3) / 4;
      if (previous < mark && current >= mark) crossed = quarter;
    }
    if (!crossed && !(is_tracked && meta.target <= 10)) {
      continue;  // small targets notify every step when tracked
    }
    const auto info = achievements().FindAchievement(meta.id);
    if (!info) continue;
    Spec spec;
    spec.style = Spec::Style::kMilestone;
    spec.heading = ach::Tr(is_tracked ? ach::Text::kToastTracked : ach::Text::kToastProgress);
    spec.title = UpperText(info->label);
    spec.detail = std::to_string(current) + " / " + std::to_string(meta.target);
    spec.progress = float(current) / float(meta.target);
    spec.icon = achievement_icons_->Get(*info, true);
    host_ui_->ShowToast(std::move(spec));
    last_shown = now;
    pinyon_shift::diagnostics::RecordEvent(
        "achievements.milestone",
        {{"id", std::to_string(meta.id)}, {"value", std::to_string(current)},
         {"target", std::to_string(meta.target)}, {"tracked", is_tracked ? "1" : "0"}});
    break;
  }
}

void PinyonShiftApp::OnPreLaunchModule() {
  rex::cs_scheduler::Actor scheduled(rex::cs_scheduler::kMain);
  pinyon_shift::diagnostics::RefreshCrashReporter();
  pinyon_shift::diagnostics::RecordEvent("guest.launch.begin");
  pinyon_shift::mod::NotifyModuleLaunched();
  PinyonShiftInstallCarChallengeProbe(runtime()->function_dispatcher());
  // The achievements screen's remembered state beside the unlock state, and
  // the tracked achievement's count from the start.
  achievement_ui_state_ = std::make_unique<pinyon_shift::ui::AchievementUiState>(
      runtime()->user_data_root() / "achievements" / "pinyon-shift-ui.toml");
  pinyon_shift::achievements::SetWanted(achievement_ui_state_->tracked().has_value());
  // Unlocks and progress arrive on guest threads; notifications are drawn on
  // the UI thread.
  achievement_listener_ = achievements().RegisterNotificationCallback(
      [this](const rex::system::AchievementEvent& event) {
        if (!window()) {
          return;
        }
        window()->app_context().CallInUIThreadDeferred(
            [this, achievement = event.achievement] { ShowUnlock(achievement); });
      });
  pinyon_shift::achievements::SetChangedCallback(
      [this](pinyon_shift::achievements::ProgressSource source, uint32_t previous,
             uint32_t current) {
        if (!window()) return;
        window()->app_context().CallInUIThreadDeferred(
            [this, source, previous, current] { ShowProgress(source, previous, current); });
      });
  pinyon_shift::achievements::SetFreeRoamCallback([this](bool) {
    if (!window()) return;
    window()->app_context().CallInUIThreadDeferred([this] {
      if (host_ui_) host_ui_->HudChanged();
    });
  });
}

void PinyonShiftApp::OnPostLaunchModule(rex::system::XThread* thread) {
  rex::cs_scheduler::Actor scheduled(rex::cs_scheduler::kMain);
  const std::string thread_id = thread ? std::to_string(thread->thread_id()) : "none";
  pinyon_shift::diagnostics::RecordEvent("guest.thread.prepared", {{"thread_id", thread_id}});
  if (REXCVAR_GET(pinyon_shift_precompile_aot_shaders)) {
    auto* graphics = runtime() ? runtime()->graphics_system() : nullptr;
    aot_precompile_thread_ = std::thread([this, graphics] {
      const auto started = std::chrono::steady_clock::now();
      const uint64_t pipelines = graphics ? graphics->WaitForShaderStoragePrewarm() : 0;
      const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::steady_clock::now() - started)
                                  .count();
      REXLOG_INFO("AOT shader precompilation finished: {} pipelines in {} ms", pipelines,
                  elapsed_ms);
      pinyon_shift::diagnostics::RecordEvent(
          "fh1.aot_precompile.complete",
          {{"pipelines", std::to_string(pipelines)}, {"elapsed_ms", std::to_string(elapsed_ms)}});
      app_context().CallInUIThreadDeferred([this] {
        if (window()) {
          if (OnWindowCloseRequested()) window()->RequestClose();
        } else {
          OnWindowCloseRequested();
          app_context().QuitFromUIThread();
        }
      });
    });
    return;
  }
  pinyon_shift::native_renderer::ApplySceneSize();
  pinyon_shift::fh1_render_test::Start(
      runtime() ? runtime()->graphics_system() : nullptr, &app_context(),
      window(), [this] { OnWindowCloseRequested(); });
}

bool PinyonShiftApp::ShouldStartModuleThread() {
  if (REXCVAR_GET(pinyon_shift_precompile_aot_shaders)) return false;
#if !defined(__ANDROID__)
  if (REXCVAR_GET(fh1_frame_inspector_replay)) return false;
#endif
  // A frame replay drives the GPU on its own; the title stays suspended.
  return rex::cvar::GetFlagByName("fh1_frame_replay").empty();
}

void PinyonShiftApp::OnGuestThreadExit(rex::system::XThread* thread) {
  const std::string thread_id = thread ? std::to_string(thread->thread_id()) : "none";
  pinyon_shift::diagnostics::RecordEvent("guest.thread.exit", {{"thread_id", thread_id}});
}

bool PinyonShiftApp::OnWindowCloseRequested() {
  // ReXGlue 0.9 deliberately hard-exits after accepting a window-close
  // request, so OnDestroy/OnShutdown are not reached on that path. Record the
  // clean qualification boundary before allowing the SDK to terminate.
  pinyon_shift::ui::WaitForBugReportCapture();
  pinyon_shift::diagnostics::FlushCpuProfilerOnShutdown();
  pinyon_shift::diagnostics::StopPlaytestSession();
  pinyon_shift::native_audio::forzatech_audio_bridge::Uninstall();
  pinyon_shift::native_renderer::forzatech_bridge::Uninstall(
      runtime() ? runtime()->graphics_system() : nullptr);
  pinyon_shift::native_renderer::UninstallShaderCapture(
      runtime() ? runtime()->graphics_system() : nullptr);
  // The same hard exit skips everything OnShutdown would do for players' data
  // and mods: finish a photo, stop the backup thread, tell mods.
  pinyon_shift::mod::NotifyShutdown();
  pinyon_shift::ui::WaitForPhoto();
  save_backups_.reset();
  ExportSaveSync();
  pinyon_shift::platform::RestoreDisplayHdr();
  RecordShutdownOnce();
#ifdef PINYON_SHIFT_PGO_GENERATE
  // The SDK's hard exit skips the executable's profile atexit handler.
  const int profile_result = __llvm_profile_dump();
  pinyon_shift::diagnostics::RecordEvent(
      "pgo.profile.dump", {{"result", std::to_string(profile_result)}});
#endif
#if REX_PLATFORM_WIN32
  // ReXApp::OnClosing calls std::_Exit(0), which on Windows calls ExitProcess(0)
  // and runs DllMain(DLL_PROCESS_DETACH) + static destructors on loaded DLLs.
  // Because forzatech_bridge::Uninstall(gs) intentionally skips shift_render_destroy
  // while the swapchain is live to avoid a DWM deadlock in vkDeviceWaitIdle, DLL
  // detach on shift_forzatech_render.dll can hit std::terminate (0xC0000409) on
  // unjoined background worker threads. TerminateProcess cleanly skips DLL detach
  // after all host state, saves, and logs are flushed.
  if (pinyon_shift::native_renderer::forzatech_bridge::IsDllLoaded()) {
    if (runtime() && runtime()->kernel_state()) {
      runtime()->kernel_state()->TerminateTitle();
    }
    if (runtime() && rex::ppc::ProbeActive()) {
      auto path = runtime()->user_data_root() / "logs" / "probe.json";
      if (rex::ppc::ProbeDump(path)) {
        REXLOG_INFO("Probe data written to {}", path.string());
      }
    }
    REXLOG_INFO("Title terminated; hard-exiting process.");
    rex::perf::FlushCsv();
    rex::FlushLogging();
    TerminateProcess(GetCurrentProcess(), 0);
  }
#endif
  return true;
}

void PinyonShiftApp::ExportSaveSync() {
  // The title has stopped: publish the save as it was left (also when
  // backups are off, or a SAVE SYNC choice changed what to publish).
  if (!save_sync_) return;
  save_sync_->StopWatching();
  save_sync_->Export(pinyon_shift::diagnostics::StateRoot() / "user");
  save_sync_.reset();
}

void PinyonShiftApp::PostToast(std::string heading, std::string title, std::string detail) {
  if (!window()) return;
  window()->app_context().CallInUIThreadDeferred(
      [this, heading = std::move(heading), title = std::move(title),
       detail = std::move(detail)]() mutable {
        if (!EnsureHostUi()) return;
        pinyon_shift::hostui::HostUi::ToastSpec spec;
        spec.heading = std::move(heading);
        spec.title = std::move(title);
        spec.detail = std::move(detail);
        host_ui_->ShowToast(std::move(spec));
      });
}

void PinyonShiftApp::OnShutdown() {
  if (aot_precompile_thread_.joinable()) {
    aot_precompile_thread_.join();
  }
  pinyon_shift::cvar_cycle::Stop();
#if !defined(__ANDROID__)
  rex::ui::UnregisterBind("bind_frame_inspector");
  frame_inspector_.reset();
#endif
  pinyon_shift::mod::NotifyShutdown();
  rex::ui::UnregisterBind("bind_game_menu");
  rex::cvar::UnregisterChangeCallbacks("pinyon_shift_hor_plus");
  rex::cvar::UnregisterChangeCallbacks("pinyon_shift_windows_hdr");
  rex::cvar::UnregisterChangeCallbacks("pinyon_shift_native_renderer");
  rex::cvar::UnregisterChangeCallbacks("pinyon_shift_touch_controls_mode");
  if (auto* input = runtime() ? dynamic_cast<rex::input::InputSystem*>(runtime()->input_system())
                              : nullptr) {
    input->SetPhysicalGamepadActivityCallback(nullptr);
  }
  PinyonShiftSetMapViewCallback(nullptr);
  PinyonShiftSetForceLetterboxCallback(nullptr);
  pinyon_shift::guest_native::SetLoadingScreenShownCallback(nullptr);
  if (resize_listener_added_ && window()) {
    window()->RemoveListener(&resize_listener_);
    resize_listener_added_ = false;
  }
  rex::ui::UnregisterBind("bind_fullscreen");
  rex::ui::UnregisterBind("bind_renderer_toggle");
  rex::ui::UnregisterBind("bind_renderer_capture");
  rex::ui::UnregisterBind("bind_session_capture_deep");
  rex::ui::UnregisterBind("bind_session_audio_clip");
  rex::ui::UnregisterBind("bind_cpu_profiler");
  rex::ui::UnregisterBind("bind_cpu_profiler_dump");
  cpu_profiler_overlay_.reset();
  pinyon_shift::ui::UninstallDebugHudPanel();
  rex::ui::UnregisterBind("bind_quit");
  rex::ui::UnregisterBind("bind_photo");
  rex::ui::UnregisterBind("bind_hud");
  rex::ui::UnregisterBind("bind_achievements_menu");
  rex::ui::UnregisterBind("bind_cheats");
  rex::ui::UnregisterBind("bind_music_next");
  rex::ui::UnregisterBind("bind_music_previous");
  pinyon_shift::music::Shutdown();
  pinyon_shift::cheats::SetAppliedCallback(nullptr);
  pinyon_shift::ui::WaitForBugReportCapture();
  pinyon_shift::diagnostics::FlushCpuProfilerOnShutdown();
  pinyon_shift::diagnostics::StopPlaytestSession();
  session_overlay_.reset();
  pinyon_shift::ui::WaitForPhoto();
  PinyonShiftSetPauseSettingsHandler(nullptr);
  rex::cvar::UnregisterChangeCallbacks("d3d12_allow_variable_refresh_rate_and_tearing");
  rex::cvar::UnregisterChangeCallbacks("vsync");
  // Before the presenter, drawer and kernel it uses are torn down.
  if (achievement_listener_ && runtime() && runtime()->kernel_state()) {
    achievements().UnregisterCallback(achievement_listener_);
    achievement_listener_ = 0;
  }
  pinyon_shift::achievements::SetChangedCallback(nullptr);
  pinyon_shift::achievements::SetFreeRoamCallback(nullptr);
  rex::kernel::xam::SetXamUiProvider(nullptr);
  pinyon_shift::mod::SetHudChangedCallback(nullptr);
  xam_dialogs_.reset();
  host_ui_.reset();
  achievement_icons_.reset();
  achievement_ui_state_.reset();
  save_backups_.reset();
  ExportSaveSync();
  pinyon_shift::fh1_render_test::Stop();
  pinyon_shift::ui::WaitForBugReportCapture();
  pinyon_shift::diagnostics::FlushCpuProfilerOnShutdown();
  pinyon_shift::diagnostics::StopPlaytestSession();
  pinyon_shift::native_audio::forzatech_audio_bridge::Uninstall();
  pinyon_shift::native_renderer::forzatech_bridge::Uninstall(
      runtime() ? runtime()->graphics_system() : nullptr);
  pinyon_shift::native_renderer::UninstallShaderCapture(
      runtime() ? runtime()->graphics_system() : nullptr);
  pinyon_shift::native_renderer::UninstallGuestOutputRenderer(
      runtime() ? runtime()->graphics_system() : nullptr);
  pinyon_shift::platform::RestoreDisplayHdr();
  RecordShutdownOnce();
}

void PinyonShiftApp::ReturnToLauncherFromMenu() {
  app_context().CallInUIThread([this] {
#if defined(__ANDROID__)
    OnWindowCloseRequested();
    rex::FlushLogging();
    if (!rex::ui::vulkan::CallAndroidActivityMethod("returnToLauncher") && window()) {
      window()->RequestClose();
    }
#else
    if (window() && OnWindowCloseRequested()) window()->RequestClose();
#endif
  });
}

void PinyonShiftApp::QuitFromMenu() {
  // A programmatic close skips OnWindowCloseRequested, which finishes
  // photos, the last save backup and the HDR switch before the SDK's hard
  // exit; run it first, as the close button does.
  app_context().CallInUIThread([this] {
#if defined(__ANDROID__)
    OnWindowCloseRequested();
    rex::FlushLogging();
    if (!rex::ui::vulkan::CallAndroidActivityMethod("exitApp") && window()) {
      window()->RequestClose();
    }
#else
    if (window() && OnWindowCloseRequested()) window()->RequestClose();
#endif
  });
}

void PinyonShiftApp::RecordShutdownOnce() {
  if (!shutdown_recorded_.exchange(true, std::memory_order_acq_rel)) {
    pinyon_shift::diagnostics::RecordEvent("process.shutdown");
#if !defined(__ANDROID__)
    // Players' data is safe from here. If the SDK's close then stalls (#946:
    // some 0.7.1 closes never reached TerminateTitle), the window stops
    // answering, Windows ends the process as hung (0xCFFFFFFF) and the
    // launcher reports a crash. End it cleanly before Windows gives up on
    // the window (5 s). TerminateProcess, not ExitProcess: DLL detach could
    // block on whatever the stalled thread holds.
    static constexpr auto exit_now = [] {
#if REX_PLATFORM_WIN32
      TerminateProcess(GetCurrentProcess(), 0);
#endif
      std::_Exit(0);
    };
    std::thread([] {
      std::this_thread::sleep_for(std::chrono::seconds(4));
      // The log may be what stalled; exit even if writing to it blocks.
      std::thread([] {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        exit_now();
      }).detach();
      pinyon_shift::diagnostics::RecordEvent("process.shutdown.stalled");
      REXLOG_WARN("Shutdown stalled after the close; exiting.");
      rex::FlushLogging();
      exit_now();
    }).detach();
#endif
  }
}
