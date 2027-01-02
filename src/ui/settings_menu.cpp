#include "ui/settings_menu.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <memory>
#include <cctype>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <filesystem>
#include <fstream>

#include <rex/audio/downmix.h>
#include <rex/input/dualsense.h>
#include <rex/input/input_system.h>
#include <rex/input/pad_remap.h>
#include <rex/input/sdl/sdl_input_driver.h>
#include <rex/input/sdl/joystick_mapping.h>
#include <rex/input/sdl/wheel.h>
#if defined(__ANDROID__)
#include <rex/ui/vulkan/android_gpu_driver.h>
#endif
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#endif
#include <rex/ui/vulkan/presenter.h>

#include "cheats.h"
#include "cheats_locations.h"
#include "cheats_travel.h"
#include "config/default_keys.h"
#include "mod/mod_host.h"
#include "native_renderer/forzatech_bridge/forzatech_bridge.h"
#include "pinyon_shift_diagnostics.h"
#include "pinyon_shift_runtime_hooks.h"
#include "ui/music.h"
#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/logging.h>
#include <rex/ui/keybinds.h>
#include <rex/ui/virtual_key.h>

REXCVAR_DEFINE_INT32(pinyon_shift_master_volume, 100, "Pinyon Shift",
                     "Master volume, 0 to 100, applied to the output mix");

namespace pinyon_shift::ui {
namespace {

using hostui::MenuRow;
using hostui::MenuScreen;

// One choice of a setting: the label shown and the TOML literal each
// setting takes (several for choices such as the resolution scale, which
// sets both axes).
struct Choice {
  std::string label;
  std::vector<std::pair<std::string, std::string>> values;
};

std::string Unquote(std::string_view literal) {
  if (literal.size() >= 2 && literal.front() == '"' && literal.back() == '"') {
    literal = literal.substr(1, literal.size() - 2);
  }
  return std::string(literal);
}

// Whole-string number, so "-0.5" and "-0.500000" compare equal.
std::optional<double> Number(std::string_view text) {
  const std::string copy(text);
  char* end = nullptr;
  const double value = std::strtod(copy.c_str(), &end);
  if (copy.empty() || end != copy.c_str() + copy.size()) {
    return std::nullopt;
  }
  return value;
}

// An installed built-in mod (tools/build-mod-patches.py's marker) whose
// mod.toml says `always_enabled = true`; the launcher keeps it enabled.
bool AlwaysEnabledBuiltin(const std::filesystem::path& mod) {
  std::error_code error;
  if (!std::filesystem::is_regular_file(mod / ".pinyon-builtin", error)) return false;
  std::ifstream manifest(mod / "mod.toml");
  for (std::string line; std::getline(manifest, line);) {
    if (line.rfind("always_enabled", 0) == 0 && line.find("true") != std::string::npos) {
      return true;
    }
  }
  return false;
}

bool SameValue(std::string_view a, std::string_view b) {
  const auto number_a = Number(a);
  const auto number_b = Number(b);
  if (number_a && number_b) {
    return *number_a == *number_b;
  }
  return a.size() == b.size() &&
         std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
           return std::tolower(static_cast<unsigned char>(x)) ==
                  std::tolower(static_cast<unsigned char>(y));
         });
}

// SDK lifecycle metadata covers renderer settings, including Android MSAA.
// Project settings below are consumed when the title or profile loads.
bool NeedsRestart(std::string_view name) {
  if (const auto* flag = rex::cvar::GetFlagInfo(name);
      flag && flag->lifecycle != rex::cvar::Lifecycle::kHotReload) return true;
  static constexpr std::string_view kNames[] = {
      "user_language",
      "user_country",
      "cheat_set_profile_fields",
  };
  return std::find(std::begin(kNames), std::end(kNames), name) != std::end(kNames);
}

std::string Upper(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(),
                 [](unsigned char c) { return char(std::toupper(c)); });
  return text;
}

std::string Lower(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(),
                 [](unsigned char c) { return char(std::tolower(c)); });
  return text;
}

// present_effect values the presenter runs through a temporal upscaler
// provider; it falls back to FSR 1 when the provider can't run.
bool IsTemporalEffect(std::string_view effect) {
  return SameValue(effect, "fsr2") || SameValue(effect, "fsr3") || SameValue(effect, "fsr4") ||
         SameValue(effect, "dlss") || SameValue(effect, "xess") || SameValue(effect, "taa") ||
         SameValue(effect, "sgsr2") || SameValue(effect, "qnn_sr") || SameValue(effect, "anf_sr") ||
         SameValue(effect, "ls1");
}

std::string TemporalUpscalerLabel(std::string_view id) {
  return SameValue(id, "fsr2")     ? "FSR 2"
         : SameValue(id, "fsr3")   ? "FSR 3"
         : SameValue(id, "fsr4")   ? "FSR 4"
         : SameValue(id, "dlss")   ? "DLSS"
         : SameValue(id, "xess")   ? "XESS"
         : SameValue(id, "taa")    ? "NATIVE TAA"
         : SameValue(id, "sgsr2")  ? "QUALCOMM SGSR 2"
         : SameValue(id, "qnn_sr") ? "QUALCOMM NPU SR (HTP)"
         : SameValue(id, "anf_sr") ? "ADRENO NEURAL FUSION SR"
         : SameValue(id, "ls1")    ? "LOSSLESS SCALING (LS1)"
                                   : Upper(std::string(id));
}

std::string FrameGeneratorLabel(std::string_view id) {
  if (SameValue(id, "fsr3")) return "FSR 3";
  if (SameValue(id, "dlss")) return "DLSS";
  if (SameValue(id, "lsfg")) return "LOSSLESS SCALING (LSFG)";
  if (SameValue(id, "mvfg")) return "MOTION-VECTOR FG (2X)";
  if (SameValue(id, "qnn_fg")) return "QUALCOMM NPU FG (2X)";
  if (SameValue(id, "anf_fg")) return "ADRENO NEURAL FUSION FG (2X)";
  return Upper(std::string(id));
}

void ApplyRowDescriptions(std::vector<MenuRow>& rows) {
  static constexpr std::pair<std::string_view, std::string_view> kDescriptions[] = {
      {"RESUME", "Close settings and return to the game."},
      {"DISPLAY", "Window mode, monitor, resolution, refresh rate, VSync, HDR, and camera."},
      {"GRAPHICS", "Renderer backend, quality preset, upscaling, frame generation, shadows, and effects."},
      {"AUDIO", "Master volume, native ForzaTech audio engine, category mix, and custom music."},
      {"CONTROLS", "Controller layout, steering wheel, deadzones, DualSense, and head tracking."},
      {"PROFILE", "Gamertag, language, local save backups, and save synchronization."},
      {"CHEATS", "Live cheats for credits, fame, wristband, vehicle, teleport, weather, AI, and camera."},
      {"CHEATS ENABLED", "Master switch for all cheats (applies live without restart or separate profile)."},
      {"PLAYER & PROGRESSION", "Live credits, popularity/fame, wristband level, and skill chain cheats."},
      {"VEHICLE & DRIVING", "Instant repair and wash, no damage, speed boost, instant stop, flip, and freeze."},
      {"TELEPORT & TRAVEL", "Fast travel anywhere, landmarks, all 9 barn finds, collectibles, and map GPS."},
      {"WORLD & WEATHER", "Game speed, time of day, hour stepping, day length, weather preset, and surface wetness."},
      {"AI & RACE", "Any car in any event, freeze AI/traffic cars, and opponent difficulty."},
      {"CAMERA & VISUALS", "Free camera, no-clip photo camera, post-processing toggles, and CPU profiler."},
      {"RESET ALL CHEATS", "Reset all active cheat toggles and overrides back to stock game defaults."},
      {"SET CREDITS", "Set your credit balance immediately using the game's live profile setter."},
      {"ADD CREDITS", "Add credits immediately to your active profile."},
      {"ADD POPULARITY / FAME", "Award popularity points immediately through the game's fame manager."},
      {"SET WRISTBAND LEVEL", "Update your Horizon wristband level (1 to 8) live without restarting."},
      {"BOOST SKILL CHAIN", "Add points and raise the multiplier on your active free-roam skill chain."},
      {"ENDLESS SKILL CHAIN", "Keep active skill chain timers topped up so chains do not expire early."},
      {"INSTANT REPAIR & WASH", "Immediately clear all body deformation, broken glass, detached parts, and dirt."},
      {"NO CAR DAMAGE", "Continuously clear visual body deformation, glass cracks, and detached parts."},
      {"ALWAYS CLEAN CAR", "Continuously keep dirt and mud accumulation at zero on your vehicle."},
      {"SPEED BOOST", "Apply an immediate forward velocity boost to the player's car."},
      {"INSTANT STOP", "Bring the player's car to an immediate standstill."},
      {"FLIP / UNSTICK CAR", "Lift and level the player's car upright to recover from rollovers or traps."},
      {"FREEZE CAR POSITION", "Lock the player's car in place at its current world coordinates."},
      {"FAST TRAVEL ANYWHERE", "Allow map fast travel to any road using the game's native streaming flow."},
      {"SHOW COLLECTIBLES", "Display unfound discount signs and spawned barn finds on the map and minimap."},
      {"TELEPORT TO LANDMARK", "Cycle verified Colorado landmarks and press Enter to queue fast travel."},
      {"GPS TO LANDMARK", "Cycle verified Colorado landmarks and press Enter to set a GPS route."},
      {"BARN FINDS (ALL 9)", "Teleport or set GPS directly to any of Colorado's 9 retail barn finds."},
      {"TELEPORT TO LAST MAP ROAD", "Fast travel to the last hovered road point from the full map."},
      {"GPS TO LAST MAP ROAD", "Set a GPS route to the last hovered road point from the full map."},
      {"SAVE LAST MAP ROAD", "Bookmark the last hovered map road for quick GPS or teleport later."},
      {"TELEPORT TO SAVED ROAD", "Fast travel to your saved Colorado road bookmark."},
      {"GPS TO SAVED ROAD", "Set a GPS route to your saved Colorado road bookmark."},
      {"GAME SPEED", "Scale gameplay simulation speed from 0.25x slow-motion up to 2.0x fast-forward."},
      {"TIME OF DAY", "Hold Colorado's sun clock at a fixed hour or let the game clock run."},
      {"STEP TIME +1 HOUR", "Advance the held time of day forward by one hour."},
      {"STEP TIME -1 HOUR", "Move the held time of day backward by one hour."},
      {"DAY LENGTH", "Control how many real minutes a 24-hour Colorado day lasts, or follow PC time."},
      {"ANY CAR IN ANY EVENT", "Lift make, class, and year restrictions when loading event tickets."},
      {"FREEZE AI & TRAFFIC CARS", "Hold AI racers and free-roam traffic vehicles motionless."},
      {"FREE CAMERA", "Toggle the game's built-in free-roam camera (moved with controller sticks)."},
      {"BLOOM", "Toggle post-processing bloom glow."},
      {"DEPTH OF FIELD", "Toggle cinematic depth-of-field blur."},
      {"TRILINEAR FILTERING", "Force trilinear mipmap filtering on world textures."},
      {"CPU PROFILER (SHIFT+F3)", "Show live per-stage CPU timings and world-coordinate frame spike capture."},
      {"LOG FILE OPENS", "Log guest file opens to diagnostics for asset troubleshooting."},
      {"MOD ACTIONS", "Custom actions exposed by active mods."},
      {"MODS", "Enable or disable installed community mods."},
      {"ACHIEVEMENTS", "View unlocked achievements and milestone progress."},
      {"SAVE PHOTO", "Save the current frame cleanly without the menu overlay."},
      {"GAMEPLAY", "Treasure map, intro skips, telemetry output, and AI opponent behavior."},
      {"RETURN TO LAUNCHER", "Exit the active session back to the Pinyon Shift launcher."},
      {"QUIT GAME", "Save and exit Forza Horizon."},
      {"EXIT APP", "Close the application."},
      {"LIVE WORLD PREVIEW", "View the crisp, unblurred 3D world beside the menu or in Fullscreen Peek (Y / Tab) while adjusting graphics live."},
      {"3D RENDERER", "Switch between Native ForzaTech (Vulkan 1.3) and legacy Xenos PM4 emulation."},
      {"RECOMMENDED DEFAULTS", "Apply balanced graphics settings detected for this GPU and display."},
      {"QUALITY PRESET", "Overall rendering quality tier (Retail Pure matches original Xbox 360; Next-Gen and Retail Next-Gen enable FH2 Xbox One upgrades)."},
      {"AMBIENT OCCLUSION", "Screen-space ambient occlusion tier (GTAO Low..Ultra or visibility-bitmask VB-GTAO SOTA)."},
      {"DYNAMIC WEATHER", "3-stage road dampness, standing puddles with SSR reflections, raindrop ripples, car beading, and GPU rain VFX."},
      {"WEATHER PRESET", "Select Dynamic cycle, Dry, Overcast, Rain, or Storm (applies live on Next-Gen, Retail Next-Gen, and Custom)."},
      {"SURFACE WETNESS", "Use automatic weather wetness or pin road and car surface wetness manually from 0% to 100%."},
      {"ATMOSPHERE SKY", "Physical Rayleigh and Mie scattering sky with night airglow, moon halo, and post-storm rainbow."},
      {"CLOUD SHADOWS", "World-space scrolling cloud shadows projected across Colorado terrain and roads."},
      {"PBR / IBL UPGRADE", "Shadowed IBL clamp, Lagarde roughness Fresnel, specular AA, and dual-lobe clearcoat car paint."},
      {"FOLIAGE SSS & WIND", "Backlit leaf subsurface translucency and 4-harmonic wind sway for trees and shrubs."},
      {"HDR AA RESOLVE", "Perceptual Hable tonemap-aware HDR MSAA resolve to suppress specular firefly aliasing."},
      {"BLOOM & GRADING", "Hue-preserving dual-band bloom, wet surface grading shift, and cockpit exposure curve."},
      {"HEADLIGHT SHADOWS", "Dynamic spot shadow maps for player and nearest AI vehicle headlights at night."},
      {"WATER SHADING", "4-octave animated water normals with depth-based absorption and reflections."},
      {"HD CLIFFS & HILLSIDES", "Xbox One 2K BC7/BC5 cliff & hillside rock textures, extended 240-420m hillside normals, and Spire blend-noise transitions."},
      {"XB1 SKY, LUTS & LENS FLARE", "Use FH2 Xbox One 4K clouds, moons, 16x16x16 grading LUTs, and lens flare textures."},
      {"XB1 HD CAR PBR & PARTICLES", "Use FH2 Xbox One HD car PBR maps, water/glass cubemaps, and particle textures."},
      {"XB1 HD WORLD TEXTURES", "Use FH2 Xbox One 1K-2K BC7/BC5 world textures when the XB1 HD Asset Pack is mounted."},
      {"XB1 HIGH-POLY CAR MODELS", "Use FH2 Xbox One high-polygon .modelbin/.materialbin vehicle geometry."},
      {"XB1 HD WEATHER & TIRE AUDIO", "Use FH2 Xbox One XMA2 rain, storm, wet/dry tire, and quad ambience audio."},
      {"TARGET RESOLUTION", "Internal native 3D render resolution before upscaling or presentation."},
      {"UPSCALER", "Image reconstruction method used to scale the rendered image to output size."},
      {"UPSCALING PRESET", "Trade off internal render scale for sharper image quality or higher FPS."},
      {"ANTI-ALIASING", "Edge smoothing method for geometry and fine foliage detail."},
      {"FRAME GENERATION", "Generate intermediate frames to increase perceived smoothness."},
      {"MOTION BLUR", "Select off, retail 5-tap object + camera blur, or high-quality McGuire motion blur."},
      {"MSAA", "Multisample anti-aliasing sample count for native geometry edges."},
      {"SHADOW RESOLUTION", "Sun shadow cascade map resolution. Higher values sharpen distant shadows."},
      {"SHADOW CASCADES", "Number of cascaded shadow splits extending outward from the camera."},
      {"ANISOTROPIC FILTERING", "Improves road and texture sharpness at shallow viewing angles."},
      {"RAY TRACING", "Experimental hardware ray tracing mode for supported Vulkan GPUs."},
      {"TONEMAPPER", "HDR-to-SDR tone mapping curve (Hable Retail, AgX, GT Filmic, or PBR Neutral; locked to Hable on Retail Pure)."},
      {"MAX LOD", "Force highest-detail LOD0 models and extended draw/stream reach (locked Off on Retail Pure)."},
      {"DISPLAY MODE", "Choose borderless fullscreen, exclusive fullscreen, or windowed mode."},
      {"MONITOR", "Select which display monitor presents the game window."},
      {"REFRESH RATE", "Preferred display refresh rate in exclusive fullscreen mode."},
      {"VSYNC", "Synchronize frame presentation with the display refresh rate to prevent tearing."},
      {"FRAME RATE LIMIT", "Cap output frames per second, or leave unlocked for minimum latency."},
      {"ASPECT RATIO", "Fill non-16:9 screens automatically or constrain to a fixed aspect ratio."},
      {"TOUCH CONTROLS", "Auto-hide on-screen touch controls when a physical controller is used, or keep always on/off."},
      {"HDR", "Enable high dynamic range output on compatible displays."},
      {"HDR CALIBRATION", "Adjust peak brightness and paper-white levels using test patterns."},
      {"FOV SCALE", "Adjust driving camera field of view relative to the retail camera."},
      {"CAMERA EDITOR", "Fine-tune cockpit, chase, hood, and bumper camera offsets."},
      {"MASTER VOLUME", "Overall game audio output level."},
      {"MUTE", "Silence all audio output."},
      {"NATIVE AUDIO", "Use the native Shift Engine FMOD audio backend for lower latency."},
      {"ENGINE", "Adjust player engine, exhaust, and induction mix level."},
      {"OTHER CARS", "Adjust opponent and traffic vehicle volume."},
      {"TYRES", "Adjust tire scrub, drift, and road surface volume."},
      {"WIND", "Adjust high-speed wind rush volume."},
      {"AMBIENCE", "Adjust festival crowd and environmental ambience volume."},
      {"GAME MUSIC", "Adjust in-game radio and menu soundtrack volume."},
      {"FULL DYNAMIC RANGE", "Disable dynamic range compression for wide-headroom speakers."},
      {"YOUR MUSIC", "Play local audio files instead of the in-game radio stations."},
      {"MUSIC VOLUME", "Volume level for custom user music playback."},
      {"SHUFFLE", "Randomize custom music track order."},
      {"NEXT TRACK", "Skip to the next custom music track."},
      {"PREVIOUS TRACK", "Return to the previous custom music track."},
      {"TREASURE MAP", "Reveal bonus boards and barn finds across Colorado on the map."},
      {"SKIP VOICE-OVERS WITH A", "Allow pressing A to dismiss dialogs before voice-over finishes."},
      {"AUTOMATIC CAR RESET", "Automatically reset the car to the road when straying off-course."},
      {"REPLAY INTRO WHEN IDLE", "Replay the attract-mode intro movie while idle at the title screen."},
      {"SKIP INTRO MOVIES", "Bypass startup splash videos when launching the game."},
      {"SKIP COPYRIGHT SCREEN", "Skip the boot legal disclaimer screen on launch."},
      {"START IN SINGLE PLAYER", "Advance past Press Start straight into single player on boot."},
      {"PHOTO CAMERA THROUGH WALLS", "Remove wall and terrain collision limits in Photo Mode."},
      {"TELEMETRY OUT (UDP)", "Broadcast Forza Data Out packets for dashboards and motion rigs."},
      {"AI OPPONENTS", "Choose stock AI, no rubber-banding, or higher race difficulty."},
      {"GAMERTAG", "Set your local profile display name (takes effect after restart)."},
      {"LANGUAGE", "Select the active game text and voice-over language (requires restart)."},
      {"SAVE BACKUPS", "Inspect or restore automatic local profile backups."},
      {"SAVE SYNC", "Synchronize your local ForzaProfile with configured remote storage."},
  };
  for (MenuRow& row : rows) {
    if (!row.description.empty()) continue;
    for (const auto& [label, desc] : kDescriptions) {
      if (row.label == label) {
        row.description = desc;
        break;
      }
    }
  }
}

std::unique_ptr<MenuScreen> MakeSettingsScreen(std::string title, std::vector<MenuRow> rows,
                                               std::function<std::string()> note = nullptr) {
  ApplyRowDescriptions(rows);
  return std::make_unique<MenuScreen>(std::move(title), std::move(rows), std::move(note));
}

// Screens of one opening of the menu. The root screen's rows own the pages
// (every other screen sits above the root on the host UI's stack), so each
// function here may capture `this`.
class SettingsPages : public std::enable_shared_from_this<SettingsPages> {
 public:
  SettingsPages(hostui::HostUi& host_ui, config::HostConfig& config, SettingsServices services)
      : host_ui_(host_ui), config_(config), services_(std::move(services)) {}

  std::unique_ptr<MenuScreen> Root();

 private:
  // The value the game started with (what is live for restart settings).
  static std::string Live(const std::string& name) { return rex::cvar::GetFlagByName(name); }
  // The saved value, or the live one when the file does not set it.
  std::string Saved(const std::string& name) const {
    return config_.Get(name).value_or(Live(name));
  }

  static int Find(const std::vector<Choice>& choices, auto&& lookup) {
    for (size_t i = 0; i < choices.size(); ++i) {
      bool all = true;
      for (const auto& [name, literal] : choices[i].values) {
        all = all && SameValue(lookup(name), Unquote(literal));
      }
      if (all) {
        return int(i);
      }
    }
    return -1;
  }

  // A row needs a restart only for the settings in NeedsRestart; the rest of
  // Multi-choice settings (>2 choices) open a Select Picker screen and only
  // apply on explicit confirm (A); 2-choice toggles step directly.
  MenuRow Setting(std::string label, std::vector<Choice> choices,
                  std::function<void()> on_applied = nullptr);
  MenuRow Toggle(std::string label, std::string name, bool inverted = false);
  // What the renderer draws and what reaches the window, for the display
  // and graphics pages' notes.
  std::string ResolutionLine() const;
  std::string NativeSummaryLine() const;
  bool IsNativeRendererSelected() const {
    return !SameValue(Unquote(Saved("pinyon_shift_native_renderer")), "xenos");
  }
  bool FrameGeneratorAvailable(std::string_view id) const {
    if (!services_.frame_generators) return false;
    for (const rex::ui::UpscalerInfo& info : services_.frame_generators()) {
      if (SameValue(info.id, id)) return info.available;
    }
    return false;
  }
  // Whether the presenter lists this temporal upscaler as able to run.
  bool TemporalUpscalerAvailable(std::string_view id) const {
    if (!services_.upscalers) return false;
    for (const rex::ui::UpscalerInfo& info : services_.upscalers()) {
      if (SameValue(info.id, id)) return info.available;
    }
    return false;
  }
  MenuRow Page(std::string label, std::unique_ptr<MenuScreen> (SettingsPages::*page)());
  std::function<std::string()> RestartNote(std::vector<MenuRow>& rows);
  void Save();
  // enabled_mods as saved (applied at the next start), and one mod switched.
  std::vector<std::string> EnabledMods() const;
  void SetModEnabled(const std::string& name, bool enabled);
  // One of the built-in mods (mods_src/builtin), when the launcher
  // installed it.
  bool BuiltinModInstalled(const std::string& name) const;

  std::unique_ptr<MenuScreen> Display();
  std::unique_ptr<MenuScreen> CameraEditor();
  std::unique_ptr<MenuScreen> HdrCalibration();
  std::unique_ptr<MenuScreen> Graphics();
  std::unique_ptr<MenuScreen> Audio();
  std::unique_ptr<MenuScreen> Controls();
  std::unique_ptr<MenuScreen> Wheel();
  std::unique_ptr<MenuScreen> HeadTracking();
  std::unique_ptr<MenuScreen> DualSense();
  std::unique_ptr<MenuScreen> Hud();
  std::unique_ptr<MenuScreen> Gameplay();
  std::unique_ptr<MenuScreen> Profile();
  std::unique_ptr<MenuScreen> Gamertag();
  std::unique_ptr<MenuScreen> Backups();
  std::unique_ptr<MenuScreen> ControllerButtons();
  std::unique_ptr<MenuScreen> MapController();
  std::unique_ptr<MenuScreen> MapControllerOptions(rex::input::sdl::JoystickInfo joystick);
  std::unique_ptr<MenuScreen> MapControllerSteps(rex::input::sdl::JoystickInfo joystick);
  std::unique_ptr<MenuScreen> Mods();
  std::unique_ptr<MenuScreen> ModActions();

 public:
  std::unique_ptr<MenuScreen> Cheats(bool standalone = false);

 private:
  std::unique_ptr<MenuScreen> CheatsFromSettings() { return Cheats(false); }
  std::unique_ptr<MenuScreen> CheatsPlayer();
  std::unique_ptr<MenuScreen> CheatsVehicle();
  std::unique_ptr<MenuScreen> CheatsTravel();
  std::unique_ptr<MenuScreen> CheatsBarnFinds();
  std::unique_ptr<MenuScreen> CheatsWorld();
  std::unique_ptr<MenuScreen> CheatsAiRace();
  std::unique_ptr<MenuScreen> CheatsCameraVisuals();
  std::unique_ptr<MenuScreen> ConfirmRestore(std::string slot);
  std::unique_ptr<MenuScreen> Sync();
  std::unique_ptr<MenuScreen> ConfirmSync(SaveSync::Remote remote);
  static constexpr size_t kMaxGamertag = 15;

  hostui::HostUi& host_ui_;
  config::HostConfig& config_;
  SettingsServices services_;
  hostui::LivePreviewMode live_preview_mode_ = hostui::LivePreviewMode::kSideBySide;
};

MenuRow SettingsPages::Setting(std::string label, std::vector<Choice> choices,
                               std::function<void()> on_applied) {
  MenuRow row;
  row.label = std::move(label);
  // The badge shows when choosing between the choices needs a restart; a
  // row whose choices all keep the same restart setting (the presets'
  // Vulkan) is marked only while a saved change is pending.
  bool restart = false;
  for (const auto& choice : choices) {
    for (const auto& [name, literal] : choice.values) {
      if (!NeedsRestart(name)) {
        continue;
      }
      restart = true;
      for (const auto& other : choices) {
        const auto same = std::find_if(other.values.begin(), other.values.end(),
                                       [&](const auto& value) {
                                         return value.first == name &&
                                                SameValue(value.second, literal);
                                       });
        row.restart_required = row.restart_required || same == other.values.end();
      }
    }
  }
  auto shared = std::make_shared<std::vector<Choice>>(std::move(choices));
  auto on_applied_shared = std::make_shared<std::function<void()>>(std::move(on_applied));
  row.value = [this, shared] {
    const int index = Find(*shared, [this](const std::string& name) { return Saved(name); });
    return index >= 0 ? (*shared)[size_t(index)].label : std::string("CUSTOM");
  };
  auto apply_choice = [self = shared_from_this(), shared, on_applied_shared,
                       label = row.label](int target_idx) {
    const auto& opts = *shared;
    if (target_idx < 0 || target_idx >= int(opts.size())) return;
    // A crash report then shows what was changed just before (#542).
    std::string values;
    bool refresh_display_rate = false;
    for (const auto& [name, literal] : opts[size_t(target_idx)].values) {
      self->config_.Set(name, literal);
      if (!NeedsRestart(name)) {
        rex::cvar::SetFlagByName(name, Unquote(literal));
      }
      if (name == "pinyon_shift_fh1_render_fps_limit" ||
          name == "present_frame_generation" ||
          name == "present_frame_generation_multiplier") {
        refresh_display_rate = true;
      }
      values += (values.empty() ? "" : " ") + name + "=" + Unquote(literal);
    }
    diagnostics::RecordEvent("settings.changed", {{"row", label},
                                                  {"choice", opts[size_t(target_idx)].label},
                                                  {"values", values}});
    self->Save();
#if defined(__ANDROID__)
    if (refresh_display_rate) {
      rex::ui::vulkan::CallAndroidActivityMethod("refreshDisplayFrameRate");
    }
#else
    (void)refresh_display_rate;
#endif
    if (*on_applied_shared) {
      (*on_applied_shared)();
    }
  };

  if (shared->size() <= 2u) {
    row.adjust = [this, shared, apply_choice](int direction) {
      const auto& opts = *shared;
      const int count = int(opts.size());
      const int current = Find(opts, [this](const std::string& name) { return Saved(name); });
      const int next = current < 0 ? 0 : (current + direction + count) % count;
      apply_choice(next);
    };
  } else {
    row.activate = [self = shared_from_this(), shared, apply_choice, label = row.label,
                    restart_req = row.restart_required] {
      const auto& opts = *shared;
      const int current = Find(opts, [self](const std::string& name) { return self->Saved(name); });
      auto picker_ptr = std::make_shared<MenuScreen*>(nullptr);
      std::vector<MenuRow> picker_rows;
      picker_rows.reserve(opts.size());
      for (int i = 0; i < int(opts.size()); ++i) {
        MenuRow opt_row;
        opt_row.label = opts[size_t(i)].label;
        if (i == current) {
          opt_row.value = [] { return std::string("CURRENT"); };
        }
        opt_row.restart_required = restart_req;
        opt_row.activate = [self, picker_ptr, apply_choice, i, current] {
          if (*picker_ptr) {
            self->host_ui_.Finish(*picker_ptr);
          }
          if (i != current || current < 0) {
            apply_choice(i);
          }
        };
        picker_rows.push_back(std::move(opt_row));
      }
      auto picker = std::make_unique<MenuScreen>(label, std::move(picker_rows));
      picker->set_body("Highlight an option and press A to confirm and apply. Press B to cancel.");
      if (current >= 0) {
        picker->SetFocus(size_t(current));
      }
      *picker_ptr = picker.get();
      self->host_ui_.Push(std::move(picker));
    };
  }
  if (restart) {
    row.restart_pending = [this, shared] {
      for (const auto& choice : *shared) {
        for (const auto& [name, literal] : choice.values) {
          if (NeedsRestart(name) && !SameValue(Unquote(Saved(name)), Live(name))) {
            return true;
          }
        }
      }
      return false;
    };
  }
  return row;
}

MenuRow SettingsPages::Toggle(std::string label, std::string name, bool inverted) {
  const char* on = inverted ? "false" : "true";
  const char* off = inverted ? "true" : "false";
  return Setting(std::move(label), {{"OFF", {{name, off}}}, {"ON", {{name, on}}}});
}

MenuRow SettingsPages::Page(std::string label,
                            std::unique_ptr<MenuScreen> (SettingsPages::*page)()) {
  MenuRow row;
  row.label = std::move(label);
  row.activate = [self = shared_from_this(), page] { self->host_ui_.Push(((*self).*page)()); };
  return row;
}

std::function<std::string()> SettingsPages::RestartNote(std::vector<MenuRow>& rows) {
  std::vector<std::function<bool()>> pending;
  for (const MenuRow& row : rows) {
    if (row.restart_pending) {
      pending.push_back(row.restart_pending);
    }
  }
  if (pending.empty()) {
    return nullptr;
  }
  return [pending] {
    for (const auto& check : pending) {
      if (check()) {
        return std::string("RESTART THE GAME TO APPLY THE MARKED CHANGES");
      }
    }
    return std::string();
  };
}

std::string SettingsPages::ResolutionLine() const {
  const auto number = [](const std::string& text, uint32_t fallback) {
    const auto value = Number(text);
    return value && *value >= 1 ? uint32_t(*value) : fallback;
  };
  uint32_t scale = services_.draw_resolution_scale ? services_.draw_resolution_scale() : 0;
  if (!scale) {
    scale = number(Unquote(Saved("draw_resolution_scale_x")), 1);
  }
  const uint32_t render_width = number(Live("video_mode_width"), 1280) * scale;
  const uint32_t render_height = number(Live("video_mode_height"), 720) * scale;
  const auto size = [](uint32_t width, uint32_t height) {
    return std::to_string(width) + "X" + std::to_string(height);
  };
  std::string line = "RENDERS " + size(render_width, render_height);
  const auto output = services_.output_size ? services_.output_size() : std::nullopt;
  if (!output || !output->first || !output->second) {
    return line;
  }
  const auto [output_width, output_height] = *output;
  const std::string effect = Unquote(Saved("present_effect"));
  if (output_width == render_width && output_height == render_height) {
    // A temporal upscaler still runs at 1:1 as native anti-aliasing (DLAA
    // for DLSS, #804).
    if (IsTemporalEffect(effect) && TemporalUpscalerAvailable(effect)) {
      return line + ", " + TemporalUpscalerLabel(effect) + " ANTI-ALIASES AT THAT SIZE";
    }
    return line + ", SHOWN AT THAT SIZE";
  }
  const char* upscaler = SameValue(effect, "fsr")    ? ", FSR 1 UPSCALES TO "
                         : SameValue(effect, "fsr2") ? ", FSR 2 UPSCALES TO "
                         : SameValue(effect, "fsr3") ? ", FSR 3 UPSCALES TO "
                         : SameValue(effect, "fsr4") ? ", FSR 4 UPSCALES TO "
                         : SameValue(effect, "dlss") ? ", DLSS UPSCALES TO "
                         : SameValue(effect, "xess") ? ", XESS UPSCALES TO "
                         : SameValue(effect, "taa")   ? ", NATIVE TAA UPSCALES TO "
                         : SameValue(effect, "sgsr2") ? ", SGSR 2 UPSCALES TO "
                         : SameValue(effect, "ls1")   ? ", LS1 UPSCALES TO "
                                                      : ", STRETCHED TO ";
  // A temporal upscaler the build lacks or whose runtime didn't load runs
  // as FSR 1 (#762): say so instead of naming the one that was chosen.
  std::string unavailable;
  if (IsTemporalEffect(effect) && !TemporalUpscalerAvailable(effect)) {
    upscaler = ", FSR 1 UPSCALES TO ";
    unavailable = " (" + TemporalUpscalerLabel(effect) + " UNAVAILABLE)";
  }
  if (output_width * output_height > render_width * render_height) {
    return line + upscaler + size(output_width, output_height) + unavailable;
  }
  return line + ", DOWNSCALED TO " + size(output_width, output_height);
}

std::string SettingsPages::NativeSummaryLine() const {
  pinyon_shift::native_renderer::forzatech_bridge::NativeRenderUiSnapshot snap{};
  pinyon_shift::native_renderer::forzatech_bridge::GetNativeRenderUiSnapshot(snap);
  const auto cur =
      services_.current_display ? services_.current_display()
                                : rex::ui::Window::DisplayMonitorInfo{};
  const uint32_t ow = snap.output_w ? snap.output_w : cur.desktop_width;
  const uint32_t oh = snap.output_h ? snap.output_h : cur.desktop_height;
  const uint32_t rw = snap.render_w ? snap.render_w : ow;
  const uint32_t rh = snap.render_h ? snap.render_h : oh;
  const int pct = (oh > 0u) ? int(std::lround(100.0 * double(rh) / double(oh))) : 100;
  const double saved_hz = Number(Unquote(Saved("host_display_refresh_rate"))).value_or(0.0);
  const int hz = int(std::lround(saved_hz > 0.0 ? saved_hz : cur.desktop_refresh_hz));
  std::string mode = Upper(Unquote(Saved("display_mode")));
  if (mode.empty()) mode = "BORDERLESS";
  const std::string saved_eff = Unquote(Saved("present_effect"));
  std::string eff = "NATIVE";
  if (IsTemporalEffect(saved_eff)) {
    eff = TemporalUpscalerAvailable(saved_eff) ? TemporalUpscalerLabel(saved_eff) : "FSR 1";
  } else if (SameValue(saved_eff, "fsr")) {
    eff = "FSR 1";
  } else if (SameValue(saved_eff, "cas")) {
    eff = "CAS";
  }
  const std::string fg = Unquote(Saved("present_frame_generation"));
  if (!fg.empty() && !SameValue(fg, "off") && FrameGeneratorAvailable(fg)) {
    eff += " + " + (SameValue(fg, "lsfg") ? std::string("LSFG") : FrameGeneratorLabel(fg));
  }
  char buf[256];
  if (snap.vram_budget_bytes > 0u) {
    const double used_gb = double(snap.vram_used_bytes) / (1024.0 * 1024.0 * 1024.0);
    const double total_gb = double(snap.vram_budget_bytes) / (1024.0 * 1024.0 * 1024.0);
    std::snprintf(buf, sizeof(buf),
                  "%uX%u@%dHZ | REN %uX%u (%d%%) | %s | VRAM %.1f/%.1fGB",
                  ow, oh, hz > 0 ? hz : 60, rw, rh, pct, eff.c_str(),
                  used_gb, total_gb);
  } else {
#if defined(__ANDROID__)
    std::snprintf(buf, sizeof(buf), "%uX%u@%dHZ | REN %uX%u (%d%%) | %s",
                  ow, oh, hz > 0 ? hz : 60, rw, rh, pct, eff.c_str());
#else
    std::snprintf(buf, sizeof(buf), "%uX%u@%dHZ (%s) | REN %uX%u (%d%%) | %s",
                  ow, oh, hz > 0 ? hz : 60, mode.c_str(), rw, rh, pct, eff.c_str());
#endif
  }
  return std::string(buf);
}

void SettingsPages::Save() {
  if (!config_.Save()) {
    REXLOG_ERROR("Settings: could not write {}", rex::path_to_utf8(config_.path()));
  }
}

std::unique_ptr<MenuScreen> SettingsPages::Display() {
  std::vector<MenuRow> rows;
  const bool native_active = IsNativeRendererSelected();
  // An Android activity is always full screen on its one display.
#if !defined(__ANDROID__)
  {
    const size_t mode_idx = rows.size();
    MenuRow mode_row = Setting(
        "DISPLAY MODE",
        {{"BORDERLESS", {{"display_mode", "\"borderless\""}, {"fullscreen", "true"}}},
         {"EXCLUSIVE FULLSCREEN",
          {{"display_mode", "\"fullscreen\""}, {"fullscreen", "true"}}},
         {"WINDOWED", {{"display_mode", "\"windowed\""}, {"fullscreen", "false"}}}},
        [self = shared_from_this(), mode_idx] {
          auto next = self->Display();
          next->SetFocus(mode_idx);
          self->host_ui_.ReplaceTop(std::move(next));
        });
    rows.push_back(std::move(mode_row));
  }
  {
    std::vector<Choice> monitors = {{"DEFAULT", {{"monitor", "0"}}}};
    const auto displays = services_.enumerate_displays
                              ? services_.enumerate_displays()
                              : std::vector<rex::ui::Window::DisplayMonitorInfo>{};
    if (!displays.empty()) {
      for (const auto& d : displays) {
        std::string name = Upper(d.name);
        if (name.size() > 26) name.resize(26);
        monitors.push_back(
            {std::to_string(d.index) + ": " + name, {{"monitor", std::to_string(d.index)}}});
      }
    } else {
      for (int i = 1; i <= 3; ++i) {
        monitors.push_back({std::to_string(i), {{"monitor", std::to_string(i)}}});
      }
    }
    rows.push_back(Setting("MONITOR", std::move(monitors)));
  }
  {
    std::vector<Choice> rates = {{"DESKTOP", {{"host_display_refresh_rate", "0.0"}}}};
    std::vector<int> hz_list;
    if (services_.current_display) {
      const auto cur = services_.current_display();
      for (const auto& m : cur.modes) {
        const int hz = int(std::lround(m.refresh_hz));
        if (hz >= 30 && std::find(hz_list.begin(), hz_list.end(), hz) == hz_list.end()) {
          hz_list.push_back(hz);
        }
      }
    }
    if (hz_list.empty()) hz_list = {60, 120, 144, 165, 240};
    std::sort(hz_list.begin(), hz_list.end());
    for (int hz : hz_list) {
      rates.push_back({std::to_string(hz) + " HZ",
                       {{"host_display_refresh_rate", std::to_string(hz) + ".0"}}});
    }
    rows.push_back(Setting("REFRESH RATE", std::move(rates)));
  }
  if (SameValue(Unquote(Saved("display_mode")), "windowed")) {
    std::vector<Choice> sizes = {{"DEFAULT", {{"window_width", "0"}, {"window_height", "0"}}}};
    for (const auto& [width, height] : {std::pair{1280, 720}, std::pair{1600, 900},
                                        std::pair{1920, 1080}, std::pair{2560, 1440},
                                        std::pair{3440, 1440}, std::pair{3840, 2160}}) {
      sizes.push_back({std::to_string(width) + "X" + std::to_string(height),
                       {{"window_width", std::to_string(width)},
                        {"window_height", std::to_string(height)}}});
    }
    rows.push_back(Setting("WINDOW SIZE", std::move(sizes)));
  }
#endif
  if (native_active) {
    rows.push_back(Setting("ASPECT RATIO",
                           {{"AUTO (FILL)", {{"pinyon_shift_native_aspect", "\"auto\""}}},
                            {"16:9 (LETTERBOX)", {{"pinyon_shift_native_aspect", "\"16:9\""}}},
                            {"16:10", {{"pinyon_shift_native_aspect", "\"16:10\""}}},
                            {"21:9", {{"pinyon_shift_native_aspect", "\"21:9\""}}},
                            {"32:9", {{"pinyon_shift_native_aspect", "\"32:9\""}}}}));
  } else {
    rows.push_back(Setting("ASPECT RATIO",
                           {{"LETTERBOX", {{"present_letterbox", "true"},
                                           {"present_allow_overscan_cutoff", "false"}}},
                            {"CROP", {{"present_letterbox", "true"},
                                      {"present_allow_overscan_cutoff", "true"}}},
                            {"STRETCH", {{"present_letterbox", "false"},
                                         {"present_allow_overscan_cutoff", "false"}}}}));
    rows.push_back(Setting("ULTRAWIDE",
                           {{"OFF", {{"pinyon_shift_hor_plus", "false"}}},
                            {"WIDER VIEW", {{"pinyon_shift_hor_plus", "true"},
                                            {"present_letterbox", "false"},
                                            {"present_allow_overscan_cutoff", "false"}}}}));
  }
  // Every camera's vertical field of view, applied at once (NP-4.4).
  {
    std::vector<Choice> fov;
    for (const char* value : {"0.9", "1.0", "1.1", "1.2", "1.3", "1.4", "1.5", "1.6", "1.7", "1.8", "1.9", "2.0"}) {
      const int percent = int(std::lround(std::stod(value) * 100));
      fov.push_back({std::to_string(percent) + "%", {{"pinyon_shift_fov_scale", value}}});
    }
    rows.push_back(Setting("FIELD OF VIEW", std::move(fov)));
  }
  rows.push_back(Page("CAMERA EDITOR", &SettingsPages::CameraEditor));
  // G-forces, lean, speed shake and head motion layered on the game's own
  // camera physics (#419), from the built-in immersive_camera mod, which
  // always loads. Its effect groups scale while the game runs (#443): a
  // preset sets all four, and changing one shows CUSTOM. Lean, shake and
  // head motion are on the cockpit and hood cameras only.
  if (BuiltinModInstalled("immersive_camera")) {
    const std::string_view groups[] = {"pinyon_shift_camera_gforce", "pinyon_shift_camera_lean",
                                       "pinyon_shift_camera_shake", "pinyon_shift_camera_head"};
    std::vector<Choice> presets;
    for (const auto& [label, value] : {std::pair{"OFF", "0.0"}, std::pair{"SUBTLE", "0.5"},
                                       std::pair{"DEFAULT", "1.0"}, std::pair{"STRONG", "1.5"}}) {
      Choice preset{label, {}};
      for (const auto group : groups) preset.values.push_back({std::string(group), value});
      presets.push_back(std::move(preset));
    }
    rows.push_back(Setting("IMMERSIVE CAMERA", std::move(presets)));
    const char* labels[] = {"CAMERA G-FORCE", "CAMERA LEAN", "CAMERA SPEED SHAKE",
                            "CAMERA HEAD MOTION"};
    for (size_t i = 0; i < std::size(groups); ++i) {
      std::vector<Choice> amounts;
      for (int percent = 0; percent <= 200; percent += 25) {
        char value[16];
        std::snprintf(value, sizeof(value), "%.2f", percent / 100.0);
        amounts.push_back({std::to_string(percent) + "%", {{std::string(groups[i]), value}}});
      }
      rows.push_back(Setting(labels[i], std::move(amounts)));
    }
  }
  {
    const uint32_t mask = services_.supported_present_modes
                              ? services_.supported_present_modes()
                              : (rex::ui::Presenter::kPresentModeImmediate |
                                 rex::ui::Presenter::kPresentModeFifo |
                                 rex::ui::Presenter::kPresentModeMailbox |
                                 rex::ui::Presenter::kPresentModeFifoRelaxed);
    std::vector<Choice> vsync_choices;
    if (mask & rex::ui::Presenter::kPresentModeImmediate) {
      vsync_choices.push_back(
          {"OFF (VRR)", {{"present_vsync_mode", "\"off\""}, {"vsync", "false"}}});
    } else {
      vsync_choices.push_back({"OFF", {{"present_vsync_mode", "\"off\""}, {"vsync", "false"}}});
    }
    vsync_choices.push_back({"ON (FIFO)", {{"present_vsync_mode", "\"on\""}, {"vsync", "true"}}});
    if (mask & rex::ui::Presenter::kPresentModeMailbox) {
      vsync_choices.push_back(
          {"FAST (MAILBOX)", {{"present_vsync_mode", "\"mailbox\""}, {"vsync", "true"}}});
    }
    if (mask & rex::ui::Presenter::kPresentModeFifoRelaxed) {
      vsync_choices.push_back(
          {"ADAPTIVE", {{"present_vsync_mode", "\"adaptive\""}, {"vsync", "false"}}});
    }
    rows.push_back(Setting("VSYNC MODE", std::move(vsync_choices)));
  }
  // Legacy Xenos scaling & sharpening controls: when Native ForzaTech owns 3D,
  // F6 > GRAPHICS owns the unified UPSCALER + QUALITY + SHARPENING + FRAME GEN block.
  if (!native_active) {
    std::vector<Choice> scaling = {{"BILINEAR", {{"present_effect", "\"bilinear\""}}},
                                   {"CAS", {{"present_effect", "\"cas\""}}},
                                   {"FSR 1", {{"present_effect", "\"fsr\""}}}};
    const std::string saved_effect = Unquote(Saved("present_effect"));
    std::vector<rex::ui::UpscalerInfo> upscalers =
        services_.upscalers ? services_.upscalers() : std::vector<rex::ui::UpscalerInfo>{};
    // The presenter lists its preferred provider first; the menu goes in
    // version order (FSR 2 before FSR 3).
    std::stable_sort(upscalers.begin(), upscalers.end(),
                     [](const auto& a, const auto& b) { return a.id < b.id; });
    bool saved_listed = false;
    for (const rex::ui::UpscalerInfo& info : upscalers) {
      if (info.kind != rex::ui::UpscalerKind::kTemporal ||
          (!info.available && !SameValue(saved_effect, info.id))) {
        continue;
      }
      saved_listed = saved_listed || SameValue(saved_effect, info.id);
      std::string label = TemporalUpscalerLabel(info.id);
      if (!info.available) label += " (UNAVAILABLE)";
      scaling.push_back({label, {{"present_effect", "\"" + info.id + "\""}}});
    }
    // Set in the launcher or the config for a build without it (DLSS on
    // Linux and macOS): still show the setting, as unavailable.
    if (IsTemporalEffect(saved_effect) && !saved_listed) {
      scaling.push_back({TemporalUpscalerLabel(saved_effect) + " (UNAVAILABLE)",
                         {{"present_effect", "\"" + Lower(saved_effect) + "\""}}});
    }
    rows.push_back(Setting("OUTPUT SCALING", std::move(scaling)));
    rows.push_back(Setting("SHARPENING", {{"OFF", {{"present_fsr_sharpness_reduction", "2.0"}}},
                                          {"LOW", {{"present_fsr_sharpness_reduction", "1.0"}}},
                                          {"MEDIUM", {{"present_fsr_sharpness_reduction", "0.5"}}},
                                          {"HIGH", {{"present_fsr_sharpness_reduction", "0.2"}}},
                                          {"MAX", {{"present_fsr_sharpness_reduction", "0.0"}}}}));
  }
  // HDR output (#417, #442): the image on an HDR (scRGB) swapchain with its
  // white at the paper white, so an HDR desktop does not wash it out, and the
  // scene's highlights (not the HUD or menus) expanded towards the display's
  // peak. All of it applies at once. Offered when the display has HDR on, or
  // while it is set.
#if defined(_WIN32)
  // Windows HDR on for the game's display while it runs and back off when it
  // closes; ON also turns the game's HDR output on (a display already in HDR
  // stays on).
  rows.push_back(Setting("WINDOWS HDR", {{"OFF", {{"pinyon_shift_windows_hdr", "false"}}},
                                         {"ON", {{"pinyon_shift_windows_hdr", "true"},
                                                 {"present_hdr", "true"}}}}));
#endif
  const rex::ui::vulkan::HdrOutputState hdr = rex::ui::vulkan::GetHdrOutputState();
  if (hdr.offered || hdr.active || SameValue(Unquote(Saved("present_hdr")), "true")) {
    rows.push_back(Toggle("HDR", "present_hdr"));
    std::vector<Choice> paper_white;
    for (const char* nits : {"100", "150", "200", "250", "300", "400"}) {
      paper_white.push_back(
          {std::string(nits) + " NITS", {{"present_hdr_paper_white_nits", nits}}});
    }
    rows.push_back(Setting("HDR PAPER WHITE", std::move(paper_white)));
    // How far SDR white in the scene goes from the paper white towards the
    // display's peak (set by the calibration).
    rows.push_back(Setting("HDR HIGHLIGHTS", {{"OFF", {{"present_hdr_highlights", "0.0"}}},
                                              {"LOW", {{"present_hdr_highlights", "0.25"}}},
                                              {"MEDIUM", {{"present_hdr_highlights", "0.5"}}},
                                              {"HIGH", {{"present_hdr_highlights", "1.0"}}}}));
    // 2.2 matches what an SDR monitor shows; sRGB's linear toe lifts the
    // blacks and washes the colors out.
    rows.push_back(Setting("HDR GAMMA", {{"2.2", {{"present_hdr_gamma", "2.2"}}},
                                         {"2.4", {{"present_hdr_gamma", "2.4"}}},
                                         {"SRGB", {{"present_hdr_gamma", "0.0"}}}}));
    // The SDR image on the left, the HDR one on the right; not saved.
    {
      MenuRow compare;
      compare.label = "HDR COMPARE";
      compare.value = [] {
        return std::string(rex::cvar::GetFlagByName("present_hdr_compare") == "true"
                               ? "SDR | HDR"
                               : "OFF");
      };
      compare.adjust = [](int) {
        const bool on = rex::cvar::GetFlagByName("present_hdr_compare") == "true";
        rex::cvar::SetFlagByName("present_hdr_compare", on ? "false" : "true");
      };
      rows.push_back(std::move(compare));
    }
    rows.push_back(Page("HDR CALIBRATION", &SettingsPages::HdrCalibration));
  }
  // The one frame rate: the rate the game simulates and renders at, which
  // sets every CPU cost (LS-1.4). DISPLAY follows the refresh rate: 144 Hz
  // and faster displays then render that many frames. 40 is an even third
  // of 120 Hz (LS-1.6). The host's own presentation limit stays off (as in
  // Lavender Shift), so no second limiter drops frames the game rendered;
  // VSYNC only decides whether presents wait for the display.
  {
    std::vector<Choice> rates = {{"DISPLAY", {{"pinyon_shift_fh1_render_fps_limit", "0"},
                                              {"host_present_fps_limit", "0"}}}};
    for (const char* rate : {"30", "40", "60", "120", "144", "240"}) {
      rates.push_back({rate, {{"pinyon_shift_fh1_render_fps_limit", rate},
                              {"host_present_fps_limit", "0"}}});
    }
    rows.push_back(Setting("FRAME RATE", std::move(rates)));
  }
  // Under Native ForzaTech, FRAME GENERATION lives next to UPSCALER in
  // F6 > GRAPHICS so scaling and frame gen stay in one place with zero duplicates.
#if defined(_WIN32) || defined(__linux__) || defined(__ANDROID__)
  const bool frame_generation_tested = true;
#else
  const bool frame_generation_tested = false;
#endif
  if (!native_active && services_.frame_generators && frame_generation_tested) {
    std::vector<Choice> generators = {{"OFF", {{"present_frame_generation", "\"off\""}}}};
    const std::string saved = Unquote(Saved("present_frame_generation"));
    for (const rex::ui::UpscalerInfo& info : services_.frame_generators()) {
      if (info.available || SameValue(saved, info.id)) {
        std::string label = FrameGeneratorLabel(info.id);
        if (!info.available) label += " (UNAVAILABLE)";
        generators.push_back({std::move(label), {{"present_frame_generation", "\"" + info.id + "\""}}});
      }
    }
    if (generators.size() > 1) {
      rows.push_back(Setting("FRAME GENERATION", std::move(generators)));
    }
  }
  rows.push_back(Page("HUD", &SettingsPages::Hud));
  auto note = [this, native_active, restart = RestartNote(rows)] {
    const std::string pending = restart ? restart() : std::string();
    if (!pending.empty()) {
      return pending;
    }
    // A presentation limit below the game's (set outside this menu) drops
    // frames the game rendered.
    const auto present = Number(Unquote(Saved("host_present_fps_limit")));
    const auto game = Number(Unquote(Saved("pinyon_shift_fh1_render_fps_limit")));
    if (present && *present > 0 && game && (*game == 0 || *game > *present)) {
      return std::string("THE GAME RENDERS FRAMES THE PRESENTATION LIMIT DROPS");
    }
    if (SameValue(Unquote(Saved("present_hdr")), "true") &&
        !rex::ui::vulkan::GetHdrOutputState().offered) {
      return std::string("HDR NEEDS HDR TURNED ON FOR THIS DISPLAY");
    }
    const std::string fg = Unquote(Saved("present_frame_generation"));
    if (!fg.empty() && !SameValue(fg, "off") && FrameGeneratorAvailable(fg)) {
      if (SameValue(Unquote(Saved("present_vsync_mode")), "mailbox")) {
        return std::string("FRAME GENERATION USES FIFO INSTEAD OF MAILBOX");
      }
      const auto cur = services_.current_display ? services_.current_display()
                                                 : rex::ui::Window::DisplayMonitorInfo{};
      const double saved_hz = Number(Unquote(Saved("host_display_refresh_rate"))).value_or(0.0);
      const double hz = saved_hz > 0.0 ? saved_hz : cur.desktop_refresh_hz;
      if (hz > 0.0 && hz < 100.0) {
        return "FRAME GENERATION: THE GAME RENDERS " + std::to_string(int(hz / 2.0 + 0.5)) +
               " FPS, BEST ON 100 HZ AND FASTER";
      }
    }
    return native_active ? NativeSummaryLine() : ResolutionLine();
  };
  return MakeSettingsScreen("DISPLAY", std::move(rows), std::move(note));
}

std::unique_ptr<MenuScreen> SettingsPages::CameraEditor() {
  std::vector<MenuRow> rows;
  for (const auto& [label, key, first, last] : {
           std::tuple{"CHASE HEIGHT", "pinyon_shift_chase_height", -2, 6},
           std::tuple{"CHASE DISTANCE", "pinyon_shift_chase_distance", -4, 12}}) {
    std::vector<Choice> choices;
    for (int step = first; step <= last; ++step) {
      char value[16], text[24];
      std::snprintf(value, sizeof(value), "%.2f", step * 0.25);
      std::snprintf(text, sizeof(text), "%+.2f M", step * 0.25);
      choices.push_back({step == 0 ? "DEFAULT" : text, {{key, value}}});
    }
    rows.push_back(Setting(label, std::move(choices)));
  }
  for (const auto& [label, key, first, last, increment] : {
           std::tuple{"CHASE FIELD OF VIEW", "pinyon_shift_chase_fov", 80, 130, 5},
           std::tuple{"CHASE STIFFNESS", "pinyon_shift_chase_stiffness", 50, 200, 25}}) {
    std::vector<Choice> choices;
    for (int percent = first; percent <= last; percent += increment) {
      char value[16];
      std::snprintf(value, sizeof(value), "%.2f", percent / 100.0);
      choices.push_back({percent == 100 ? "DEFAULT" : std::to_string(percent) + "%", {{key, value}}});
    }
    rows.push_back(Setting(label, std::move(choices)));
  }
  rows.push_back(Setting("DRIVING VIEW",
      {{"NORMAL", {{"pinyon_shift_drive_camera", "0"}}},
       {"WHEEL", {{"pinyon_shift_drive_camera", "10"}}},
       {"REPLAY", {{"pinyon_shift_drive_camera", "15"}}}}));
  MenuRow reset;
  reset.label = "RESET CAMERA EDITOR";
  reset.activate = [this] {
    for (const auto& [key, value] : {
             std::pair{"pinyon_shift_chase_height", "0.0"},
             std::pair{"pinyon_shift_chase_distance", "0.0"},
             std::pair{"pinyon_shift_chase_fov", "1.0"},
             std::pair{"pinyon_shift_chase_stiffness", "1.0"},
             std::pair{"pinyon_shift_drive_camera", "0"}}) {
      config_.Set(key, value);
      rex::cvar::SetFlagByName(key, value);
    }
    Save();
  };
  rows.push_back(std::move(reset));
  return std::make_unique<MenuScreen>("CAMERA EDITOR", std::move(rows), [] {
    return std::string("APPLIES LIVE TO BOTH CHASE VIEWS. OFFSETS ARE RELATIVE TO CAMERA DATA.");
  });
}

std::unique_ptr<MenuScreen> SettingsPages::HdrCalibration() {
  // Test patterns the HDR pass draws under the menu (#442), in three steps:
  // the TV's own brightness for the blacks, then the paper white, then the
  // display's peak, which the highlights expand towards. The pattern is
  // never saved; leaving the page removes it.
  auto step = std::make_shared<int>(1);
  const auto show = [](int pattern) {
    rex::cvar::SetFlagByName("present_hdr_test_pattern", std::to_string(pattern));
  };
  show(*step);
  std::vector<MenuRow> rows;
  {
    MenuRow pattern;
    pattern.label = "STEP";
    pattern.value = [step] {
      static constexpr const char* kSteps[] = {"1 BLACK LEVEL", "2 PAPER WHITE", "3 PEAK"};
      return std::string(kSteps[*step - 1]);
    };
    pattern.adjust = [step, show](int direction) {
      *step = (*step - 1 + (direction < 0 ? 2 : 1)) % 3 + 1;
      show(*step);
    };
    rows.push_back(std::move(pattern));
  }
  {
    std::vector<Choice> paper_white;
    for (int nits = 80; nits <= 500; nits += 10) {
      paper_white.push_back({std::to_string(nits) + " NITS",
                             {{"present_hdr_paper_white_nits", std::to_string(nits)}}});
    }
    MenuRow row = Setting("PAPER WHITE", std::move(paper_white));
    row.enabled = [step] { return *step == 2; };
    rows.push_back(std::move(row));
  }
  {
    std::vector<Choice> peak;
    for (int nits = 300; nits <= 4000; nits += nits < 1500 ? 50 : 100) {
      peak.push_back(
          {std::to_string(nits) + " NITS", {{"present_hdr_peak_nits", std::to_string(nits)}}});
    }
    MenuRow row = Setting("PEAK", std::move(peak));
    row.enabled = [step] { return *step == 3; };
    rows.push_back(std::move(row));
  }
  auto note = [step] {
    switch (*step) {
      case 1:
        return std::string("TV BRIGHTNESS: FIRST SQUARE BLACK, SECOND JUST SHOWS");
      case 2:
        return std::string("THE WHITE SQUARE SHOULD LOOK LIKE WHITE PAPER");
      default:
#if defined(__ANDROID__)
        return std::string("RAISE UNTIL SQUARE DISAPPEARS; IF IT STAYS VISIBLE, KEEP YOUR PEAK");
#else
        return std::string("RAISE THE PEAK UNTIL THE SQUARE DISAPPEARS");
#endif
    }
  };
  auto screen = std::make_unique<MenuScreen>("HDR CALIBRATION", std::move(rows), std::move(note));
  // The patterns' band (hdr_output.ps.glsl kPatternTop and kPatternBottom).
  screen->set_backdrop_gap(0.62f, 0.88f);
  screen->set_on_back([show] { show(0); });
  return screen;
}

std::unique_ptr<MenuScreen> SettingsPages::Graphics() {
  std::vector<MenuRow> rows;
  const bool native_active = !SameValue(Unquote(Saved("pinyon_shift_native_renderer")), "xenos");

#if defined(__ANDROID__)
  auto append_android_driver_rows = [&]() {
    // The Vulkan driver loaded at the next start: AUTO is the one recommended
    // for the GPU (turnip-gen8-v37 on Adreno 8xx, turnip-shift-v1 on Adreno
    // 7xx, both bundled), SYSTEM the
    // device's own, and every package under state/drivers (bundled or
    // imported) by its folder name.
    std::vector<Choice> drivers = {{"AUTO", {{"android_gpu_driver", "\"auto\""}}},
                                   {"SYSTEM", {{"android_gpu_driver", "\"\""}}}};
    if (const char* root = std::getenv("REX_ANDROID_DRIVERS_DIR")) {
      std::vector<std::string> names;
      std::error_code error;
      for (auto it = std::filesystem::directory_iterator(root, error);
           !error && it != std::filesystem::directory_iterator(); it.increment(error)) {
        const std::string name = rex::path_to_utf8(it->path().filename());
        if (it->is_directory(error) && !name.empty() && name[0] != '.') names.push_back(name);
      }
      std::sort(names.begin(), names.end());
      for (const auto& name : names) {
        drivers.push_back({Upper(name), {{"android_gpu_driver", config::Quote(name)}}});
      }
    }
    rows.push_back(Setting("GPU DRIVER", std::move(drivers)));
    {
      MenuRow turbo_row = Setting("GPU TURBO",
                                  {{"OFF (DVFS)", {{"android_gpu_turbo", "false"}}},
                                   {"ON (MAX CLOCKS)", {{"android_gpu_turbo", "true"}}}},
                                  [] { rex::ui::vulkan::SetAndroidGpuTurbo(true); });
      rows.push_back(std::move(turbo_row));
    }
    MenuRow import;
    import.label = "IMPORT DRIVER (.ZIP)";
    import.activate = [] { rex::ui::vulkan::CallAndroidActivityMethod("importGpuDriver"); };
    rows.push_back(std::move(import));
  };
#endif

  auto live_screen_slot = std::make_shared<MenuScreen*>(nullptr);
  if (native_active) {
    MenuRow preview_row;
    preview_row.label = "LIVE WORLD PREVIEW";
    preview_row.value = [self = shared_from_this()]() -> std::string {
      switch (self->live_preview_mode_) {
        case hostui::LivePreviewMode::kSideBySide:
          return "SPLIT VIEW";
        case hostui::LivePreviewMode::kFullscreenPeek:
          return "FULLSCREEN PEEK";
        case hostui::LivePreviewMode::kOff:
          return "OFF";
      }
      return "SPLIT VIEW";
    };
    preview_row.adjust = [self = shared_from_this(), live_screen_slot](int dir) {
      static constexpr hostui::LivePreviewMode kOrder[3] = {
          hostui::LivePreviewMode::kSideBySide,
          hostui::LivePreviewMode::kFullscreenPeek,
          hostui::LivePreviewMode::kOff,
      };
      int cur = 0;
      for (int i = 0; i < 3; ++i) {
        if (kOrder[i] == self->live_preview_mode_) {
          cur = i;
          break;
        }
      }
      const hostui::LivePreviewMode next_mode = kOrder[(cur + dir + 3) % 3];
      self->live_preview_mode_ = next_mode;
      if (*live_screen_slot) {
        (*live_screen_slot)->set_live_preview_mode(next_mode);
      }
    };
    rows.push_back(std::move(preview_row));
  }

  {
    MenuRow renderer_row = Setting(
        "3D RENDERER",
        {{"NATIVE FORZATECH", {{"pinyon_shift_native_renderer", "\"native\""}}},
         {"XENOS", {{"pinyon_shift_native_renderer", "\"xenos\""}}}},
        [self = shared_from_this()] {
          auto next = self->Graphics();
          for (size_t i = 0; i < next->rows().size(); ++i) {
            if (next->rows()[i].label == "3D RENDERER") {
              next->SetFocus(i);
              break;
            }
          }
          self->host_ui_.ReplaceTop(std::move(next));
        });
    rows.push_back(std::move(renderer_row));
  }

  if (native_active) {
    // Hardware-tier one-click recommended defaults (for both Android & desktop).
    if (services_.recommended_preset) {
      const auto preset = services_.recommended_preset();
      const size_t rec_idx = rows.size();
      MenuRow rec_row;
      rec_row.label = "RECOMMENDED DEFAULTS";
      rec_row.value = [label = std::string(preset.tier_label)] { return label; };
      rec_row.activate = [self = shared_from_this(), preset, rec_idx] {
        pinyon_shift::platform::ApplyHardwarePresetNow(preset, self->config_);
        auto next = self->Graphics();
        next->SetFocus(rec_idx);
        self->host_ui_.ReplaceTop(std::move(next));
      };
      rows.push_back(std::move(rec_row));
    }

    const std::string saved_eff = Unquote(Saved("present_effect"));
    const bool temporal_aa_active =
        IsTemporalEffect(saved_eff) && TemporalUpscalerAvailable(saved_eff);
    const std::string managed_label =
        "MANAGED (" + TemporalUpscalerLabel(saved_eff.empty() ? "UPSCALER" : saved_eff) + ")";

    // 1. Target Output Resolution (replaces legacy 1X..4X Xenos Resolution Scale!)
    {
      std::vector<Choice> targets = {
          {
#if defined(__ANDROID__)
              "PANEL / NATIVE",
#else
              "DESKTOP / NATIVE",
#endif
              {{"pinyon_shift_native_target_width", "0"},
               {"pinyon_shift_native_target_height", "0"}}}};
      std::vector<std::pair<uint32_t, uint32_t>> res_list = {
          {1280, 720}, {1600, 900}, {1920, 1080}, {2560, 1440}, {2560, 1600},
          {3440, 1440}, {3840, 2160}, {5120, 1440}};
      if (services_.current_display) {
        const auto cur = services_.current_display();
        for (const auto& m : cur.modes) {
          if (m.width >= 1280 && m.height >= 720) {
            const std::pair<uint32_t, uint32_t> p{m.width, m.height};
            if (std::find(res_list.begin(), res_list.end(), p) == res_list.end()) {
              res_list.push_back(p);
            }
          }
        }
      }
      std::sort(res_list.begin(), res_list.end());
      for (const auto& [rw, rh] : res_list) {
        targets.push_back({std::to_string(rw) + "X" + std::to_string(rh),
                           {{"pinyon_shift_native_target_width", std::to_string(rw)},
                            {"pinyon_shift_native_target_height", std::to_string(rh)}}});
      }
      rows.push_back(Setting("TARGET RESOLUTION", std::move(targets)));
    }
    rows.push_back(Setting("ASPECT RATIO",
                           {{"AUTO (FILL)", {{"pinyon_shift_native_aspect", "\"auto\""}}},
                            {"16:9 (LETTERBOX)", {{"pinyon_shift_native_aspect", "\"16:9\""}}},
                            {"16:10", {{"pinyon_shift_native_aspect", "\"16:10\""}}},
                            {"21:9", {{"pinyon_shift_native_aspect", "\"21:9\""}}},
                            {"32:9", {{"pinyon_shift_native_aspect", "\"32:9\""}}}}));

    // 2. Unified Upscaler + Quality Mode + Render Scale %
    {
      std::vector<Choice> upscaler_choices = {{"OFF", {{"present_effect", "\"bilinear\""}}},
                                              {"CAS", {{"present_effect", "\"cas\""}}},
                                              {"FSR 1", {{"present_effect", "\"fsr\""}}}};
      std::vector<rex::ui::UpscalerInfo> upscalers =
          services_.upscalers ? services_.upscalers() : std::vector<rex::ui::UpscalerInfo>{};
      std::stable_sort(upscalers.begin(), upscalers.end(),
                       [](const auto& a, const auto& b) { return a.id < b.id; });
      std::string saved_unavail_reason;
      for (const auto& info : upscalers) {
        if (info.kind != rex::ui::UpscalerKind::kTemporal) continue;
        const bool is_npu_provider = SameValue(info.id, "qnn_sr") || SameValue(info.id, "anf_sr");
        const bool is_ls1_provider = SameValue(info.id, "ls1");
        if (!info.available && !SameValue(saved_eff, info.id) && !is_npu_provider &&
            !is_ls1_provider) {
          continue;
        }
        std::string label = TemporalUpscalerLabel(info.id);
        if (!info.available) {
          label += is_npu_provider
                       ? " (FALLBACK: SGSR 2)"
                       : (is_ls1_provider ? " (SELECT LOSSLESS.DLL)" : " (UNAVAILABLE)");
          if (SameValue(saved_eff, info.id) && !info.unavailable_reason.empty()) {
            saved_unavail_reason = info.unavailable_reason;
          }
        }
        upscaler_choices.push_back({label, {{"present_effect", "\"" + info.id + "\""}}});
      }
      const size_t up_idx = rows.size();
      MenuRow up_row = Setting("UPSCALER", std::move(upscaler_choices),
                               [self = shared_from_this(), up_idx] {
                                 auto next = self->Graphics();
                                 next->SetFocus(up_idx);
                                 self->host_ui_.ReplaceTop(std::move(next));
                               });
      if (!saved_unavail_reason.empty()) {
        up_row.description = saved_unavail_reason;
      }
      rows.push_back(std::move(up_row));
    }
    if (SameValue(saved_eff, "ls1") && TemporalUpscalerAvailable("ls1")) {
      rows.push_back(Setting("LS1 MODE",
                             {{"QUALITY (4-PASS)", {{"present_ls1_performance", "false"}}},
                              {"PERFORMANCE (2-PASS)", {{"present_ls1_performance", "true"}}}}));
    }
    if (temporal_aa_active) {
      const size_t qm_idx = rows.size();
      MenuRow qm_row =
          Setting("UPSCALER QUALITY",
                  {{"NATIVE AA (100%)", {{"present_fsr_quality_mode", "\"nativeaa\""}}},
                   {"QUALITY (67%)", {{"present_fsr_quality_mode", "\"quality\""}}},
                   {"BALANCED (59%)", {{"present_fsr_quality_mode", "\"balanced\""}}},
                   {"PERFORMANCE (50%)", {{"present_fsr_quality_mode", "\"performance\""}}},
                   {"ULTRA PERF (33%)", {{"present_fsr_quality_mode", "\"ultra_performance\""}}},
                   {"CUSTOM %", {{"present_fsr_quality_mode", "\"auto\""}}}},
                  [self = shared_from_this(), qm_idx] {
                    auto next = self->Graphics();
                    next->SetFocus(qm_idx);
                    self->host_ui_.ReplaceTop(std::move(next));
                  });
      rows.push_back(std::move(qm_row));
    }
    if (!temporal_aa_active || SameValue(Unquote(Saved("present_fsr_quality_mode")), "auto")) {
      std::vector<Choice> pcts;
      for (int p : {50, 67, 75, 80, 85, 100, 125, 150}) {
        pcts.push_back(
            {std::to_string(p) + "%", {{"pinyon_shift_native_render_scale_pct", std::to_string(p)}}});
      }
      rows.push_back(Setting("RENDER SCALE", std::move(pcts)));
    }
    if (SameValue(saved_eff, "dlss") && TemporalUpscalerAvailable("dlss")) {
      rows.push_back(Setting("DLSS PRESET",
                             {{"AUTO (DLSS 4.5)", {{"present_dlss_preset", "\"auto\""}}},
                              {"K (GEN-1 FAST)", {{"present_dlss_preset", "\"k\""}}},
                              {"M (GEN-2 PERF)", {{"present_dlss_preset", "\"m\""}}},
                              {"L (GEN-2 ULTRA)", {{"present_dlss_preset", "\"l\""}}},
                              {"J", {{"present_dlss_preset", "\"j\""}}},
                              {"DRIVER DEFAULT", {{"present_dlss_preset", "\"default\""}}}}));
    }
    if (!saved_eff.empty() && !SameValue(saved_eff, "bilinear")) {
      rows.push_back(Setting("SHARPENING",
                             {{"OFF", {{"present_fsr_sharpness_reduction", "2.0"}}},
                              {"LOW", {{"present_fsr_sharpness_reduction", "1.0"}}},
                              {"MEDIUM", {{"present_fsr_sharpness_reduction", "0.5"}}},
                              {"HIGH", {{"present_fsr_sharpness_reduction", "0.2"}}},
                              {"MAX", {{"present_fsr_sharpness_reduction", "0.0"}}}}));
    }

    // 2b. Frame Generation (single home under Native across desktop & Android:
    // only providers confirmed available on this system).
#if defined(_WIN32) || defined(__linux__) || defined(__ANDROID__)
    if (services_.frame_generators) {
      std::vector<Choice> generators = {{"OFF", {{"present_frame_generation", "\"off\""}}}};
      const std::string saved_fg = Unquote(Saved("present_frame_generation"));
      std::string saved_fg_reason;
      for (const rex::ui::UpscalerInfo& info : services_.frame_generators()) {
        const bool is_npu_fg = SameValue(info.id, "qnn_fg") || SameValue(info.id, "anf_fg");
        const bool is_lsfg = SameValue(info.id, "lsfg");
        if (info.available || SameValue(saved_fg, info.id) || is_npu_fg || is_lsfg) {
          std::string label = FrameGeneratorLabel(info.id);
          if (!info.available) {
            label += is_npu_fg ? " (FALLBACK: MVFG)"
                               : (is_lsfg ? " (SELECT LOSSLESS.DLL)" : " (UNAVAILABLE)");
            if (SameValue(saved_fg, info.id) && !info.unavailable_reason.empty()) {
              saved_fg_reason = info.unavailable_reason;
            }
          }
          generators.push_back(
              {std::move(label), {{"present_frame_generation", "\"" + info.id + "\""}}});
        }
      }
      if (generators.size() > 1) {
        const size_t fg_idx = rows.size();
        MenuRow fg_row = Setting("FRAME GENERATION", std::move(generators),
                                 [self = shared_from_this(), fg_idx] {
                                   auto next = self->Graphics();
                                   next->SetFocus(fg_idx);
                                   self->host_ui_.ReplaceTop(std::move(next));
                                 });
        if (!saved_fg_reason.empty()) {
          fg_row.description = saved_fg_reason;
        }
        rows.push_back(std::move(fg_row));
      }
      if (SameValue(saved_fg, "lsfg") && FrameGeneratorAvailable("lsfg")) {
        rows.push_back(Setting("LSFG MODE",
                               {{"QUALITY", {{"present_lsfg_performance", "false"}}},
                                {"PERFORMANCE", {{"present_lsfg_performance", "true"}}}}));
        rows.push_back(Setting("LSFG FLOW SCALE",
                               {{"50% (FAST)", {{"present_lsfg_flow_scale", "0.5"}}},
                                {"75% (BALANCED)", {{"present_lsfg_flow_scale", "0.75"}}},
                                {"100% (NATIVE)", {{"present_lsfg_flow_scale", "1.0"}}}}));
      }
      // Lossless.dll picker (in-game on both Android & Desktop) for LS1 & LSFG.
      {
        const size_t dll_idx = rows.size();
        MenuRow dll_row;
        dll_row.label = "LOSSLESS.DLL";
        dll_row.description =
            "Select your own Lossless.dll to enable Lossless Scaling (LS1) upscaling and LSFG 3.1 "
            "frame generation immediately.";
        dll_row.value = [self = shared_from_this()]() -> std::string {
          if (self->FrameGeneratorAvailable("lsfg") || self->TemporalUpscalerAvailable("ls1")) {
            return "READY";
          }
          const std::string configured = Unquote(self->Saved("present_lsfg_dll"));
          return configured.empty() ? "SELECT FILE..." : "NOT FOUND";
        };
        dll_row.activate = [self = shared_from_this(), dll_idx] {
#if defined(__ANDROID__)
          rex::ui::vulkan::CallAndroidActivityMethod("importLosslessDll");
#elif defined(_WIN32)
          HMODULE comdlg = LoadLibraryW(L"comdlg32.dll");
          using GetOpenFileNameWFn = BOOL(WINAPI*)(LPOPENFILENAMEW);
          auto open_fn = comdlg ? reinterpret_cast<GetOpenFileNameWFn>(
                                      GetProcAddress(comdlg, "GetOpenFileNameW"))
                                : nullptr;
          if (open_fn) {
            wchar_t path_buf[MAX_PATH * 4]{};
            OPENFILENAMEW ofn{};
            ofn.lStructSize = sizeof(ofn);
            ofn.lpstrFilter = L"Lossless Scaling DLL (Lossless.dll)\0*.dll\0All Files\0*.*\0";
            ofn.lpstrFile = path_buf;
            ofn.nMaxFile = DWORD(std::size(path_buf));
            ofn.lpstrTitle = L"Select Lossless.dll";
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (open_fn(&ofn) && path_buf[0] != L'\0') {
              std::string utf8 = rex::path_to_utf8(std::filesystem::path(path_buf));
              std::replace(utf8.begin(), utf8.end(), '\\', '/');
              self->config_.Set("present_lsfg_dll", config::Quote(utf8));
              rex::cvar::SetFlagByName("present_lsfg_dll", utf8);
              self->Save();
              auto next = self->Graphics();
              next->SetFocus(dll_idx);
              self->host_ui_.ReplaceTop(std::move(next));
            }
          }
          if (comdlg) FreeLibrary(comdlg);
#else
          self->host_ui_.ShowToast("LOSSLESS.DLL", "SET PATH IN CONFIG",
                                   "Set present_lsfg_dll in pinyon_shift.toml or install Lossless "
                                   "Scaling in Steam.");
          (void)dll_idx;
#endif
        };
        rows.push_back(std::move(dll_row));
      }
    }
#endif

    // 3. Quality Preset (Retail Pure / Low / Medium / High / Ultra / Next-Gen / Retail Next-Gen / Custom)
    const std::string saved_q = Unquote(Saved("pinyon_shift_native_renderer_quality"));
#if defined(__ANDROID__)
    constexpr bool kMobile = true;
#else
    constexpr bool kMobile = false;
#endif
    auto seed_custom_from = [](SettingsPages& page, const std::string& prev_q) {
      auto set_both = [&page](const char* key, const char* literal) {
        page.config_.Set(key, literal);
        rex::cvar::SetFlagByName(key, Unquote(literal));
      };
      const bool is_nextgen = (prev_q == "6");
      const bool is_retail_ng = (prev_q == "7");
      const bool is_any_nextgen = (is_nextgen || is_retail_ng);
      const bool is_retail_base = (prev_q == "4" || is_retail_ng);
      const bool is_ultra = (prev_q == "3" || is_nextgen);
      const bool is_high = (prev_q == "2");
      const bool is_med = (prev_q == "1");
      set_both("pinyon_shift_native_ssao",
               is_any_nextgen ? "5"
               : (prev_q == "3") ? (kMobile ? "3" : "4")
               : is_high ? (kMobile ? "0" : "3")
               : (is_med && !kMobile) ? "1" : "0");
      set_both("pinyon_shift_native_contact_shadows",
               (is_ultra || ((is_high || is_med) && !kMobile)) ? "true" : "false");
      set_both("pinyon_shift_native_ssr",
               kMobile ? "0" : (prev_q == "3") ? "2" : is_high ? "1" : "0");
      set_both("pinyon_shift_native_volumetric_fog",
               (prev_q == "3") ? (kMobile ? "1" : "2")
               : is_nextgen ? "1"
               : (is_high && !kMobile) ? "1" : "0");
      set_both("pinyon_shift_native_shadow_pcss",
               (is_ultra || is_high || (is_med && !kMobile)) ? "true" : "false");
      set_both("pinyon_shift_native_shadow_distance", is_ultra ? "2" : is_high ? "1" : "0");
      if (Unquote(page.Saved("pinyon_shift_native_velocity_blur")).empty()) {
        set_both("pinyon_shift_native_velocity_blur",
                 (is_retail_base || is_nextgen) ? "3"
                 : (prev_q == "3") ? (kMobile ? "3" : "2")
                 : (is_high && !kMobile) ? "1" : "0");
      }
      set_both("pinyon_shift_native_vrs",
               kMobile ? (is_ultra ? "false" : "true")
                       : ((is_retail_base || is_ultra) ? "false" : "true"));
      if (prev_q == "4" || Unquote(page.Saved("pinyon_shift_native_tonemapper")).empty()) {
        set_both("pinyon_shift_native_tonemapper", "0");
      }
      set_both("pinyon_shift_native_hex_tiling", (!kMobile && (is_ultra || is_high)) ? "true" : "false");
      set_both("pinyon_shift_native_model_lod",
               is_ultra ? "3"
               : (is_high || (is_retail_base && !kMobile)) ? "2"
               : (is_med || is_retail_base) ? "1" : "0");
      set_both("pinyon_shift_native_draw_distance",
               is_ultra ? "3"
               : (is_high || (is_retail_base && !kMobile)) ? "2"
               : (is_med || is_retail_base) ? "1" : "0");
      set_both("pinyon_shift_native_car_detail",
               (is_ultra || (is_high && !kMobile)) ? "true" : "false");
      if (prev_q == "4" || Unquote(page.Saved("pinyon_shift_native_max_lod")).empty()) {
        set_both("pinyon_shift_native_max_lod", "false");
      }
      set_both("pinyon_shift_native_weather", is_any_nextgen ? (kMobile ? "2" : "3") : "0");
      set_both("pinyon_shift_native_atmosphere", is_any_nextgen ? "2" : "0");
      set_both("pinyon_shift_native_cloud_shadows", is_any_nextgen ? (kMobile ? "1" : "2") : "0");
      set_both("pinyon_shift_native_pbr_ibl", is_any_nextgen ? "2" : "0");
      set_both("pinyon_shift_native_foliage", is_any_nextgen ? "2" : "0");
      set_both("pinyon_shift_native_hdr_aa", is_any_nextgen ? "1" : "0");
      set_both("pinyon_shift_native_bloom_grading", is_any_nextgen ? "2" : "0");
      set_both("pinyon_shift_native_headlight_shadows", is_any_nextgen ? (kMobile ? "1" : "2") : "0");
      set_both("pinyon_shift_native_water", is_any_nextgen ? "1" : "0");
      set_both("pinyon_shift_native_hd_cliffs", is_any_nextgen ? "1" : "0");
      static constexpr const char* kXb1Keys[] = {
          "pinyon_shift_native_xb1_sky_luts",
          "pinyon_shift_native_xb1_car_pbr_vfx",
          "pinyon_shift_native_xb1_world_textures",
          "pinyon_shift_native_xb1_car_models",
          "pinyon_shift_native_xb1_audio",
      };
      for (const char* k : kXb1Keys) {
        const bool keep_on = is_any_nextgen && !SameValue(Unquote(page.Saved(k)), "false");
        set_both(k, keep_on ? "true" : "false");
      }
    };
    {
      const size_t q_idx = rows.size();
      const std::string prev_q = saved_q;
      MenuRow q_row = Setting("QUALITY PRESET",
                              {{"RETAIL PURE", {{"pinyon_shift_native_renderer_quality", "4"}}},
                               {"LOW", {{"pinyon_shift_native_renderer_quality", "0"}}},
                               {"MEDIUM", {{"pinyon_shift_native_renderer_quality", "1"}}},
                               {"HIGH", {{"pinyon_shift_native_renderer_quality", "2"}}},
                               {"ULTRA", {{"pinyon_shift_native_renderer_quality", "3"}}},
                               {"NEXT-GEN", {{"pinyon_shift_native_renderer_quality", "6"}}},
                               {"RETAIL NEXT-GEN", {{"pinyon_shift_native_renderer_quality", "7"}}},
                               {"CUSTOM", {{"pinyon_shift_native_renderer_quality", "5"}}}},
                              [self = shared_from_this(), seed_custom_from, prev_q, q_idx] {
                                const std::string new_q =
                                    Unquote(self->Saved("pinyon_shift_native_renderer_quality"));
                                if (new_q == "5" && prev_q != "5") {
                                  seed_custom_from(*self, prev_q);
                                  self->Save();
                                }
                                auto next = self->Graphics();
                                next->SetFocus(q_idx);
                                self->host_ui_.ReplaceTop(std::move(next));
                              });
      rows.push_back(std::move(q_row));
    }

    // 4. Anti-Aliasing: MSAA remains user-selectable even with temporal/NPU
    // upscalers (2x/4x hardware MSAA resolves depth + MVs cleanly into SGSR 2 /
    // QNN SR / FSR), while spatial post-process AA stays managed by the upscaler.
    rows.push_back(Setting("MSAA",
                           {{"1X", {{"pinyon_shift_native_renderer_msaa", "1"}}},
                            {"2X", {{"pinyon_shift_native_renderer_msaa", "2"}}},
                            {"4X", {{"pinyon_shift_native_renderer_msaa", "4"}}}}));
    if (temporal_aa_active) {
      MenuRow ppaa_locked;
      ppaa_locked.label = "POST-PROCESS AA";
      ppaa_locked.value = [managed_label] { return managed_label; };
      ppaa_locked.enabled = [] { return false; };
      rows.push_back(std::move(ppaa_locked));
    } else {
      rows.push_back(Setting("POST-PROCESS AA",
                             {{"OFF", {{"swap_post_effect", "\"none\""}}},
                              {"FXAA", {{"swap_post_effect", "\"fxaa\""}}},
                              {"FXAA EXTREME", {{"swap_post_effect", "\"fxaa_extreme\""}}},
                              {"SMAA 1X", {{"swap_post_effect", "\"smaa\""}}}}));
    }

    rows.push_back(Setting("ANISOTROPIC FILTERING",
                           {{"1X", {{"pinyon_shift_native_anisotropy", "1"}}},
                            {"2X", {{"pinyon_shift_native_anisotropy", "2"}}},
                            {"4X", {{"pinyon_shift_native_anisotropy", "4"}}},
                            {"8X", {{"pinyon_shift_native_anisotropy", "8"}}},
                            {"16X", {{"pinyon_shift_native_anisotropy", "16"}}}}));
    rows.push_back(Setting("SHADOW RESOLUTION",
                           {{"1024", {{"pinyon_shift_native_renderer_shadow_size", "1024"}}},
                            {"2048", {{"pinyon_shift_native_renderer_shadow_size", "2048"}}},
                            {"4096", {{"pinyon_shift_native_renderer_shadow_size", "4096"}}}}));
    rows.push_back(Setting("SHADOW CASCADES",
                           {{"2", {{"pinyon_shift_native_renderer_shadow_cascades", "2"}}},
                            {"3", {{"pinyon_shift_native_renderer_shadow_cascades", "3"}}}}));
    rows.push_back(Toggle("BLOOM", "pinyon_shift_native_bloom"));
    rows.push_back(Toggle("DEPTH OF FIELD", "pinyon_shift_native_dof"));
    rows.push_back(Setting("MOTION BLUR",
                           {{"OFF",
                             {{"pinyon_shift_native_velocity_blur", "0"},
                              {"disable_motion_blur", "true"}}},
                            {"RETAIL",
                             {{"pinyon_shift_native_velocity_blur", "3"},
                              {"disable_motion_blur", "false"}}},
                            {"SOTA (LOW)",
                             {{"pinyon_shift_native_velocity_blur", "1"},
                              {"disable_motion_blur", "false"}}},
                            {"SOTA (HIGH)",
                             {{"pinyon_shift_native_velocity_blur", "2"},
                              {"disable_motion_blur", "false"}}}}));
#if !defined(__ANDROID__)
    rows.push_back(Setting("RAY TRACING",
                           {{"OFF", {{"pinyon_shift_native_renderer_rt", "0"}}},
                            {"HYBRID", {{"pinyon_shift_native_renderer_rt", "1"}}},
                            {"PATH TRACE", {{"pinyon_shift_native_renderer_rt", "2"}}}}));
#endif

    // Tonemapper & Max LOD: directly visible & live-adjustable on all non-Retail Native presets
    // (Low/Medium/High/Ultra/Custom/Next-Gen/Retail Next-Gen), strictly locked on Retail Pure (q=4).
    if (SameValue(saved_q, "4")) {
      MenuRow tm_locked;
      tm_locked.label = "TONEMAPPER";
      tm_locked.value = [] { return std::string("HABLE (RETAIL)"); };
      tm_locked.enabled = [] { return false; };
      rows.push_back(std::move(tm_locked));

      MenuRow lod_locked;
      lod_locked.label = "MAX LOD";
      lod_locked.value = [] { return std::string("OFF"); };
      lod_locked.enabled = [] { return false; };
      rows.push_back(std::move(lod_locked));
    } else {
      rows.push_back(Setting("TONEMAPPER",
                             {{"HABLE (RETAIL)", {{"pinyon_shift_native_tonemapper", "0"}}},
                              {"AGX", {{"pinyon_shift_native_tonemapper", "1"}}},
                              {"GT FILMIC", {{"pinyon_shift_native_tonemapper", "2"}}},
                              {"PBR NEUTRAL", {{"pinyon_shift_native_tonemapper", "3"}}}}));
      rows.push_back(Setting("MAX LOD",
                             {{"OFF", {{"pinyon_shift_native_max_lod", "false"}}},
                              {"ON", {{"pinyon_shift_native_max_lod", "true"}}}}));
    }

    // 5. All 17 individual Next-Gen Graphics & XB1 HD Asset Pack toggles (always visible
    // whenever Native ForzaTech is selected; display true effective preset values and
    // auto-seed cleanly into CUSTOM when stepping away from a locked preset).
    auto add_preset_aware_setting =
        [&](const char* label, const char* cvar_name, std::vector<Choice> choices,
            std::function<std::string(const std::string&)> effective_for_preset,
            bool live_on_nextgen) {
          const size_t row_idx = rows.size();
          MenuRow row;
          row.label = label;
          auto shared = std::make_shared<std::vector<Choice>>(std::move(choices));
          std::string cvar_key(cvar_name);
          std::string label_str(label);
          row.value = [self = shared_from_this(), shared, cvar_key, effective_for_preset] {
            const std::string cur_q = Unquote(self->Saved("pinyon_shift_native_renderer_quality"));
            const std::string eff = SameValue(cur_q, "5") ? Unquote(self->Saved(cvar_key))
                                                          : effective_for_preset(cur_q);
            for (const auto& c : *shared) {
              if (!c.values.empty() && SameValue(Unquote(c.values[0].second), eff)) {
                return c.label;
              }
            }
            return std::string("CUSTOM");
          };
          auto apply_preset_choice = [self = shared_from_this(), shared, cvar_key, label_str,
                                      seed_custom_from, live_on_nextgen, row_idx](int target_idx) {
            const auto& opts = *shared;
            if (target_idx < 0 || target_idx >= int(opts.size())) return;
            const std::string prev_q = Unquote(self->Saved("pinyon_shift_native_renderer_quality"));
            const bool is_custom = SameValue(prev_q, "5");
            const bool is_any_nextgen = (SameValue(prev_q, "6") || SameValue(prev_q, "7"));
            const bool stay_in_preset = is_custom || (live_on_nextgen && is_any_nextgen);
            if (!stay_in_preset) {
              seed_custom_from(*self, prev_q);
              self->config_.Set("pinyon_shift_native_renderer_quality", "5");
              rex::cvar::SetFlagByName("pinyon_shift_native_renderer_quality", "5");
            }
            std::string values;
            for (const auto& [name, literal] : opts[size_t(target_idx)].values) {
              self->config_.Set(name, literal);
              if (!NeedsRestart(name)) {
                rex::cvar::SetFlagByName(name, Unquote(literal));
              }
              values += (values.empty() ? "" : " ") + name + "=" + Unquote(literal);
            }
            if (!stay_in_preset) {
              values += " pinyon_shift_native_renderer_quality=5";
            }
            diagnostics::RecordEvent("settings.changed",
                                     {{"row", label_str},
                                      {"choice", opts[size_t(target_idx)].label},
                                      {"values", values}});
            self->Save();
            if (!stay_in_preset) {
              auto next_screen = self->Graphics();
              next_screen->SetFocus(row_idx);
              self->host_ui_.ReplaceTop(std::move(next_screen));
            }
          };
          if (shared->size() <= 2u) {
            row.adjust = [self = shared_from_this(), shared, cvar_key, effective_for_preset,
                          apply_preset_choice](int dir) {
              const std::string prev_q =
                  Unquote(self->Saved("pinyon_shift_native_renderer_quality"));
              const bool is_custom = SameValue(prev_q, "5");
              const std::string eff =
                  is_custom ? Unquote(self->Saved(cvar_key)) : effective_for_preset(prev_q);
              const auto& opts = *shared;
              const int count = int(opts.size());
              int current = -1;
              for (int i = 0; i < count; ++i) {
                if (!opts[size_t(i)].values.empty() &&
                    SameValue(Unquote(opts[size_t(i)].values[0].second), eff)) {
                  current = i;
                  break;
                }
              }
              const int next = current < 0 ? 0 : (current + dir + count) % count;
              apply_preset_choice(next);
            };
          } else {
            row.activate = [self = shared_from_this(), shared, cvar_key, label_str,
                            effective_for_preset, apply_preset_choice] {
              const std::string prev_q =
                  Unquote(self->Saved("pinyon_shift_native_renderer_quality"));
              const bool is_custom = SameValue(prev_q, "5");
              const std::string eff =
                  is_custom ? Unquote(self->Saved(cvar_key)) : effective_for_preset(prev_q);
              const auto& opts = *shared;
              int current = -1;
              for (int i = 0; i < int(opts.size()); ++i) {
                if (!opts[size_t(i)].values.empty() &&
                    SameValue(Unquote(opts[size_t(i)].values[0].second), eff)) {
                  current = i;
                  break;
                }
              }
              auto picker_ptr = std::make_shared<MenuScreen*>(nullptr);
              std::vector<MenuRow> picker_rows;
              picker_rows.reserve(opts.size());
              for (int i = 0; i < int(opts.size()); ++i) {
                MenuRow opt_row;
                opt_row.label = opts[size_t(i)].label;
                if (i == current) {
                  opt_row.value = [] { return std::string("CURRENT"); };
                }
                opt_row.activate = [self, picker_ptr, apply_preset_choice, i, current] {
                  if (*picker_ptr) {
                    self->host_ui_.Finish(*picker_ptr);
                  }
                  if (i != current || current < 0) {
                    apply_preset_choice(i);
                  }
                };
                picker_rows.push_back(std::move(opt_row));
              }
              auto picker = std::make_unique<MenuScreen>(label_str, std::move(picker_rows));
              picker->set_body(
                  "Highlight an option and press A to confirm and apply. Press B to cancel.");
              if (current >= 0) {
                picker->SetFocus(size_t(current));
              }
              *picker_ptr = picker.get();
              self->host_ui_.Push(std::move(picker));
            };
          }
          rows.push_back(std::move(row));
        };

    auto nextgen_eff = [](const char* on_val) {
      return [on_val](const std::string& q) -> std::string {
        return (SameValue(q, "6") || SameValue(q, "7")) ? std::string(on_val) : std::string("0");
      };
    };
    auto xb1_asset_eff = [self = shared_from_this()](const char* cvar_name) {
      std::string key(cvar_name);
      return [self, key](const std::string& q) -> std::string {
        if (SameValue(q, "6") || SameValue(q, "7")) {
          return SameValue(Unquote(self->Saved(key)), "false") ? "false" : "true";
        }
        return "false";
      };
    };

    // 1. AMBIENT OCCLUSION
    add_preset_aware_setting(
        "AMBIENT OCCLUSION", "pinyon_shift_native_ssao",
        {{"OFF", {{"pinyon_shift_native_ssao", "0"}}},
         {"LOW", {{"pinyon_shift_native_ssao", "1"}}},
         {"MEDIUM", {{"pinyon_shift_native_ssao", "2"}}},
         {"HIGH", {{"pinyon_shift_native_ssao", "3"}}},
         {"ULTRA", {{"pinyon_shift_native_ssao", "4"}}},
         {"VB-GTAO (SOTA)", {{"pinyon_shift_native_ssao", "5"}}}},
        [](const std::string& q) -> std::string {
          if (SameValue(q, "6") || SameValue(q, "7")) return "5";
          if (SameValue(q, "3")) return kMobile ? "3" : "4";
          if (SameValue(q, "2")) return kMobile ? "0" : "3";
          if (SameValue(q, "1")) return kMobile ? "0" : "1";
          return "0";
        },
        /*live_on_nextgen=*/false);
    // 2. DYNAMIC WEATHER
    add_preset_aware_setting(
        "DYNAMIC WEATHER", "pinyon_shift_native_weather",
        {{"OFF (RETAIL)", {{"pinyon_shift_native_weather", "0"}}},
         {"WETNESS ONLY", {{"pinyon_shift_native_weather", "1"}}},
         {"PUDDLES + SSR", {{"pinyon_shift_native_weather", "2"}}},
         {"FULL (RAIN/BEADS)", {{"pinyon_shift_native_weather", "3"}}}},
        nextgen_eff(kMobile ? "2" : "3"),
        /*live_on_nextgen=*/false);
    // 3. WEATHER PRESET
    add_preset_aware_setting(
        "WEATHER PRESET", "pinyon_shift_native_weather_preset",
        {{"DRY", {{"pinyon_shift_native_weather_preset", "0"}}},
         {"DYNAMIC", {{"pinyon_shift_native_weather_preset", "1"}}},
         {"OVERCAST", {{"pinyon_shift_native_weather_preset", "2"}}},
         {"RAIN", {{"pinyon_shift_native_weather_preset", "3"}}},
         {"STORM", {{"pinyon_shift_native_weather_preset", "4"}}}},
        [self = shared_from_this()](const std::string& q) -> std::string {
          if (SameValue(q, "6") || SameValue(q, "7")) {
            const std::string s = Unquote(self->Saved("pinyon_shift_native_weather_preset"));
            return s.empty() ? "1" : s;
          }
          return "0";
        },
        /*live_on_nextgen=*/true);
    // 4. SURFACE WETNESS
    add_preset_aware_setting(
        "SURFACE WETNESS", "pinyon_shift_native_wetness_override",
        {{"AUTO (WEATHER)", {{"pinyon_shift_native_wetness_override", "-1.0"}}},
         {"0% DRY", {{"pinyon_shift_native_wetness_override", "0.0"}}},
         {"25% DAMP", {{"pinyon_shift_native_wetness_override", "0.25"}}},
         {"50% WET", {{"pinyon_shift_native_wetness_override", "0.5"}}},
         {"75% PUDDLES", {{"pinyon_shift_native_wetness_override", "0.75"}}},
         {"100% SOAKED", {{"pinyon_shift_native_wetness_override", "1.0"}}}},
        [self = shared_from_this()](const std::string& q) -> std::string {
          if (SameValue(q, "6") || SameValue(q, "7")) {
            const std::string s = Unquote(self->Saved("pinyon_shift_native_wetness_override"));
            return s.empty() ? "-1.0" : s;
          }
          return "-1.0";
        },
        /*live_on_nextgen=*/true);
    // 5. ATMOSPHERE SKY
    add_preset_aware_setting(
        "ATMOSPHERE SKY", "pinyon_shift_native_atmosphere",
        {{"RETAIL", {{"pinyon_shift_native_atmosphere", "0"}}},
         {"RAYLEIGH + MIE", {{"pinyon_shift_native_atmosphere", "1"}}},
         {"FULL (+AIRGLOW/BOW)", {{"pinyon_shift_native_atmosphere", "2"}}}},
        nextgen_eff("2"),
        /*live_on_nextgen=*/false);
    // 6. CLOUD SHADOWS
    add_preset_aware_setting(
        "CLOUD SHADOWS", "pinyon_shift_native_cloud_shadows",
        {{"OFF", {{"pinyon_shift_native_cloud_shadows", "0"}}},
         {"SINGLE LAYER", {{"pinyon_shift_native_cloud_shadows", "1"}}},
         {"DUAL LAYER", {{"pinyon_shift_native_cloud_shadows", "2"}}}},
        nextgen_eff(kMobile ? "1" : "2"),
        /*live_on_nextgen=*/false);
    // 7. PBR / IBL UPGRADE
    add_preset_aware_setting(
        "PBR / IBL UPGRADE", "pinyon_shift_native_pbr_ibl",
        {{"RETAIL", {{"pinyon_shift_native_pbr_ibl", "0"}}},
         {"SHADOW CLAMP + FRESNEL", {{"pinyon_shift_native_pbr_ibl", "1"}}},
         {"FULL (DUAL CLEARCOAT)", {{"pinyon_shift_native_pbr_ibl", "2"}}}},
        nextgen_eff("2"),
        /*live_on_nextgen=*/false);
    // 8. FOLIAGE SSS & WIND
    add_preset_aware_setting(
        "FOLIAGE SSS & WIND", "pinyon_shift_native_foliage",
        {{"RETAIL", {{"pinyon_shift_native_foliage", "0"}}},
         {"BACKLIT SSS", {{"pinyon_shift_native_foliage", "1"}}},
         {"SSS + 4-HARMONIC WIND", {{"pinyon_shift_native_foliage", "2"}}}},
        nextgen_eff("2"),
        /*live_on_nextgen=*/false);
    // 9. HDR AA RESOLVE
    add_preset_aware_setting(
        "HDR AA RESOLVE", "pinyon_shift_native_hdr_aa",
        {{"LINEAR MSAA", {{"pinyon_shift_native_hdr_aa", "0"}}},
         {"TONEMAP MSAA (XB1)", {{"pinyon_shift_native_hdr_aa", "1"}}},
         {"TAA NATIVE", {{"pinyon_shift_native_hdr_aa", "2"}}},
         {"UPSCALER NATIVE AA", {{"pinyon_shift_native_hdr_aa", "3"}}}},
        nextgen_eff("1"),
        /*live_on_nextgen=*/false);
    // 10. BLOOM & GRADING
    add_preset_aware_setting(
        "BLOOM & GRADING", "pinyon_shift_native_bloom_grading",
        {{"RETAIL", {{"pinyon_shift_native_bloom_grading", "0"}}},
         {"DUAL-BAND HUE CAP", {{"pinyon_shift_native_bloom_grading", "1"}}},
         {"FULL (+WET/COCKPIT)", {{"pinyon_shift_native_bloom_grading", "2"}}}},
        nextgen_eff("2"),
        /*live_on_nextgen=*/false);
    // 11. HEADLIGHT SHADOWS
    add_preset_aware_setting(
        "HEADLIGHT SHADOWS", "pinyon_shift_native_headlight_shadows",
        {{"OFF", {{"pinyon_shift_native_headlight_shadows", "0"}}},
         {"PLAYER ONLY (2)", {{"pinyon_shift_native_headlight_shadows", "1"}}},
         {"PLAYER + NEAREST (4)", {{"pinyon_shift_native_headlight_shadows", "2"}}}},
        nextgen_eff(kMobile ? "1" : "2"),
        /*live_on_nextgen=*/false);
    // 12. WATER SHADING
    add_preset_aware_setting(
        "WATER SHADING", "pinyon_shift_native_water",
        {{"RETAIL", {{"pinyon_shift_native_water", "0"}}},
         {"ENHANCED (4-OCTAVE)", {{"pinyon_shift_native_water", "1"}}}},
        nextgen_eff("1"),
        /*live_on_nextgen=*/false);
    // 13. HD CLIFFS & HILLSIDES
    add_preset_aware_setting(
        "HD CLIFFS & HILLSIDES", "pinyon_shift_native_hd_cliffs",
        {{"RETAIL", {{"pinyon_shift_native_hd_cliffs", "0"}}},
         {"HD CLIFFS (XB1)", {{"pinyon_shift_native_hd_cliffs", "1"}}}},
        nextgen_eff("1"),
        /*live_on_nextgen=*/false);
    // 13..17. XB1 HD Asset Pack subsystem toggles (live on Next-Gen/Retail Next-Gen/Custom; OFF on Retail Pure..Ultra).
    add_preset_aware_setting(
        "XB1 SKY, LUTS & LENS FLARE", "pinyon_shift_native_xb1_sky_luts",
        {{"OFF", {{"pinyon_shift_native_xb1_sky_luts", "false"}}},
         {"ON", {{"pinyon_shift_native_xb1_sky_luts", "true"}}}},
        xb1_asset_eff("pinyon_shift_native_xb1_sky_luts"),
        /*live_on_nextgen=*/true);
    add_preset_aware_setting(
        "XB1 HD CAR PBR & PARTICLES", "pinyon_shift_native_xb1_car_pbr_vfx",
        {{"OFF", {{"pinyon_shift_native_xb1_car_pbr_vfx", "false"}}},
         {"ON", {{"pinyon_shift_native_xb1_car_pbr_vfx", "true"}}}},
        xb1_asset_eff("pinyon_shift_native_xb1_car_pbr_vfx"),
        /*live_on_nextgen=*/true);
    add_preset_aware_setting(
        "XB1 HD WORLD TEXTURES", "pinyon_shift_native_xb1_world_textures",
        {{"OFF", {{"pinyon_shift_native_xb1_world_textures", "false"}}},
         {"ON", {{"pinyon_shift_native_xb1_world_textures", "true"}}}},
        xb1_asset_eff("pinyon_shift_native_xb1_world_textures"),
        /*live_on_nextgen=*/true);
    add_preset_aware_setting(
        "XB1 HIGH-POLY CAR MODELS", "pinyon_shift_native_xb1_car_models",
        {{"OFF", {{"pinyon_shift_native_xb1_car_models", "false"}}},
         {"ON", {{"pinyon_shift_native_xb1_car_models", "true"}}}},
        xb1_asset_eff("pinyon_shift_native_xb1_car_models"),
        /*live_on_nextgen=*/true);
    add_preset_aware_setting(
        "XB1 HD WEATHER & TIRE AUDIO", "pinyon_shift_native_xb1_audio",
        {{"OFF", {{"pinyon_shift_native_xb1_audio", "false"}}},
         {"ON", {{"pinyon_shift_native_xb1_audio", "true"}}}},
        xb1_asset_eff("pinyon_shift_native_xb1_audio"),
        /*live_on_nextgen=*/true);

    // Granular Native graphics knobs (auto-switch preset to CUSTOM when adjusted).
    auto add_custom_setting = [&](const char* label, std::vector<Choice> choices) {
      for (auto& c : choices) {
        c.values.push_back({"pinyon_shift_native_renderer_quality", "5"});
      }
      rows.push_back(Setting(label, std::move(choices)));
    };
    if (SameValue(saved_q, "5")) {
      add_custom_setting("CONTACT SHADOWS",
                         {{"OFF", {{"pinyon_shift_native_contact_shadows", "false"}}},
                          {"ON", {{"pinyon_shift_native_contact_shadows", "true"}}}});
      add_custom_setting("SCREEN-SPACE REFLECTIONS",
                         {{"OFF", {{"pinyon_shift_native_ssr", "0"}}},
                          {"LOW", {{"pinyon_shift_native_ssr", "1"}}},
                          {"HIGH", {{"pinyon_shift_native_ssr", "2"}}}});
      add_custom_setting("VOLUMETRIC FOG",
                         {{"OFF", {{"pinyon_shift_native_volumetric_fog", "0"}}},
                          {"LOW", {{"pinyon_shift_native_volumetric_fog", "1"}}},
                          {"HIGH", {{"pinyon_shift_native_volumetric_fog", "2"}}}});
      add_custom_setting("SOFT SHADOWS (PCSS)",
                         {{"OFF", {{"pinyon_shift_native_shadow_pcss", "false"}}},
                          {"ON", {{"pinyon_shift_native_shadow_pcss", "true"}}}});
      add_custom_setting("SHADOW DISTANCE",
                         {{"DEFAULT", {{"pinyon_shift_native_shadow_distance", "0"}}},
                          {"FAR", {{"pinyon_shift_native_shadow_distance", "1"}}},
                          {"ULTRA", {{"pinyon_shift_native_shadow_distance", "2"}}}});
      add_custom_setting("VARIABLE RATE SHADING",
                         {{"OFF", {{"pinyon_shift_native_vrs", "false"}}},
                          {"ON", {{"pinyon_shift_native_vrs", "true"}}}});
      add_custom_setting("MODEL LOD",
                         {{"LOW", {{"pinyon_shift_native_model_lod", "0"}}},
                          {"MEDIUM", {{"pinyon_shift_native_model_lod", "1"}}},
                          {"HIGH", {{"pinyon_shift_native_model_lod", "2"}}},
                          {"ULTRA", {{"pinyon_shift_native_model_lod", "3"}}}});
      add_custom_setting("DRAW DISTANCE",
                         {{"LOW", {{"pinyon_shift_native_draw_distance", "0"}}},
                          {"MEDIUM", {{"pinyon_shift_native_draw_distance", "1"}}},
                          {"HIGH", {{"pinyon_shift_native_draw_distance", "2"}}},
                          {"ULTRA", {{"pinyon_shift_native_draw_distance", "3"}}}});
      add_custom_setting("TEXTURE RESOLUTION CAP",
                         {{"FULL", {{"pinyon_shift_native_texture_cap", "0"}}},
                          {"1024", {{"pinyon_shift_native_texture_cap", "1"}}},
                          {"512", {{"pinyon_shift_native_texture_cap", "2"}}},
                          {"256", {{"pinyon_shift_native_texture_cap", "3"}}}});
      add_custom_setting("CAR DETAIL",
                         {{"DEFAULT", {{"pinyon_shift_native_car_detail", "false"}}},
                          {"ULTRA", {{"pinyon_shift_native_car_detail", "true"}}}});
      add_custom_setting("HEX TILING",
                         {{"OFF", {{"pinyon_shift_native_hex_tiling", "false"}}},
                          {"ON", {{"pinyon_shift_native_hex_tiling", "true"}}}});
    }

    // Colour LUT (LUT STRENGTH shown only when a LUT is active)
    {
      std::vector<Choice> luts = {{"OFF", {{"scene_lut_path", "\"\""}}}};
      std::vector<std::filesystem::path> files;
      std::error_code error;
      const std::filesystem::path root = services_.mods_root.parent_path() / "luts";
      for (auto it = std::filesystem::directory_iterator(root, error);
           !error && it != std::filesystem::directory_iterator(); it.increment(error)) {
        std::string extension = rex::path_to_utf8(it->path().extension());
        std::transform(extension.begin(), extension.end(), extension.begin(),
                       [](unsigned char c) { return char(std::tolower(c)); });
        if (it->is_regular_file(error) && extension == ".cube") files.push_back(it->path());
      }
      std::sort(files.begin(), files.end());
      for (const auto& file : files) {
        std::string path = rex::path_to_utf8(file);
        std::replace(path.begin(), path.end(), '\\', '/');
        luts.push_back({Upper(rex::path_to_utf8(file.stem())),
                        {{"scene_lut_path", config::Quote(path)}}});
      }
      const size_t lut_idx = rows.size();
      MenuRow lut_row = Setting("COLOUR LUT", std::move(luts),
                                [self = shared_from_this(), lut_idx] {
                                  auto next = self->Graphics();
                                  next->SetFocus(lut_idx);
                                  self->host_ui_.ReplaceTop(std::move(next));
                                });
      rows.push_back(std::move(lut_row));
      if (!Unquote(Saved("scene_lut_path")).empty()) {
        std::vector<Choice> strengths;
        for (int strength : {25, 50, 75, 100}) {
          strengths.push_back(
              {std::to_string(strength) + "%", {{"scene_lut_strength", std::to_string(strength)}}});
        }
        rows.push_back(Setting("LUT STRENGTH", std::move(strengths)));
      }
    }

    const size_t compare_idx = rows.size();
    {
      MenuRow cmp_row = Setting(
          "3D RENDERER COMPARE",
          {{"OFF", {{"pinyon_shift_native_renderer_compare", "0"}}},
           {"HALF-HALF", {{"pinyon_shift_native_renderer_compare", "1"}}},
           {"DIFF HEATMAP", {{"pinyon_shift_native_renderer_compare", "2"}}},
           {"SIDE-BY-SIDE", {{"pinyon_shift_native_renderer_compare", "3"}}}},
          [self = shared_from_this(), compare_idx] {
            auto next = self->Graphics();
            next->SetFocus(compare_idx);
            self->host_ui_.ReplaceTop(std::move(next));
          });
      rows.push_back(std::move(cmp_row));
    }
    if (!SameValue(Unquote(Saved("pinyon_shift_native_renderer_compare")), "0")) {
      rows.push_back(Setting("COMPARE SPLIT",
                             {{"25%", {{"pinyon_shift_native_renderer_compare_split", "0.25"}}},
                              {"50%", {{"pinyon_shift_native_renderer_compare_split", "0.5"}}},
                              {"75%", {{"pinyon_shift_native_renderer_compare_split", "0.75"}}}}));
    }
#if defined(__ANDROID__)
    append_android_driver_rows();
#endif
    auto note = [this, restart = RestartNote(rows)] {
      const std::string pending = restart ? restart() : std::string();
      if (!pending.empty()) return pending;
#if defined(__ANDROID__)
      const std::string& driver = rex::ui::vulkan::LoadedAndroidGpuDriver();
      return NativeSummaryLine() + " | DRV " +
             (driver.empty() ? std::string("SYSTEM") : Upper(driver));
#else
      return NativeSummaryLine();
#endif
    };
    auto screen = MakeSettingsScreen("GRAPHICS", std::move(rows), std::move(note));
    *live_screen_slot = screen.get();
    screen->set_live_preview_supported(true);
    screen->set_live_preview_mode(live_preview_mode_);
    screen->set_on_live_preview_changed([self = shared_from_this()](hostui::LivePreviewMode mode) {
      self->live_preview_mode_ = mode;
    });
    screen->set_live_stats([] {
      return pinyon_shift::native_renderer::forzatech_bridge::GetLivePreviewStatsSummary();
    });
    return screen;
  }

  // Legacy Xenos renderer settings (shown only when 3D RENDERER = XENOS).
#if defined(__ANDROID__)
  rows.push_back(Setting("GRAPHICS PRESET",
                         {{"ULTRA LOW 30",
                           {{"gpu_backend", "\"vulkan\""},
                            {"gpu_record_thread", "true"},
                            {"draw_resolution_scale_x", "1"},
                            {"draw_resolution_scale_y", "1"},
                            {"present_effect", "\"bilinear\""},
                            {"anisotropic_override", "-1"},
                            {"fh1_msaa_single_sample", "true"},
                            {"fh1_msaa_2x", "false"},
                            {"fh1_untile_predicated_tiling", "true"},
                            {"pinyon_shift_fh1_env_map_rate", "0.25"},
                            {"pinyon_shift_fh1_shadows", "false"},
                            {"vulkan_texture_max_size", "256"},
                            {"host_present_fps_limit", "0"},
                            {"pinyon_shift_fh1_render_fps_limit", "30"}}},
                          {"QUALITY 30",
                           {{"gpu_backend", "\"vulkan\""},
                            {"gpu_record_thread", "true"},
                            {"draw_resolution_scale_x", "1"},
                            {"draw_resolution_scale_y", "1"},
                            {"present_effect", "\"bilinear\""},
                            {"anisotropic_override", "-1"},
                            {"fh1_msaa_single_sample", "false"},
                            {"fh1_msaa_2x", "false"},
                            {"fh1_untile_predicated_tiling", "true"},
                            {"pinyon_shift_fh1_env_map_rate", "0.25"},
                            {"pinyon_shift_fh1_shadows", "true"},
                            {"vulkan_texture_max_size", "0"},
                            {"host_present_fps_limit", "0"},
                            {"pinyon_shift_fh1_render_fps_limit", "30"}}},
                          {"SMOOTH 60",
                           {{"gpu_backend", "\"vulkan\""},
                            {"gpu_record_thread", "true"},
                            {"draw_resolution_scale_x", "1"},
                            {"draw_resolution_scale_y", "1"},
                            {"present_effect", "\"bilinear\""},
                            {"anisotropic_override", "-1"},
                            {"fh1_msaa_single_sample", "false"},
                            {"fh1_msaa_2x", "true"},
                            {"fh1_untile_predicated_tiling", "true"},
                            {"pinyon_shift_fh1_env_map_rate", "0.25"},
                            {"pinyon_shift_fh1_shadows", "false"},
                            {"vulkan_texture_max_size", "0"},
                            {"host_present_fps_limit", "0"},
                            {"pinyon_shift_fh1_render_fps_limit", "60"}}}}));
  rows.push_back(Setting("MSAA", {{"4X", {{"fh1_msaa_single_sample", "false"},
                                          {"fh1_msaa_2x", "false"}}},
                                  {"2X", {{"fh1_msaa_single_sample", "false"},
                                          {"fh1_msaa_2x", "true"}}},
                                  {"OFF", {{"fh1_msaa_single_sample", "true"}}}}));
  rows.push_back(Setting(
      "SCENE SHADING",
      {{"FULL", {{"fh1_coarse_shading", "\"\""}, {"fh1_coarse_shading_alpha_test", "false"}}},
       {"COARSE",
        {{"fh1_coarse_shading", "\"1024/32/4x/d1+0/32/4x/c3=2x2,0/16/1x/d1+720/16/1x/c0=2x2\""},
         {"fh1_coarse_shading_alpha_test", "true"}}}}));
  rows.push_back(Setting("TEXTURE GAMMA", {{"ACCURATE", {{"texture_gamma_host_srgb", "false"}}},
                                           {"FAST", {{"texture_gamma_host_srgb", "true"}}}}));
  append_android_driver_rows();
#else
#if defined(__linux__)
  static constexpr const char* kSinglePassScene = "true";
#else
  static constexpr const char* kSinglePassScene = "false";
#endif
#if defined(__APPLE__)
  static constexpr const char* kShaderMathDefault = "true";
#else
  static constexpr const char* kShaderMathDefault = "false";
#endif
#if defined(_WIN32)
  static constexpr const char* kCheapShaderMath = "true";
  static constexpr const char* kCheapImplicitLod = "true";
#else
  static constexpr const char* kCheapShaderMath = kShaderMathDefault;
  static constexpr const char* kCheapImplicitLod = "false";
#endif
  const auto preset = [](const char* scale, const char* effect, const char* msaa_off,
                         const char* fps,
                         std::vector<std::pair<std::string, std::string>> extra = {}) {
    std::vector<std::pair<std::string, std::string>> values = {
        {"gpu_backend", "\"vulkan\""},
        {"gpu_record_thread", "true"},
        {"draw_resolution_scale_x", scale},
        {"draw_resolution_scale_y", scale},
        {"present_effect", effect},
        {"fh1_msaa_single_sample", msaa_off},
        {"fh1_msaa_2x", "false"},
        {"host_present_fps_limit", "0"},
        {"pinyon_shift_fh1_render_fps_limit", fps},
        {"pinyon_shift_fh1_shadows", "true"},
        {"pinyon_shift_fh1_env_map_rate", "1"},
        {"fh1_untile_predicated_tiling", kSinglePassScene},
        {"vulkan_texture_max_size", "0"},
        {"pinyon_shift_lod_distance_scale", "1"},
        {"spirv_specialize_texture_signs", kShaderMathDefault},
        {"spirv_fast_pixel_math", kShaderMathDefault},
        {"spirv_implicit_lod_2d", "false"}};
    for (auto& [name, value] : extra) {
      const auto it = std::find_if(values.begin(), values.end(),
                                   [&](const auto& setting) { return setting.first == name; });
      if (it != values.end()) {
        it->second = value;
      } else {
        values.emplace_back(name, value);
      }
    }
    return values;
  };
  const std::vector<std::pair<std::string, std::string>> cheapest = {
      {"anisotropic_override", "-1"},
      {"swap_post_effect", "\"none\""},
      {"pinyon_shift_lod_distance_scale", "2"},
      {"spirv_specialize_texture_signs", kCheapShaderMath},
      {"spirv_fast_pixel_math", kCheapShaderMath},
      {"spirv_implicit_lod_2d", kCheapImplicitLod}};
  auto ultra_low = cheapest;
  ultra_low.insert(ultra_low.end(), {{"pinyon_shift_fh1_shadows", "false"},
                                     {"pinyon_shift_fh1_env_map_rate", "0.25"},
                                     {"fh1_untile_predicated_tiling", "true"},
                                     {"vulkan_texture_max_size", "256"}});

  rows.push_back(Setting(
      "GRAPHICS PRESET",
      {{"ULTRA LOW 30", preset("1", "\"bilinear\"", "true", "30", ultra_low)},
       {"LOW-SPEC 60", preset("1", "\"bilinear\"", "true", "60", cheapest)},
       {"BALANCED 40", preset("1", "\"bilinear\"", "true", "40", cheapest)},
       // The reference desktop (Ryzen 7 5800X, RTX 4080) holds the 120 limit
       // in the race at 1x (8.3 ms median) and runs it at 9.5 ms at 3x.
       {"PERFORMANCE 120",
        preset("1", "\"fsr\"", "true", "120", {{"fh1_untile_predicated_tiling", "false"}})},
#if defined(__APPLE__)
       // 2x with 4X MSAA averaged 51 fps on an M4 Pro (19.5 ms of GPU a
       // frame), so a Mac stores the game's 4x surfaces with two samples:
       // 59.6-60.0 fps at the 60 limit, 16.7 ms of GPU.
       {"QUALITY 60", preset("2", "\"bilinear\"", "false", "60", {{"fh1_msaa_2x", "true"}})}}));
#else
       {"QUALITY 60", preset("2", "\"bilinear\"", "false", "60")}}));
#endif
  // The game's 4x MSAA, apart from the post-process FXAA row below: off,
  // edges are harder and targets take a quarter of the memory.
  // 2X stores the game's 4x surfaces with two samples each (Vulkan): on the
  // Odin 2 Portal 16.2 ms of GPU a frame against 18.7 at 4X and 15.2 OFF.
  rows.push_back(Setting("MSAA", {{"4X", {{"fh1_msaa_single_sample", "false"},
                                          {"fh1_msaa_2x", "false"}}},
                                  {"2X", {{"fh1_msaa_single_sample", "false"},
                                          {"fh1_msaa_2x", "true"}}},
                                  {"OFF", {{"fh1_msaa_single_sample", "true"}}}}));
  // FAST samples the game's gamma textures through sRGB views: terrain and
  // foliage a little darker. The frame-600 replay at 1x goes from 12.3-12.7
  // to 11.3-11.7 ms on an M4 Pro (MoltenVK); no change on an RTX 4080 (#427).
  // On the Steam Deck 11.2 to 11.0 ms. Applies at the next start.
  rows.push_back(Setting("TEXTURE GAMMA", {{"ACCURATE", {{"texture_gamma_host_srgb", "false"}}},
                                           {"FAST", {{"texture_gamma_host_srgb", "true"}}}}));
#if defined(__linux__)
  // COARSE shades the scene and the shadow mask once per 2x2 pixels, as on
  // Android: surfaces a little softer, geometry edges unchanged. The
  // frame-600 replay on the Steam Deck goes from 11.2 to 10.3 ms (#427).
  // Linux enables VK_KHR_fragment_shading_rate; without it the row does
  // nothing. Applies on the next frame.
  rows.push_back(Setting(
      "SCENE SHADING",
      {{"FULL", {{"fh1_coarse_shading", "\"\""}, {"fh1_coarse_shading_alpha_test", "false"}}},
       {"COARSE",
        {{"fh1_coarse_shading", "\"1024/32/4x/d1+0/32/4x/c3=2x2,0/16/1x/d1+720/16/1x/c0=2x2\""},
         {"fh1_coarse_shading_alpha_test", "true"}}}}));
#endif
#endif
  std::vector<Choice> scales;
  // Android renders at 1x: higher scales need resolve buffers a phone's
  // shared memory cannot hold (AP-2.5).
#if defined(__ANDROID__)
  constexpr int kMaxScale = 1;
#else
  constexpr int kMaxScale = 4;
#endif
  for (int scale = 1; scale <= kMaxScale; ++scale) {
    const std::string value = std::to_string(scale);
    scales.push_back({value + "X",
                      {{"draw_resolution_scale_x", value}, {"draw_resolution_scale_y", value}}});
  }
  // Vulkan switches resolution scale between frames.
  MenuRow resolution = Setting("RESOLUTION SCALE", std::move(scales));
  if (services_.draw_resolution_scale) {
    resolution.restart_pending = [this] {
      return std::to_string(services_.draw_resolution_scale()) !=
             Unquote(Saved("draw_resolution_scale_x"));
    };
  }
  rows.push_back(std::move(resolution));
  // The game's own scene at 960x540 instead of 1280x720 (its tiling bands
  // scaled, the decoder rewriting the static world's window registers); the
  // presenter scales the frame up, and RESOLUTION SCALE multiplies either.
  // UHD 620: 15.6 % less GPU time than tiled 720p (#1070). Exposure and sun
  // glare still differ a little from 720p. Applies at the next start.
  rows.push_back(Setting("SCENE RESOLUTION",
                         {{"720P", {{"pinyon_shift_fh1_scene_size", "\"\""}}},
                          {"540P", {{"pinyon_shift_fh1_scene_size", "\"960x540\""}}}}));
  // anisotropic_override holds the Xenos filter: 3, 4 and 5 are 4x, 8x, 16x;
  // -1 keeps what each of the game's textures asks for.
  rows.push_back(Setting("ANISOTROPIC FILTERING",
                         {{"GAME", {{"anisotropic_override", "-1"}}},
                          {"4X", {{"anisotropic_override", "3"}}},
                          {"8X", {{"anisotropic_override", "4"}}},
                          {"16X", {{"anisotropic_override", "5"}}}}));
  rows.push_back(Toggle("TRILINEAR FILTERING", "force_trilinear_filtering"));
  rows.push_back(Setting("TEXTURE DETAIL",
                         {{"SOFT", {{"texture_mip_lod_bias", "0.5"}}},
                          {"DEFAULT", {{"texture_mip_lod_bias", "0.0"}}},
                          {"SHARP", {{"texture_mip_lod_bias", "-0.5"}}},
                          {"SHARPEST", {{"texture_mip_lod_bias", "-1.0"}}}}));
  // Mipmapped textures larger than this start at the first level that
  // fits, so the larger levels take no video memory and are not uploaded:
  // softer up close. 256 took the game's dedicated GPU memory from 877 to
  // 751 MB on a free-roam drive (RTX 4080). Applies at the next start.
  rows.push_back(Setting("TEXTURE SIZE", {{"FULL", {{"vulkan_texture_max_size", "0"}}},
                                         {"1024", {{"vulkan_texture_max_size", "1024"}}},
                                         {"512", {{"vulkan_texture_max_size", "512"}}},
                                         {"256", {{"vulkan_texture_max_size", "256"}}}}));
  // FXAA / SMAA over the finished frame; the game's MSAA is its own row.
  rows.push_back(Setting("POST-PROCESS AA",
                         {{"OFF", {{"swap_post_effect", "\"none\""}}},
                          {"FXAA", {{"swap_post_effect", "\"fxaa\""}}},
                          {"FXAA EXTREME", {{"swap_post_effect", "\"fxaa_extreme\""}}},
                          {"SMAA 1X", {{"swap_post_effect", "\"smaa\""}}}}));
  // The sun's shadows: off drops the shadow maps, a depth pre-pass and the
  // screen's shadow mask (about 6 ms a frame on the Odin 2 Portal) and
  // lights everything. Applies on the next frame, and only by day: from
  // 18:50 to 08:02 the same passes light the road for the headlights, so
  // the choice says so (#733).
  rows.push_back(Setting("SHADOWS", {{"OFF BY DAY", {{"pinyon_shift_fh1_shadows", "false"}}},
                                     {"ON", {{"pinyon_shift_fh1_shadows", "true"}}}}));
  // How often the dynamic cubemap that cars reflect is redrawn.
  rows.push_back(Setting("REFLECTION UPDATES",
                         {{"FULL", {{"pinyon_shift_fh1_env_map_rate", "1"}}},
                          {"QUARTER", {{"pinyon_shift_fh1_env_map_rate", "0.25"}}}}));
  // How often the HUD and the rest of the interface update (#1071): HALF
  // runs the interface's update on every other frame, which took 0.5-0.7 ms
  // of CPU a frame off the simulation thread on the Steam Deck; the minimap
  // still draws every frame.
  rows.push_back(Setting("HUD UPDATES",
                         {{"FULL", {{"pinyon_shift_ui_update_interval", "1"}}},
                          {"HALF", {{"pinyon_shift_ui_update_interval", "2"}}}}));
  // FH1's three predicated tiles drawn as one pass (the same image, about
  // 3 ms a frame cheaper on the Odin); a change rebuilds the renderer
  // between frames.
  rows.push_back(Toggle("SINGLE-PASS SCENE", "fh1_untile_predicated_tiling"));
  rows.push_back(Toggle("BLOOM", "disable_bloom", true));
  rows.push_back(Toggle("MOTION BLUR", "disable_motion_blur", true));
  rows.push_back(Toggle("DEPTH OF FIELD", "disable_depth_of_field", true));
  // POST-PROCESS AA covers the scene only, so HUD text stays sharp; ON also
  // smooths the HUD, as it did before. Menus without a scene get none.
  rows.push_back(Toggle("AA ON THE HUD", "swap_post_effect_scene_only", true));
  // FH1 has no ambient occlusion pass; ShiftGlue adds one at swap from the
  // scene depth (from Lavender Shift's SR-3): contact shade under cars and
  // along kerbs, darker cockpits, the sky and HUD untouched. Applies on the
  // next frame; off by default.
  rows.push_back(Setting("AMBIENT OCCLUSION",
                         {{"OFF", {{"swap_ambient_occlusion", "false"}}},
                          {"LOW", {{"swap_ambient_occlusion", "true"},
                                   {"swap_ambient_occlusion_strength", "40"}}},
                          {"MEDIUM", {{"swap_ambient_occlusion", "true"},
                                      {"swap_ambient_occlusion_strength", "70"}}},
                          {"HIGH", {{"swap_ambient_occlusion", "true"},
                                    {"swap_ambient_occlusion_strength", "100"}}}}));
  // A .cube colour LUT from state/luts on the scene; the HUD keeps its
  // colours. Applies on the next frame.
  {
    std::vector<Choice> luts = {{"OFF", {{"scene_lut_path", "\"\""}}}};
    std::vector<std::filesystem::path> files;
    std::error_code error;
    const std::filesystem::path root = services_.mods_root.parent_path() / "luts";
    for (auto it = std::filesystem::directory_iterator(root, error);
         !error && it != std::filesystem::directory_iterator(); it.increment(error)) {
      std::string extension = rex::path_to_utf8(it->path().extension());
      std::transform(extension.begin(), extension.end(), extension.begin(),
                     [](unsigned char c) { return char(std::tolower(c)); });
      if (it->is_regular_file(error) && extension == ".cube") files.push_back(it->path());
    }
    std::sort(files.begin(), files.end());
    for (const auto& file : files) {
      // UTF-8 throughout: path::string() throws on Windows for a name the
      // ANSI code page can't hold (#552).
      std::string path = rex::path_to_utf8(file);
      std::replace(path.begin(), path.end(), '\\', '/');
      luts.push_back({Upper(rex::path_to_utf8(file.stem())),
                      {{"scene_lut_path", config::Quote(path)}}});
    }
    rows.push_back(Setting("COLOUR LUT", std::move(luts)));
    std::vector<Choice> strengths;
    for (int strength : {25, 50, 75, 100}) {
      strengths.push_back(
          {std::to_string(strength) + "%", {{"scene_lut_strength", std::to_string(strength)}}});
    }
    rows.push_back(Setting("LUT STRENGTH", std::move(strengths)));
  }
  auto note = [this, restart = RestartNote(rows)] {
    const std::string pending = restart ? restart() : std::string();
    if (!pending.empty()) return pending;
#if defined(__ANDROID__)
    const std::string& driver = rex::ui::vulkan::LoadedAndroidGpuDriver();
    return ResolutionLine() + ", DRIVER " + (driver.empty() ? std::string("SYSTEM") : Upper(driver));
#else
    return ResolutionLine();
#endif
  };
  return MakeSettingsScreen("GRAPHICS", std::move(rows), std::move(note));
}

std::unique_ptr<MenuScreen> SettingsPages::Hud() {
  std::vector<MenuRow> rows;
  // The same switch as F2: the HUD's elements hide while it is off.
  rows.push_back(Toggle("HUD", "hud_hidden", true));
  // Size around the screen's centre, over the game world; menus without one
  // keep theirs. Vulkan renderer only; applies at once.
  std::vector<Choice> scales;
  for (int percent = 80; percent <= 120; percent += 5) {
    scales.push_back({std::to_string(percent) + "%",
                      {{"fh1_hud_scale", std::to_string(percent / 100.0)}}});
  }
  rows.push_back(Setting("HUD SCALE", std::move(scales)));
  // A margin kept clear on each side, for TVs that crop the picture.
  rows.push_back(Setting("SAFE ZONE", {{"OFF", {{"fh1_hud_safe_zone", "0.0"}}},
                                       {"2.5%", {{"fh1_hud_safe_zone", "0.025"}}},
                                       {"5%", {{"fh1_hud_safe_zone", "0.05"}}},
                                       {"7.5%", {{"fh1_hud_safe_zone", "0.075"}}},
                                       {"10%", {{"fh1_hud_safe_zone", "0.1"}}}}));
  return std::make_unique<MenuScreen>("HUD", std::move(rows));
}

// The Treasure Map, then switches from FH1's developer launch options (#477),
// which the retail game keeps but never reads from a command line; the host
// sets the flags. Those are all off by default and applied at once.
std::unique_ptr<MenuScreen> SettingsPages::Gameplay() {
  std::vector<MenuRow> rows;
  // The Treasure Map add-on (src/dlc_treasure_map.cpp), on by default since
  // it can no longer be bought; applied in free roam. The reveal is saved
  // with the profile, so turning it off does not hide the signs again.
  rows.push_back(Toggle("TREASURE MAP", "pinyon_shift_dlc_treasure_map"));
  // Dialogs wait for their voice-over to end before A closes them.
  rows.push_back(Toggle("SKIP VOICE-OVERS WITH A", "pinyon_shift_skip_voiceover"));
  // The game puts the car back on the road when it strays too far.
  rows.push_back(Toggle("AUTOMATIC CAR RESET", "pinyon_shift_no_auto_reset", true));
  // After about 55 s idle on the title screen the game replays its intro.
  rows.push_back(Toggle("REPLAY INTRO WHEN IDLE", "pinyon_shift_no_attract_video", true));
  // The boot splash movies end through the title's own end-of-stream path
  // (#617); read once at boot, so it applies at the next start.
  rows.push_back(Toggle("SKIP INTRO MOVIES", "pinyon_shift_skip_opening_movies"));
  // Skips the boot copyright/legal disclaimer screen (P_STA_Disclaimer.xds);
  // on by default, applies at the next start.
  rows.push_back(Toggle("SKIP COPYRIGHT SCREEN", "pinyon_shift_skip_copyright_screen"));
  // Passes Press Start and SINGLE PLAYER at boot when a profile exists
  // (#617); read at boot, so it applies at the next start.
  rows.push_back(Toggle("START IN SINGLE PLAYER", "pinyon_shift_auto_start_single_player"));
  // The photo mode camera stops at walls and terrain unless the
  // disablephotomodecollisiondetection developer flag is set (#488).
  rows.push_back(Toggle("PHOTO CAMERA THROUGH WALLS", "pinyon_shift_photo_camera_through_walls"));
  // Forza Data Out (Dash) packets for SimHub and dashboards (#481), to
  // telemetry_udp_target (127.0.0.1:5300 unless the settings file says
  // otherwise).
  rows.push_back(Toggle("TELEMETRY OUT (UDP)", "telemetry_udp"));
  // How the AI race (#482): without the rubber band and catch-up, or also
  // one difficulty level up. The game reads it when it sets up the next
  // event's opponents.
  rows.push_back(Setting("AI OPPONENTS",
                         {{"STOCK", {{"pinyon_shift_ai_opponents", "\"stock\""}}},
                          {"NO RUBBER-BANDING", {{"pinyon_shift_ai_opponents", "\"fair\""}}},
                          {"HARD", {{"pinyon_shift_ai_opponents", "\"hard\""}}}}));
  rows.push_back(Toggle("CPU PROFILER (SHIFT+F3)", "pinyon_shift_cpu_profiler"));
  return MakeSettingsScreen("GAMEPLAY", std::move(rows), [] {
    return std::string("AI OPPONENTS APPLIES FROM THE NEXT EVENT");
  });
}

std::unique_ptr<MenuScreen> SettingsPages::Audio() {
  std::vector<MenuRow> rows;
  std::vector<Choice> volumes;
  for (int volume = 0; volume <= 100; volume += 10) {
    volumes.push_back({std::to_string(volume), {{"pinyon_shift_master_volume",
                                                 std::to_string(volume)}}});
  }
  rows.push_back(Setting("MASTER VOLUME", std::move(volumes)));
  rows.push_back(Toggle("MUTE", "audio_mute"));
#if !defined(__ANDROID__)
  rows.push_back(Toggle("NATIVE AUDIO", "pinyon_shift_native_audio"));
#endif
  // The mixer (#486): the game's own level of each category, scaled; the
  // game reads the levels when it starts.
  const auto mix = [&](std::string label, std::string name) {
    std::vector<Choice> levels;
    for (int percent = 0; percent <= 200; percent += 10) {
      levels.push_back({std::to_string(percent) + "%", {{name, std::to_string(percent)}}});
    }
    rows.push_back(Setting(std::move(label), std::move(levels)));
  };
  mix("ENGINE", "pinyon_shift_mix_engine");
  mix("OTHER CARS", "pinyon_shift_mix_opponents");
  mix("TYRES", "pinyon_shift_mix_tyres");
  mix("WIND", "pinyon_shift_mix_wind");
  mix("AMBIENCE", "pinyon_shift_mix_ambience");
  mix("GAME MUSIC", "pinyon_shift_mix_music");
  rows.push_back(Toggle("FULL DYNAMIC RANGE", "pinyon_shift_mix_full_dynamic_range"));
  // Your music (#420): the player's own files instead of the game's radio,
  // which the game mutes once the host player has the music.
  rows.push_back(Toggle("YOUR MUSIC", "pinyon_shift_music"));
  std::vector<Choice> music_volumes;
  for (int volume = 0; volume <= 100; volume += 10) {
    music_volumes.push_back({std::to_string(volume), {{"pinyon_shift_music_volume",
                                                       std::to_string(volume)}}});
  }
  rows.push_back(Setting("MUSIC VOLUME", std::move(music_volumes)));
  rows.push_back(Toggle("SHUFFLE", "pinyon_shift_music_shuffle"));
  MenuRow next;
  next.label = "NEXT TRACK";
  next.activate = [] { music::Next(); };
  rows.push_back(std::move(next));
  MenuRow previous;
  previous.label = "PREVIOUS TRACK";
  previous.activate = [] { music::Previous(); };
  rows.push_back(std::move(previous));
  auto note = [restart = RestartNote(rows)] {
    const std::string pending = restart ? restart() : std::string();
    return pending.empty() ? music::StatusLine() : pending;
  };
  return MakeSettingsScreen("AUDIO", std::move(rows), std::move(note));
}

// The controller mapping assistant (#432): for a controller SDL's database
// does not know, or one the player wants to lay out differently, ask for each
// Xbox 360 control in turn, read the controller's raw input, let the player
// try the result and save it as an SDL mapping (kept in
// config/controller_mappings.txt). It works with the controller alone.
std::unique_ptr<MenuScreen> SettingsPages::MapController() {
  std::vector<MenuRow> rows;
  for (auto& joystick : rex::input::sdl::ListJoysticks()) {
    MenuRow row;
    row.label = Upper(joystick.name);
    row.value = [user = joystick.user_mapping, mapped = !joystick.mapping.empty()] {
      return std::string(user ? "YOUR MAPPING" : mapped ? "MAPPED" : "NOT MAPPED");
    };
    row.activate = [self = shared_from_this(), joystick] {
      self->host_ui_.Push(self->MapControllerOptions(joystick));
    };
    rows.push_back(std::move(row));
  }
  auto screen = std::make_unique<MenuScreen>("MAP CONTROLLER", std::move(rows));
  screen->set_body(screen->rows().empty()
                       ? "No controller is connected. Connect one and open this page again."
                       : "Choose a controller. The keyboard works here too if the controller "
                         "does not move through menus yet.");
  return screen;
}

std::unique_ptr<MenuScreen> SettingsPages::MapControllerOptions(
    rex::input::sdl::JoystickInfo joystick) {
  auto user_mapping = std::make_shared<bool>(joystick.user_mapping);
  auto screen_ref = std::make_shared<MenuScreen*>(nullptr);
  std::vector<MenuRow> rows;
  MenuRow map;
  map.label = "MAP BUTTONS";
  map.activate = [self = shared_from_this(), joystick] {
    self->host_ui_.Push(self->MapControllerSteps(joystick));
  };
  rows.push_back(std::move(map));
  MenuRow reset;
  reset.label = "RESET TO DEFAULT MAPPING";
  reset.enabled = [user_mapping] { return *user_mapping; };
  reset.activate = [user_mapping, screen_ref, guid = joystick.guid] {
    *user_mapping = false;
    (*screen_ref)
        ->set_body(rex::input::sdl::RemoveUserMapping(guid)
                       ? "Your mapping is removed and the default one applies."
                       : "Your mapping is removed. The default one applies after a restart.");
  };
  rows.push_back(std::move(reset));
  // A wheel SDL does not know as one: its steering and pedals are reshaped by
  // the RACING WHEEL page once it is marked here.
  MenuRow wheel;
  wheel.label = "RACING WHEEL";
  wheel.value = [guid = joystick.guid, known = joystick.wheel_type] {
    if (known) return std::string("YES (DETECTED)");
    return std::string(rex::input::sdl::IsListedWheel(guid) ? "YES" : "NO");
  };
  wheel.enabled = [known = joystick.wheel_type] { return !known; };
  wheel.adjust = [this, guid = joystick.guid](int) {
    rex::input::sdl::SetListedWheel(guid, !rex::input::sdl::IsListedWheel(guid));
    config_.Set("hid_wheel_guids", config::Quote(rex::cvar::GetFlagByName("hid_wheel_guids")));
    diagnostics::RecordEvent("settings.changed",
                             {{"row", "RACING WHEEL"},
                              {"values", "hid_wheel_guids=" +
                                             rex::cvar::GetFlagByName("hid_wheel_guids")}});
    Save();
  };
  wheel.activate = [adjust = wheel.adjust] { adjust(1); };
  rows.push_back(std::move(wheel));
  auto screen = std::make_unique<MenuScreen>(Upper(joystick.name), std::move(rows));
  *screen_ref = screen.get();
  screen->set_body(joystick.user_mapping ? "This controller uses a mapping you made."
                   : joystick.mapping.empty()
                       ? "SDL does not know this controller. Map its buttons to use it."
                       : "This controller uses SDL's mapping for it.");
  return screen;
}

std::unique_ptr<MenuScreen> SettingsPages::MapControllerSteps(
    rex::input::sdl::JoystickInfo joystick) {
  struct Step {
    const char* prompt;
    const char* output;
    // The same control's name on a PlayStation pad (FB-3.5), or null.
    const char* playstation = nullptr;
  };
  // SDL's names for the Xbox 360 controls; a leading sign is a half axis.
  static constexpr Step kSteps[] = {
      {"A", "a", "CROSS"},
      {"B", "b", "CIRCLE"},
      {"X", "x", "SQUARE"},
      {"Y", "y", "TRIANGLE"},
      {"LEFT BUMPER (LB)", "leftshoulder", "L1"},
      {"RIGHT BUMPER (RB)", "rightshoulder", "R1"},
      {"LEFT TRIGGER (LT)", "lefttrigger", "L2"},
      {"RIGHT TRIGGER (RT)", "righttrigger", "R2"},
      {"BACK", "back", "CREATE (SHARE)"},
      {"START", "start", "OPTIONS"},
      {"GUIDE (XBOX BUTTON)", "guide", "PS BUTTON"},
      {"D-PAD UP", "dpup"},
      {"D-PAD DOWN", "dpdown"},
      {"D-PAD LEFT", "dpleft"},
      {"D-PAD RIGHT", "dpright"},
      {"LEFT STICK LEFT", "-leftx"},
      {"LEFT STICK RIGHT", "+leftx"},
      {"LEFT STICK UP", "-lefty"},
      {"LEFT STICK DOWN", "+lefty"},
      {"LEFT STICK PRESS", "leftstick", "L3 (LEFT STICK PRESS)"},
      {"RIGHT STICK LEFT", "-rightx"},
      {"RIGHT STICK RIGHT", "+rightx"},
      {"RIGHT STICK UP", "-righty"},
      {"RIGHT STICK DOWN", "+righty"},
      {"RIGHT STICK PRESS", "rightstick", "R3 (RIGHT STICK PRESS)"},
  };
  static constexpr size_t kStepCount = std::size(kSteps);
  static constexpr auto kStepTime = std::chrono::seconds(8);
  static constexpr auto kHoldTime = std::chrono::seconds(2);
  enum class Phase { kCapture, kTest, kDone };
  struct Session {
    rex::input::sdl::JoystickInfo joystick;
    rex::input::sdl::JoystickCapture capture;
    rex::input::sdl::GamepadView view;
    // The captured input for each step, empty when skipped.
    std::vector<std::string> inputs = std::vector<std::string>(kStepCount);
    size_t step = 0;
    Phase phase = Phase::kCapture;
    std::string note;
    std::chrono::steady_clock::time_point step_started, phase_started;
    std::string held_control;
    std::chrono::steady_clock::time_point held_since;
    bool saved = false;
  };
  auto session = std::make_shared<Session>();
  session->joystick = std::move(joystick);
  const bool opened = session->capture.Begin(session->joystick.instance_id);
  session->step_started = std::chrono::steady_clock::now();

  // Prompts in the labels printed on the pad being mapped.
  const bool playstation = session->joystick.playstation;
  const auto prompt = [playstation](const Step& step) {
    return std::string(playstation && step.playstation ? step.playstation : step.prompt);
  };
  const auto control_name = [prompt](const std::string& output) {
    for (const Step& step : kSteps) {
      if (output == step.output) return prompt(step);
    }
    return Upper(output);
  };
  // Pairs of half axes on one input become a full axis ("leftx:a0").
  const auto mapping = [session] {
    std::vector<std::pair<std::string, std::string>> bindings;
    for (size_t i = 0; i < kStepCount; ++i) {
      const std::string output = kSteps[i].output;
      const std::string& input = session->inputs[i];
      if (input.empty()) continue;
      if (output[0] == '-' || output[0] == '+') {
        size_t other = 0;
        while (other < kStepCount &&
               (other == i ||
                std::string_view(kSteps[other].output).substr(1) != output.substr(1))) {
          ++other;
        }
        if (other < kStepCount) {
          const std::string& paired = session->inputs[other];
          if (input.size() > 1 && paired.size() > 1 && (input[0] == '+' || input[0] == '-') &&
              input.substr(1) == paired.substr(1) && input[0] != paired[0]) {
            if (output[0] == '+') {
              bindings.emplace_back(output.substr(1),
                                    input[0] == '+' ? input.substr(1) : input.substr(1) + "~");
            }
            continue;
          }
        }
      }
      bindings.emplace_back(output, input);
    }
    return rex::input::sdl::BuildMapping(session->joystick, bindings);
  };
  // Leaving or starting over while trying a mapping puts the old one back.
  const auto restore = [session] {
    if (session->phase == Phase::kTest && !session->joystick.mapping.empty()) {
      rex::input::sdl::ApplyMapping(session->joystick.mapping);
    }
  };
  const auto begin_test = [session, mapping] {
    session->capture.End();
    session->phase = Phase::kTest;
    session->phase_started = std::chrono::steady_clock::now();
    session->held_control.clear();
    if (!rex::input::sdl::ApplyMapping(mapping()) ||
        !session->view.Begin(session->joystick.instance_id)) {
      session->note = "The mapping could not be applied (see the log).";
    }
  };
  const auto restart = [session, restore] {
    restore();
    session->view.End();
    session->inputs.assign(kStepCount, std::string());
    session->step = 0;
    session->phase = Phase::kCapture;
    session->note.clear();
    session->capture.Begin(session->joystick.instance_id);
    session->step_started = std::chrono::steady_clock::now();
  };
  const auto save = [session, mapping] {
    session->view.End();
    session->saved = rex::input::sdl::SaveMapping(mapping());
    session->phase = Phase::kDone;
    session->phase_started = std::chrono::steady_clock::now();
  };
  const auto advance = [session, begin_test] {
    session->note.clear();
    if (++session->step >= kStepCount) {
      session->step = kStepCount - 1;
      begin_test();
    }
    session->step_started = std::chrono::steady_clock::now();
  };

  auto screen = std::make_unique<MenuScreen>(Upper(session->joystick.name), std::vector<MenuRow>{});
  MenuScreen* raw = screen.get();
  const auto show = [session, raw, control_name, prompt] {
    const auto now = std::chrono::steady_clock::now();
    const std::string note = session->note.empty() ? std::string() : session->note + "\n";
    std::string body;
    switch (session->phase) {
      case Phase::kCapture: {
        const auto left = std::chrono::duration_cast<std::chrono::seconds>(
            kStepTime - (now - session->step_started));
        body = "Press " + prompt(kSteps[session->step]) + " on the controller.\n" +
               std::to_string(session->step + 1) + " of " + std::to_string(kStepCount) +
               ". Skipped in " + std::to_string(std::max<int64_t>(0, left.count() + 1)) +
               " s if the controller has none.\n" + note +
               "Keyboard: any key skips, Backspace goes back, R starts over, Escape cancels.";
        break;
      }
      case Phase::kTest: {
        std::string held;
        for (const auto& control : session->view.Held()) {
          held += (held.empty() ? "" : ", ") + control_name(control);
        }
        body = "Try the controller. Held: " + (held.empty() ? std::string("nothing") : held) +
               "\n" + note +
               "Hold START for 2 s to save it, or BACK to map it again.\n"
               "Keyboard: Enter saves, R maps again, Escape cancels.";
        break;
      }
      case Phase::kDone:
        body = session->saved ? "Saved. The controller now works as an Xbox 360 controller."
                              : "The mapping could not be saved (see the log).";
        break;
    }
    raw->set_body(std::move(body));
  };
  if (!opened) {
    session->phase = Phase::kDone;
    raw->set_body("The controller could not be opened. Press any key to go back.");
  } else {
    show();
    screen->set_tick([self = shared_from_this(), session, raw, show, advance, restart, save, prompt] {
      const auto now = std::chrono::steady_clock::now();
      switch (session->phase) {
        case Phase::kCapture:
          if (auto input = session->capture.Poll()) {
            const auto used = std::find(session->inputs.begin(), session->inputs.end(), *input);
            if (used == session->inputs.end()) {
              session->inputs[session->step] = *input;
              advance();
            } else {
              session->note = "That is already " +
                              prompt(kSteps[used - session->inputs.begin()]) +
                              ". Press another control.";
            }
          } else if (now - session->step_started >= kStepTime) {
            advance();
          }
          break;
        case Phase::kTest: {
          // Holding START or BACK (through the new mapping) decides, so the
          // controller alone can finish.
          const auto held = session->view.Held();
          std::string control;
          for (const char* name : {"start", "back"}) {
            if (std::find(held.begin(), held.end(), name) != held.end()) control = name;
          }
          if (control != session->held_control) {
            session->held_control = control;
            session->held_since = now;
          } else if (!control.empty() && now - session->held_since >= kHoldTime) {
            if (control == "start") {
              save();
            } else {
              restart();
            }
          }
          break;
        }
        case Phase::kDone:
          // The result stays up for a few seconds, then the screen goes back
          // by itself, so a player with only the controller is not stuck.
          if (now - session->phase_started >= std::chrono::seconds(4)) {
            self->host_ui_.Finish(raw);
            return;
          }
          break;
      }
      show();
    });
  }
  screen->set_key_capture(
      [self = shared_from_this(), session, raw, show, advance, restart, save, restore](
          int virtual_key) {
        using rex::ui::VirtualKey;
        const auto key = VirtualKey(virtual_key);
        if (session->phase == Phase::kDone || key == VirtualKey::kEscape) {
          restore();
          session->capture.End();
          session->view.End();
          self->host_ui_.Finish(raw);
          return;
        }
        if (key == VirtualKey::kR) {
          restart();
        } else if (session->phase == Phase::kTest) {
          if (key == VirtualKey::kReturn) save();
        } else if (key == VirtualKey::kBack) {
          if (session->step > 0) {
            session->inputs[--session->step].clear();
            session->note.clear();
            session->step_started = std::chrono::steady_clock::now();
          }
        } else {
          advance();
        }
        show();
      });
  screen->set_on_back([session, restore] {
    restore();
    session->capture.End();
    session->view.End();
  });
  return screen;
}

std::unique_ptr<MenuScreen> SettingsPages::ControllerButtons() {
  // One row per physical control, showing what the title receives from it;
  // swapping A and B is A SENDS B and B SENDS A. Menus here keep the
  // physical layout whatever is set.
  using rex::input::PadControl;
  std::vector<MenuRow> rows;
  for (size_t i = 0; i < rex::input::kPadControlCount; ++i) {
    MenuRow row;
    row.label = std::string(rex::input::PadControlName(PadControl(i))) + " SENDS";
    row.value = [this, i] {
      const auto remap = rex::input::ParsePadRemap(Unquote(Saved("pad_remap")));
      return std::string(rex::input::PadControlName(remap[i]));
    };
    row.adjust = [this, i](int direction) {
      auto remap = rex::input::ParsePadRemap(Unquote(Saved("pad_remap")));
      const size_t count = rex::input::kPadControlCount;
      remap[i] = PadControl((size_t(remap[i]) + count + (direction > 0 ? 1 : count - 1)) % count);
      const std::string text = rex::input::FormatPadRemap(remap);
      config_.Set("pad_remap", config::Quote(text));
      rex::cvar::SetFlagByName("pad_remap", text);
      Save();
    };
    rows.push_back(std::move(row));
  }
  rows.push_back(Toggle("INVERT LOOK", "pad_invert_right_stick_y"));
  // Buttons held together (or single paddles / L4 / R4) that trigger host
  // shortcuts; press A/Enter on any row to capture a button, paddle, or chord.
  auto add_chord_row = [&](const char* label, const char* cvar,
                           std::vector<std::string> presets) {
    MenuRow row;
    row.label = label;
    row.value = [this, cvar] {
      const std::string raw = Unquote(Saved(cvar));
      if (raw.empty()) return std::string("OFF");
      const std::string pretty = rex::input::FormatPadChordDisplay(raw);
      return pretty.empty() ? Upper(raw) : pretty;
    };
    row.adjust = [this, cvar, presets = std::move(presets)](int direction) {
      const std::string cur = Upper(Unquote(Saved(cvar)));
      size_t idx = presets.size();
      for (size_t i = 0; i < presets.size(); ++i) {
        if (Upper(presets[i]) == cur) {
          idx = i;
          break;
        }
      }
      const size_t n = presets.size();
      const size_t next =
          idx < n ? (idx + n + (direction > 0 ? 1 : n - 1)) % n : (direction > 0 ? 0 : n - 1);
      config_.Set(cvar, config::Quote(presets[next]));
      rex::cvar::SetFlagByName(cvar, presets[next]);
      Save();
    };
    row.activate = [self = shared_from_this(), label = std::string(label),
                    cvar = std::string(cvar)] {
      struct CaptureState {
        enum class Phase { kWaitRest, kHoldChord };
        Phase phase = Phase::kWaitRest;
        rex::input::PadChordTerm peak;
        std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
        bool done = false;
        ~CaptureState() {
          if (auto* is = rex::input::InputSystem::Live()) {
            is->SetChordCaptureSuppressed(false);
          }
        }
      };
      auto cap = std::make_shared<CaptureState>();
      if (auto* is = rex::input::InputSystem::Live()) {
        is->SetChordCaptureSuppressed(true);
      }
      auto prompt =
          std::make_unique<MenuScreen>("PRESS PAD BUTTON / CHORD", std::vector<MenuRow>{});
      prompt->set_body("Press any controller button, paddle (L4/R4/P1-P4), or chord for " + label +
                       " and release to save. Backspace/Delete clears; Escape or 10s wait cancels.");
      const MenuScreen* screen = prompt.get();
      prompt->set_on_back([cap] {
        cap->done = true;
        if (auto* is = rex::input::InputSystem::Live()) {
          is->SetChordCaptureSuppressed(false);
        }
      });
      prompt->set_key_capture([self, screen, cvar, cap](int virtual_key) {
        if (cap->done) return;
        const auto key = rex::ui::VirtualKey(virtual_key);
        if (key == rex::ui::VirtualKey::kEscape) {
          cap->done = true;
          if (auto* is = rex::input::InputSystem::Live()) is->SetChordCaptureSuppressed(false);
          self->host_ui_.Finish(screen);
          return;
        }
        if (key == rex::ui::VirtualKey::kBack || key == rex::ui::VirtualKey::kDelete) {
          cap->done = true;
          if (auto* is = rex::input::InputSystem::Live()) is->SetChordCaptureSuppressed(false);
          self->config_.Set(cvar, config::Quote(""));
          rex::cvar::SetFlagByName(cvar, "");
          self->Save();
          self->host_ui_.Finish(screen);
        }
      });
      prompt->set_tick([self, screen, cvar, cap]() {
        if (cap->done) return;
        const auto elapsed = std::chrono::steady_clock::now() - cap->started;
        if (elapsed > std::chrono::seconds(10)) {
          cap->done = true;
          if (auto* is = rex::input::InputSystem::Live()) is->SetChordCaptureSuppressed(false);
          self->host_ui_.Finish(screen);
          return;
        }
        auto* is = rex::input::InputSystem::Live();
        if (!is) return;
        rex::input::PadExtraState extra = {};
        if (is->GetHostPadExtraState(0, &extra) != 0u) return;
        constexpr uint8_t kTrigThres = 30;
        const bool any_down = extra.extra_buttons != 0 || extra.raw_buttons != 0 ||
                              extra.raw_xbuttons != 0 || extra.left_trigger > kTrigThres ||
                              extra.right_trigger > kTrigThres;
        if (cap->phase == CaptureState::Phase::kWaitRest) {
          if (!any_down) {
            cap->phase = CaptureState::Phase::kHoldChord;
          }
          return;
        }
        if (any_down) {
          cap->peak.extra_buttons |= extra.extra_buttons;
          cap->peak.raw_buttons |= extra.raw_buttons;
          cap->peak.xbuttons |= extra.raw_xbuttons;
          if (extra.left_trigger > kTrigThres) cap->peak.left_trigger = true;
          if (extra.right_trigger > kTrigThres) cap->peak.right_trigger = true;
          return;
        }
        if (!cap->peak.empty()) {
          const std::string chord = rex::input::FormatPadChordTerm(cap->peak);
          if (!chord.empty()) {
            cap->done = true;
            is->SetChordCaptureSuppressed(false);
            self->config_.Set(cvar, config::Quote(chord));
            rex::cvar::SetFlagByName(cvar, chord);
            self->Save();
            self->host_ui_.Finish(screen);
          }
        }
      });
      self->host_ui_.Push(std::move(prompt));
    };
    rows.push_back(std::move(row));
  };
  add_chord_row("PERFORMANCE PANEL", "pad_chord_debug_overlay", {"LS+RS", "BACK+RS", ""});
  add_chord_row("SETTINGS MENU", "pad_chord_game_menu", {"BACK+START", "LS+RS+START", ""});
  add_chord_row("TOGGLE 3D RENDERER", "pad_chord_renderer_toggle",
                {"", "L4", "R4", "BACK+LS", "BACK+RB", "LB+RB"});
  add_chord_row("CAPTURE XENOS + NATIVE", "pad_chord_renderer_capture",
                {"", "R4", "L4", "BACK+LB", "BACK+Y", "LS+RS+BACK"});
  MenuRow reset;
  reset.label = "RESET TO DEFAULT";
  reset.activate = [this] {
    config_.Set("pad_remap", config::Quote(""));
    rex::cvar::SetFlagByName("pad_remap", "");
    Save();
  };
  rows.push_back(std::move(reset));
  return std::make_unique<MenuScreen>("CONTROLLER", std::move(rows), [this] {
    return rex::input::FormatPadRemap(rex::input::ParsePadRemap(Unquote(Saved("pad_remap"))))
                   .empty()
               ? std::string("EVERY BUTTON SENDS ITSELF")
               : std::string("CHANGES APPLY AT ONCE; MENUS HERE KEEP THE PHYSICAL LAYOUT");
  });
}

std::vector<std::string> SettingsPages::EnabledMods() const {
  std::vector<std::string> list;
  const std::string text = Unquote(Saved("enabled_mods"));
  size_t start = 0;
  while (start <= text.size()) {
    const size_t comma = text.find(',', start);
    std::string name =
        text.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
    if (!name.empty()) list.push_back(name);
    if (comma == std::string::npos) break;
    start = comma + 1;
  }
  return list;
}

void SettingsPages::SetModEnabled(const std::string& name, bool enabled) {
  auto list = EnabledMods();
  const auto it = std::find(list.begin(), list.end(), name);
  if ((it != list.end()) == enabled) return;
  if (enabled) {
    list.push_back(name);
  } else {
    list.erase(it);
  }
  std::string text;
  for (const auto& entry : list) text += (text.empty() ? "" : ",") + entry;
  config_.Set("enabled_mods", config::Quote(text));
  Save();
}

bool SettingsPages::BuiltinModInstalled(const std::string& name) const {
  std::error_code error;
  return !services_.mods_root.empty() &&
         std::filesystem::is_regular_file(services_.mods_root / name / "mod.toml", error);
}

std::unique_ptr<MenuScreen> SettingsPages::Mods() {
  // One row per folder in <state>/mods, switched on and off in enabled_mods
  // (at the next start); the note under the list is the focused mod's state.
  std::vector<std::string> names;
  std::error_code error;
  for (auto it = std::filesystem::directory_iterator(services_.mods_root, error);
       !error && it != std::filesystem::directory_iterator(); it.increment(error)) {
    // A built-in mod that always loads (the immersive camera) has its own
    // settings instead of a row here.
    if (it->is_directory(error) && !AlwaysEnabledBuiltin(it->path())) {
      names.push_back(rex::path_to_utf8(it->path().filename()));
    }
  }
  std::sort(names.begin(), names.end());
  std::vector<MenuRow> rows;
  for (const auto& name : names) {
    MenuRow row;
    row.label = Upper(name);
    row.restart_required = true;
    row.value = [this, name] {
      const auto list = EnabledMods();
      return std::string(std::find(list.begin(), list.end(), name) != list.end() ? "ON" : "OFF");
    };
    row.adjust = [this, name](int) {
      const auto list = EnabledMods();
      SetModEnabled(name, std::find(list.begin(), list.end(), name) == list.end());
    };
    rows.push_back(std::move(row));
  }
  // Texture replacements (NP-10.3) reload in place, for editing them while
  // the game runs.
  const bool texture_reload = !rex::cvar::GetFlagByName("texture_replacement_dirs").empty();
  if (texture_reload) {
    MenuRow row;
    row.label = "RELOAD TEXTURES";
    row.activate = [] {
      const std::string current = rex::cvar::GetFlagByName("texture_replacement_reload");
      const int next = (current.empty() ? 0 : std::atoi(current.c_str())) + 1;
      rex::cvar::SetFlagByName("texture_replacement_reload", std::to_string(next));
      diagnostics::RecordEvent("mods.textures_reloaded", {{"generation", std::to_string(next)}});
    };
    rows.push_back(std::move(row));
  }
  auto self = std::make_shared<const MenuScreen*>(nullptr);
  auto screen = std::make_unique<MenuScreen>("MODS", std::move(rows), [self, names,
                                                                      texture_reload] {
    if (size_t((*self)->focus()) >= names.size()) {
      return std::string(texture_reload
                             ? "READS THE MODS' TEXTURES FOLDERS AGAIN AND RELOADS EVERY TEXTURE"
                             : "PUT MODS IN THE MODS FOLDER OF THE GAME'S STATE");
    }
    const std::string& name = names[(*self)->focus()];
    for (const auto& info : pinyon_shift::mod::Mods()) {
      if (info.name == name) {
        return info.loaded ? std::string("LOADED ") + info.version
                           : std::string("NOT LOADED: ") + Upper(info.problem);
      }
    }
    return std::string("MODS PLAY A SEPARATE PROFILE; CHANGES APPLY AT THE NEXT START");
  });
  *self = screen.get();
  return screen;
}

std::unique_ptr<MenuScreen> SettingsPages::ModActions() {
  // Actions mods added through the UI extension API (NP-11).
  std::vector<MenuRow> rows;
  for (const auto& action : pinyon_shift::mod::MenuActions()) {
    MenuRow row;
    row.label = Upper(action.label);
    row.activate = [action] {
      diagnostics::RecordEvent("mod.menu_action", {{"label", action.label}});
      action.callback(action.user);
    };
    rows.push_back(std::move(row));
  }
  return std::make_unique<MenuScreen>("MOD ACTIONS", std::move(rows));
}

std::unique_ptr<MenuScreen> SettingsPages::Cheats(bool standalone) {
  std::vector<MenuRow> rows;
  if (standalone) {
    MenuRow resume;
    resume.label = "RESUME";
    resume.activate = [self = shared_from_this()] { self->host_ui_.Close(); };
    rows.push_back(std::move(resume));
  }
  rows.push_back(Toggle("CHEATS ENABLED", "pinyon_shift_cheats"));
  rows.push_back(Page("PLAYER & PROGRESSION", &SettingsPages::CheatsPlayer));
  rows.push_back(Page("VEHICLE & DRIVING", &SettingsPages::CheatsVehicle));
  rows.push_back(Page("TELEPORT & TRAVEL", &SettingsPages::CheatsTravel));
  rows.push_back(Page("WORLD & WEATHER", &SettingsPages::CheatsWorld));
  rows.push_back(Page("AI & RACE", &SettingsPages::CheatsAiRace));
  rows.push_back(Page("CAMERA & VISUALS", &SettingsPages::CheatsCameraVisuals));
  MenuRow reset;
  reset.label = "RESET ALL CHEATS";
  reset.value = [] {
    return std::string(cheats::Active().empty() ? "STOCK" : "ACTIVE");
  };
  reset.activate = [this] {
    cheats::ResetAllCheats();
    config_.Set("cheat_time_scale", "1.0");
    config_.Set("cheat_time_of_day", "-1.0");
    config_.Set("cheat_day_length_minutes", "0.0");
    config_.Set("cheat_free_camera", "false");
    config_.Set("cheat_any_car_events", "false");
    config_.Set("cheat_fast_travel_anywhere", "false");
    config_.Set("cheat_show_collectibles", "false");
    config_.Set("cheat_no_damage", "false");
    config_.Set("cheat_always_clean", "false");
    config_.Set("cheat_endless_skill_chain", "false");
    config_.Set("cheat_freeze_ai_cars", "false");
    config_.Set("cheat_freeze_player_car", "false");
    Save();
  };
  rows.push_back(std::move(reset));
  return MakeSettingsScreen("CHEATS", std::move(rows), [] {
    if (!cheats::Enabled()) {
      return std::string("CHEATS ARE OFF — TURN CHEATS ENABLED ON TO APPLY CHANGES LIVE");
    }
    return std::string("F7 / F10 OPENS CHEATS — APPLIES LIVE TO ACTIVE PROFILE (SAVE BACKUPS AUTOMATIC)");
  });
}

std::unique_ptr<MenuScreen> SettingsPages::CheatsPlayer() {
  std::vector<MenuRow> rows;
  using Amount = std::pair<const char*, int32_t>;
  static constexpr Amount kSetAmounts[] = {
      {"0", 0}, {"250,000", 250000}, {"1,000,000", 1000000}, {"5,000,000", 5000000},
      {"20,000,000", 20000000}, {"100,000,000", 100000000}};
  static constexpr Amount kAddAmounts[] = {
      {"+100,000", 100000}, {"+1,000,000", 1000000}, {"+10,000,000", 10000000}};
  static constexpr Amount kFameAmounts[] = {
      {"+5,000", 5000}, {"+25,000", 25000}, {"+100,000", 100000}, {"+500,000", 500000}};
  static constexpr Amount kWristbandLevels[] = {
      {"LEVEL 1 (YELLOW)", 1}, {"LEVEL 2 (GREEN)", 2}, {"LEVEL 3 (BLUE)", 3},
      {"LEVEL 4 (PINK)", 4},   {"LEVEL 5 (ORANGE)", 5}, {"LEVEL 6 (PURPLE)", 6},
      {"LEVEL 7 (GOLD)", 7},   {"LEVEL 8 (MAX)", 8}};
  struct SkillBoostChoice {
    const char* label;
    int32_t points;
    float mult;
  };
  static constexpr SkillBoostChoice kSkillBoosts[] = {
      {"+10,000 (3X)", 10000, 3.0f},
      {"+50,000 (5X)", 50000, 5.0f},
      {"+250,000 (10X)", 250000, 10.0f},
  };

  const auto amount_row = [](std::string label, const Amount* amounts, int count, int first,
                             std::function<void(int32_t)> apply) {
    auto index = std::make_shared<int>(first);
    MenuRow row;
    row.label = std::move(label);
    row.enabled = [] { return cheats::Enabled(); };
    row.value = [amounts, index] { return std::string(amounts[*index].first); };
    row.adjust = [count, index](int direction) { *index = (*index + direction + count) % count; };
    row.activate = [amounts, index, apply = std::move(apply)] { apply(amounts[*index].second); };
    return row;
  };

  rows.push_back(amount_row("SET CREDITS", kSetAmounts, int(std::size(kSetAmounts)), 2,
                            [this](int32_t credits) {
                              const std::string value = std::to_string(credits);
                              config_.Set("cheat_set_credits", value);
                              rex::cvar::SetFlagByName("cheat_set_credits", value);
                              Save();
                            }));
  rows.push_back(amount_row("ADD CREDITS", kAddAmounts, int(std::size(kAddAmounts)), 1,
                            [](int32_t credits) { cheats::AddCredits(credits); }));
  rows.push_back(amount_row("ADD POPULARITY / FAME", kFameAmounts, int(std::size(kFameAmounts)), 1,
                            [](int32_t amount) {
                              cheats::RequestAddFame(static_cast<uint32_t>(amount));
                            }));
  rows.push_back(amount_row("SET WRISTBAND LEVEL", kWristbandLevels,
                            int(std::size(kWristbandLevels)), 6, [](int32_t level) {
                              cheats::RequestSetWristbandLevel(static_cast<uint32_t>(level));
                            }));
  {
    auto index = std::make_shared<int>(1);
    MenuRow row;
    row.label = "BOOST SKILL CHAIN";
    row.enabled = [] { return cheats::Enabled(); };
    row.value = [index] { return std::string(kSkillBoosts[*index].label); };
    row.adjust = [index](int direction) {
      constexpr int kCount = int(std::size(kSkillBoosts));
      *index = (*index + direction + kCount) % kCount;
    };
    row.activate = [index] {
      const auto& choice = kSkillBoosts[*index];
      cheats::RequestSkillChainBoost(choice.points, choice.mult);
    };
    rows.push_back(std::move(row));
  }
  rows.push_back(Toggle("ENDLESS SKILL CHAIN", "cheat_endless_skill_chain"));
  return MakeSettingsScreen("PLAYER & PROGRESSION", std::move(rows), [] {
    if (cheats::CreditsPending() || cheats::FamePending() || cheats::WristbandPending()) {
      return std::string("APPLYING LIVE TO ACTIVE PROFILE...");
    }
    return std::string("LEFT/RIGHT TO PICK A VALUE — ENTER APPLIES LIVE WITH NO RESTART");
  });
}

std::unique_ptr<MenuScreen> SettingsPages::CheatsVehicle() {
  std::vector<MenuRow> rows;
  {
    MenuRow repair;
    repair.label = "INSTANT REPAIR & WASH";
    repair.enabled = [] { return cheats::Enabled(); };
    repair.value = [] { return std::string("APPLY"); };
    repair.activate = [] {
      cheats::RequestVehicleAction(cheats::VehicleAction::kRepairAndWash);
    };
    rows.push_back(std::move(repair));
  }
  rows.push_back(Toggle("NO CAR DAMAGE", "cheat_no_damage"));
  rows.push_back(Toggle("ALWAYS CLEAN CAR", "cheat_always_clean"));
  {
    using BoostChoice = std::pair<const char*, float>;
    static constexpr BoostChoice kBoosts[] = {
        {"+50 KM/H", 50.0f / 3.6f},
        {"+100 KM/H", 100.0f / 3.6f},
        {"+150 KM/H", 150.0f / 3.6f},
    };
    auto index = std::make_shared<int>(1);
    MenuRow boost;
    boost.label = "SPEED BOOST";
    boost.enabled = [] { return cheats::Enabled(); };
    boost.value = [index] { return std::string(kBoosts[*index].first); };
    boost.adjust = [index](int direction) {
      constexpr int kCount = int(std::size(kBoosts));
      *index = (*index + direction + kCount) % kCount;
    };
    boost.activate = [this, index] {
      if (cheats::RequestVehicleAction(cheats::VehicleAction::kSpeedBoost,
                                       kBoosts[*index].second)) {
        host_ui_.Close();
      }
    };
    rows.push_back(std::move(boost));
  }
  {
    MenuRow stop;
    stop.label = "INSTANT STOP";
    stop.enabled = [] { return cheats::Enabled(); };
    stop.value = [] { return std::string("APPLY"); };
    stop.activate = [this] {
      if (cheats::RequestVehicleAction(cheats::VehicleAction::kInstantStop)) {
        host_ui_.Close();
      }
    };
    rows.push_back(std::move(stop));
  }
  {
    MenuRow flip;
    flip.label = "FLIP / UNSTICK CAR";
    flip.enabled = [] { return cheats::Enabled(); };
    flip.value = [] { return std::string("APPLY"); };
    flip.activate = [this] {
      if (cheats::RequestVehicleAction(cheats::VehicleAction::kFlipUnstick)) {
        host_ui_.Close();
      }
    };
    rows.push_back(std::move(flip));
  }
  rows.push_back(Toggle("FREEZE CAR POSITION", "cheat_freeze_player_car"));
  return MakeSettingsScreen("VEHICLE & DRIVING", std::move(rows), [] {
    return std::string("ALL VEHICLE CHEATS APPLY IMMEDIATELY WHILE DRIVING IN COLORADO");
  });
}

std::unique_ptr<MenuScreen> SettingsPages::CheatsTravel() {
  std::vector<MenuRow> rows;
  rows.push_back(Toggle("FAST TRAVEL ANYWHERE", "cheat_fast_travel_anywhere"));
  rows.push_back(Toggle("SHOW COLLECTIBLES", "cheat_show_collectibles"));
  rows.push_back(Toggle("TREASURE MAP", "pinyon_shift_dlc_treasure_map"));
  {
    auto index = std::make_shared<int>(0);
    MenuRow tp;
    tp.label = "TELEPORT TO LANDMARK";
    tp.enabled = [] { return cheats::Enabled(); };
    tp.value = [index] { return std::string(cheats::kColoradoLandmarks[size_t(*index)].label); };
    tp.adjust = [index](int direction) {
      constexpr int kCount = int(cheats::kColoradoLandmarks.size());
      *index = (*index + direction + kCount) % kCount;
    };
    tp.activate = [this, index] {
      if (cheats::RequestTeleportDestination(cheats::kColoradoLandmarks[size_t(*index)].point)) {
        host_ui_.Close();
      }
    };
    rows.push_back(std::move(tp));
  }
  {
    auto index = std::make_shared<int>(0);
    MenuRow gps;
    gps.label = "GPS TO LANDMARK";
    gps.enabled = [] { return cheats::Enabled(); };
    gps.value = [index] { return std::string(cheats::kColoradoLandmarks[size_t(*index)].label); };
    gps.adjust = [index](int direction) {
      constexpr int kCount = int(cheats::kColoradoLandmarks.size());
      *index = (*index + direction + kCount) % kCount;
    };
    gps.activate = [this, index] {
      if (cheats::RequestGpsDestination(cheats::kColoradoLandmarks[size_t(*index)].point)) {
        host_ui_.Close();
      }
    };
    rows.push_back(std::move(gps));
  }
  rows.push_back(Page("BARN FINDS (ALL 9)", &SettingsPages::CheatsBarnFinds));
  {
    MenuRow teleport;
    teleport.label = "TELEPORT TO LAST MAP ROAD";
    teleport.enabled = [] { return cheats::Enabled() && cheats::MapDestination().has_value(); };
    teleport.activate = [this] {
      if (const auto point = cheats::MapDestination();
          point && cheats::RequestTeleportDestination(*point)) {
        host_ui_.Close();
      }
    };
    rows.push_back(std::move(teleport));
  }
  {
    MenuRow gps;
    gps.label = "GPS TO LAST MAP ROAD";
    gps.enabled = [] { return cheats::Enabled() && cheats::MapDestination().has_value(); };
    gps.activate = [this] {
      if (const auto point = cheats::MapDestination();
          point && cheats::RequestGpsDestination(*point)) {
        host_ui_.Close();
      }
    };
    rows.push_back(std::move(gps));
  }
  {
    MenuRow remember;
    remember.label = "SAVE LAST MAP ROAD";
    remember.enabled = [] { return cheats::Enabled() && cheats::MapDestination().has_value(); };
    remember.activate = [this] {
      if (const auto point = cheats::MapDestination()) {
        const std::string text = std::to_string((*point)[0]) + "," +
                                 std::to_string((*point)[1]) + "," +
                                 std::to_string((*point)[2]);
        config_.Set("cheat_saved_destination", "\"" + text + "\"");
        rex::cvar::SetFlagByName("cheat_saved_destination", text);
        Save();
      }
    };
    rows.push_back(std::move(remember));
  }
  {
    MenuRow saved_travel;
    saved_travel.label = "TELEPORT TO SAVED ROAD";
    saved_travel.enabled = [] {
      return cheats::Enabled() &&
             cheats::ParseDestination(rex::cvar::GetFlagByName("cheat_saved_destination"))
                 .has_value();
    };
    saved_travel.activate = [this] {
      const auto point =
          cheats::ParseDestination(rex::cvar::GetFlagByName("cheat_saved_destination"));
      if (point && cheats::RequestTeleportDestination(*point)) host_ui_.Close();
    };
    rows.push_back(std::move(saved_travel));
  }
  {
    MenuRow saved;
    saved.label = "GPS TO SAVED ROAD";
    saved.enabled = [] {
      return cheats::Enabled() &&
             cheats::ParseDestination(rex::cvar::GetFlagByName("cheat_saved_destination"))
                 .has_value();
    };
    saved.activate = [this] {
      const auto point =
          cheats::ParseDestination(rex::cvar::GetFlagByName("cheat_saved_destination"));
      if (point && cheats::RequestGpsDestination(*point)) host_ui_.Close();
    };
    rows.push_back(std::move(saved));
  }
  return MakeSettingsScreen("TELEPORT & TRAVEL", std::move(rows), [] {
    return std::string("TELEPORT: OPEN THE GAME MAP FIRST SO COLORADO STREAMS THE TARGET ROAD");
  });
}

std::unique_ptr<MenuScreen> SettingsPages::CheatsBarnFinds() {
  std::vector<MenuRow> rows;
  auto mode_teleport = std::make_shared<bool>(true);
  {
    MenuRow mode;
    mode.label = "ACTION MODE";
    mode.description = "Choose whether pressing Enter on a Barn Find queues Fast Travel or sets GPS.";
    mode.value = [mode_teleport] { return std::string(*mode_teleport ? "TELEPORT" : "SET GPS"); };
    mode.adjust = [mode_teleport](int) { *mode_teleport = !*mode_teleport; };
    rows.push_back(std::move(mode));
  }
  for (const auto& barn : cheats::kBarnFindLocations) {
    MenuRow row;
    row.label = std::string(barn.label);
    row.description = "Verified retail Colorado barn find location from GameObjs.xml.";
    row.enabled = [] { return cheats::Enabled(); };
    row.value = [mode_teleport] { return std::string(*mode_teleport ? "TRAVEL" : "GPS"); };
    row.activate = [this, point = barn.point, mode_teleport] {
      const bool ok = *mode_teleport ? cheats::RequestTeleportDestination(point)
                                     : cheats::RequestGpsDestination(point);
      if (ok) host_ui_.Close();
    };
    rows.push_back(std::move(row));
  }
  return MakeSettingsScreen("BARN FINDS (ALL 9)", std::move(rows), [] {
    return std::string("OPEN THE FULL MAP FIRST FOR TELEPORT; GPS WORKS DIRECTLY IN FREE ROAM");
  });
}

std::unique_ptr<MenuScreen> SettingsPages::CheatsWorld() {
  std::vector<MenuRow> rows;
  std::vector<Choice> speeds;
  for (const char* value : {"0.25", "0.5", "0.75", "1.0", "1.25", "1.5", "2.0"}) {
    speeds.push_back({std::string(value) + "X", {{"cheat_time_scale", value}}});
  }
  rows.push_back(Setting("GAME SPEED", std::move(speeds)));
  std::vector<Choice> times;
  times.push_back({"RUNNING", {{"cheat_time_of_day", "-1"}}});
  for (const char* hour : {"0", "3", "6", "9", "12", "15", "18", "21"}) {
    const std::string label = std::string(hour[1] ? "" : "0") + hour + ":00";
    times.push_back({label, {{"cheat_time_of_day", hour}}});
  }
  rows.push_back(Setting("TIME OF DAY", std::move(times)));
  {
    MenuRow step_plus;
    step_plus.label = "STEP TIME +1 HOUR";
    step_plus.enabled = [] { return cheats::Enabled(); };
    step_plus.value = [] {
      const double sec = cheats::TimeOfDaySeconds();
      if (sec < 0.0) return std::string("RUNNING");
      const int h = int(sec / 3600.0) % 24;
      const int m = int(sec / 60.0) % 60;
      char buf[16];
      std::snprintf(buf, sizeof(buf), "%02d:%02d", h, m);
      return std::string(buf);
    };
    step_plus.activate = [this] {
      const double next = cheats::StepTimeOfDay(1.0);
      if (next >= 0.0) {
        config_.Set("cheat_time_of_day", std::to_string(next));
        Save();
      }
    };
    rows.push_back(std::move(step_plus));
  }
  {
    MenuRow step_minus;
    step_minus.label = "STEP TIME -1 HOUR";
    step_minus.enabled = [] { return cheats::Enabled(); };
    step_minus.value = [] {
      const double sec = cheats::TimeOfDaySeconds();
      if (sec < 0.0) return std::string("RUNNING");
      const int h = int(sec / 3600.0) % 24;
      const int m = int(sec / 60.0) % 60;
      char buf[16];
      std::snprintf(buf, sizeof(buf), "%02d:%02d", h, m);
      return std::string(buf);
    };
    step_minus.activate = [this] {
      const double next = cheats::StepTimeOfDay(-1.0);
      if (next >= 0.0) {
        config_.Set("cheat_time_of_day", std::to_string(next));
        Save();
      }
    };
    rows.push_back(std::move(step_minus));
  }
  rows.push_back(Setting("DAY LENGTH", {{"GAME", {{"cheat_day_length_minutes", "0"}}},
                                        {"12 MIN", {{"cheat_day_length_minutes", "12"}}},
                                        {"24 MIN", {{"cheat_day_length_minutes", "24"}}},
                                        {"48 MIN", {{"cheat_day_length_minutes", "48"}}},
                                        {"2 H", {{"cheat_day_length_minutes", "120"}}},
                                        {"6 H", {{"cheat_day_length_minutes", "360"}}},
                                        {"24 H", {{"cheat_day_length_minutes", "1440"}}},
                                        {"PC CLOCK", {{"cheat_day_length_minutes", "-1"}}}}));
  if (IsNativeRendererSelected()) {
    rows.push_back(Setting("WEATHER PRESET",
                           {{"DRY", {{"pinyon_shift_native_weather_preset", "0"}}},
                            {"DYNAMIC", {{"pinyon_shift_native_weather_preset", "1"}}},
                            {"OVERCAST", {{"pinyon_shift_native_weather_preset", "2"}}},
                            {"RAIN", {{"pinyon_shift_native_weather_preset", "3"}}},
                            {"STORM", {{"pinyon_shift_native_weather_preset", "4"}}}}));
    rows.push_back(Setting("SURFACE WETNESS",
                           {{"AUTO (WEATHER)", {{"pinyon_shift_native_wetness_override", "-1.0"}}},
                            {"0% DRY", {{"pinyon_shift_native_wetness_override", "0.0"}}},
                            {"25% DAMP", {{"pinyon_shift_native_wetness_override", "0.25"}}},
                            {"50% WET", {{"pinyon_shift_native_wetness_override", "0.5"}}},
                            {"75% PUDDLES", {{"pinyon_shift_native_wetness_override", "0.75"}}},
                            {"100% SOAKED", {{"pinyon_shift_native_wetness_override", "1.0"}}}}));
  }
  return MakeSettingsScreen("WORLD & WEATHER", std::move(rows));
}

std::unique_ptr<MenuScreen> SettingsPages::CheatsAiRace() {
  std::vector<MenuRow> rows;
  rows.push_back(Toggle("ANY CAR IN ANY EVENT", "cheat_any_car_events"));
  rows.push_back(Toggle("FREEZE AI & TRAFFIC CARS", "cheat_freeze_ai_cars"));
  rows.push_back(Setting("AI OPPONENTS",
                         {{"STOCK", {{"pinyon_shift_ai_opponents", "\"stock\""}}},
                          {"NO RUBBER-BANDING", {{"pinyon_shift_ai_opponents", "\"fair\""}}},
                          {"HARD", {{"pinyon_shift_ai_opponents", "\"hard\""}}}}));
  return MakeSettingsScreen("AI & RACE", std::move(rows), [] {
    return std::string("ANY CAR IN ANY EVENT AND AI OPPONENTS APPLY FROM THE NEXT EVENT");
  });
}

std::unique_ptr<MenuScreen> SettingsPages::CheatsCameraVisuals() {
  std::vector<MenuRow> rows;
  rows.push_back(Toggle("FREE CAMERA", "cheat_free_camera"));
  rows.push_back(Toggle("PHOTO CAMERA THROUGH WALLS", "pinyon_shift_photo_camera_through_walls"));
  rows.push_back(Toggle("BLOOM", "disable_bloom", true));
  rows.push_back(Toggle("MOTION BLUR", "disable_motion_blur", true));
  rows.push_back(Toggle("DEPTH OF FIELD", "disable_depth_of_field", true));
  rows.push_back(Toggle("TRILINEAR FILTERING", "force_trilinear_filtering"));
  rows.push_back(Toggle("CPU PROFILER (SHIFT+F3)", "pinyon_shift_cpu_profiler"));
  rows.push_back(Toggle("LOG FILE OPENS", "fh1_render_test_log_file_opens"));
  return MakeSettingsScreen("CAMERA & VISUALS", std::move(rows));
}

// Racing wheels (#337) through the SDL gamepad path: steering on the left
// stick's X axis and the pedals on the triggers, from SDL's database or MAP
// CONTROLLER. FH1 shapes that input for a thumbstick, so these rows reshape a
// wheel's input first; gamepads are untouched. All apply at once.
std::unique_ptr<MenuScreen> SettingsPages::Wheel() {
  std::vector<MenuRow> rows;
  const auto percents = [](const char* name, std::initializer_list<int> values) {
    std::vector<Choice> choices;
    for (int value : values) {
      choices.push_back({std::to_string(value) + "%", {{name, std::to_string(value)}}});
    }
    return choices;
  };
  // Full lock at this share of the wheel's rotation: 50% on a 900-degree
  // wheel locks at 225 degrees each side.
  rows.push_back(Setting("STEERING SATURATION",
                         percents("hid_wheel_steering_saturation",
                                  {100, 90, 80, 70, 60, 50, 40, 30, 20})));
  // Skips the game's stick deadzone so the car answers the first degrees.
  rows.push_back(Setting("STEERING DEADZONE",
                         percents("hid_wheel_steering_deadzone", {0, 5, 10, 15, 20, 25, 30})));
  std::vector<Choice> curves;
  for (const auto& [label, value] : std::initializer_list<std::pair<const char*, int>>{
           {"LINEAR", 100}, {"SOFT CENTRE", 150}, {"SOFTER CENTRE", 200}, {"SHARP CENTRE", 75}}) {
    curves.push_back({label, {{"hid_wheel_steering_linearity", std::to_string(value)}}});
  }
  rows.push_back(Setting("STEERING CURVE", std::move(curves)));
  rows.push_back(
      Setting("PEDAL DEADZONE", percents("hid_wheel_pedal_deadzone", {0, 5, 10, 15, 20})));
  MenuRow map;
  map.label = "MAP A WHEEL";
  map.activate = [this] { host_ui_.Push(MapController()); };
  rows.push_back(std::move(map));
  // The raw wheel path (wheel_enabled): the base, pedals and buttons each
  // from their own USB device, bound by the launcher's Wheel screen into the wheel_*
  // cvars, and the game's own Xbox 360 force feedback effects played on the
  // base. The rows below apply to that path only.
  rows.push_back(Toggle("SEPARATE DEVICES", "wheel_enabled"));
  rows.push_back(Setting("FORCE FEEDBACK", {{"OFF", {{"wheel_ffb_mode", "\"off\""}}},
                                            {"ON", {{"wheel_ffb_mode", "\"difference\""}}},
                                            {"RUMBLE ONLY", {{"wheel_ffb_mode", "\"rumble\""}}}}));
  rows.push_back(Setting("FFB STRENGTH", percents("wheel_ffb_strength", {10, 25, 50, 75, 100})));
  rows.push_back(Toggle("REVERSE FORCES", "wheel_ffb_invert"));
  rows.push_back(Toggle("RECORD FFB TRACE", "wheel_ffb_trace"));
  auto screen = std::make_unique<MenuScreen>("RACING WHEEL", std::move(rows), [] {
    int wheels = 0;
    for (const auto& joystick : rex::input::sdl::ListJoysticks()) {
      if (joystick.wheel_type || rex::input::sdl::IsListedWheel(joystick.guid)) ++wheels;
    }
    return wheels == 0   ? std::string("NO WHEEL CONNECTED")
           : wheels == 1 ? std::string("1 WHEEL CONNECTED")
                         : std::to_string(wheels) + " WHEELS CONNECTED";
  });
  screen->set_body(
      "A wheel drives through its controller mapping: steering on the left stick, throttle on "
      "the right trigger and brake on the left trigger. If the game does not see it, choose MAP "
      "A WHEEL, then the wheel, and mark it as a racing wheel. SEPARATE DEVICES reads the "
      "wheel, pedals and buttons from the devices bound in the launcher's Wheel screen instead, and "
      "plays the game's own force feedback; keep its strength low on a direct-drive base.");
  return screen;
}

// Head tracking (#489): the cockpit and hood cameras follow OpenTrack's UDP
// output through the immersive camera mod's head layers. All apply at once.
std::unique_ptr<MenuScreen> SettingsPages::HeadTracking() {
  std::vector<MenuRow> rows;
  rows.push_back(Toggle("HEAD TRACKING", "head_tracking"));
  std::vector<Choice> ports;
  for (int port : {4242, 4243, 5555}) {
    ports.push_back({std::to_string(port), {{"head_tracking_port", std::to_string(port)}}});
  }
  rows.push_back(Setting("UDP PORT", std::move(ports)));
  rows.push_back(Setting("REVERSE", {{"NONE", {{"head_tracking_invert", "\"\""}}},
                                     {"YAW", {{"head_tracking_invert", "\"yaw\""}}},
                                     {"PITCH", {{"head_tracking_invert", "\"pitch\""}}},
                                     {"YAW AND PITCH", {{"head_tracking_invert", "\"yaw,pitch\""}}},
                                     {"ROLL", {{"head_tracking_invert", "\"roll\""}}}}));
  const bool installed = BuiltinModInstalled("immersive_camera");
  auto screen = std::make_unique<MenuScreen>("HEAD TRACKING", std::move(rows));
  screen->set_body(
      installed
          ? "Turns and moves the cockpit and hood cameras with your head. In OpenTrack, choose "
            "the output UDP over network, address 127.0.0.1 and the port here, and any tracker "
            "(TrackIR, a webcam, a phone or a VR headset). Its curves set how far the view turns."
          : "Needs the built-in immersive camera mod, which the launcher installs.");
  return screen;
}

// DualSense (#561): adaptive triggers, lightbar and tilt steering through
// SDL's PS5 driver. All of it applies at once; the triggers follow the
// title's brake and throttle wherever pad_remap puts them.
std::unique_ptr<MenuScreen> SettingsPages::DualSense() {
  std::vector<MenuRow> rows;
  rows.push_back(Setting("ADAPTIVE TRIGGERS", {{"OFF", {{"pad_ds_triggers", "\"off\""}}},
                                               {"BRAKE", {{"pad_ds_triggers", "\"brake\""}}},
                                               {"FULL", {{"pad_ds_triggers", "\"full\""}}}}));
  std::vector<Choice> strengths;
  for (int value : {25, 50, 75, 100}) {
    strengths.push_back(
        {std::to_string(value) + "%", {{"pad_ds_trigger_strength", std::to_string(value)}}});
  }
  rows.push_back(Setting("TRIGGER STRENGTH", std::move(strengths)));
  rows.push_back(Toggle("GEAR CLICK", "pad_ds_gear_click"));
  rows.push_back(Setting("LIGHTBAR", {{"PLAYER", {{"pad_ds_lightbar", "\"player\""}}},
                                      {"RPM", {{"pad_ds_lightbar", "\"rpm\""}}},
                                      {"OFF", {{"pad_ds_lightbar", "\"off\""}}}}));
  rows.push_back(Toggle("PLAYER LIGHTS", "pad_ds_player_leds"));
  rows.push_back(Toggle("TILT STEERING", "pad_gyro_steering"));
  std::vector<Choice> sensitivities;
  for (int value : {50, 75, 100, 150, 200, 300}) {
    sensitivities.push_back(
        {std::to_string(value) + "%", {{"pad_gyro_sensitivity", std::to_string(value)}}});
  }
  rows.push_back(Setting("TILT SENSITIVITY", std::move(sensitivities)));
  // Greyed until a DualSense is connected (the status line below says why).
  for (auto& row : rows) {
    row.enabled = [] {
      for (const auto& joystick : rex::input::sdl::ListJoysticks()) {
        if (joystick.dualsense) return true;
      }
      return false;
    };
  }
  auto screen = std::make_unique<MenuScreen>("DUALSENSE", std::move(rows), [] {
    bool dualsense = false;
    bool wireless = false;
    bool steam = false;
    for (const auto& joystick : rex::input::sdl::ListJoysticks()) {
      if (joystick.dualsense) {
        dualsense = true;
        wireless |= joystick.wireless;
      }
      steam |= joystick.steam_virtual;
    }
    if (dualsense) {
      return std::string(wireless ? "DUALSENSE CONNECTED (BLUETOOTH)"
                                  : "DUALSENSE CONNECTED (USB)");
    }
    if (steam || rex::input::sdl::SteamInputHidesDualSense()) {
      return std::string("STEAM INPUT HAS THE CONTROLLER");
    }
    return std::string("NO DUALSENSE CONNECTED");
  });
  screen->set_body(
      "The brake trigger stiffens and pulses when the wheels lock; FULL adds a buzz on the "
      "throttle when the wheels spin. RPM colours the lightbar toward the redline. Tilt "
      "steering adds the pad's tilt to the left stick; press the touchpad to re-centre. If Steam "
      "Input has the controller, turn it off for this game (Steam: Properties, Controller, "
      "Disable Steam Input) and restart.");
  return screen;
}

std::unique_ptr<MenuScreen> SettingsPages::Controls() {
  std::vector<MenuRow> rows;
  MenuRow controller;
  controller.label = "CONTROLLER BUTTONS";
  controller.activate = [this] { host_ui_.Push(ControllerButtons()); };
  rows.push_back(std::move(controller));
  MenuRow map;
  map.label = "MAP CONTROLLER";
  map.activate = [this] { host_ui_.Push(MapController()); };
  rows.push_back(std::move(map));
  rows.push_back(Page("RACING WHEEL", &SettingsPages::Wheel));
  // OpenTrack runs on the same PC, so not on Android.
#if !defined(__ANDROID__)
  rows.push_back(Page("HEAD TRACKING", &SettingsPages::HeadTracking));
#endif
  // Always listed so players can find it; the page greys its options out while no
  // DualSense is connected and says why in its status line.
  rows.push_back(Page("DUALSENSE", &SettingsPages::DualSense));
  rows.push_back(Setting("RUMBLE",
                         {{"OFF", {{"pad_rumble_strength", "0"}}},
                          {"25%", {{"pad_rumble_strength", "25"}}},
                          {"50%", {{"pad_rumble_strength", "50"}}},
                          {"75%", {{"pad_rumble_strength", "75"}}},
                          {"100%", {{"pad_rumble_strength", "100"}}}}));
  rows.push_back(Setting("TOUCH CONTROLS",
                         {{"AUTO", {{"pinyon_shift_touch_controls_mode", "\"auto\""},
                                    {"pinyon_shift_touch_controls", "true"}}},
                          {"ON", {{"pinyon_shift_touch_controls_mode", "\"on\""},
                                  {"pinyon_shift_touch_controls", "true"}}},
                          {"OFF", {{"pinyon_shift_touch_controls_mode", "\"off\""},
                                   {"pinyon_shift_touch_controls", "false"}}}}));
  rows.push_back(Toggle("MOUSE AND KEYBOARD", "mnk_mode"));
  rows.push_back(Setting("MOUSE",
                         {{"OFF", {{"mnk_mouse", "false"}, {"mnk_mouse_steering", "false"}}},
                          {"CAMERA", {{"mnk_mouse", "true"}, {"mnk_mouse_steering", "false"}}},
                          {"STEERING", {{"mnk_mouse", "false"}, {"mnk_mouse_steering", "true"}}}}));
  std::vector<Choice> sensitivities;
  for (const char* value : {"0.25", "0.5", "0.75", "1.0", "1.5", "2.0", "3.0"}) {
    sensitivities.push_back({value, {{"mnk_sensitivity", value}}});
  }
  rows.push_back(Setting("MOUSE SENSITIVITY", std::move(sensitivities)));
  // The keys each pad control maps to in mouse-and-keyboard mode (NP-6.1,
  // #401). Choosing a row asks for a key; it replaces the row's keys and
  // applies at once, since the keyboard driver reads them on every press.
  static constexpr std::pair<const char*, const char*> binds[] = {
      // Labelled with the pad control and its role while driving.
      {"THROTTLE (RT)", "keybind_right_trigger"},
      {"BRAKE (LT)", "keybind_left_trigger"},
      {"STEER LEFT", "keybind_lstick_left"},
      {"STEER RIGHT", "keybind_lstick_right"},
      {"HANDBRAKE, ACCEPT (A)", "keybind_a"},
      {"SHIFT UP, BACK (B)", "keybind_b"},
      {"SHIFT DOWN (X)", "keybind_x"},
      {"REWIND (Y)", "keybind_y"},
      {"CLUTCH (LB)", "keybind_left_shoulder"},
      {"CAMERA (RB)", "keybind_right_shoulder"},
      {"RIGHT STICK PRESS", "keybind_rstick_press"},
      {"BACK", "keybind_back"},
      {"PAUSE (START)", "keybind_start"},
  };
  for (const auto& [label, name] : binds) {
    MenuRow row;
    row.label = label;
    row.value = [this, name = std::string(name)] {
      std::string keys = Upper(Saved(name));
      for (size_t at = keys.find(','); at != std::string::npos; at = keys.find(',', at + 3)) {
        keys.replace(at, 1, " / ");
      }
      return keys.empty() ? std::string("NONE") : keys;
    };
    row.activate = [self = shared_from_this(), label = std::string(label),
                    name = std::string(name)] {
      auto prompt = std::make_unique<MenuScreen>("PRESS A KEY", std::vector<MenuRow>{});
      prompt->set_body("Press the key or mouse button for " + label +
                       ". Escape or the controller's B cancels.");
      const MenuScreen* screen = prompt.get();
      prompt->set_key_capture([self, screen, name](int virtual_key) {
        const auto key = rex::ui::VirtualKey(virtual_key);
        if (key == rex::ui::VirtualKey::kEscape) {
          self->host_ui_.Finish(screen);
          return;
        }
        const std::string key_name = rex::ui::VirtualKeyToString(key);
        if (key_name.empty()) {
          return;  // a key the keyboard driver cannot name; keep waiting
        }
        self->config_.Set(name, config::Quote(key_name));
        rex::cvar::SetFlagByName(name, key_name);
        self->Save();
        self->host_ui_.Finish(screen);
      });
      self->host_ui_.Push(std::move(prompt));
    };
    rows.push_back(std::move(row));
  }
  static constexpr std::tuple<const char*, const char*, const char*> kHostBinds[] = {
      {"TOGGLE 3D RENDERER", "bind_renderer_toggle", "pad_chord_renderer_toggle"},
      {"CAPTURE XENOS + NATIVE", "bind_renderer_capture", "pad_chord_renderer_capture"},
  };
  for (const auto& [label, key_cvar, pad_cvar] : kHostBinds) {
    MenuRow row;
    row.label = label;
    row.value = [this, key_cvar, pad_cvar] {
      std::string keys = Upper(Saved(key_cvar));
      for (size_t at = keys.find(','); at != std::string::npos; at = keys.find(',', at + 3)) {
        keys.replace(at, 1, " / ");
      }
      const std::string raw_pad = Unquote(Saved(pad_cvar));
      const std::string pad =
          raw_pad.empty() ? std::string{} : rex::input::FormatPadChordDisplay(raw_pad);
      if (!keys.empty() && !pad.empty()) return keys + " / PAD: " + pad;
      if (!keys.empty()) return keys;
      if (!pad.empty()) return std::string("PAD: ") + pad;
      return std::string("NONE");
    };
    row.activate = [self = shared_from_this(), label = std::string(label),
                    key_cvar = std::string(key_cvar), pad_cvar = std::string(pad_cvar)] {
      struct CaptureState {
        enum class Phase { kWaitRest, kHoldChord };
        Phase phase = Phase::kWaitRest;
        rex::input::PadChordTerm peak;
        std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
        bool done = false;
        ~CaptureState() {
          if (auto* is = rex::input::InputSystem::Live()) {
            is->SetChordCaptureSuppressed(false);
          }
        }
      };
      auto cap = std::make_shared<CaptureState>();
      if (auto* is = rex::input::InputSystem::Live()) {
        is->SetChordCaptureSuppressed(true);
      }
      auto prompt =
          std::make_unique<MenuScreen>("PRESS A KEY OR PAD BUTTON", std::vector<MenuRow>{});
      prompt->set_body("Press a key OR controller button/paddle (L4/R4/P1-P4)/chord for " + label +
                       ". Backspace clears key; Delete clears both; Escape or 10s wait cancels.");
      const MenuScreen* screen = prompt.get();
      prompt->set_on_back([cap] {
        cap->done = true;
        if (auto* is = rex::input::InputSystem::Live()) {
          is->SetChordCaptureSuppressed(false);
        }
      });
      prompt->set_key_capture([self, screen, key_cvar, pad_cvar, cap](int virtual_key) {
        if (cap->done) return;
        const auto key = rex::ui::VirtualKey(virtual_key);
        if (key == rex::ui::VirtualKey::kEscape) {
          cap->done = true;
          if (auto* is = rex::input::InputSystem::Live()) is->SetChordCaptureSuppressed(false);
          self->host_ui_.Finish(screen);
          return;
        }
        if (key == rex::ui::VirtualKey::kBack) {
          cap->done = true;
          if (auto* is = rex::input::InputSystem::Live()) is->SetChordCaptureSuppressed(false);
          self->config_.Set(key_cvar, config::Quote(""));
          rex::cvar::SetFlagByName(key_cvar, "");
          self->Save();
          self->host_ui_.Finish(screen);
          return;
        }
        if (key == rex::ui::VirtualKey::kDelete) {
          cap->done = true;
          if (auto* is = rex::input::InputSystem::Live()) is->SetChordCaptureSuppressed(false);
          self->config_.Set(key_cvar, config::Quote(""));
          rex::cvar::SetFlagByName(key_cvar, "");
          self->config_.Set(pad_cvar, config::Quote(""));
          rex::cvar::SetFlagByName(pad_cvar, "");
          self->Save();
          self->host_ui_.Finish(screen);
          return;
        }
        const std::string key_name = rex::ui::VirtualKeyToString(key);
        if (key_name.empty()) {
          return;
        }
        cap->done = true;
        if (auto* is = rex::input::InputSystem::Live()) is->SetChordCaptureSuppressed(false);
        self->config_.Set(key_cvar, config::Quote(key_name));
        rex::cvar::SetFlagByName(key_cvar, key_name);
        self->Save();
        self->host_ui_.Finish(screen);
      });
      prompt->set_tick([self, screen, pad_cvar, cap]() {
        if (cap->done) return;
        if (std::chrono::steady_clock::now() - cap->started > std::chrono::seconds(10)) {
          cap->done = true;
          if (auto* is = rex::input::InputSystem::Live()) is->SetChordCaptureSuppressed(false);
          self->host_ui_.Finish(screen);
          return;
        }
        auto* is = rex::input::InputSystem::Live();
        if (!is) return;
        rex::input::PadExtraState extra = {};
        if (is->GetHostPadExtraState(0, &extra) != 0u) return;
        constexpr uint8_t kTrigThres = 30;
        const bool any_down = extra.extra_buttons != 0 || extra.raw_buttons != 0 ||
                              extra.raw_xbuttons != 0 || extra.left_trigger > kTrigThres ||
                              extra.right_trigger > kTrigThres;
        if (cap->phase == CaptureState::Phase::kWaitRest) {
          if (!any_down) cap->phase = CaptureState::Phase::kHoldChord;
          return;
        }
        if (any_down) {
          cap->peak.extra_buttons |= extra.extra_buttons;
          cap->peak.raw_buttons |= extra.raw_buttons;
          cap->peak.xbuttons |= extra.raw_xbuttons;
          if (extra.left_trigger > kTrigThres) cap->peak.left_trigger = true;
          if (extra.right_trigger > kTrigThres) cap->peak.right_trigger = true;
          return;
        }
        if (!cap->peak.empty()) {
          const std::string chord = rex::input::FormatPadChordTerm(cap->peak);
          if (!chord.empty()) {
            cap->done = true;
            is->SetChordCaptureSuppressed(false);
            self->config_.Set(pad_cvar, config::Quote(chord));
            rex::cvar::SetFlagByName(pad_cvar, chord);
            self->Save();
            self->host_ui_.Finish(screen);
          }
        }
      });
      self->host_ui_.Push(std::move(prompt));
    };
    rows.push_back(std::move(row));
  }
  MenuRow reset;
  reset.label = "RESET KEYS";
  // Every keyboard bind, not only the rows above, back to Pinyon Shift's
  // driving-first keys (#432).
  reset.activate = [this] {
    for (const auto& key : config::kDefaultKeys) {
      config_.Set(key.name, config::Quote(key.keys));
      rex::cvar::SetFlagByName(key.name, key.keys);
    }
    config_.Set("bind_renderer_toggle", config::Quote(config::kRendererToggleKeys));
    rex::cvar::SetFlagByName("bind_renderer_toggle", std::string(config::kRendererToggleKeys));
    config_.Set("bind_renderer_capture", config::Quote(config::kRendererCaptureKeys));
    rex::cvar::SetFlagByName("bind_renderer_capture", std::string(config::kRendererCaptureKeys));
    Save();
  };
  rows.push_back(std::move(reset));
  return MakeSettingsScreen("CONTROLS", std::move(rows));
}

std::unique_ptr<MenuScreen> SettingsPages::Gamertag() {
  // Edited one character at a time so the pad works as well as the
  // keyboard: LETTER cycles the character at POSITION, SAVE writes it.
  struct Draft {
    std::string name;
    size_t cursor = 0;
  };
  auto draft = std::make_shared<Draft>();
  draft->name = Unquote(Saved("user_name"));
  draft->cursor = draft->name.size() < kMaxGamertag ? draft->name.size() : kMaxGamertag - 1;
  static constexpr std::string_view kCharacters =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 ";
  std::vector<MenuRow> rows(5);
  rows[0].label = "NAME";
  rows[0].value = [draft] { return draft->name.empty() ? std::string("-") : draft->name; };
  rows[0].enabled = [] { return false; };
  rows[1].label = "LETTER";
  rows[1].value = [draft] {
    return draft->cursor < draft->name.size() ? std::string(1, draft->name[draft->cursor])
                                              : std::string("+");
  };
  rows[1].adjust = [draft](int direction) {
    const size_t count = kCharacters.size();
    if (draft->cursor >= draft->name.size()) {
      draft->name.push_back(direction > 0 ? kCharacters.front() : kCharacters.back());
      return;
    }
    const size_t index = kCharacters.find(draft->name[draft->cursor]);
    const size_t next = index == std::string_view::npos
                            ? 0
                            : (index + count + size_t(direction > 0 ? 1 : count - 1)) % count;
    draft->name[draft->cursor] = kCharacters[next];
  };
  rows[2].label = "POSITION";
  rows[2].value = [draft] {
    return std::to_string(draft->cursor + 1) + " OF " + std::to_string(kMaxGamertag);
  };
  rows[2].adjust = [draft](int direction) {
    const size_t last = std::min(draft->name.size(), kMaxGamertag - 1);
    draft->cursor = direction > 0 ? std::min(draft->cursor + 1, last)
                                  : (draft->cursor ? draft->cursor - 1 : 0);
  };
  rows[3].label = "DELETE LETTER";
  rows[3].activate = [draft] {
    if (draft->cursor < draft->name.size()) {
      draft->name.erase(draft->cursor, 1);
    } else if (!draft->name.empty()) {
      draft->name.pop_back();
      draft->cursor = draft->name.size();
    }
  };
  rows[4].label = "SAVE";
  rows[4].restart_required = true;
  rows[4].restart_pending = [this] {
    return !SameValue(Unquote(Saved("user_name")), Live("user_name"));
  };
  rows[4].activate = [this, draft] {
    config_.Set("user_name", config::Quote(draft->name));
    Save();
  };
  return std::make_unique<MenuScreen>("GAMERTAG", std::move(rows), [this] {
    return SameValue(Unquote(Saved("user_name")), Live("user_name"))
               ? std::string("LETTERS, DIGITS AND SPACES, UP TO 15")
               : std::string("RESTART THE GAME TO USE THE NEW GAMERTAG");
  });
}

std::unique_ptr<MenuScreen> SettingsPages::Profile() {
  std::vector<MenuRow> rows(2);
  rows[0].label = "GAMERTAG";
  rows[0].value = [this] { return Unquote(Saved("user_name")); };
  rows[0].activate = [this] { host_ui_.Push(Gamertag()); };
  rows[0].restart_required = true;
  rows[0].restart_pending = [this] {
    return !SameValue(Unquote(Saved("user_name")), Live("user_name"));
  };
  // FH1 picks its string table from the console language and country; each
  // pair was checked to load its table (probe of 2026-09-29).
  const std::tuple<const char*, int, int> languages[] = {
      {"ENGLISH (US)", 1, 103},        {"ENGLISH (UK)", 1, 35},
      {"FRENCH", 4, 34},               {"GERMAN", 3, 24},
      {"ITALIAN", 6, 50},              {"SPANISH (SPAIN)", 5, 31},
      {"SPANISH (MEXICO)", 5, 71},     {"PORTUGUESE (BRAZIL)", 9, 13},
      {"DUTCH", 16, 74},               {"DANISH", 1, 25},
      {"NORWEGIAN", 15, 75},           {"SWEDISH", 13, 90},
      {"FINNISH", 1, 32},              {"POLISH", 11, 82},
      {"CZECH", 1, 23},                {"HUNGARIAN", 1, 42},
      {"RUSSIAN", 12, 88},             {"JAPANESE", 2, 53},
      {"KOREAN", 7, 56},               {"CHINESE (TRADITIONAL)", 8, 101},
  };
  std::vector<Choice> choices;
  for (const auto& [label, language, country] : languages) {
    choices.push_back({label,
                       {{"user_language", std::to_string(language)},
                        {"user_country", std::to_string(country)}}});
  }
  rows[1] = Setting("LANGUAGE", std::move(choices));
  if (services_.save_backups) {
    MenuRow backups;
    backups.label = "SAVE BACKUPS";
    backups.activate = [this] { host_ui_.Push(Backups()); };
    rows.push_back(std::move(backups));
  }
  if (services_.save_sync) {
    MenuRow sync;
    sync.label = "SAVE SYNC";
    sync.activate = [this] { host_ui_.Push(Sync()); };
    rows.push_back(std::move(sync));
  }
  return MakeSettingsScreen("PROFILE", std::move(rows));
}

// "20260929T074240Z-session" as "2026-09-29 07:42 SESSION START".
std::string SlotLabel(const std::string& name) {
  if (name.size() < 16) {
    return Upper(name);
  }
  std::string label = name.substr(0, 4) + "-" + name.substr(4, 2) + "-" + name.substr(6, 2) +
                      " " + name.substr(9, 2) + ":" + name.substr(11, 2);
  std::string reason = name.size() > 17 ? name.substr(17) : std::string();
  // "-2": a second slot in the same second.
  if (const size_t dash = reason.rfind('-'); dash != std::string::npos &&
      reason.find_first_not_of("0123456789", dash + 1) == std::string::npos) {
    reason.resize(dash);
  }
  if (reason == "session") {
    label += " SESSION START";
  } else if (reason == "before-restore") {
    label += " BEFORE RESTORE";
  } else if (reason == "sync") {
    label += " FROM SAVE SYNC";
  }
  return label;
}

// "2026-11-14T18:02:11Z" as "2026-11-14 18:02".
std::string SyncTime(const std::string& utc) {
  if (utc.size() < 16) return utc.empty() ? std::string("NEVER") : Upper(utc);
  return utc.substr(0, 10) + " " + utc.substr(11, 5);
}

const char* RelationLabel(const SaveSync::Remote& remote) {
  if (!remote.loadable) return "NEEDS THE V4 BUILD";
  switch (remote.relation) {
    case SaveSync::Relation::kSame: return "SAME SAVE";
    case SaveSync::Relation::kRemoteAhead: return "NEWER";
    case SaveSync::Relation::kLocalAhead: return "OLDER";
    case SaveSync::Relation::kDiverged: return "DIFFERENT";
  }
  return "";
}

// The other devices sharing the sync folder and how their saves compare to
// this one's; a newer or different save can be chosen for the next start,
// or this device's kept over it.
std::unique_ptr<MenuScreen> SettingsPages::Sync() {
  SaveSync* sync = services_.save_sync;
  const auto remotes = sync->Remotes();
  std::vector<MenuRow> rows;
  if (sync->ImportPending()) {
    MenuRow cancel;
    cancel.label = "CANCEL LOADING THE CHOSEN SAVE";
    cancel.activate = [sync] { sync->CancelImport(); };
    rows.push_back(std::move(cancel));
  }
  for (const auto& remote : remotes) {
    MenuRow row;
    row.label = Upper(remote.device_name.empty() ? remote.device_id.substr(0, 8)
                                                 : remote.device_name);
    row.value = [label = std::string(RelationLabel(remote))] { return label; };
    if (remote.loadable && (remote.relation == SaveSync::Relation::kRemoteAhead ||
                            remote.relation == SaveSync::Relation::kDiverged)) {
      row.activate = [this, remote] { host_ui_.Push(ConfirmSync(remote)); };
    } else {
      row.enabled = [] { return false; };
    }
    rows.push_back(std::move(row));
  }
  const bool empty = remotes.empty();
  auto screen = std::make_unique<MenuScreen>("SAVE SYNC", std::move(rows), [sync, empty] {
    if (sync->ImportPending()) return std::string("RESTART THE GAME TO LOAD THE CHOSEN SAVE");
    return std::string(empty ? "NO OTHER DEVICE HAS SHARED A SAVE IN THIS FOLDER YET"
                             : "UTC TIMES");
  });
  // The folder's name only: a whole path does not wrap.
  const std::string last = sync->LastExportUtc();
  screen->set_body("This device, " + sync->device_name() + ", shares its save through the folder " +
                   rex::path_to_utf8(sync->folder().filename()) + ". " +
                   (last.empty() ? std::string("It hasn't shared a save yet.")
                                 : "Last shared " + SyncTime(last) + " UTC."));
  return screen;
}

std::unique_ptr<MenuScreen> SettingsPages::ConfirmSync(SaveSync::Remote remote) {
  SaveSync* sync = services_.save_sync;
  auto self = std::make_shared<const MenuScreen*>(nullptr);
  const std::string name = Upper(remote.device_name);
  std::vector<MenuRow> rows(3);
  rows[0].label = "LOAD " + name + "'S SAVE AT NEXT START";
  rows[0].activate = [this, sync, id = remote.device_id, self] {
    sync->ScheduleImport(id);
    host_ui_.Finish(*self);
  };
  rows[1].label = "KEEP THIS DEVICE'S SAVE";
  rows[1].activate = [this, sync, id = remote.device_id, self] {
    sync->KeepLocal(id);
    host_ui_.Finish(*self);
  };
  rows[2].label = "CANCEL";
  rows[2].activate = [this, self] { host_ui_.Finish(*self); };
  auto screen = std::make_unique<MenuScreen>("CHOOSE A SAVE", std::move(rows));
  const bool diverged = remote.relation == SaveSync::Relation::kDiverged;
  screen->set_body(
      std::string(diverged ? "The save changed both here and on " + remote.device_name +
                                 " since they last had the same one."
                           : remote.device_name + " has a newer save that continued from this "
                                                  "one.") +
      " " + remote.device_name + "'s save is from " + SyncTime(remote.written_utc) + " UTC, with " +
      std::to_string(remote.achievements) +
      " achievements. Loading it backs up this device's save first (SAVE BACKUPS). Keeping "
      "this device's makes " + remote.device_name + " load it instead, next time it starts.");
  screen->SetFocus(2);
  *self = screen.get();
  return screen;
}

std::unique_ptr<MenuScreen> SettingsPages::Backups() {
  SaveBackups* backups = services_.save_backups;
  std::vector<MenuRow> rows;
  if (backups->RestorePending()) {
    MenuRow cancel;
    cancel.label = "CANCEL THE RESTORE";
    cancel.activate = [backups] { backups->CancelRestore(); };
    rows.push_back(std::move(cancel));
  }
  for (const auto& slot : backups->List()) {
    MenuRow row;
    row.label = SlotLabel(slot.name);
    row.value = [kilobytes = slot.bytes >> 10] { return std::to_string(kilobytes) + " KB"; };
    row.activate = [this, name = slot.name] { host_ui_.Push(ConfirmRestore(name)); };
    rows.push_back(std::move(row));
  }
  const bool empty = rows.empty();
  return std::make_unique<MenuScreen>("SAVE BACKUPS", std::move(rows), [backups, empty] {
    if (backups->RestorePending()) {
      return std::string("RESTART THE GAME TO RESTORE THE CHOSEN BACKUP");
    }
    return std::string(empty ? "A BACKUP IS TAKEN AFTER EACH SAVE" : "NEWEST FIRST, UTC TIMES");
  });
}

std::unique_ptr<MenuScreen> SettingsPages::ConfirmRestore(std::string slot) {
  SaveBackups* backups = services_.save_backups;
  auto self = std::make_shared<const MenuScreen*>(nullptr);
  std::vector<MenuRow> rows(2);
  rows[0].label = "RESTORE AT NEXT START";
  rows[0].activate = [this, backups, slot, self] {
    backups->ScheduleRestore(slot);
    host_ui_.Finish(*self);
  };
  rows[1].label = "CANCEL";
  rows[1].activate = [this, self] { host_ui_.Finish(*self); };
  auto screen = std::make_unique<MenuScreen>("RESTORE BACKUP", std::move(rows));
  screen->set_body("The game will restore the saves from " + SlotLabel(slot) +
                   " when it next starts. Your current saves are backed up first, so this can "
                   "be undone.");
  screen->SetFocus(1);
  *self = screen.get();
  return screen;
}

std::unique_ptr<MenuScreen> SettingsPages::Root() {
  std::vector<MenuRow> rows;
  MenuRow resume;
  resume.label = "RESUME";
  resume.activate = [self = shared_from_this()] { self->host_ui_.Close(); };
  rows.push_back(std::move(resume));
  rows.push_back(Page("DISPLAY", &SettingsPages::Display));
  rows.push_back(Page("GRAPHICS", &SettingsPages::Graphics));
  rows.push_back(Page("AUDIO", &SettingsPages::Audio));
  rows.push_back(Page("CONTROLS", &SettingsPages::Controls));
  rows.push_back(Page("PROFILE", &SettingsPages::Profile));
  rows.push_back(Page("CHEATS", &SettingsPages::CheatsFromSettings));
  if (!pinyon_shift::mod::MenuActions().empty()) {
    rows.push_back(Page("MOD ACTIONS", &SettingsPages::ModActions));
  }
  if (!services_.mods_root.empty()) {
    MenuRow row;
    row.label = "MODS";
    row.activate = [self = shared_from_this()] { self->host_ui_.Push(self->Mods()); };
    rows.push_back(std::move(row));
  }
  if (services_.achievements) {
    MenuRow row;
    row.label = "ACHIEVEMENTS";
    row.activate = [self = shared_from_this()] {
      self->host_ui_.Push(self->services_.achievements());
    };
    rows.push_back(std::move(row));
  }
  if (services_.save_photo) {
    MenuRow row;
    row.label = "SAVE PHOTO";
    // After the menu closes, so the photo is the game alone.
    row.activate = [self = shared_from_this()] {
      self->host_ui_.Close();
      self->services_.save_photo();
    };
    rows.push_back(std::move(row));
  }
  // Last, so the rows above keep their places for scripted routes.
  rows.push_back(Page("GAMEPLAY", &SettingsPages::Gameplay));
  if (services_.return_to_launcher) {
    MenuRow row;
    row.label = "RETURN TO LAUNCHER";
    row.activate = [self = shared_from_this()] {
      self->host_ui_.Close();
      self->services_.return_to_launcher();
    };
    rows.push_back(std::move(row));
  }
  if (services_.quit) {
    MenuRow row;
#if defined(__ANDROID__)
    row.label = "EXIT APP";
#else
    row.label = "QUIT GAME";
#endif
    row.activate = [self = shared_from_this()] {
      self->host_ui_.Close();
      self->services_.quit();
    };
    rows.push_back(std::move(row));
  }
  return MakeSettingsScreen("SETTINGS", std::move(rows));
}

}  // namespace

std::unique_ptr<hostui::MenuScreen> CreateSettingsMenu(hostui::HostUi& host_ui,
                                                       config::HostConfig& config,
                                                       SettingsServices services) {
  if (!config.Load()) {
    REXLOG_ERROR("Settings: cannot read {}; changes will not be saved", rex::path_to_utf8(config.path()));
  }
  return std::make_shared<SettingsPages>(host_ui, config, std::move(services))->Root();
}

std::unique_ptr<hostui::MenuScreen> CreateCheatsMenu(hostui::HostUi& host_ui,
                                                     config::HostConfig& config) {
  if (!config.Load()) {
    REXLOG_ERROR("Cheats: cannot read {}; changes will not be saved",
                 rex::path_to_utf8(config.path()));
  }
  return std::make_shared<SettingsPages>(host_ui, config, SettingsServices{})->Cheats(true);
}

std::unique_ptr<hostui::MenuScreen> CreateTrainerMenu(hostui::HostUi& host_ui,
                                                      config::HostConfig& config) {
  return CreateCheatsMenu(host_ui, config);
}

void ApplyMasterVolume() {
  const int volume = std::clamp(REXCVAR_GET(pinyon_shift_master_volume), 0, 100);
  // Squared so equal steps sound roughly even.
  const float linear = float(volume) / 100.0f;
  rex::audio::SetOutputGain(linear * linear);
}

}  // namespace pinyon_shift::ui
