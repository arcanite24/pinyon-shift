#include "native_renderer/forzatech_bridge/forzatech_bridge.h"

#include "diagnostics/frame_profiler.h"
#include "fh1_guest_address.h"
#include "guest_native/guest_native.h"
#include "native_audio/forzatech_audio_bridge.h"
#include "pinyon_shift_diagnostics.h"
#include "pinyon_shift_runtime_hooks.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <rex/cvar.h>
#include <rex/logging/macros.h>
#include <rex/memory.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>
#include <rex/system/interfaces/graphics.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>
#include <rex/types.h>
#include <rex/ui/overlay/debug_overlay.h>
#include <imgui.h>

namespace rex::kernel::xam {
bool xeXamIsUIActive();
}

#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
#include <shift/forzatech_render_api.h>
#include <vulkan/vulkan.h>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#endif

REXCVAR_DECLARE(double, pinyon_shift_fov_scale);
REXCVAR_DECLARE(bool, pinyon_shift_native_audio);

REXCVAR_DEFINE_STRING(
    pinyon_shift_native_renderer, "native", "Graphics",
    "3D world/car renderer backend: 'native' (default Shift Engine native Vulkan 1.3 ForzaTech "
    "renderer on the borrowed VkDevice, with automatic fallback to Xenos for menus/World Map/"
    "Photo Mode/Stage 3 hybrid UI4/lockstep compare) or 'xenos' (legacy Xenos PM4 executor)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_renderer_msaa, 4, "Graphics",
                      "MSAA sample count for native ForzaTech renderer (1, 2, or 4)")
    .range(1, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_renderer_shadow_size, 2048, "Graphics",
                      "Sun shadow cascade resolution for native ForzaTech renderer")
    .range(0, 4096)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_renderer_shadow_cascades, 3, "Graphics",
                      "Sun shadow cascade count for native ForzaTech renderer (2 or 3)")
    .range(2, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(
    pinyon_shift_native_renderer_quality, 4, "Graphics",
    "Native ForzaTech renderer quality preset (0=Low, 1=Medium, 2=High, 3=Ultra, 4=Retail Pure, 5=Custom)")
    .range(0, 5)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_renderer_rt, 0, "Graphics",
                      "Native ForzaTech hardware ray tracing (0=Off, 1=Hybrid, 2=PathTrace)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(
    pinyon_shift_native_renderer_bypass_stage, 4, "Graphics",
    "Native ForzaTech guest PM4 bypass stage (1=GPU skip only, 2=+RunCommandBuffer skip, "
    "3=+direct D3D draw elision with Xenos Transmittance-Alpha HUD, "
    "4=+native 1:1 UI4 HUD/minimap zero-Xenos driving bypass [default])")
    .range(1, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DECLARE(bool, disable_motion_blur);
REXCVAR_DECLARE(bool, disable_bloom);
REXCVAR_DECLARE(bool, disable_depth_of_field);
REXCVAR_DEFINE_BOOL(pinyon_shift_native_bloom, true, "Graphics",
                    "Enable retail ToD bloom on the Native ForzaTech renderer")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pinyon_shift_native_dof, true, "Graphics",
                    "Enable depth of field on the Native ForzaTech renderer")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// Decoupled modern PC target resolution, aspect ratio, render scale, and granular quality knobs.
REXCVAR_DEFINE_UINT32(pinyon_shift_native_target_width, 0, "Graphics",
                      "Native ForzaTech output target width in pixels (0 = Desktop/Monitor Native)")
    .range(0, 7680)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_target_height, 0, "Graphics",
                      "Native ForzaTech output target height in pixels (0 = Desktop/Monitor Native)")
    .range(0, 4320)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pinyon_shift_native_aspect, "auto", "Graphics",
                      "Native ForzaTech aspect ratio override: auto, 16:9, 16:10, 21:9, 32:9")
    .allowed({"auto", "16:9", "16:10", "21:9", "32:9"})
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_render_scale_pct, 100, "Graphics",
                      "Native ForzaTech internal render scale percentage (33..200) when upscaler quality is Auto/Custom")
    .range(33, 200)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_anisotropy, 16, "Graphics",
                      "Native ForzaTech anisotropic filtering level (1, 2, 4, 8, 16)")
    .range(1, 16)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_texture_cap, 0, "Graphics",
                      "Native ForzaTech max texture cap (0=Full, 1=1024, 2=512, 3=256)")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pinyon_shift_native_mip_bias, 0.0, "Graphics",
                      "Native ForzaTech texture mip LOD bias (-1.0..+0.5)")
    .range(-1.0, 0.5)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_ssao, 0, "Graphics",
                      "Native ForzaTech GTAO/SSAO quality (0=Off, 1=Low, 2=Medium, 3=High)")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pinyon_shift_native_contact_shadows, false, "Graphics",
                    "Native ForzaTech screen-space contact shadows")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_ssr, 0, "Graphics",
                      "Native ForzaTech screen-space reflections (0=Off, 1=Low, 2=High)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_volumetric_fog, 0, "Graphics",
                      "Native ForzaTech volumetric fog quality (0=Off, 1=Low, 2=High)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pinyon_shift_native_shadow_pcss, false, "Graphics",
                    "Native ForzaTech PCSS soft shadows")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_shadow_distance, 0, "Graphics",
                      "Native ForzaTech shadow distance (0=Default, 1=Far, 2=Ultra)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_velocity_blur, 1, "Graphics",
                      "Native ForzaTech camera/velocity motion blur (0=Off, 1=Low, 2=High)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pinyon_shift_native_vrs, false, "Graphics",
                    "Native ForzaTech variable rate shading (2x2 peripheral VRS)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_tonemapper, 0, "Graphics",
                      "Native ForzaTech tonemapper (0=Hable, 1=ACES, 2=AgX, 3=Reinhard)")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pinyon_shift_native_car_detail, true, "Graphics",
                    "Native ForzaTech ultra car LOD detail")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pinyon_shift_native_hex_tiling, false, "Graphics",
                    "Native ForzaTech stochastic hex-tiling anti-repetition")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_model_lod, 3, "Graphics",
                      "Native ForzaTech model LOD quality (0=Low, 1=Medium, 2=High, 3=Ultra)")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_draw_distance, 3, "Graphics",
                      "Native ForzaTech draw distance quality (0=Low, 1=Medium, 2=High, 3=Ultra)")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pinyon_shift_native_max_lod, true, "Graphics",
                    "Native ForzaTech force max LOD0 meshes & full texture quality")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_rt_bounces, 2, "Graphics",
                      "Native ForzaTech RT reflection/GI bounce count (1..4)")
    .range(1, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_rt_spp, 1, "Graphics",
                      "Native ForzaTech RT samples per pixel (1..4)")
    .range(1, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pinyon_shift_native_rt_denoise, true, "Graphics",
                    "Native ForzaTech RT denoiser")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_UINT32(
    pinyon_shift_native_renderer_compare, 0, "Graphics",
    "Lockstep Xenos vs Native ForzaTech visual comparison (0=Off, 1=Half-Half Xenos|Native, "
    "2=Xenos|Diff Heatmap, 3=Full-Res Side-by-Side 2xW, 4=HUD-Only Lockstep Diff)")
    .range(0, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(
    pinyon_shift_native_renderer_compare_split, 0.5, "Graphics",
    "Horizontal split ratio [0.05..0.95] for 3D renderer comparison mode")
    .range(0.05, 0.95)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_STRING(
    pinyon_shift_native_renderer_dll, "", "Graphics",
    "Optional explicit path to shift_forzatech_render.dll / libshift_forzatech_render.so")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(
    pinyon_shift_native_fmv, true, "Graphics",
    "Decode fullscreen WMV9/WMA Pro movies natively via Shift Engine Media Foundation / FFmpeg "
    "without guest XAudio2 voice hand-back")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace pinyon_shift::native_renderer::forzatech_bridge {
namespace {

std::atomic<float> g_aspect_scale{1.0f};
std::atomic<float> g_native_active_aspect{0.0f};
std::atomic<uint32_t> g_native_live_render_w{0u};
std::atomic<uint32_t> g_native_live_render_h{0u};
std::atomic<uint32_t> g_native_live_output_w{0u};
std::atomic<uint32_t> g_native_live_output_h{0u};
std::atomic<bool> g_narrow_view{true};
std::atomic<bool> g_game_view_active{false};
std::atomic<bool> g_map_view_active{false};
std::atomic<bool> g_pause_menu_open{false};
std::atomic<bool> g_bypass_active{false};
std::atomic<bool> g_full_bypass_active{false};
std::atomic<bool> g_renderer_ready{false};
std::atomic<bool> g_native_fmv_active{false};
std::atomic<bool> g_native_fmv_finished{false};
std::atomic<uint64_t> g_bypassed_cmdbufs{0};
std::atomic<uint8_t> g_wristband_tier{0};
std::mutex g_race_stats_mutex;
GuestRaceStatsSnapshot g_race_stats_snapshot{};
GuestProfileHudSettings g_profile_hud_settings{};

#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER

struct RenderApi {
#if defined(_WIN32)
  HMODULE handle = nullptr;
#else
  void* handle = nullptr;
#endif
  decltype(&shift_render_create) create = nullptr;
  decltype(&shift_render_destroy) destroy = nullptr;
  decltype(&shift_render_mount_content) mount_content = nullptr;
  decltype(&shift_render_set_world) set_world = nullptr;
  decltype(&shift_render_prewarm) prewarm = nullptr;
  decltype(&shift_render_prewarm_ex) prewarm_ex = nullptr;
  decltype(&shift_render_has_car_asset) has_car_asset = nullptr;
  decltype(&shift_render_prewarm_car) prewarm_car = nullptr;
  decltype(&shift_render_prime_spawn) prime_spawn = nullptr;
  decltype(&shift_render_reset_auto_exposure) reset_auto_exposure = nullptr;
  decltype(&shift_render_set_car_livery_rgba) set_car_livery_rgba = nullptr;
  decltype(&shift_render_set_car_livery_blocks) set_car_livery_blocks = nullptr;
  decltype(&shift_render_compose_car_livery) compose_car_livery = nullptr;
  decltype(&shift_render_clear_car_livery) clear_car_livery = nullptr;
  decltype(&shift_render_set_car_damage) set_car_damage = nullptr;
  decltype(&shift_render_set_car_damage_ex) set_car_damage_ex = nullptr;
  decltype(&shift_render_trigger_collision_vfx) trigger_collision_vfx = nullptr;
  decltype(&shift_render_trigger_collision_vfx_ex) trigger_collision_vfx_ex = nullptr;
  decltype(&shift_render_trigger_world_vfx) trigger_world_vfx = nullptr;
  decltype(&shift_render_record_frame) record_frame = nullptr;
  decltype(&shift_render_set_quality) set_quality = nullptr;
  decltype(&shift_render_set_graphics) set_graphics = nullptr;
  decltype(&shift_render_trim_caches) trim_caches = nullptr;
  decltype(&shift_render_get_debug_stats) get_debug_stats = nullptr;
  decltype(&shift_fmv_open_file) fmv_open_file = nullptr;
  decltype(&shift_fmv_close) fmv_close = nullptr;
  decltype(&shift_fmv_update) fmv_update = nullptr;
  decltype(&shift_fmv_read_audio_stereo) fmv_read_audio_stereo = nullptr;
  decltype(&shift_fmv_record_frame) fmv_record_frame = nullptr;

  bool Load() {
    if (handle) return true;
    std::vector<std::filesystem::path> candidates;
    const std::string override_path = REXCVAR_GET(pinyon_shift_native_renderer_dll);
    if (!override_path.empty()) candidates.emplace_back(override_path);
#if defined(_WIN32)
    wchar_t exe_buf[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, exe_buf, MAX_PATH) > 0) {
      const auto exe_dir = std::filesystem::path(exe_buf).parent_path();
      candidates.push_back(exe_dir / "shift_forzatech_render.dll");
    }
    if (const char* env = std::getenv("PINYON_SHIFT_FORZATECH_RENDER_DLL"); env && *env) {
      candidates.emplace_back(env);
    }
#if defined(PINYON_SHIFT_FORZATECH_RENDER_DEFAULT_DLL)
    candidates.emplace_back(PINYON_SHIFT_FORZATECH_RENDER_DEFAULT_DLL);
#endif
#else
    if (const char* env = std::getenv("PINYON_SHIFT_FORZATECH_RENDER_DLL"); env && *env) {
      candidates.emplace_back(env);
    }
    candidates.emplace_back("libshift_forzatech_render.so");
#endif
    for (const auto& path : candidates) {
      std::error_code ec;
      if (!path.is_absolute() || std::filesystem::exists(path, ec)) {
#if defined(_WIN32)
        handle = LoadLibraryW(path.c_str());
#else
        handle = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
        if (handle) {
          REXLOG_INFO("ForzaTech native renderer loaded: {}", path.string());
          break;
        }
      }
    }
    if (!handle) return false;
    auto sym = [&](const char* name) -> void* {
#if defined(_WIN32)
      return reinterpret_cast<void*>(GetProcAddress(handle, name));
#else
      return dlsym(handle, name);
#endif
    };
    create = reinterpret_cast<decltype(create)>(sym("shift_render_create"));
    destroy = reinterpret_cast<decltype(destroy)>(sym("shift_render_destroy"));
    mount_content = reinterpret_cast<decltype(mount_content)>(sym("shift_render_mount_content"));
    set_world = reinterpret_cast<decltype(set_world)>(sym("shift_render_set_world"));
    prewarm = reinterpret_cast<decltype(prewarm)>(sym("shift_render_prewarm"));
    prewarm_ex = reinterpret_cast<decltype(prewarm_ex)>(sym("shift_render_prewarm_ex"));
    has_car_asset = reinterpret_cast<decltype(has_car_asset)>(sym("shift_render_has_car_asset"));
    prewarm_car = reinterpret_cast<decltype(prewarm_car)>(sym("shift_render_prewarm_car"));
    prime_spawn = reinterpret_cast<decltype(prime_spawn)>(sym("shift_render_prime_spawn"));
    reset_auto_exposure =
        reinterpret_cast<decltype(reset_auto_exposure)>(sym("shift_render_reset_auto_exposure"));
    set_car_livery_rgba =
        reinterpret_cast<decltype(set_car_livery_rgba)>(sym("shift_render_set_car_livery_rgba"));
    set_car_livery_blocks = reinterpret_cast<decltype(set_car_livery_blocks)>(
        sym("shift_render_set_car_livery_blocks"));
    compose_car_livery =
        reinterpret_cast<decltype(compose_car_livery)>(sym("shift_render_compose_car_livery"));
    clear_car_livery =
        reinterpret_cast<decltype(clear_car_livery)>(sym("shift_render_clear_car_livery"));
    set_car_damage =
        reinterpret_cast<decltype(set_car_damage)>(sym("shift_render_set_car_damage"));
    set_car_damage_ex =
        reinterpret_cast<decltype(set_car_damage_ex)>(sym("shift_render_set_car_damage_ex"));
    trigger_collision_vfx = reinterpret_cast<decltype(trigger_collision_vfx)>(
        sym("shift_render_trigger_collision_vfx"));
    trigger_collision_vfx_ex = reinterpret_cast<decltype(trigger_collision_vfx_ex)>(
        sym("shift_render_trigger_collision_vfx_ex"));
    trigger_world_vfx = reinterpret_cast<decltype(trigger_world_vfx)>(
        sym("shift_render_trigger_world_vfx"));
    record_frame = reinterpret_cast<decltype(record_frame)>(sym("shift_render_record_frame"));
    set_quality = reinterpret_cast<decltype(set_quality)>(sym("shift_render_set_quality"));
    set_graphics = reinterpret_cast<decltype(set_graphics)>(sym("shift_render_set_graphics"));
    trim_caches = reinterpret_cast<decltype(trim_caches)>(sym("shift_render_trim_caches"));
    get_debug_stats =
        reinterpret_cast<decltype(get_debug_stats)>(sym("shift_render_get_debug_stats"));
    fmv_open_file = reinterpret_cast<decltype(fmv_open_file)>(sym("shift_fmv_open_file"));
    fmv_close = reinterpret_cast<decltype(fmv_close)>(sym("shift_fmv_close"));
    fmv_update = reinterpret_cast<decltype(fmv_update)>(sym("shift_fmv_update"));
    fmv_read_audio_stereo =
        reinterpret_cast<decltype(fmv_read_audio_stereo)>(sym("shift_fmv_read_audio_stereo"));
    fmv_record_frame = reinterpret_cast<decltype(fmv_record_frame)>(sym("shift_fmv_record_frame"));
    if (!create || !destroy || !mount_content || !set_world || !prewarm || !record_frame) {
      Unload();
      return false;
    }
    return true;
  }

  void Unload() {
    if (handle) {
#if defined(_WIN32)
      FreeLibrary(handle);
#else
      dlclose(handle);
#endif
      handle = nullptr;
    }
    create = nullptr;
    destroy = nullptr;
    mount_content = nullptr;
    set_world = nullptr;
    prewarm = nullptr;
    record_frame = nullptr;
  }
};

struct TargetSlot {
  VkImage image = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkImageView view = VK_NULL_HANDLE;
  uint32_t width = 0;
  uint32_t height = 0;
};

struct LiveryMirrorEntry {
  uint64_t stable_id = 0;
  bool has_baked = false;
  uint32_t base_addr = 0;
  uint32_t data_format = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t pitch_px = 0;
  uint32_t endian = 0;
  bool tiled = false;
};

struct DamageMirrorState {
  uint64_t stable_id = 0;
  float body_dirt = 0.0f;
  float tyre_dirt = 0.0f;
  float overall_damage = 0.0f;
  uint32_t detached_mask = 0;
  uint32_t glass_broken_mask = 0;
  float glass_damage[5]{};
  uint32_t voxel_guest_addr = 0;
  uint64_t voxel_hash = 0;
  float bbox_min[3]{};
  float bbox_max[3]{};
  bool has_voxel_grid = false;
  bool valid = false;
};

struct SceneSnapshot {
  static constexpr uint32_t kMaxCars = 32;
  static constexpr uint32_t kMaxBlips = 64;
  static constexpr uint32_t kMaxGpsRoute = 512;
  static constexpr uint32_t kMaxBarnFindZones = 10;
  static constexpr uint32_t kMaxCheckpoints = 8;
  static constexpr uint32_t kMaxDrivingLine = 128;
  static constexpr uint32_t kMaxAnimatedObjects = 1024;
  static constexpr uint32_t kMaxCrowdSpectators = 4096;
  static constexpr uint32_t kMaxSkidQuads = 4000;
  static constexpr uint32_t kMaxParticleEmitters = 128;
  static constexpr uint32_t kMaxParticles = 2400;
  static constexpr uint32_t kMaxSmashables = 384;
  static constexpr uint32_t kMaxHiddenWorldObjects = 160;
  uint64_t seq = 0;
  uint32_t frame_flags = 0;
  bool valid_3d = false;
  bool skinned_cutscene_active = false;
  bool is_showroom = false;
  bool host_ui_open = false;
  bool suppress_motion_blur = false;
  bool load_game_ready = false;
  bool pure_driving_stage4 = false;
  uint32_t game_mode = 0;
  uint32_t track_id = 317;
  uint32_t camera_mode = 0;
  bool is_paused = false;
  bool is_rewinding = false;
  bool race_started = false;
  float race_time_s = 0.0f;
  double view_proj_d[16]{};
  double eye_d[3]{};
  float near_plane = 0.25f;
  float far_plane = 20000.0f;
  float fov_y = 1.0472f;
  float proj00 = 1.0f;
  float proj11 = -1.0f;
  float time_of_day_sec = 45000.0f;
  float real_time_sec = 0.0f;
  float dt_sec = 1.0f / 60.0f;
  float tunnel_blend = 0.0f;
  float screen_fade_rgba[4]{};
  bool rearview_mirror_enabled = false;
  float mirror_vp[16]{};
  float mirror_eye[3]{};
  uint32_t car_count = 0;
  ShiftCarState cars[kMaxCars]{};
  LiveryMirrorEntry liveries[kMaxCars]{};
  DamageMirrorState car_damages[kMaxCars]{};
  DamageMirrorState player_damage{};
  uint32_t checkpoint_count = 0;
  ShiftCheckpointState checkpoints[kMaxCheckpoints]{};
  uint32_t driving_line_count = 0;
  ShiftDrivingLineVertex driving_line[kMaxDrivingLine]{};
  uint32_t animated_object_count = 0;
  ShiftAnimatedObjectState animated_objects[kMaxAnimatedObjects]{};
  ShiftDrivingHudState hud{};
  ShiftMinimapBlip hud_blips[kMaxBlips]{};
  ShiftHudLeaderboardRow hud_leaderboard[kMaxCars]{};
  uint32_t hud_gps_route_count = 0;
  ShiftHudRoutePoint hud_gps_route[kMaxGpsRoute]{};
  uint32_t hud_barn_find_zone_count = 0;
  ShiftMinimapBarnFindZone hud_barn_find_zones[kMaxBarnFindZones]{};
  uint32_t smashable_body_count = 0;
  bool guest_smashables_authoritative = false;
  ShiftSmashableBodyState smashable_bodies[kMaxSmashables]{};
  uint32_t hidden_world_object_count = 0;
  ShiftHiddenWorldObject hidden_world_objects[kMaxHiddenWorldObjects]{};
  uint32_t crowd_spectator_count = 0;
  uint64_t crowd_layout_hash = 0;
  ShiftCrowdSpectatorState crowd_spectators[kMaxCrowdSpectators]{};
  uint32_t skid_quad_count = 0;
  uint64_t skid_layout_hash = 0;
  ShiftSkidQuadState skid_quads[kMaxSkidQuads]{};
  uint32_t particle_emitter_count = 0;
  uint32_t particle_count = 0;
  uint64_t particle_layout_hash = 0;
  ShiftParticleEmitterState particle_emitters[kMaxParticleEmitters]{};
  ShiftParticleState particles[kMaxParticles]{};

  void ResetHeader(uint64_t new_seq) {
    seq = new_seq;
    frame_flags = 0;
    valid_3d = false;
    skinned_cutscene_active = false;
    is_showroom = false;
    host_ui_open = false;
    suppress_motion_blur = false;
    load_game_ready = false;
    pure_driving_stage4 = false;
    game_mode = 0;
    track_id = 317;
    camera_mode = 0;
    is_paused = false;
    is_rewinding = false;
    race_started = false;
    race_time_s = 0.0f;
    std::memset(view_proj_d, 0, sizeof(view_proj_d));
    std::memset(eye_d, 0, sizeof(eye_d));
    near_plane = 0.25f;
    far_plane = 20000.0f;
    fov_y = 1.0472f;
    proj00 = 1.0f;
    proj11 = -1.0f;
    time_of_day_sec = 45000.0f;
    real_time_sec = 0.0f;
    dt_sec = 1.0f / 60.0f;
    tunnel_blend = 0.0f;
    std::memset(screen_fade_rgba, 0, sizeof(screen_fade_rgba));
    rearview_mirror_enabled = false;
    std::memset(mirror_vp, 0, sizeof(mirror_vp));
    std::memset(mirror_eye, 0, sizeof(mirror_eye));
    car_count = 0;
    player_damage = {};
    checkpoint_count = 0;
    driving_line_count = 0;
    animated_object_count = 0;
    hud = {};
    hud_gps_route_count = 0;
    hud_barn_find_zone_count = 0;
    smashable_body_count = 0;
    guest_smashables_authoritative = false;
    hidden_world_object_count = 0;
    crowd_spectator_count = 0;
    crowd_layout_hash = 0;
    skid_quad_count = 0;
    skid_layout_hash = 0;
    particle_emitter_count = 0;
    particle_count = 0;
    particle_layout_hash = 0;
  }

  void CopyFrom(const SceneSnapshot& src) {
    seq = src.seq;
    frame_flags = src.frame_flags;
    valid_3d = src.valid_3d;
    skinned_cutscene_active = src.skinned_cutscene_active;
    is_showroom = src.is_showroom;
    host_ui_open = src.host_ui_open;
    suppress_motion_blur = src.suppress_motion_blur;
    load_game_ready = src.load_game_ready;
    pure_driving_stage4 = src.pure_driving_stage4;
    game_mode = src.game_mode;
    track_id = src.track_id;
    camera_mode = src.camera_mode;
    is_paused = src.is_paused;
    is_rewinding = src.is_rewinding;
    race_started = src.race_started;
    race_time_s = src.race_time_s;
    std::memcpy(view_proj_d, src.view_proj_d, sizeof(view_proj_d));
    std::memcpy(eye_d, src.eye_d, sizeof(eye_d));
    near_plane = src.near_plane;
    far_plane = src.far_plane;
    fov_y = src.fov_y;
    proj00 = src.proj00;
    proj11 = src.proj11;
    time_of_day_sec = src.time_of_day_sec;
    real_time_sec = src.real_time_sec;
    dt_sec = src.dt_sec;
    tunnel_blend = src.tunnel_blend;
    std::memcpy(screen_fade_rgba, src.screen_fade_rgba, sizeof(screen_fade_rgba));
    rearview_mirror_enabled = src.rearview_mirror_enabled;
    std::memcpy(mirror_vp, src.mirror_vp, sizeof(mirror_vp));
    std::memcpy(mirror_eye, src.mirror_eye, sizeof(mirror_eye));
    car_count = std::min(src.car_count, kMaxCars);
    if (car_count > 0u) {
      std::memcpy(cars, src.cars, car_count * sizeof(ShiftCarState));
      std::memcpy(liveries, src.liveries, car_count * sizeof(LiveryMirrorEntry));
      std::memcpy(car_damages, src.car_damages, car_count * sizeof(DamageMirrorState));
    }
    player_damage = src.player_damage;
    checkpoint_count = std::min(src.checkpoint_count, kMaxCheckpoints);
    if (checkpoint_count > 0u) {
      std::memcpy(checkpoints, src.checkpoints, checkpoint_count * sizeof(ShiftCheckpointState));
    }
    driving_line_count = std::min(src.driving_line_count, kMaxDrivingLine);
    if (driving_line_count > 0u) {
      std::memcpy(driving_line, src.driving_line, driving_line_count * sizeof(ShiftDrivingLineVertex));
    }
    animated_object_count = std::min(src.animated_object_count, kMaxAnimatedObjects);
    if (animated_object_count > 0u) {
      std::memcpy(animated_objects, src.animated_objects,
                  animated_object_count * sizeof(ShiftAnimatedObjectState));
    }
    hud = src.hud;
    const uint32_t blips = std::min(src.hud.blip_count, kMaxBlips);
    if (blips > 0u) {
      std::memcpy(hud_blips, src.hud_blips, blips * sizeof(ShiftMinimapBlip));
    }
    const uint32_t lb = std::min(src.hud.leaderboard_count, kMaxCars);
    if (lb > 0u) {
      std::memcpy(hud_leaderboard, src.hud_leaderboard, lb * sizeof(ShiftHudLeaderboardRow));
    }
    hud_gps_route_count = std::min(src.hud_gps_route_count, kMaxGpsRoute);
    if (hud_gps_route_count > 0u) {
      std::memcpy(hud_gps_route, src.hud_gps_route, hud_gps_route_count * sizeof(ShiftHudRoutePoint));
    }
    hud_barn_find_zone_count = std::min(src.hud_barn_find_zone_count, kMaxBarnFindZones);
    if (hud_barn_find_zone_count > 0u) {
      std::memcpy(hud_barn_find_zones, src.hud_barn_find_zones,
                  hud_barn_find_zone_count * sizeof(ShiftMinimapBarnFindZone));
    }
    guest_smashables_authoritative = src.guest_smashables_authoritative;
    smashable_body_count = std::min(src.smashable_body_count, kMaxSmashables);
    if (smashable_body_count > 0u) {
      std::memcpy(smashable_bodies, src.smashable_bodies,
                  smashable_body_count * sizeof(ShiftSmashableBodyState));
    }
    hidden_world_object_count = std::min(src.hidden_world_object_count, kMaxHiddenWorldObjects);
    if (hidden_world_object_count > 0u) {
      std::memcpy(hidden_world_objects, src.hidden_world_objects,
                  hidden_world_object_count * sizeof(ShiftHiddenWorldObject));
    }
    crowd_spectator_count = std::min(src.crowd_spectator_count, kMaxCrowdSpectators);
    crowd_layout_hash = src.crowd_layout_hash;
    if (crowd_spectator_count > 0u) {
      std::memcpy(crowd_spectators, src.crowd_spectators,
                  crowd_spectator_count * sizeof(ShiftCrowdSpectatorState));
    }
    skid_quad_count = std::min(src.skid_quad_count, kMaxSkidQuads);
    skid_layout_hash = src.skid_layout_hash;
    if (skid_quad_count > 0u) {
      std::memcpy(skid_quads, src.skid_quads, skid_quad_count * sizeof(ShiftSkidQuadState));
    }
    particle_emitter_count = std::min(src.particle_emitter_count, kMaxParticleEmitters);
    particle_count = std::min(src.particle_count, kMaxParticles);
    particle_layout_hash = src.particle_layout_hash;
    if (particle_emitter_count > 0u) {
      std::memcpy(particle_emitters, src.particle_emitters,
                  particle_emitter_count * sizeof(ShiftParticleEmitterState));
    }
    if (particle_count > 0u) {
      std::memcpy(particles, src.particles, particle_count * sizeof(ShiftParticleState));
    }
  }
};

// Map FH1 Tracks.id to Shift Engine world manifest name.
// Tracks 302 (UIThumbnail) and 303 (UIThumBig) render car-card RTTs and must stay on Xenos.
const char* ResolveWorldName(uint32_t track_id, bool& out_is_showroom, bool& out_is_thumbnail) {
  out_is_showroom = false;
  out_is_thumbnail = false;
  switch (track_id) {
    case 300u:
      out_is_showroom = true;
      return "uiautoshow";
    case 301u:
      out_is_showroom = true;
      return "uipaintshop";
    case 302u:
    case 303u:
      out_is_thumbnail = true;
      return nullptr;
    case 304u:
      out_is_showroom = true;
      return "uiworkshop";
    case 1148u:
      return "ColoradoDirt";
    default:
      return "colorado";
  }
}

// Helpers to safely read big-endian guest memory on the render thread.
bool GuestReadable(rex::memory::Memory* mem, uint32_t addr, uint32_t size) {
  if (!mem || addr < 0x10000u || size == 0u || addr > UINT32_MAX - size) return false;
  auto* heap = mem->LookupHeap(addr);
  return heap &&
         heap->QueryRangeAccess(addr, addr + size - 1u) != rex::memory::PageAccess::kNoAccess;
}

uint32_t ReadBeU32(rex::memory::Memory* mem, uint32_t addr) {
  return rex::byte_swap(*mem->TranslateVirtual<uint32_t*>(addr));
}

uint16_t ReadBeU16(rex::memory::Memory* mem, uint32_t addr) {
  uint16_t raw = 0u;
  std::memcpy(&raw, mem->TranslateVirtual<const uint8_t*>(addr), sizeof(raw));
  return rex::byte_swap(raw);
}

uint8_t ReadU8(rex::memory::Memory* mem, uint32_t addr) {
  return *mem->TranslateVirtual<uint8_t*>(addr);
}

float ReadBeF32(rex::memory::Memory* mem, uint32_t addr) {
  const uint32_t bits = ReadBeU32(mem, addr);
  float v = 0.0f;
  std::memcpy(&v, &bits, sizeof(v));
  return v;
}

double ReadBeF64(rex::memory::Memory* mem, uint32_t addr) {
  uint64_t raw = 0;
  std::memcpy(&raw, mem->TranslateVirtual<const uint8_t*>(addr), sizeof(raw));
  raw = rex::byte_swap(raw);
  double v = 0.0;
  std::memcpy(&v, &raw, sizeof(v));
  return v;
}

uint32_t ReadGuestPtr(rex::memory::Memory* mem, uint32_t field, uint32_t target_size) {
  if (!GuestReadable(mem, field, 4u)) return 0u;
  const uint32_t ptr = ReadBeU32(mem, field);
  if ((ptr & 3u) != 0u) return 0u;
  return (ptr && GuestReadable(mem, ptr, target_size)) ? ptr : 0u;
}

void ReadGuestMsvcString(rex::memory::Memory* mem, uint32_t addr, char* out, size_t out_size) {
  if (!out || out_size == 0) return;
  out[0] = '\0';
  if (!GuestReadable(mem, addr, 28u)) return;
  const uint32_t len = ReadBeU32(mem, addr + 16u);
  const uint32_t cap = ReadBeU32(mem, addr + 20u);
  if (len == 0u || len > 128u || cap < len || cap > 4096u) return;
  const uint32_t data_addr = (cap < 16u) ? addr : ReadBeU32(mem, addr);
  if (!GuestReadable(mem, data_addr, len)) return;
  const size_t n = std::min(size_t(len), out_size - 1u);
  const auto* src = mem->TranslateVirtual<const char*>(data_addr);
  for (size_t i = 0; i < n; ++i) {
    const unsigned char c = static_cast<unsigned char>(src[i]);
    if (c < 0x20u || c > 0x7Eu) {
      out[0] = '\0';
      return;
    }
    out[i] = static_cast<char>(c);
  }
  out[n] = '\0';
}

bool IContainsAscii(const char* haystack, const char* needle) {
  if (!haystack || !needle || !needle[0]) return false;
  for (const char* h = haystack; *h; ++h) {
    const char* a = h;
    const char* b = needle;
    while (*a && *b &&
           std::tolower(static_cast<unsigned char>(*a)) ==
               std::tolower(static_cast<unsigned char>(*b))) {
      ++a;
      ++b;
    }
    if (*b == '\0') return true;
  }
  return false;
}

bool ReadGuestUtf16ToAscii(rex::memory::Memory* mem, uint32_t waddr, char* out, size_t out_size) {
  if (!out || out_size < 2u || !waddr || (waddr & 1u) != 0u || !GuestReadable(mem, waddr, 4u)) return false;
  size_t n = 0u;
  const size_t max_chars = std::min<size_t>(out_size - 1u, 48u);
  size_t safe_chars = 0u;
  if (GuestReadable(mem, waddr, uint32_t(max_chars * 2u))) {
    safe_chars = max_chars;
  } else {
    const uint32_t page_rem = 4096u - (waddr & 4095u);
    const uint32_t fast_bytes = std::min<uint32_t>(uint32_t(max_chars * 2u), page_rem);
    if (fast_bytes >= 2u && GuestReadable(mem, waddr, fast_bytes)) {
      safe_chars = fast_bytes / 2u;
    }
  }
  const uint8_t* base_ptr = mem->TranslateVirtual<const uint8_t*>(waddr);
  for (size_t i = 0u; i < max_chars; ++i) {
    if (i >= safe_chars && !GuestReadable(mem, waddr + uint32_t(i * 2u), 2u)) break;
    uint16_t ch = 0u;
    std::memcpy(&ch, base_ptr + i * 2u, 2u);
    ch = rex::byte_swap(ch);
    if (ch == 0u) break;
    if (ch < 0x20u || ch > 0x024Fu) return false;
    out[n++] = (ch <= 0x7Eu) ? static_cast<char>(ch) : '?';
  }
  out[n] = '\0';
  return n >= 2u;
}

bool ReadGuestStringHandle(rex::memory::Memory* mem, uint32_t handle, char* out, size_t out_size) {
  if (!handle || !out || out_size < 2u || !GuestReadable(mem, handle, 16u)) return false;
  out[0] = '\0';
  // FH1 intrusive wide-string handle (sub_82CAC8D8 / sub_82CAC2C8):
  // +0 vtable, +4 UTF-16BE wchar_t* buffer, +8 capacity, +12 refcount.
  const uint32_t wptr = ReadGuestPtr(mem, handle + 4u, 4u);
  if (wptr && ReadGuestUtf16ToAscii(mem, wptr, out, out_size)) return true;
  for (uint32_t off : {8u, 12u}) {
    const uint32_t p = ReadGuestPtr(mem, handle + off, 4u);
    if (p && ReadGuestUtf16ToAscii(mem, p, out, out_size)) return true;
  }
  return false;
}

bool ReadGuestDriverName(rex::memory::Memory* mem, uint32_t rec_addr, uint32_t car_addr,
                         char* out, size_t out_size) {
  if (!out || out_size < 2u) return false;
  out[0] = '\0';
  // CRaceStatRecord + 40/+44 (copied via sub_82630200 from CCar + 12472/+12476)
  // store the intrusive UTF-16BE driver display-name handles.
  if (rec_addr) {
    for (uint32_t off : {40u, 44u}) {
      const uint32_t h = ReadGuestPtr(mem, rec_addr + off, 16u);
      if (h && ReadGuestStringHandle(mem, h, out, out_size)) return true;
    }
  }
  if (car_addr) {
    for (uint32_t off : {12472u, 12476u}) {
      const uint32_t h = ReadGuestPtr(mem, car_addr + off, 16u);
      if (h && ReadGuestStringHandle(mem, h, out, out_size)) return true;
    }
  }
  return false;
}

uint32_t ResolveGameComponent(rex::memory::Memory* mem, uint32_t idx_global_addr, size_t min_bytes) {
  const uint32_t holder = ReadGuestPtr(mem, FH1_ADDR(0x832DF024u), 8u);
  if (!holder) return 0u;
  const uint32_t handle = ReadGuestPtr(mem, holder + 4u, 80u);
  if (!handle) return 0u;
  const uint32_t comps = ReadGuestPtr(mem, handle + 76u, 4u);
  const uint32_t array = comps ? ReadGuestPtr(mem, comps, 4u) : 0u;
  if (!array || !GuestReadable(mem, idx_global_addr, 4u)) return 0u;
  const uint32_t idx = ReadBeU32(mem, idx_global_addr);
  if (idx > 4096u) return 0u;
  return ReadGuestPtr(mem, array + idx * 4u, min_bytes);
}

struct SatNavRouteCache {
  uint32_t seg_beg = 0u;
  uint32_t seg_end = 0u;
  uint32_t cur_head0 = 0u;
  uint32_t dest_arr = 0u;
  uint32_t dest_cnt = 0u;
  uint64_t last_seq = 0u;
  uint8_t has_gps_dest = 0u;
  double gps_dest_x = 0.0;
  double gps_dest_z = 0.0;
  uint32_t count = 0u;
  ShiftHudRoutePoint points[SceneSnapshot::kMaxGpsRoute]{};
};

void ReadSatNavRoute(rex::memory::Memory* mem, const double player_pos[3], uint64_t seq,
                     SatNavRouteCache& cache, SceneSnapshot& out) {
  out.hud_gps_route_count = 0u;
  out.hud.has_gps_dest = 0u;
  const uint32_t satnav = ResolveGameComponent(mem, FH1_ADDR(0x832FF054u), 608u);
  if (!satnav) {
    cache.count = 0u;
    return;
  }
  const uint32_t state = ReadBeU32(mem, satnav + 584u);
  if (state != 3u) {
    cache.count = 0u;
    return;
  }

  // Destination list: satnav+52 = RoadPoint*[], satnav+60 = count (sub_82999820).
  const uint32_t dest_arr = ReadGuestPtr(mem, satnav + 52u, 4u);
  const uint32_t dest_cnt = ReadBeU32(mem, satnav + 60u);
  // Segment linked-list vector at satnav+592..596, active cursor at satnav+588 (sub_82CD93A0).
  const uint32_t seg_beg = ReadBeU32(mem, satnav + 592u);
  const uint32_t seg_end = ReadBeU32(mem, satnav + 596u);
  if (seg_end <= seg_beg || ((seg_end - seg_beg) & 3u) != 0u || (seg_end - seg_beg) > 128u * 4u ||
      !GuestReadable(mem, seg_beg, seg_end - seg_beg)) {
    cache.count = 0u;
    return;
  }
  const uint32_t cur_head0 = ReadGuestPtr(mem, satnav + 588u, 24u);
  if (cache.count >= 2u && cache.seg_beg == seg_beg && cache.seg_end == seg_end &&
      cache.cur_head0 == cur_head0 && cache.dest_arr == dest_arr && cache.dest_cnt == dest_cnt &&
      (seq - cache.last_seq) < 30u) {
    out.hud.has_gps_dest = cache.has_gps_dest;
    out.hud.gps_dest_x = cache.gps_dest_x;
    out.hud.gps_dest_z = cache.gps_dest_z;
    std::memcpy(out.hud_gps_route, cache.points, cache.count * sizeof(ShiftHudRoutePoint));
    out.hud_gps_route[0] = {player_pos[0], player_pos[2]};
    out.hud_gps_route_count = cache.count;
    return;
  }
  if (dest_arr && dest_cnt > 0u && dest_cnt <= 64u) {
    const uint32_t dest_pt = ReadGuestPtr(mem, dest_arr + (dest_cnt - 1u) * 4u, 16u);
    if (dest_pt) {
      const float dx = ReadBeF32(mem, dest_pt + 4u);
      const float dz = ReadBeF32(mem, dest_pt + 12u);
      if (std::isfinite(dx) && std::isfinite(dz) && (std::fabs(dx) > 1e-2f || std::fabs(dz) > 1e-2f)) {
        out.hud.has_gps_dest = 1u;
        out.hud.gps_dest_x = double(dx);
        out.hud.gps_dest_z = double(dz);
      }
    }
  }
  const uint32_t seg_cnt = (seg_end - seg_beg) / 4u;
  uint32_t out_n = 0u;
  out.hud_gps_route[out_n++] = {player_pos[0], player_pos[2]};
  double last_x = player_pos[0], last_z = player_pos[2];
  uint32_t total_steps = 0u;
  for (uint32_t si = 0u; si < seg_cnt && out_n < SceneSnapshot::kMaxGpsRoute && total_steps < 2048u; ++si) {
    uint32_t node = (si == 0u && cur_head0) ? cur_head0 : ReadGuestPtr(mem, seg_beg + si * 4u, 24u);
    uint32_t guard = 0u;
    while (node && guard < 1024u && total_steps < 2048u && out_n < SceneSnapshot::kMaxGpsRoute) {
      ++guard;
      ++total_steps;
      const uint32_t road_pt = ReadGuestPtr(mem, node + 20u, 16u);
      if (road_pt) {
        const float px = ReadBeF32(mem, road_pt + 4u);
        const float pz = ReadBeF32(mem, road_pt + 12u);
        if (std::isfinite(px) && std::isfinite(pz)) {
          const double ddx = double(px) - last_x;
          const double ddz = double(pz) - last_z;
          if (ddx * ddx + ddz * ddz >= 16.0) {
            out.hud_gps_route[out_n++] = {double(px), double(pz)};
            last_x = double(px);
            last_z = double(pz);
          }
        }
      }
      const uint32_t next = ReadGuestPtr(mem, node + 4u, 24u);
      if (next == node) break;
      node = next;
    }
  }
  if (out.hud.has_gps_dest && out_n < SceneSnapshot::kMaxGpsRoute) {
    const double ddx = out.hud.gps_dest_x - last_x;
    const double ddz = out.hud.gps_dest_z - last_z;
    if (ddx * ddx + ddz * ddz >= 9.0) {
      out.hud_gps_route[out_n++] = {out.hud.gps_dest_x, out.hud.gps_dest_z};
    }
  }
  out.hud_gps_route_count = (out_n >= 2u) ? out_n : 0u;
  cache.seg_beg = seg_beg;
  cache.seg_end = seg_end;
  cache.cur_head0 = cur_head0;
  cache.dest_arr = dest_arr;
  cache.dest_cnt = dest_cnt;
  cache.last_seq = seq;
  cache.has_gps_dest = out.hud.has_gps_dest;
  cache.gps_dest_x = out.hud.gps_dest_x;
  cache.gps_dest_z = out.hud.gps_dest_z;
  cache.count = out.hud_gps_route_count;
  if (cache.count > 0u) {
    std::memcpy(cache.points, out.hud_gps_route, cache.count * sizeof(ShiftHudRoutePoint));
  }
}

struct CachedActivityRecord {
  uint32_t act = 0u;
  double x = 0.0;
  double y = 0.0;
  double z = 0.0;
  double trig_r2 = 576.0;
  uint8_t poi_icon_id = 7u;
  bool skip_prompt = false;
  bool skip_blip = false;
  char raw_name[64]{};
};

struct ActivityPromptCache {
  uint32_t mgr = 0u;
  uint32_t beg = 0u;
  uint32_t end = 0u;
  uint64_t list_seq = 0u;
  uint64_t query_seq = 0u;
  double query_x = 0.0;
  double query_z = 0.0;
  bool valid_query = false;
  bool has_prompt = false;
  char prompt_title[64]{};
  char prompt_action[32]{};
  float prompt_world_pos[3]{};
  uint32_t poi_blip_count = 0u;
  ShiftMinimapBlip poi_blips[SceneSnapshot::kMaxBlips]{};
  std::vector<CachedActivityRecord> records;
};

bool ProbeNearestActivityPrompt(rex::memory::Memory* mem, const double player_pos[3], uint64_t seq,
                                ActivityPromptCache& cache, ShiftDrivingHudState& hud,
                                ShiftMinimapBlip* out_blips, uint32_t& blip_count,
                                uint32_t max_blips, bool allow_prompt, uint32_t live_prompt_status) {
  const uint32_t mgr = ResolveGameComponent(mem, FH1_ADDR(0x832FEE8Cu), 16u);
  if (!mgr) {
    cache.valid_query = false;
    return false;
  }
  const uint32_t beg = ReadBeU32(mem, mgr + 4u);
  const uint32_t end = ReadBeU32(mem, mgr + 8u);
  if (end <= beg || ((end - beg) & 3u) != 0u || (end - beg) > 4096u * 4u ||
      !GuestReadable(mem, beg, end - beg)) {
    cache.valid_query = false;
    return false;
  }
  bool rebuilt = false;
  if (cache.mgr != mgr || cache.beg != beg || cache.end != end ||
      cache.records.empty() || (seq - cache.list_seq) >= 600u) {
    cache.records.clear();
    const uint32_t count = (end - beg) / 4u;
    cache.records.reserve(std::min(count, 256u));
    for (uint32_t i = 0u; i < count; ++i) {
      const uint32_t act = ReadGuestPtr(mem, beg + i * 4u, 244u);
      if (!act) continue;
      const uint8_t tflags = ReadU8(mem, act + 240u);
      if ((tflags & 0x20u) == 0u) continue;
      const float tx = ReadBeF32(mem, act + 112u);
      const float ty = ReadBeF32(mem, act + 116u);
      const float tz = ReadBeF32(mem, act + 120u);
      if (!std::isfinite(tx) || !std::isfinite(ty) || !std::isfinite(tz)) continue;
      if (std::fabs(tx) < 1e-2f && std::fabs(tz) < 1e-2f) continue;

      CachedActivityRecord rec{};
      rec.act = act;
      rec.x = double(tx);
      rec.y = double(ty);
      rec.z = double(tz);
      ReadGuestMsvcString(mem, act + 16u, rec.raw_name, sizeof(rec.raw_name));
      const char* nm = rec.raw_name;
      rec.skip_prompt = IContainsAscii(nm, "flyer") || IContainsAscii(nm, "speed") ||
                        IContainsAscii(nm, "zone") || IContainsAscii(nm, "camera") ||
                        IContainsAscii(nm, "barn") || IContainsAscii(nm, "gas") ||
                        IContainsAscii(nm, "prstunt");
      rec.skip_blip = (nm[0] == '\0') || IContainsAscii(nm, "prstunt");
      if (!rec.skip_blip) {
        if (IContainsAscii(nm, "garage") || IContainsAscii(nm, "workshop")) {
          rec.poi_icon_id = 2u;
        } else if (IContainsAscii(nm, "autoshow")) {
          rec.poi_icon_id = 3u;
        } else if (IContainsAscii(nm, "paint")) {
          rec.poi_icon_id = 4u;
        } else if (IContainsAscii(nm, "carclub") || IContainsAscii(nm, "club")) {
          rec.poi_icon_id = 5u;
        } else if (IContainsAscii(nm, "dlc") || IContainsAscii(nm, "market")) {
          rec.poi_icon_id = 6u;
        } else if (IContainsAscii(nm, "racecentral") || IContainsAscii(nm, "festival") ||
                   IContainsAscii(nm, "hub")) {
          rec.poi_icon_id = 0u;
        } else if (IContainsAscii(nm, "outpost") || IContainsAscii(nm, "gas")) {
          rec.poi_icon_id = 1u;
        } else if (IContainsAscii(nm, "street")) {
          rec.poi_icon_id = 8u;
        } else if (IContainsAscii(nm, "exhibition") || IContainsAscii(nm, "showcase") ||
                   IContainsAscii(nm, "plane") || IContainsAscii(nm, "chopper") ||
                   IContainsAscii(nm, "biplane") || IContainsAscii(nm, "balloon")) {
          rec.poi_icon_id = 9u;
        } else if (IContainsAscii(nm, "speed") && IContainsAscii(nm, "zone")) {
          rec.poi_icon_id = 11u;
        } else if (IContainsAscii(nm, "speed") || IContainsAscii(nm, "camera")) {
          rec.poi_icon_id = 10u;
        } else if (IContainsAscii(nm, "flyer")) {
          rec.poi_icon_id = 12u;
        } else if (IContainsAscii(nm, "barn")) {
          rec.poi_icon_id = 13u;
        } else {
          rec.poi_icon_id = 7u;
        }
      }
      const float raw_rad = ReadBeF32(mem, act + 144u);
      const double trig_r = (std::isfinite(raw_rad) && raw_rad >= 6.0f && raw_rad <= 60.0f)
                                ? std::clamp(double(raw_rad), 12.0, 45.0)
                                : 24.0;
      rec.trig_r2 = trig_r * trig_r;
      cache.records.push_back(rec);
    }
    cache.mgr = mgr;
    cache.beg = beg;
    cache.end = end;
    cache.list_seq = seq;
    rebuilt = true;
  }

  const double move_dx = player_pos[0] - cache.query_x;
  const double move_dz = player_pos[2] - cache.query_z;
  const bool need_refresh = rebuilt || !cache.valid_query || (seq - cache.query_seq) >= 8u ||
                            (move_dx * move_dx + move_dz * move_dz) >= 4.0;
  // Always check live CTriggerZone->hud_status (act+180) on nearby activities so enabled
  // prompts (e.g. Dak's Garage / unlocked events) appear on Frame 0 while locked/disabled
  // events (tflags bit 0 == 0 or hud_status == nullptr) never show a bogus prompt.
  const CachedActivityRecord* live_prompt_rec = nullptr;
  uint32_t live_prompt_st = 0u;
  if (allow_prompt) {
    double best_d2 = 1e18;
    for (const CachedActivityRecord& rec : cache.records) {
      if (rec.skip_prompt) continue;
      const double dx = rec.x - player_pos[0];
      const double dz = rec.z - player_pos[2];
      const double d2 = dx * dx + dz * dz;
      if (d2 > rec.trig_r2 * 4.0 || d2 >= best_d2 || std::fabs(rec.y - player_pos[1]) > 20.0) continue;
      if (!GuestReadable(mem, rec.act, 244u)) continue;
      const uint8_t live_tf = ReadU8(mem, rec.act + 240u);
      if ((live_tf & 0x01u) == 0u) continue;  // locked / disabled trigger zone
      const uint32_t st = ReadGuestPtr(mem, rec.act + 180u, 36u);
      if (!st || ReadBeU32(mem, st) != 0x8201E728u) continue;
      if (ReadU8(mem, st + 12u) != 0u || ReadU8(mem, st + 32u) != 0u) continue;
      best_d2 = d2;
      live_prompt_rec = &rec;
      live_prompt_st = st;
    }
  }
  if (need_refresh) {
    cache.poi_blip_count = 0u;
    for (const CachedActivityRecord& rec : cache.records) {
      const double dx = rec.x - player_pos[0];
      const double dz = rec.z - player_pos[2];
      const double d2 = dx * dx + dz * dz;
      if (!rec.skip_blip && d2 <= 1000.0 * 1000.0 && cache.poi_blip_count < SceneSnapshot::kMaxBlips) {
        ShiftMinimapBlip& pb = cache.poi_blips[cache.poi_blip_count++];
        pb = {};
        pb.world_x = rec.x;
        pb.world_z = rec.z;
        pb.world_y = float(rec.y);
        pb.kind = 3u;
        pb.color_rgba = 0xFFFFFFFFu;
        pb.poi_icon_id = rec.poi_icon_id;
      }
    }
    cache.query_seq = seq;
    cache.query_x = player_pos[0];
    cache.query_z = player_pos[2];
    cache.valid_query = true;
  }
  cache.has_prompt = false;
  if (live_prompt_rec && live_prompt_st) {
    char loc_title[64]{};
    char loc_sub[64]{};
    char loc_act[32]{};
    const uint32_t th = ReadGuestPtr(mem, live_prompt_st + 16u, 16u);
    const uint32_t sh = ReadGuestPtr(mem, live_prompt_st + 20u, 16u);
    const uint32_t ah = ReadGuestPtr(mem, live_prompt_st + 24u, 16u);
    if (th) ReadGuestStringHandle(mem, th, loc_title, sizeof(loc_title));
    if (sh) ReadGuestStringHandle(mem, sh, loc_sub, sizeof(loc_sub));
    if (ah) ReadGuestStringHandle(mem, ah, loc_act, sizeof(loc_act));
    if (!loc_title[0]) {
      if (const uint32_t ath = ReadGuestPtr(mem, live_prompt_rec->act + 164u, 16u)) {
        ReadGuestStringHandle(mem, ath, loc_title, sizeof(loc_title));
      }
    }
    if (!loc_sub[0]) {
      if (const uint32_t ash = ReadGuestPtr(mem, live_prompt_rec->act + 168u, 16u)) {
        ReadGuestStringHandle(mem, ash, loc_sub, sizeof(loc_sub));
      }
    }
    if (loc_title[0] || loc_sub[0] || live_prompt_rec->raw_name[0]) {
      char best_name[64]{};
      char best_action[32]{};
      if (loc_title[0] && loc_sub[0] && std::strcmp(loc_title, loc_sub) != 0) {
        std::snprintf(best_name, sizeof(best_name), "%s|%s", loc_title, loc_sub);
        std::snprintf(best_action, sizeof(best_action), "%s", loc_act[0] ? loc_act : "SIGN ME UP!");
      } else {
        std::snprintf(best_name, sizeof(best_name), "%s",
                      loc_title[0] ? loc_title : (loc_sub[0] ? loc_sub : live_prompt_rec->raw_name));
        std::snprintf(best_action, sizeof(best_action), "%s", loc_act[0] ? loc_act : "ENTER NOW");
      }
      size_t len = 0u;
      bool has_pipe = false;
      for (; best_name[len] && len < sizeof(best_name) - 1u; ++len) {
        if (best_name[len] == '_') best_name[len] = ' ';
        else best_name[len] = char(std::toupper(static_cast<unsigned char>(best_name[len])));
        if (best_name[len] == '|') has_pipe = true;
      }
      for (char* p = best_action; *p; ++p) {
        *p = char(std::toupper(static_cast<unsigned char>(*p)));
      }
      const char* final_title = best_name;
      if (!has_pipe) {
        if (std::strstr(best_name, "AUTOSHOW")) final_title = "AUTOSHOW";
        else if (std::strstr(best_name, "PAINTSHOP")) final_title = "HORIZON PAINTSHOP";
        else if (std::strstr(best_name, "GARAGE") || std::strstr(best_name, "WORKSHOP"))
          final_title = "DAK'S GARAGE";
        else if (std::strstr(best_name, "FESTIVAL") && len < 22u) final_title = "HORIZON FESTIVAL";
        else if (std::strstr(best_name, "OUTPOST") && len < 22u) final_title = "HORIZON OUTPOST";
      }
      std::snprintf(cache.prompt_title, sizeof(cache.prompt_title), "%s", final_title);
      std::snprintf(cache.prompt_action, sizeof(cache.prompt_action), "%s",
                    best_action[0] ? best_action : "ENTER NOW");
      cache.prompt_world_pos[0] = float(live_prompt_rec->x);
      cache.prompt_world_pos[1] = float(live_prompt_rec->y + 2.5);
      cache.prompt_world_pos[2] = float(live_prompt_rec->z);
      cache.has_prompt = true;
    }
  }

  if (out_blips && blip_count < max_blips && cache.poi_blip_count > 0u) {
    const uint32_t to_copy = std::min(cache.poi_blip_count, max_blips - blip_count);
    std::memcpy(out_blips + blip_count, cache.poi_blips, to_copy * sizeof(ShiftMinimapBlip));
    blip_count += to_copy;
  }
  if (!allow_prompt) {
    if (live_prompt_status != 0u && !hud.prompt_has_world_pos) {
      for (const CachedActivityRecord& rec : cache.records) {
        if (GuestReadable(mem, rec.act + 180u, 4u) &&
            ReadBeU32(mem, rec.act + 180u) == live_prompt_status) {
          hud.prompt_world_pos[0] = float(rec.x);
          hud.prompt_world_pos[1] = float(rec.y + 2.5);
          hud.prompt_world_pos[2] = float(rec.z);
          hud.prompt_has_world_pos = 1u;
          break;
        }
      }
    }
    return false;
  }
  if (!cache.has_prompt) return false;
  std::snprintf(hud.prompt_title, sizeof(hud.prompt_title), "%s", cache.prompt_title);
  std::snprintf(hud.prompt_action, sizeof(hud.prompt_action), "%s", cache.prompt_action);
  hud.prompt_world_pos[0] = cache.prompt_world_pos[0];
  hud.prompt_world_pos[1] = cache.prompt_world_pos[1];
  hud.prompt_world_pos[2] = cache.prompt_world_pos[2];
  hud.prompt_has_world_pos = 1u;
  return true;
}

uint32_t WristbandColorRgba(int32_t wb) {
  // Retail FH1 wristband ring colors (ABGR packed for ui::rgba(r,g,b,a)).
  switch (wb) {
    case 0: return 0xFC00D4FFu;  // Yellow
    case 1: return 0xFC28DE66u;  // Green
    case 2: return 0xFCFFA424u;  // Blue
    case 3: return 0xFC6400F9u;  // Pink
    case 4: return 0xFC1080FFu;  // Orange
    case 5: return 0xFCFF48A8u;  // Purple
    case 6: return 0xFC38C8FFu;  // Gold
    default: return 0xFC28DE66u;
  }
}

bool MapActivityTagToPoi(const char* tag, uint8_t& out_icon, uint8_t& out_completed) {
  out_completed = 0u;
  if (!tag || !tag[0]) return false;
  if (IContainsAscii(tag, "racecentral")) { out_icon = 0u; return true; }
  if (IContainsAscii(tag, "gas_station") || IContainsAscii(tag, "outpost")) { out_icon = 1u; return true; }
  if (IContainsAscii(tag, "workshop")) { out_icon = 2u; return true; }
  if (IContainsAscii(tag, "autoshow")) { out_icon = 3u; return true; }
  if (IContainsAscii(tag, "paintshop")) { out_icon = 4u; return true; }
  if (IContainsAscii(tag, "carclub")) { out_icon = 5u; return true; }
  if (IContainsAscii(tag, "dlccenter")) { out_icon = 6u; return true; }
  if (IContainsAscii(tag, "streetrace")) { out_icon = 8u; return true; }
  if (IContainsAscii(tag, "exhibition")) { out_icon = 9u; return true; }
  if (IContainsAscii(tag, "average_speed")) {
    out_icon = 11u;
    out_completed = IContainsAscii(tag, "completed") ? 1u : 0u;
    return true;
  }
  if (IContainsAscii(tag, "speed_camera")) {
    out_icon = 10u;
    out_completed = IContainsAscii(tag, "completed") ? 1u : 0u;
    return true;
  }
  if (IContainsAscii(tag, "flyer")) {
    out_icon = 12u;
    out_completed = IContainsAscii(tag, "collected") ? 1u : 0u;
    return true;
  }
  if (IContainsAscii(tag, "barnfind")) {
    out_icon = 13u;
    out_completed = IContainsAscii(tag, "collected") ? 1u : 0u;
    return true;
  }
  if (IContainsAscii(tag, "nemesisrace")) { out_icon = 8u; return true; }
  if (IContainsAscii(tag, "race")) { out_icon = 7u; return true; }
  return false;
}

bool ProbeRetailMapEntitiesAndBarnFinds(rex::memory::Memory* mem, const double player_pos[3],
                                        ShiftMinimapBlip* out_blips, uint32_t& blip_count,
                                        uint32_t max_blips, ShiftMinimapBarnFindZone* out_zones,
                                        uint32_t& zone_count, uint32_t max_zones) {
  zone_count = 0u;
  const uint32_t bf_idx_addr = pinyon_shift::fh1::kTitleUpdateV4 ? 0x833EDBF8u : 0x832FF044u;
  if (bf_idx_addr && out_zones && max_zones > 0u) {
    const uint32_t bf_src = ResolveGameComponent(mem, bf_idx_addr, 0x340u);
    if (bf_src) {
      const int32_t cnt = std::clamp<int32_t>(int32_t(ReadBeU32(mem, bf_src + 824u)), 0, 10);
      for (int32_t i = 0; i < cnt && zone_count < max_zones; ++i) {
        const uint32_t ent = bf_src + 16u + uint32_t(i) * 80u;
        if (ReadU8(mem, ent + 64u) != 0u) continue;  // hidden != 0
        const float cx = ReadBeF32(mem, ent + 16u);
        const float cz = ReadBeF32(mem, ent + 24u);
        const float ayx = ReadBeF32(mem, ent + 32u);
        const float ayz = ReadBeF32(mem, ent + 40u);
        const float axx = ReadBeF32(mem, ent + 48u);
        const float axz = ReadBeF32(mem, ent + 56u);
        if (!std::isfinite(cx) || !std::isfinite(cz)) continue;
        const float rx = std::hypot(axx - cx, axz - cz);
        const float rz = std::hypot(ayx - cx, ayz - cz);
        if (!std::isfinite(rx) || !std::isfinite(rz) || rx < 20.0f || rx > 2000.0f) continue;
        ShiftMinimapBarnFindZone& z = out_zones[zone_count++];
        z.world_x = double(cx);
        z.world_z = double(cz);
        z.radius_x_m = rx;
        z.radius_z_m = (rz >= 20.0f && rz <= 2000.0f) ? rz : rx;
      }
    }
  }
  const uint32_t act_idx_addr = pinyon_shift::fh1::kTitleUpdateV4 ? 0x833EDC58u : 0x832FF0A4u;
  if (!act_idx_addr || !out_blips) return false;
  const uint32_t act_src = ResolveGameComponent(mem, act_idx_addr, 0xC020u);
  if (!act_src) return false;
  const int32_t cnt = std::clamp<int32_t>(int32_t(ReadBeU32(mem, act_src + 49176u)), 0, 512);
  if (cnt <= 0) return false;
  for (int32_t i = 0; i < cnt && blip_count < max_blips; ++i) {
    const uint32_t ent = act_src + 16u + uint32_t(i) * 96u;
    if (ReadU8(mem, ent + 52u) == 0u) continue;  // on_map == 0
    const float wx = ReadBeF32(mem, ent + 16u);
    const float wy = ReadBeF32(mem, ent + 20u);
    const float wz = ReadBeF32(mem, ent + 24u);
    if (!std::isfinite(wx) || !std::isfinite(wz)) continue;
    const double dx = double(wx) - player_pos[0];
    const double dz = double(wz) - player_pos[2];
    if (dx * dx + dz * dz > 1200.0 * 1200.0) continue;
    const uint32_t tag_ptr = ReadGuestPtr(mem, ent + 44u, 4u);
    if (!tag_ptr) continue;
    char tag[48]{};
    for (size_t k = 0u; k < sizeof(tag) - 1u; ++k) {
      const char ch = char(ReadU8(mem, tag_ptr + uint32_t(k)));
      if (ch == '\0') break;
      tag[k] = ch;
    }
    uint8_t icon_id = 7u, completed = 0u;
    if (!MapActivityTagToPoi(tag, icon_id, completed)) continue;
    uint8_t is_new = (ReadU8(mem, ent + 92u) != 0u) ? 1u : 0u;
    uint32_t col = 0xFFFFFFFFu;
    if (const uint32_t cs = ReadGuestPtr(mem, ent + 64u, 56u)) {
      if (ReadU8(mem, cs + 16u) != 0u) is_new = 1u;
      if (ReadBeU32(mem, cs + 20u) == 1u) completed = 1u;
      const int32_t wb = int32_t(ReadBeU32(mem, cs + 28u));
      if (wb >= 0 && wb <= 6) col = WristbandColorRgba(wb);
    }
    if (const uint32_t pr = ReadGuestPtr(mem, ent + 88u, 28u)) {
      if (ReadU8(mem, pr + 4u) != 0u) is_new = 1u;
      if (ReadU8(mem, pr + 24u) != 0u) completed = 1u;
    }
    ShiftMinimapBlip& pb = out_blips[blip_count++];
    pb = {};
    pb.world_x = double(wx);
    pb.world_z = double(wz);
    pb.world_y = std::isfinite(wy) ? wy : 0.0f;
    pb.kind = 3u;
    pb.poi_icon_id = icon_id;
    pb.is_new = is_new;
    pb.is_completed = completed;
    pb.color_rgba = col;
  }
  return true;
}

struct HudInterfaceProbeResult {
  bool component_valid = false;
  bool has_radio_status = false;
  bool has_feat_chain = false;
  bool has_activation_prompt = false;
  uint32_t activation_prompt_status = 0u;
  int32_t radio_station_id = -1;
  char radio_track[64]{};
  char radio_artist[64]{};
};

HudInterfaceProbeResult ProbeHudInterfaceStatuses(rex::memory::Memory* mem, ShiftDrivingHudState& hud) {
  HudInterfaceProbeResult res{};
  const uint32_t idx_addr = pinyon_shift::fh1::kTitleUpdateV4 ? 0x833EDA24u : 0x832FEE94u;
  if (!idx_addr) return res;
  const uint32_t comp = ResolveGameComponent(mem, idx_addr, 8u);
  if (!comp) return res;
  res.component_valid = true;
  const uint32_t beg = ReadBeU32(mem, comp + 0u);
  const uint32_t end = ReadBeU32(mem, comp + 4u);
  if (end <= beg || ((end - beg) & 3u) != 0u || (end - beg) > 256u || !GuestReadable(mem, beg, end - beg)) {
    return res;
  }
  const uint32_t vt_feat = pinyon_shift::fh1::kTitleUpdateV4 ? 0x8208B148u : 0x8207ACE8u;
  const uint32_t vt_chain = pinyon_shift::fh1::kTitleUpdateV4 ? 0x8208B168u : 0x8207AD08u;
  const uint32_t vt_radio = pinyon_shift::fh1::kTitleUpdateV4 ? 0x8201E7A8u : 0x82017AE0u;
  const uint32_t vt_prompt = 0x8201E728u;
  const uint32_t vt_count = pinyon_shift::fh1::kTitleUpdateV4 ? 0x82090C74u : 0x820805C4u;
  const uint32_t n = (end - beg) / 4u;
  float best_feat_age = 1e9f;
  for (uint32_t i = 0u; i < n; ++i) {
    const uint32_t st = ReadGuestPtr(mem, beg + i * 4u, 52u);
    if (!st) continue;
    const uint32_t vt = ReadBeU32(mem, st);
    if (vt == vt_chain) {
      const float mult = ReadBeF32(mem, st + 16u);
      const int32_t pts = int32_t(ReadBeU32(mem, st + 20u));
      if (pts > 0 && pts < 10000000) {
        hud.skill_active = 1u;
        hud.skill_points = pts;
        hud.skill_mult = (std::isfinite(mult) && mult >= 1.0f && mult <= 20.0f) ? mult : 1.0f;
        res.has_feat_chain = true;
      }
    } else if (vt == vt_feat) {
      const float age = ReadBeF32(mem, st + 40u);
      const int32_t pts = int32_t(ReadBeU32(mem, st + 24u));
      const int32_t fcat = int32_t(ReadBeU32(mem, st + 32u));
      const uint8_t ftid = ReadU8(mem, st + 36u);
      const int32_t fstate = int32_t(ReadBeU32(mem, st + 44u));
      if (fcat == 1 || ftid == 26u || ftid == 27u) continue;
      if (std::isfinite(age) && age >= 0.0f && age <= best_feat_age) {
        char nm[48]{};
        if (const uint32_t sh = ReadGuestPtr(mem, st + 16u, 16u)) {
          ReadGuestStringHandle(mem, sh, nm, sizeof(nm));
        }
        if (!nm[0] && ftid < 54u) {
          const uint32_t table_addr = pinyon_shift::fh1::kTitleUpdateV4 ? 0x82026FE8u : 0x8201FA48u;
          if (table_addr) {
            if (const uint32_t nptr = ReadGuestPtr(mem, table_addr + uint32_t(ftid) * 8u, 4u)) {
              for (size_t k = 0u; k < sizeof(nm) - 1u; ++k) {
                const char ch = char(ReadU8(mem, nptr + uint32_t(k)));
                if (ch == '\0') break;
                nm[k] = (ch == '_') ? ' ' : ch;
              }
            }
          }
        }
        if (!nm[0] || IContainsAscii(nm, "multiplier")) continue;
        if (pts <= 0 && age <= 0.0f) continue;
        best_feat_age = age;
        for (char* p = nm; *p; ++p) *p = char(std::toupper(static_cast<unsigned char>(*p)));
        std::snprintf(hud.skill_label, sizeof(hud.skill_label), "%s", nm);
        if (pts > 0 && pts < 1000000) {
          std::snprintf(hud.skill_label_2, sizeof(hud.skill_label_2), "%d", pts);
        }
        hud.skill_failed = (fstate == 3) ? 1u : 0u;
        hud.skill_banked = (ReadU8(mem, st + 48u) != 0u) ? 1u : 0u;
        res.has_feat_chain = true;
      }
    } else if (vt == vt_radio) {
      res.has_radio_status = true;
      res.radio_station_id = int32_t(ReadBeU32(mem, st + 24u));
      if (const uint32_t tsh = ReadGuestPtr(mem, st + 16u, 16u)) {
        ReadGuestStringHandle(mem, tsh, res.radio_track, sizeof(res.radio_track));
      }
      if (const uint32_t ash = ReadGuestPtr(mem, st + 20u, 16u)) {
        ReadGuestStringHandle(mem, ash, res.radio_artist, sizeof(res.radio_artist));
      }
    } else if (vt == vt_prompt) {
      // CHudStatusActivationPrompt (TU4 0x8201E728): +12 dismiss_requested, +16 title,
      // +20 subtitle, +24 call_to_action, +28 icon_type, +32 is_locked_prompt.
      if (ReadU8(mem, st + 12u) == 0u && ReadU8(mem, st + 32u) == 0u) {
        char loc_title[64]{};
        char loc_sub[64]{};
        char loc_act[32]{};
        if (const uint32_t th = ReadGuestPtr(mem, st + 16u, 16u)) {
          ReadGuestStringHandle(mem, th, loc_title, sizeof(loc_title));
        }
        if (const uint32_t sh = ReadGuestPtr(mem, st + 20u, 16u)) {
          ReadGuestStringHandle(mem, sh, loc_sub, sizeof(loc_sub));
        }
        if (const uint32_t ah = ReadGuestPtr(mem, st + 24u, 16u)) {
          ReadGuestStringHandle(mem, ah, loc_act, sizeof(loc_act));
        }
        if (loc_title[0] || loc_sub[0]) {
          char combined[64]{};
          if (loc_title[0] && loc_sub[0] && std::strcmp(loc_title, loc_sub) != 0) {
            std::snprintf(combined, sizeof(combined), "%s|%s", loc_title, loc_sub);
          } else {
            std::snprintf(combined, sizeof(combined), "%s", loc_title[0] ? loc_title : loc_sub);
          }
          for (char* p = combined; *p; ++p) {
            *p = (*p == '_') ? ' ' : char(std::toupper(static_cast<unsigned char>(*p)));
          }
          for (char* p = loc_act; *p; ++p) {
            *p = char(std::toupper(static_cast<unsigned char>(*p)));
          }
          std::snprintf(hud.prompt_title, sizeof(hud.prompt_title), "%s", combined);
          std::snprintf(hud.prompt_action, sizeof(hud.prompt_action), "%s",
                        loc_act[0] ? loc_act : "ENTER NOW");
          res.has_activation_prompt = true;
          res.activation_prompt_status = st;
        }
      }
    } else if (vt == vt_count) {
      const float elapsed = ReadBeF32(mem, st + 16u);
      if (std::isfinite(elapsed) && elapsed > 0.0f && elapsed < 5.0f) {
        if (elapsed <= 1.0f) hud.countdown_digit = 3u;
        else if (elapsed <= 2.0f) hud.countdown_digit = 2u;
        else if (elapsed <= 3.0f) hud.countdown_digit = 1u;
        else hud.countdown_digit = 4u;
      }
    }
  }
  return res;
}

void ReadCarPaint(rex::memory::Memory* mem, uint32_t car, ShiftCarState& cs) {
  // M0.1 confirmed chain (base & v4): car+12292 (CCarLiveryResource*) -> +148 (livery_data*)
  // -> +56 + 4*region (region 0 = body): +8 has_primary, +9 has_secondary, +12 primary ARGB,
  // +16 secondary ARGB, +36 finish (0=Normal, 1=Metallic, 2=Normal/Carbon, 3=Matte).
  const uint32_t livery_res = ReadGuestPtr(mem, car + 12292u, 168u);
  if (!livery_res) return;
  const uint32_t livery_data = ReadGuestPtr(mem, livery_res + 148u, 88u);
  if (!livery_data) return;
  const uint32_t body_region = ReadGuestPtr(mem, livery_data + 56u, 40u);
  if (!body_region) return;
  if (ReadU8(mem, body_region + 8u) != 0u) {
    const uint32_t argb = ReadBeU32(mem, body_region + 12u);
    cs.paint_rgb[0] = float((argb >> 16) & 0xFFu) / 255.0f;
    cs.paint_rgb[1] = float((argb >> 8) & 0xFFu) / 255.0f;
    cs.paint_rgb[2] = float(argb & 0xFFu) / 255.0f;
    cs.has_paint_override = 1u;
  }
  if (ReadU8(mem, body_region + 9u) != 0u) {
    const uint32_t sargb = ReadBeU32(mem, body_region + 16u);
    cs.stripe_rgb[0] = float((sargb >> 16) & 0xFFu) / 255.0f;
    cs.stripe_rgb[1] = float((sargb >> 8) & 0xFFu) / 255.0f;
    cs.stripe_rgb[2] = float(sargb & 0xFFu) / 255.0f;
    cs.has_stripe_override = 2u;
  }
  const uint32_t fin = ReadBeU32(mem, body_region + 36u);
  if (fin == 1u) {
    cs.paint_finish = 1u;  // Metallic
  } else if (fin == 3u) {
    cs.paint_finish = 2u;  // Matte
  } else {
    cs.paint_finish = 0u;  // Gloss / Normal
  }
}

uint32_t ResolveCarPresentation(rex::memory::Memory* mem, uint32_t car) {
  uint32_t iface = ReadGuestPtr(mem, car + 11668u, 16u);
  if (!iface) return 0u;
  constexpr uint32_t kDeferredVtable =
      pinyon_shift::fh1::kTitleUpdateV4 ? 0x8225461Cu : 0x82241404u;
  uint32_t vtbl = ReadBeU32(mem, iface);
  if (vtbl == kDeferredVtable) {
    iface = ReadGuestPtr(mem, iface + 4u, 5700u);
    if (!iface) return 0u;
    vtbl = ReadBeU32(mem, iface);
  }
  if (vtbl < 0x82000000u || vtbl >= 0x84000000u || (vtbl & 3u) != 0u) return 0u;
  return GuestReadable(mem, iface, 5700u) ? iface : 0u;
}

uint32_t ResolveCarModel(rex::memory::Memory* mem, uint32_t pres) {
  if (!pres) return 0u;
  constexpr uint32_t kModelOfs = pinyon_shift::fh1::kTitleUpdateV4 ? 5676u : 5648u;
  return ReadGuestPtr(mem, pres + kModelOfs, 33000u);
}

void ReadCarLiveryDescriptor(rex::memory::Memory* mem, uint32_t car_model, uint64_t stable_id,
                             LiveryMirrorEntry& out) {
  out = {};
  out.stable_id = stable_id;
  if (!car_model) return;
  if (ReadU8(mem, car_model + 985u) == 0u) return;
  uint32_t tex_res = ReadGuestPtr(mem, car_model + 928u + 8u, 176u);  // pristine LOD0
  if (!tex_res) tex_res = ReadGuestPtr(mem, car_model + 928u + 4u, 176u);
  if (!tex_res) return;
  const uint32_t ctex = ReadGuestPtr(mem, tex_res + 168u, 16u);
  if (!ctex) return;
  const uint32_t d3dtex = ReadGuestPtr(mem, ctex + 4u, 56u);
  if (!d3dtex) return;
  const uint32_t w0 = ReadBeU32(mem, d3dtex + 28u);
  const uint32_t w2 = ReadBeU32(mem, d3dtex + 36u);
  const uint32_t w3 = ReadBeU32(mem, d3dtex + 40u);
  const uint32_t base_addr = w2 & ~0xFFFu;
  const uint32_t fmt = w2 & 0x3Fu;
  const uint32_t w = (w3 & 0x1FFFu) + 1u;
  const uint32_t h = ((w3 >> 13) & 0x1FFFu) + 1u;
  if (!base_addr || w < 32u || h < 32u || w > 2048u || h > 2048u) return;
  out.has_baked = true;
  out.base_addr = base_addr;
  out.data_format = fmt;
  out.width = w;
  out.height = h;
  out.pitch_px = ((w0 >> 22) & 0x1FFu) * 32u;
  out.endian = (w2 >> 6) & 3u;
  out.tiled = (w0 >> 31) != 0u;
}

float ReadActiveAeroDeploy(rex::memory::Memory* mem, uint32_t car) {
  // Continuous animation controllers at car + 11676 (0x2D9C): +16..+20 vector of 44-byte controllers,
  // each controller +28..+32 vector of 84-byte sub-clips (+0 min, +4 max, +12 current_val).
  const uint32_t anim_base = car + 11676u;
  if (!GuestReadable(mem, anim_base + 16u, 8u)) return -1.0f;
  const uint32_t cbeg = ReadBeU32(mem, anim_base + 16u);
  const uint32_t cend = ReadBeU32(mem, anim_base + 20u);
  if (cend <= cbeg || ((cend - cbeg) % 44u) != 0u || (cend - cbeg) > 16u * 44u ||
      !GuestReadable(mem, cbeg, cend - cbeg)) {
    return -1.0f;
  }
  float max_deploy = 0.0f;
  bool any_clip = false;
  const uint32_t cnt = (cend - cbeg) / 44u;
  for (uint32_t i = 0u; i < cnt; ++i) {
    const uint32_t ctrl = cbeg + i * 44u;
    const uint32_t sbeg = ReadBeU32(mem, ctrl + 28u);
    const uint32_t send = ReadBeU32(mem, ctrl + 32u);
    if (send <= sbeg || ((send - sbeg) % 84u) != 0u || (send - sbeg) > 16u * 84u ||
        !GuestReadable(mem, sbeg, send - sbeg)) {
      continue;
    }
    const uint32_t sn = (send - sbeg) / 84u;
    for (uint32_t s = 0u; s < sn; ++s) {
      const uint32_t clip = sbeg + s * 84u;
      const float mn = ReadBeF32(mem, clip + 0u);
      const float mx = ReadBeF32(mem, clip + 4u);
      const float cur = ReadBeF32(mem, clip + 12u);
      if (std::isfinite(mn) && std::isfinite(mx) && std::isfinite(cur) && (mx - mn) > 1e-3f) {
        any_clip = true;
        max_deploy = std::max(max_deploy, std::clamp((cur - mn) / (mx - mn), 0.0f, 1.0f));
      }
    }
  }
  return any_clip ? max_deploy : -1.0f;
}

void ReadPlayerDamageState(rex::memory::Memory* mem, uint32_t pres, uint32_t car_model, uint32_t car,
                           uint64_t stable_id, DamageMirrorState& out) {
  out = {};
  out.stable_id = stable_id;
  if (!car_model) return;
  // Retail body dirt scalar at car_model + 988 (clamped render dirt) with car + 15272 fallback.
  float dirt = ReadBeF32(mem, car_model + 988u);
  if (!std::isfinite(dirt) || dirt < 0.0f || dirt > 4.0f) {
    dirt = (car && GuestReadable(mem, car + 15272u, 4u)) ? ReadBeF32(mem, car + 15272u) : 0.0f;
  }
  out.body_dirt = (std::isfinite(dirt) && dirt > 0.0f) ? std::clamp(dirt, 0.0f, 1.0f) : 0.0f;
  out.tyre_dirt = out.body_dirt;
  float max_dmg = 0.0f;
  uint32_t detached_mask = 0u;
  uint32_t glass_broken_mask = 0u;
  const uint32_t begin = ReadBeU32(mem, car_model + 32844u);
  const uint32_t end = ReadBeU32(mem, car_model + 32848u);
  if (end > begin && end - begin <= 8u * 256u && GuestReadable(mem, begin, end - begin)) {
    for (uint32_t p = begin, idx = 0u; p + 8u <= end && idx < 256u; p += 8u, ++idx) {
      const uint32_t part = ReadGuestPtr(mem, p, 268u);
      if (!part) continue;
      char pname_buf[64]{};
      ReadGuestMsvcString(mem, part, pname_buf, sizeof(pname_buf));
      std::string pname(pname_buf);
      for (char& ch : pname) ch = char(std::tolower(static_cast<unsigned char>(ch)));
      // Verified TU4 offsets: part + 28 = detached, part + 30 = glass_broken, part + 256 = raw part_dmg.
      const uint8_t det = ReadU8(mem, part + 28u);
      if (det != 0u) {
        if (pname.rfind("bumperf", 0) == 0) detached_mask |= (1u << 0);
        else if (pname.rfind("bumperr", 0) == 0) detached_mask |= (1u << 1);
        else if (pname.rfind("mirrorl", 0) == 0) detached_mask |= (1u << 2);
        else if (pname.rfind("mirrorr", 0) == 0) detached_mask |= (1u << 3);
        else if (pname.rfind("wing", 0) == 0 || pname.rfind("spoiler", 0) == 0) detached_mask |= (1u << 4);
        else if (pname.rfind("exhaustl", 0) == 0) detached_mask |= (1u << 6);
        else if (pname.rfind("exhaustr", 0) == 0) detached_mask |= (1u << 7);
        else if (pname.rfind("exhaust", 0) == 0) detached_mask |= (1u << 5);
      }
      const float raw_dmg = ReadBeF32(mem, part + 256u);
      const float clamped_raw = (std::isfinite(raw_dmg) && raw_dmg >= 0.0f && raw_dmg <= 100.0f) ? raw_dmg : 0.0f;
      if (clamped_raw > 0.0f) max_dmg = std::max(max_dmg, std::min(clamped_raw, 1.0f));
      const bool is_glass =
          pname.rfind("glass", 0) == 0 || pname.rfind("lexan", 0) == 0 || pname.find("windsh") != std::string::npos;
      if (is_glass) {
        // Retail sub_82468648: glassdamageAmount = clamp(1 - exp(-part_dmg), 0, 1).
        const float gd = std::clamp(1.0f - std::exp(-clamped_raw), 0.0f, 1.0f);
        const uint8_t gb = ReadU8(mem, part + 30u);
        int pane = -1;
        if (pname == "glassf" || pname == "lexanf" || pname.find("windsh") != std::string::npos) pane = 0;
        else if (pname == "glassr" || pname == "lexanr") pane = 1;
        else if (pname.rfind("glassl", 0) == 0 || pname.rfind("lexanl", 0) == 0 || pname == "glassfl" ||
                 pname == "glassrl") pane = 2;
        else if (pname.rfind("glassr", 0) == 0 || pname.rfind("lexanr", 0) == 0 || pname == "glassfr" ||
                 pname == "glassrr") pane = 3;
        else if (pname.rfind("glasst", 0) == 0 || pname.rfind("lexant", 0) == 0) pane = 4;
        if (pane >= 0 && pane < 5) {
          out.glass_damage[pane] = std::max(out.glass_damage[pane], gd);
          if (gb != 0u && pane > 0) glass_broken_mask |= (1u << uint32_t(pane));
        }
      }
    }
  }
  // Retail TU4 10x10x10 visual damage voxel grid ([pres + 5228], 32,000 B) + car-space AABB (car_model + 32672/32688).
  if (pres && GuestReadable(mem, car_model + 32672u, 32u)) {
    const uint32_t vox = ReadGuestPtr(mem, pres + 5228u, 32000u);
    const float bmin[3] = {ReadBeF32(mem, car_model + 32672u), ReadBeF32(mem, car_model + 32676u),
                           ReadBeF32(mem, car_model + 32680u)};
    const float bmax[3] = {ReadBeF32(mem, car_model + 32688u), ReadBeF32(mem, car_model + 32692u),
                           ReadBeF32(mem, car_model + 32696u)};
    const bool valid_aabb = std::isfinite(bmin[0]) && std::isfinite(bmax[0]) &&
                            (bmax[0] - bmin[0]) > 0.2f && (bmax[0] - bmin[0]) < 12.0f &&
                            (bmax[1] - bmin[1]) > 0.2f && (bmax[1] - bmin[1]) < 12.0f &&
                            (bmax[2] - bmin[2]) > 0.2f && (bmax[2] - bmin[2]) < 16.0f;
    if (vox && valid_aabb) {
      const uint32_t* raw_words = reinterpret_cast<const uint32_t*>(mem->TranslateVirtual(vox));
      if (raw_words) {
        uint64_t h = 14695981039346656037ull;
        bool any_nz = false;
        for (size_t i = 0; i < 8000u; ++i) {
          const uint32_t w = raw_words[i];
          if ((w & 0xFFFF7FFFu) != 0u) any_nz = true;  // big-endian non-zero float check
          h ^= uint64_t(w);
          h *= 1099511628211ull;
        }
        out.voxel_guest_addr = vox;
        out.voxel_hash = h ? h : 1ull;
        for (int k = 0; k < 3; ++k) {
          out.bbox_min[k] = bmin[k];
          out.bbox_max[k] = bmax[k];
        }
        out.has_voxel_grid = true;
        if (any_nz && max_dmg < 0.05f) max_dmg = 0.05f;
      }
    }
  }
  out.overall_damage = max_dmg;
  out.detached_mask = detached_mask;
  out.glass_broken_mask = glass_broken_mask;
  out.valid = true;
}

// Xbox 360 2D tile address (32x32 macro-tile, 8x8 micro-tile) for BC/RGBA blocks.
uint32_t XenosTile2D(uint32_t x, uint32_t y, uint32_t pitch_blocks, uint32_t log2_bpb) {
  const uint32_t macro = ((x >> 5) + (y >> 5) * ((pitch_blocks + 31u) >> 5)) << (log2_bpb + 7u);
  const uint32_t micro = (((x & 7u) + ((y & 6u) << 2)) << log2_bpb);
  const uint32_t offset = macro + ((micro & ~15u) << 1) + (micro & 15u) + ((y & 8u) << (3u + log2_bpb));
  return (((offset & ~511u) << 3) + ((offset & 448u) << 2) + (offset & 63u) +
          ((y & 16u) << 7) + (((((y & 8u) >> 2) + (x >> 3)) & 3u) << 6) + ((y & 1u) << 4u)) >>
         log2_bpb;
}

// Fast zero-decode Xenos untile + endian swap directly into Vulkan BC1/BC3/RGBA8 payload.
bool ExtractGuestLiveryBlocks(rex::memory::Memory* mem, const LiveryMirrorEntry& desc,
                              std::vector<uint8_t>& out, uint32_t& out_format) {
  if (!mem || !desc.has_baked || desc.width == 0u || desc.height == 0u) return false;
  if (desc.data_format == 0x12u || desc.data_format == 0x14u) {
    const bool is_dxt5 = (desc.data_format == 0x14u);
    const uint32_t bw = (desc.width + 3u) / 4u;
    const uint32_t bh = (desc.height + 3u) / 4u;
    const uint32_t pitch_hint_b = (desc.pitch_px >= desc.width) ? ((desc.pitch_px + 3u) / 4u) : bw;
    const uint32_t pitch_b = desc.tiled ? ((pitch_hint_b + 31u) & ~31u) : pitch_hint_b;
    const uint32_t h_b = desc.tiled ? ((bh + 31u) & ~31u) : bh;
    const uint32_t bpb = is_dxt5 ? 16u : 8u;
    const uint32_t log2_bpb = is_dxt5 ? 4u : 3u;
    if (!GuestReadable(mem, desc.base_addr, pitch_b * h_b * bpb)) return false;
    const auto* src = mem->TranslateVirtual<const uint8_t*>(desc.base_addr);
    out.resize(size_t(bw) * size_t(bh) * bpb);
    const bool swap16 = (desc.endian == 1u || desc.endian == 0u);  // Xenos DXT stores 8-in-16 BE
    const bool swap32 = (desc.endian == 2u);
    for (uint32_t by = 0; by < bh; ++by) {
      for (uint32_t bx = 0; bx < bw; ++bx) {
        const uint32_t bi = desc.tiled ? XenosTile2D(bx, by, pitch_b, log2_bpb) : (by * pitch_b + bx);
        const uint8_t* s = src + size_t(bi) * bpb;
        uint8_t* d = out.data() + (size_t(by) * bw + bx) * bpb;
        if (swap32) {
          for (uint32_t k = 0; k < bpb; k += 4u) {
            d[k + 0] = s[k + 3];
            d[k + 1] = s[k + 2];
            d[k + 2] = s[k + 1];
            d[k + 3] = s[k + 0];
          }
        } else if (swap16) {
          for (uint32_t k = 0; k < bpb; k += 2u) {
            d[k + 0] = s[k + 1];
            d[k + 1] = s[k + 0];
          }
        } else {
          std::memcpy(d, s, bpb);
        }
      }
    }
    out_format = is_dxt5 ? SHIFT_LIVERY_FMT_BC3 : SHIFT_LIVERY_FMT_BC1;
    return true;
  }
  if (desc.data_format == 0x06u) {
    const uint32_t pitch_hint = (desc.pitch_px >= desc.width) ? desc.pitch_px : desc.width;
    const uint32_t pitch = desc.tiled ? ((pitch_hint + 31u) & ~31u) : pitch_hint;
    const uint32_t h_al = desc.tiled ? ((desc.height + 31u) & ~31u) : desc.height;
    if (!GuestReadable(mem, desc.base_addr, pitch * h_al * 4u)) return false;
    const auto* src = mem->TranslateVirtual<const uint32_t*>(desc.base_addr);
    out.resize(size_t(desc.width) * size_t(desc.height) * 4u);
    for (uint32_t y = 0; y < desc.height; ++y) {
      for (uint32_t x = 0; x < desc.width; ++x) {
        const uint32_t idx = desc.tiled ? XenosTile2D(x, y, pitch, 2u) : (y * pitch + x);
        const uint32_t px = rex::byte_swap(src[idx]);
        uint8_t* d = &out[(size_t(y) * desc.width + x) * 4u];
        d[0] = uint8_t((px >> 16) & 0xFFu);
        d[1] = uint8_t((px >> 8) & 0xFFu);
        d[2] = uint8_t(px & 0xFFu);
        d[3] = uint8_t((px >> 24) & 0xFFu);
      }
    }
    out_format = SHIFT_LIVERY_FMT_RGBA8;
    return true;
  }
  return false;
}

void DecodeRgb565(uint16_t c, uint8_t out[3]) {
  out[0] = uint8_t((((c >> 11) & 31u) * 255u + 15u) / 31u);
  out[1] = uint8_t((((c >> 5) & 63u) * 255u + 31u) / 63u);
  out[2] = uint8_t(((c & 31u) * 255u + 15u) / 31u);
}

bool DecodeGuestLiveryToRgba(rex::memory::Memory* mem, const LiveryMirrorEntry& desc,
                             std::vector<uint8_t>& rgba_out) {
  if (!mem || !desc.has_baked || desc.width == 0u || desc.height == 0u) return false;
  // Xbox 360 D3DFMT codes: 0x12=DXT1 (8 B/block), 0x14=DXT5 (16 B/block), 0x06=A8R8G8B8 (4 B/px).
  if (desc.data_format != 0x12u && desc.data_format != 0x14u && desc.data_format != 0x06u) {
    return false;
  }
  rgba_out.assign(size_t(desc.width) * size_t(desc.height) * 4u, 255u);
  if (desc.data_format == 0x06u) {
    const uint32_t pitch = desc.tiled ? ((desc.width + 31u) & ~31u) : desc.width;
    const uint32_t h_al = desc.tiled ? ((desc.height + 31u) & ~31u) : desc.height;
    if (!GuestReadable(mem, desc.base_addr, pitch * h_al * 4u)) return false;
    const auto* src = mem->TranslateVirtual<const uint32_t*>(desc.base_addr);
    for (uint32_t y = 0; y < desc.height; ++y) {
      for (uint32_t x = 0; x < desc.width; ++x) {
        const uint32_t idx = desc.tiled ? XenosTile2D(x, y, pitch, 2u) : (y * pitch + x);
        const uint32_t px = rex::byte_swap(src[idx]);
        uint8_t* d = &rgba_out[(size_t(y) * desc.width + x) * 4u];
        d[0] = uint8_t((px >> 16) & 0xFFu);
        d[1] = uint8_t((px >> 8) & 0xFFu);
        d[2] = uint8_t(px & 0xFFu);
        d[3] = uint8_t((px >> 24) & 0xFFu);
      }
    }
    return true;
  }
  const bool is_dxt5 = (desc.data_format == 0x14u);
  const uint32_t bw = (desc.width + 3u) / 4u;
  const uint32_t bh = (desc.height + 3u) / 4u;
  const uint32_t pitch_b = desc.tiled ? ((bw + 31u) & ~31u) : bw;
  const uint32_t h_b = desc.tiled ? ((bh + 31u) & ~31u) : bh;
  const uint32_t bpb = is_dxt5 ? 16u : 8u;
  const uint32_t log2_bpb = is_dxt5 ? 4u : 3u;
  if (!GuestReadable(mem, desc.base_addr, pitch_b * h_b * bpb)) return false;
  const auto* src = mem->TranslateVirtual<const uint8_t*>(desc.base_addr);
  for (uint32_t by = 0; by < bh; ++by) {
    for (uint32_t bx = 0; bx < bw; ++bx) {
      const uint32_t bi = desc.tiled ? XenosTile2D(bx, by, pitch_b, log2_bpb) : (by * pitch_b + bx);
      const uint8_t* blk = src + size_t(bi) * bpb;
      // Xbox 360 stores BC blocks 16-bit endian-swapped.
      auto rd16 = [](const uint8_t* p) -> uint16_t { return uint16_t((uint16_t(p[0]) << 8) | p[1]); };
      uint8_t alpha_lut[8]{255, 255, 255, 255, 255, 255, 255, 255};
      uint64_t alpha_bits = 0;
      const uint8_t* cblk = blk;
      if (is_dxt5) {
        const uint16_t a01 = rd16(blk);
        const uint8_t a0 = uint8_t(a01 & 0xFFu);
        const uint8_t a1 = uint8_t(a01 >> 8);
        alpha_lut[0] = a0;
        alpha_lut[1] = a1;
        if (a0 > a1) {
          for (int k = 1; k <= 6; ++k) alpha_lut[k + 1] = uint8_t(((7 - k) * a0 + k * a1) / 7);
        } else {
          for (int k = 1; k <= 4; ++k) alpha_lut[k + 1] = uint8_t(((5 - k) * a0 + k * a1) / 5);
          alpha_lut[6] = 0u;
          alpha_lut[7] = 255u;
        }
        alpha_bits = uint64_t(rd16(blk + 2)) | (uint64_t(rd16(blk + 4)) << 16) |
                     (uint64_t(rd16(blk + 6)) << 32);
        cblk = blk + 8;
      }
      const uint16_t c0 = rd16(cblk);
      const uint16_t c1 = rd16(cblk + 2);
      uint8_t pal[4][4]{};
      DecodeRgb565(c0, pal[0]);
      DecodeRgb565(c1, pal[1]);
      pal[0][3] = pal[1][3] = pal[2][3] = pal[3][3] = 255u;
      if (c0 > c1 || is_dxt5) {
        for (int ch = 0; ch < 3; ++ch) {
          pal[2][ch] = uint8_t((2u * pal[0][ch] + pal[1][ch]) / 3u);
          pal[3][ch] = uint8_t((pal[0][ch] + 2u * pal[1][ch]) / 3u);
        }
      } else {
        for (int ch = 0; ch < 3; ++ch) pal[2][ch] = uint8_t((pal[0][ch] + pal[1][ch]) / 2u);
        pal[3][3] = 0u;
      }
      const uint32_t cbits = uint32_t(rd16(cblk + 4)) | (uint32_t(rd16(cblk + 6)) << 16);
      for (uint32_t py = 0; py < 4u; ++py) {
        const uint32_t y = by * 4u + py;
        if (y >= desc.height) continue;
        for (uint32_t px = 0; px < 4u; ++px) {
          const uint32_t x = bx * 4u + px;
          if (x >= desc.width) continue;
          const uint32_t pidx = py * 4u + px;
          const uint32_t ci = (cbits >> (pidx * 2u)) & 3u;
          uint8_t* d = &rgba_out[(size_t(y) * desc.width + x) * 4u];
          d[0] = pal[ci][0];
          d[1] = pal[ci][1];
          d[2] = pal[ci][2];
          d[3] = is_dxt5 ? alpha_lut[(alpha_bits >> (pidx * 3u)) & 7u] : pal[ci][3];
        }
      }
    }
  }
  return true;
}

void BuildRearviewMirrorVp(const float rx[3], const float ry[3], const float rz[3],
                           const double car_pos[3], float out_vp[16], float out_eye[3]) {
  // Look backward along -rz from interior mirror height (car_pos is hub plane, +0.85 m = ~1.14 m above road).
  const double ex = car_pos[0] + ry[0] * 0.85 + rz[0] * 0.20;
  const double ey = car_pos[1] + ry[1] * 0.85 + rz[1] * 0.20;
  const double ez = car_pos[2] + ry[2] * 0.85 + rz[2] * 0.20;
  out_eye[0] = float(ex);
  out_eye[1] = float(ey);
  out_eye[2] = float(ez);
  // Right-handed rear-facing camera (det = +1 so world triangles are not backface-culled;
  // showroom_frag.glsl already mirrors horizontal U via 1.0 - u_loc).
  const double r[3] = {-rx[0], -rx[1], -rx[2]};
  const double u[3] = {ry[0], ry[1], ry[2]};
  const double f[3] = {-rz[0], -rz[1], -rz[2]};
  double view[16]{};
  view[0] = r[0]; view[4] = r[1]; view[8] = r[2];
  view[12] = -(r[0] * ex + r[1] * ey + r[2] * ez);
  view[1] = u[0]; view[5] = u[1]; view[9] = u[2];
  view[13] = -(u[0] * ex + u[1] * ey + u[2] * ez);
  view[2] = -f[0]; view[6] = -f[1]; view[10] = -f[2];
  view[14] = (f[0] * ex + f[1] * ey + f[2] * ez);
  view[15] = 1.0;
  const double fov = 55.0 * 3.14159265358979323846 / 180.0;
  const double fv = 1.0 / std::tan(fov * 0.5);
  const double aspect = 2.6;
  const double zn = 0.25, zf = 2500.0;
  double proj[16]{};
  proj[0] = fv / aspect;
  proj[5] = -fv;
  proj[10] = zn / (zf - zn);
  proj[11] = -1.0;
  proj[14] = (zf * zn) / (zf - zn);
  for (int c = 0; c < 4; ++c) {
    for (int row = 0; row < 4; ++row) {
      out_vp[c * 4 + row] = float(proj[0 * 4 + row] * view[c * 4 + 0] +
                                  proj[1 * 4 + row] * view[c * 4 + 1] +
                                  proj[2 * 4 + row] * view[c * 4 + 2] +
                                  proj[3 * 4 + row] * view[c * 4 + 3]);
    }
  }
}

bool ComputeCarCheckpointProgress(rex::memory::Memory* mem, uint32_t car_addr,
                                  const double car_pos[3], float& out_progress_01) {
  if (!car_addr) return false;
  const uint32_t tracker = ReadGuestPtr(mem, car_addr + 11744u, 112u);
  if (!tracker) return false;
  const uint32_t begin = ReadBeU32(mem, tracker + 20u);
  const uint32_t end = ReadBeU32(mem, tracker + 24u);
  if (end <= begin || (end - begin) % 96u != 0u) return false;
  const uint32_t total = (end - begin) / 96u;
  if (total == 0u || total > 256u || !GuestReadable(mem, begin, end - begin)) return false;
  const int32_t next_gate = int32_t(ReadBeU32(mem, tracker + 36u));
  if (next_gate < 0 || uint32_t(next_gate) >= total) return false;
  const uint32_t cp = begin + uint32_t(next_gate) * 96u;
  float next_p = ReadBeF32(mem, cp + 80u);
  if (!std::isfinite(next_p) || next_p < 0.0f || next_p > 1.05f) {
    next_p = float(next_gate + 1) / float(total);
  }
  float prev_p = 0.0f;
  double prev_x = car_pos[0], prev_z = car_pos[2];
  if (next_gate > 0) {
    const uint32_t pcp = begin + uint32_t(next_gate - 1) * 96u;
    const float pp = ReadBeF32(mem, pcp + 80u);
    prev_p = (std::isfinite(pp) && pp >= 0.0f && pp <= next_p) ? pp : (float(next_gate) / float(total));
    prev_x = double(ReadBeF32(mem, pcp + 0u));
    prev_z = double(ReadBeF32(mem, pcp + 8u));
  }
  const double nx = double(ReadBeF32(mem, cp + 0u));
  const double nz = double(ReadBeF32(mem, cp + 8u));
  float frac = 0.0f;
  if (std::isfinite(nx) && std::isfinite(nz)) {
    const double seg = std::max(1.0, std::hypot(nx - prev_x, nz - prev_z));
    const double rem = std::hypot(nx - car_pos[0], nz - car_pos[2]);
    frac = std::clamp(float(1.0 - rem / seg), 0.0f, 1.0f);
  }
  out_progress_01 = std::clamp(prev_p + (next_p - prev_p) * frac, 0.0f, 1.0f);
  return true;
}

void ReadPlayerCheckpoints(rex::memory::Memory* mem, uint32_t player_car, SceneSnapshot& out) {
  out.checkpoint_count = 0;
  const uint32_t tracker = ReadGuestPtr(mem, player_car + 11744u, 112u);
  if (!tracker) return;
  const uint32_t begin = ReadBeU32(mem, tracker + 20u);
  const uint32_t end = ReadBeU32(mem, tracker + 24u);
  if (end <= begin || (end - begin) % 96u != 0u) return;
  const uint32_t total = (end - begin) / 96u;
  if (total == 0u || total > 256u || !GuestReadable(mem, begin, end - begin)) return;
  const int32_t next_gate = int32_t(ReadBeU32(mem, tracker + 36u));
  if (next_gate < 0 || uint32_t(next_gate) >= total) return;
  const uint32_t ind_mode = std::clamp(ReadBeU32(mem, tracker + 100u), 1u, 2u);
  const bool final_lap =
      (!out.hud.circuit || out.hud.total_laps <= 1 || out.hud.lap >= out.hud.total_laps);
  const uint32_t emit_gates = std::min<uint32_t>(2u, total - uint32_t(next_gate));
  for (uint32_t gi = 0u; gi < emit_gates && out.checkpoint_count < SceneSnapshot::kMaxCheckpoints; ++gi) {
    const uint32_t gate_idx = uint32_t(next_gate) + gi;
    const uint32_t cp = begin + gate_idx * 96u;
    const float cx = ReadBeF32(mem, cp + 0u);
    const float cy = ReadBeF32(mem, cp + 4u);
    const float cz = ReadBeF32(mem, cp + 8u);
    const float lx = ReadBeF32(mem, cp + 16u);
    const float lz = ReadBeF32(mem, cp + 24u);
    const float rx = ReadBeF32(mem, cp + 32u);
    const float rz = ReadBeF32(mem, cp + 40u);
    const float iax = ReadBeF32(mem, cp + 48u);
    const float iay = ReadBeF32(mem, cp + 52u);
    const float iaz = ReadBeF32(mem, cp + 56u);
    const float ibx = ReadBeF32(mem, cp + 64u);
    const float iby = ReadBeF32(mem, cp + 68u);
    const float ibz = ReadBeF32(mem, cp + 72u);
    if (!std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(cz)) continue;
    const float dx = rx - lx;
    const float dz = rz - lz;
    ShiftCheckpointState& dst = out.checkpoints[out.checkpoint_count++];
    dst = {};
    dst.center[0] = cx;
    dst.center[1] = cy;
    dst.center[2] = cz;
    dst.heading_rad = std::atan2(dx, -dz);
    dst.width_m = std::clamp(std::sqrt(dx * dx + dz * dz), 6.0f, 40.0f);
    dst.is_active = (gi == 0u) ? 1u : 0u;
    dst.is_finish = (final_lap && gate_idx + 1u == total) ? 1u : 0u;
    dst.indicator_count = (dst.is_finish || ind_mode >= 2u) ? 2u : 1u;
    const bool valid_a = std::isfinite(iax) && std::isfinite(iay) && std::isfinite(iaz) &&
                         (std::fabs(iax) > 0.01f || std::fabs(iaz) > 0.01f);
    const bool valid_b = std::isfinite(ibx) && std::isfinite(iby) && std::isfinite(ibz) &&
                         (std::fabs(ibx) > 0.01f || std::fabs(ibz) > 0.01f);
    dst.indicator_a[0] = valid_a ? iax : lx;
    dst.indicator_a[1] = valid_a ? iay : cy;
    dst.indicator_a[2] = valid_a ? iaz : lz;
    dst.indicator_b[0] = valid_b ? ibx : rx;
    dst.indicator_b[1] = valid_b ? iby : cy;
    dst.indicator_b[2] = valid_b ? ibz : rz;
    if (dst.is_finish) {
      dst.accent_rgb[0] = 0.95f; dst.accent_rgb[1] = 0.18f; dst.accent_rgb[2] = 0.15f;
    } else {
      dst.accent_rgb[0] = 1.0f; dst.accent_rgb[1] = 0.62f; dst.accent_rgb[2] = 0.08f;
    }
  }
}

void ReadDrivingLine(rex::memory::Memory* mem, const double player_pos[3], SceneSnapshot& out) {
  out.driving_line_count = 0;
  constexpr uint32_t kRacelineGlobal =
      pinyon_shift::fh1::kTitleUpdateV4 ? 0x833D4628u : 0x832E6A18u;
  const uint32_t rl = ReadGuestPtr(mem, kRacelineGlobal, 60u);
  if (!rl) return;
  // CRaceLineRenderer is 60 bytes (constructor sub_8259E588): rl + 36 = vector.begin,
  // rl + 40 = vector.end (80 B/SRaceLineNode). sub_825A1CB0 empties the vector when
  // driving line is off or outside an active route.
  const uint32_t begin = ReadBeU32(mem, rl + 36u);
  const uint32_t end = ReadBeU32(mem, rl + 40u);
  if (end <= begin || (end - begin) % 80u != 0u) return;
  const uint32_t total = (end - begin) / 80u;
  if (total < 2u || total > 16384u || !GuestReadable(mem, begin, end - begin)) return;

  const uint32_t emit_count = std::min<uint32_t>(SceneSnapshot::kMaxDrivingLine, total);
  float local_arc[SceneSnapshot::kMaxDrivingLine]{};
  float pos_x[SceneSnapshot::kMaxDrivingLine]{};
  float pos_y[SceneSnapshot::kMaxDrivingLine]{};
  float pos_z[SceneSnapshot::kMaxDrivingLine]{};
  float acc = 0.0f;
  double best_d2 = 1e30;
  uint32_t best = 0u;
  for (uint32_t i = 0u; i < emit_count; ++i) {
    const uint32_t n = begin + i * 80u;
    pos_x[i] = ReadBeF32(mem, n + 0u);
    pos_y[i] = ReadBeF32(mem, n + 4u);
    pos_z[i] = ReadBeF32(mem, n + 8u);
    if (!std::isfinite(pos_x[i]) || !std::isfinite(pos_y[i]) || !std::isfinite(pos_z[i])) {
      return;
    }
    if (i > 0u) {
      const float dx = pos_x[i] - pos_x[i - 1u];
      const float dy = pos_y[i] - pos_y[i - 1u];
      const float dz = pos_z[i] - pos_z[i - 1u];
      const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
      if (std::isfinite(d) && d < 50.0f) acc += d;
    }
    local_arc[i] = acc;
    const double cdx = double(pos_x[i]) - player_pos[0];
    const double cdz = double(pos_z[i]) - player_pos[2];
    const double cd2 = cdx * cdx + cdz * cdz;
    if (cd2 < best_d2) {
      best_d2 = cd2;
      best = i;
    }
  }
  if (best_d2 > 22500.0) return;  // >150m away from driving line

  // Keep chevron phase world-locked as the guest ~114-node sliding window advances along the route.
  static bool s_has_anchor = false;
  static double s_anchor_pos[3]{};
  static double s_anchor_s = 0.0;
  double s_base = 0.0;
  if (s_has_anchor) {
    uint32_t nearest_anchor = 0u;
    double nearest_d2 = 1e30;
    for (uint32_t i = 0u; i < emit_count; ++i) {
      const double dx = double(pos_x[i]) - s_anchor_pos[0];
      const double dz = double(pos_z[i]) - s_anchor_pos[2];
      const double d2 = dx * dx + dz * dz;
      if (d2 < nearest_d2) {
        nearest_d2 = d2;
        nearest_anchor = i;
      }
    }
    if (nearest_d2 < 400.0) {
      // Project residual onto local ribbon tangent for sub-node world-locking.
      const uint32_t j0 = (nearest_anchor > 0u) ? (nearest_anchor - 1u) : nearest_anchor;
      const uint32_t j1 = (nearest_anchor + 1u < emit_count) ? (nearest_anchor + 1u) : nearest_anchor;
      double tx = double(pos_x[j1]) - double(pos_x[j0]);
      double tz = double(pos_z[j1]) - double(pos_z[j0]);
      const double tlen = std::hypot(tx, tz);
      double proj = 0.0;
      if (tlen > 1e-4) {
        tx /= tlen;
        tz /= tlen;
        proj = (double(pos_x[nearest_anchor]) - s_anchor_pos[0]) * tx +
               (double(pos_z[nearest_anchor]) - s_anchor_pos[2]) * tz;
      }
      s_base = s_anchor_s + proj - double(local_arc[nearest_anchor]);
    }
  }
  s_anchor_pos[0] = double(pos_x[best]);
  s_anchor_pos[1] = double(pos_y[best]);
  s_anchor_pos[2] = double(pos_z[best]);
  s_anchor_s = s_base + double(local_arc[best]);
  s_has_anchor = true;
  // Keep arc-length bounded modulo 420m (exact multiple of 4.2m chevron pitch) to preserve float precision.
  constexpr double kWrapPeriodM = 420.0;
  double s_base_mod = std::fmod(s_base, kWrapPeriodM);
  if (s_base_mod < 0.0) s_base_mod += kWrapPeriodM;
  s_anchor_s = s_base_mod + double(local_arc[best]);

  for (uint32_t i = 0u; i < emit_count; ++i) {
    const uint32_t n = begin + i * 80u;
    const uint32_t argb = ReadBeU32(mem, n + 64u);
    const float a = float((argb >> 24) & 0xFFu) / 255.0f;
    ShiftDrivingLineVertex& v = out.driving_line[out.driving_line_count++];
    v.position[0] = pos_x[i];
    v.position[1] = pos_y[i];
    v.position[2] = pos_z[i];
    v.half_width[0] = ReadBeF32(mem, n + 32u);
    v.half_width[1] = ReadBeF32(mem, n + 36u);
    v.half_width[2] = ReadBeF32(mem, n + 40u);
    v.normal[0] = ReadBeF32(mem, n + 48u);
    v.normal[1] = ReadBeF32(mem, n + 52u);
    v.normal[2] = ReadBeF32(mem, n + 56u);
    v.arc_length_m = float(s_base_mod + double(local_arc[i]));
    v.color_rgba[0] = float((argb >> 16) & 0xFFu) / 255.0f;
    v.color_rgba[1] = float((argb >> 8) & 0xFFu) / 255.0f;
    v.color_rgba[2] = float(argb & 0xFFu) / 255.0f;
    v.color_rgba[3] = a;
  }
}

void BasisRowsToQuat(const float rx[3], const float ry[3], const float rz[3], float out_q[4]) {
  // Body local axes in world coordinates form the columns of rotation matrix R.
  const float r00 = rx[0], r01 = ry[0], r02 = rz[0];
  const float r10 = rx[1], r11 = ry[1], r12 = rz[1];
  const float r20 = rx[2], r21 = ry[2], r22 = rz[2];
  const float trace = r00 + r11 + r22;
  if (trace > 0.0f) {
    const float s = std::sqrt(trace + 1.0f) * 2.0f;
    out_q[3] = 0.25f * s;
    out_q[0] = (r21 - r12) / s;
    out_q[1] = (r02 - r20) / s;
    out_q[2] = (r10 - r01) / s;
  } else if (r00 > r11 && r00 > r22) {
    const float s = std::sqrt(std::max(1.0f + r00 - r11 - r22, 1e-8f)) * 2.0f;
    out_q[3] = (r21 - r12) / s;
    out_q[0] = 0.25f * s;
    out_q[1] = (r01 + r10) / s;
    out_q[2] = (r02 + r20) / s;
  } else if (r11 > r22) {
    const float s = std::sqrt(std::max(1.0f + r11 - r00 - r22, 1e-8f)) * 2.0f;
    out_q[3] = (r02 - r20) / s;
    out_q[0] = (r01 + r10) / s;
    out_q[1] = 0.25f * s;
    out_q[2] = (r12 + r21) / s;
  } else {
    const float s = std::sqrt(std::max(1.0f + r22 - r00 - r11, 1e-8f)) * 2.0f;
    out_q[3] = (r10 - r01) / s;
    out_q[0] = (r02 + r20) / s;
    out_q[1] = (r12 + r21) / s;
    out_q[2] = 0.25f * s;
  }
  const float len = std::sqrt(out_q[0] * out_q[0] + out_q[1] * out_q[1] +
                              out_q[2] * out_q[2] + out_q[3] * out_q[3]);
  if (len > 1e-6f) {
    const float inv = (out_q[3] < 0.0f ? -1.0f : 1.0f) / len;
    for (int i = 0; i < 4; ++i) out_q[i] *= inv;
  } else {
    out_q[0] = out_q[1] = out_q[2] = 0.0f;
    out_q[3] = 1.0f;
  }
}

struct GuestSmashableTracker {
  uint32_t prev_mask[12]{};
  uint32_t prev_def_id[384]{};
  float origin_pos[384][3]{};
  float origin_up[384][3]{};
  uint8_t broken_confirmed[384]{};
};

// Reads active Havok smashable rigid bodies from CWorldCollObjMan (384-slot pool).
// Layout: coll_mgr = [[0x832FE790]+72] (v4 [[0x833ECF6C]+72]), u32[12] active mask at +49184,
// active count at +49232, CPhysicsDefinitionList* at +49304, 128 B CWorldCollObj at +32+128*slot
// (+4 render_inst, +32/+48/+64 3x3 rows, +80 pos, +120 flags, +122 u16 global_index, +124 u16 child_index).
void ReadGuestSmashables(rex::memory::Memory* mem, GuestSmashableTracker& tracker, SceneSnapshot& out) {
  out.smashable_body_count = 0u;
  out.guest_smashables_authoritative = false;
  if (!mem || out.is_showroom) return;
  constexpr uint32_t kPhysRootGlobal =
      pinyon_shift::fh1::kTitleUpdateV4 ? 0x833ECF6Cu : 0x832FE790u;
  const uint32_t phys_root = ReadGuestPtr(mem, kPhysRootGlobal, 80u);
  if (!phys_root) return;
  const uint32_t coll_mgr = ReadGuestPtr(mem, phys_root + 72u, 49344u);
  if (!coll_mgr) return;
  const uint32_t active_count = ReadBeU32(mem, coll_mgr + 49232u);
  const uint32_t defs_ptr = ReadGuestPtr(mem, coll_mgr + 49304u, 24u);
  if (active_count > 384u || !defs_ptr) return;

  out.guest_smashables_authoritative = true;
  auto norm_row = [](float v[3]) -> bool {
    if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2])) return false;
    const float len = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (len < 0.05f || len > 10.0f) return false;
    v[0] /= len;
    v[1] /= len;
    v[2] /= len;
    return true;
  };

  bool fired_break_audio = false;
  for (uint32_t w = 0u; w < 12u; ++w) {
    const uint32_t bits = ReadBeU32(mem, coll_mgr + 49184u + w * 4u);
    uint32_t rem = bits;
    while (rem != 0u && out.smashable_body_count < SceneSnapshot::kMaxSmashables) {
      unsigned long bit_idx = 0u;
#ifdef _MSC_VER
      _BitScanForward(&bit_idx, rem);
#else
      bit_idx = static_cast<unsigned long>(__builtin_ctz(rem));
#endif
      rem &= (rem - 1u);
      const uint32_t slot = w * 32u + uint32_t(bit_idx);
      const uint32_t obj = coll_mgr + 32u + slot * 128u;
      const uint8_t flags = ReadU8(mem, obj + 120u);
      if ((flags & 2u) != 0u) continue;  // bit 1 (0x02) = PENDING_DESTROY
      // Authoritative TU4 intact-vs-shattered discriminator (verified CWorldCollObj 0x82A5ADE8):
      // intact static props have parent_world_object_id (+0x6C) == 0xFFFFFFFF, render_inst (+0x04) == 0,
      // and render_slot_index (+0x79) == 0xFF. Only shattered/dynamic pieces bind render_inst and
      // set parent_world_object_id != 0xFFFFFFFF & render_slot_index < 128.
      const uint32_t parent_world_id = ReadBeU32(mem, obj + 108u);
      const uint8_t render_slot_idx = ReadU8(mem, obj + 121u);
      if (parent_world_id == 0xFFFFFFFFu || render_slot_idx >= 128u || ReadBeU32(mem, obj + 4u) == 0u) continue;

      const float px = ReadBeF32(mem, obj + 80u);
      const float py = ReadBeF32(mem, obj + 84u);
      const float pz = ReadBeF32(mem, obj + 88u);
      if (!std::isfinite(px) || !std::isfinite(py) || !std::isfinite(pz)) continue;
      if (std::fabs(px) > 20000.0f || std::fabs(py) > 5000.0f || std::fabs(pz) > 20000.0f) continue;

      float rx[3] = {ReadBeF32(mem, obj + 32u), ReadBeF32(mem, obj + 36u), ReadBeF32(mem, obj + 40u)};
      float ry[3] = {ReadBeF32(mem, obj + 48u), ReadBeF32(mem, obj + 52u), ReadBeF32(mem, obj + 56u)};
      float rz[3] = {ReadBeF32(mem, obj + 64u), ReadBeF32(mem, obj + 68u), ReadBeF32(mem, obj + 72u)};
      float quat[4] = {0.0f, 0.0f, 0.0f, 1.0f};
      const bool have_basis = norm_row(rx) && norm_row(ry) && norm_row(rz);
      if (have_basis) {
        BasisRowsToQuat(rx, ry, rz, quat);
      }

      const uint32_t def_id = ReadBeU32(mem, obj + 122u);
      const uint16_t raw_global = uint16_t(def_id >> 16);
      const uint16_t raw_child = uint16_t(def_id & 0xFFFFu);
      const bool is_child_shard = (raw_child != 0xFFFFu && raw_child < 64u);
      const bool was_active = ((tracker.prev_mask[w] >> bit_idx) & 1u) != 0u;
      const bool slot_reset = (!was_active || tracker.prev_def_id[slot] != def_id);
      bool newly_broken = false;
      if (slot_reset) {
        tracker.origin_pos[slot][0] = px;
        tracker.origin_pos[slot][1] = py;
        tracker.origin_pos[slot][2] = pz;
        tracker.origin_up[slot][0] = have_basis ? ry[0] : 0.0f;
        tracker.origin_up[slot][1] = have_basis ? ry[1] : 1.0f;
        tracker.origin_up[slot][2] = have_basis ? ry[2] : 0.0f;
        tracker.prev_def_id[slot] = def_id;
        // Intact nearby CWorldCollObj roots also bind render_inst via 0x82A5A130 (called from 0x82A5A7D0).
        // Only treat child shards (spawned by 0x82A5ADE8 on shatter) as immediately broken; root bodies
        // wait until Havok actually displaces (>0.20 m) or tilts (>10 deg) them from their resting pose.
        tracker.broken_confirmed[slot] = is_child_shard ? 1u : 0u;
        newly_broken = is_child_shard;
      } else if (!tracker.broken_confirmed[slot]) {
        const float dx = px - tracker.origin_pos[slot][0];
        const float dy = py - tracker.origin_pos[slot][1];
        const float dz = pz - tracker.origin_pos[slot][2];
        const float disp2 = dx * dx + dy * dy + dz * dz;
        const float up_dot = have_basis ? (ry[0] * tracker.origin_up[slot][0] + ry[1] * tracker.origin_up[slot][1] +
                                           ry[2] * tracker.origin_up[slot][2])
                                        : 1.0f;
        if (disp2 > 0.04f || up_dot < 0.985f) {
          tracker.broken_confirmed[slot] = 1u;
          newly_broken = true;
        }
      }
      if (!tracker.broken_confirmed[slot]) continue;

      if (newly_broken && !fired_break_audio) {
        fired_break_audio = true;
        const float bpos[3] = {px, py, pz};
        pinyon_shift::native_audio::forzatech_audio_bridge::TriggerCollision(
            16.0f, bpos, false, true, -1, nullptr);
      }

      ShiftSmashableBodyState& sb = out.smashable_bodies[out.smashable_body_count++];
      sb = {};
      sb.slot_id = slot;
      sb.global_index = (raw_global < 512u) ? int32_t(raw_global) : -1;
      sb.child_index = is_child_shard ? int32_t(raw_child) : -1;
      sb.render_model_member = -1;
      sb.pos[0] = px;
      sb.pos[1] = py;
      sb.pos[2] = pz;
      sb.quat[0] = quat[0];
      sb.quat[1] = quat[1];
      sb.quat[2] = quat[2];
      sb.quat[3] = quat[3];
      sb.origin_pos[0] = tracker.origin_pos[slot][0];
      sb.origin_pos[1] = tracker.origin_pos[slot][1];
      sb.origin_pos[2] = tracker.origin_pos[slot][2];
      sb.hide_radius = 1.8f;
      sb.surface_type_index = -1;
      sb.newly_broken = newly_broken ? 1u : 0u;
      sb.is_persistent = ((flags & 4u) != 0u) ? 1u : 0u;
    }
    tracker.prev_mask[w] = bits;
  }
}

bool IsValidGuestViewMatrix(const float v_guest[16], const double eye[3]) {
  for (int i = 0; i < 16; ++i) {
    if (!std::isfinite(v_guest[i])) return false;
  }
  for (int i = 0; i < 3; ++i) {
    if (!std::isfinite(eye[i])) return false;
  }
  const double r2 = double(v_guest[0]) * v_guest[0] + double(v_guest[4]) * v_guest[4] +
                    double(v_guest[8]) * v_guest[8];
  const double u2 = double(v_guest[1]) * v_guest[1] + double(v_guest[5]) * v_guest[5] +
                    double(v_guest[9]) * v_guest[9];
  const double f2 = double(v_guest[2]) * v_guest[2] + double(v_guest[6]) * v_guest[6] +
                    double(v_guest[10]) * v_guest[10];
  if (r2 < 0.25 || r2 > 4.0 || u2 < 0.25 || u2 > 4.0 || f2 < 0.25 || f2 > 4.0) return false;
  const double e2 = eye[0] * eye[0] + eye[1] * eye[1] + eye[2] * eye[2];
  return e2 > 1.0 && e2 < 1.0e11;
}

void BuildVulkanVpFromGuestView(const float v_guest[16], float fov_rad, float aspect,
                                double near_plane, double out_vp[16], double out_eye[3],
                                float& out_proj00, float& out_proj11) {
  // Guest controller+0xF0 is a row-vector world-to-camera matrix (columns = right, up, fwd).
  const double rx = v_guest[0], ry = v_guest[4], rz = v_guest[8], rt = v_guest[12];
  const double ux = v_guest[1], uy = v_guest[5], uz = v_guest[9], ut = v_guest[13];
  const double fx = v_guest[2], fy = v_guest[6], fz = v_guest[10], ft = v_guest[14];
  out_eye[0] = -(rt * rx + ut * ux + ft * fx);
  out_eye[1] = -(rt * ry + ut * uy + ft * fy);
  out_eye[2] = -(rt * rz + ut * uz + ft * fz);

  // Shift Engine column-major view matrix (render_depth.cpp:74-86):
  // row 0 = +right, row 1 = +up, row 2 = -fwd.
  double view[16]{};
  view[0] = rx;
  view[4] = ry;
  view[8] = rz;
  view[12] = rt;
  view[1] = ux;
  view[5] = uy;
  view[9] = uz;
  view[13] = ut;
  view[2] = -fx;
  view[6] = -fy;
  view[10] = -fz;
  view[14] = -ft;
  view[15] = 1.0;

  constexpr double kMaxFov = 170.0 * 3.14159265358979323846 / 180.0;
  const double scale = REXCVAR_GET(pinyon_shift_fov_scale);
  double eff_fov = double(fov_rad);
  if (!(eff_fov > 0.05 && eff_fov < 3.05)) eff_fov = 60.0 * 3.14159265358979323846 / 180.0;
  if (scale != 1.0) eff_fov = std::min(eff_fov * scale, std::max(eff_fov, kMaxFov));
  const double f = 1.0 / std::tan(eff_fov * 0.5);
  const double safe_aspect = std::max(double(aspect), 0.25);
  const double zn = near_plane;
  const double zf = 20000.0;
  double proj[16]{};
  proj[0] = f / safe_aspect;
  proj[5] = -f;
  proj[10] = zn / (zf - zn);
  proj[11] = -1.0;
  proj[14] = (zf * zn) / (zf - zn);
  out_proj00 = float(proj[0]);
  out_proj11 = float(proj[5]);

  for (int c = 0; c < 4; ++c) {
    for (int r = 0; r < 4; ++r) {
      out_vp[c * 4 + r] = proj[0 * 4 + r] * view[c * 4 + 0] + proj[1 * 4 + r] * view[c * 4 + 1] +
                          proj[2 * 4 + r] * view[c * 4 + 2] + proj[3 * 4 + r] * view[c * 4 + 3];
    }
  }
}

bool IsTemporalUpscalerActive() {
  const std::string eff = rex::cvar::GetFlagByName("present_effect");
  return eff == "dlss" || eff == "fsr2" || eff == "fsr3" || eff == "taa";
}

uint32_t RoundEvenClamped(double v, uint32_t lo, uint32_t hi) {
  const uint32_t rounded = uint32_t(std::lround(v));
  const uint32_t even = rounded & ~1u;
  return std::clamp(even, lo, hi);
}

struct NativeFrameSizing {
  uint32_t render_w = 1280u;
  uint32_t render_h = 720u;
  uint32_t display_w = 1280u;
  uint32_t display_h = 720u;
  bool pre_scaled = false;
};

NativeFrameSizing ComputeNativeFrameSizing(const rex::system::NativePreSwapRequest& req,
                                           uint32_t compare_mode) {
  NativeFrameSizing s;
  if (compare_mode != 0u) {
    s.render_w = req.width;
    s.render_h = req.height;
    s.display_w = req.width;
    s.display_h = req.height;
    s.pre_scaled = false;
    return s;
  }
  uint32_t out_w = REXCVAR_GET(pinyon_shift_native_target_width);
  uint32_t out_h = REXCVAR_GET(pinyon_shift_native_target_height);
  if (out_w == 0u || out_h == 0u) {
    if (req.display_surface_width >= 640u && req.display_surface_height >= 360u) {
      out_w = req.display_surface_width;
      out_h = req.display_surface_height;
    } else {
      out_w = req.width;
      out_h = req.height;
    }
  }
  out_w = RoundEvenClamped(double(out_w), 640u, 7680u);
  out_h = RoundEvenClamped(double(out_h), 360u, 4320u);

  const std::string aspect_str = REXCVAR_GET(pinyon_shift_native_aspect);
  double forced_aspect = 0.0;
  if (aspect_str == "16:9") forced_aspect = 16.0 / 9.0;
  else if (aspect_str == "16:10") forced_aspect = 16.0 / 10.0;
  else if (aspect_str == "21:9") forced_aspect = 21.0 / 9.0;
  else if (aspect_str == "32:9") forced_aspect = 32.0 / 9.0;
  if (forced_aspect > 0.0) {
    const double cur_aspect = double(out_w) / double(out_h);
    if (cur_aspect > forced_aspect) {
      out_w = RoundEvenClamped(double(out_h) * forced_aspect, 640u, out_w);
    } else {
      out_h = RoundEvenClamped(double(out_w) / forced_aspect, 360u, out_h);
    }
  }

  double scale = double(REXCVAR_GET(pinyon_shift_native_render_scale_pct)) / 100.0;
  if (IsTemporalUpscalerActive()) {
    const std::string qm = rex::cvar::GetFlagByName("present_fsr_quality_mode");
    if (qm == "nativeaa") scale = 1.0;
    else if (qm == "quality") scale = 1.0 / 1.5;
    else if (qm == "balanced") scale = 1.0 / 1.7;
    else if (qm == "performance") scale = 0.5;
    else if (qm == "ultra_performance") scale = 1.0 / 3.0;
  }
  scale = std::clamp(scale, 0.33, 2.0);
  s.display_w = out_w;
  s.display_h = out_h;
  s.render_w = RoundEvenClamped(double(out_w) * scale, 640u, 7680u);
  s.render_h = RoundEvenClamped(double(out_h) * scale, 360u, 4320u);
  s.pre_scaled = true;
  return s;
}

uint32_t EffectiveNativeMsaa() {
  if (IsTemporalUpscalerActive()) {
    return 1u;  // Temporal upscaler (DLSS / FSR 2 / FSR 3 / TAA) owns anti-aliasing.
  }
  const uint32_t raw_msaa = REXCVAR_GET(pinyon_shift_native_renderer_msaa);
  const uint32_t live_h = g_native_live_render_h.load(std::memory_order_relaxed);
  uint32_t est_h = live_h;
  if (est_h == 0u) {
    const uint32_t target_h = REXCVAR_GET(pinyon_shift_native_target_height);
    const double scale = std::clamp(double(REXCVAR_GET(pinyon_shift_native_render_scale_pct)) / 100.0, 0.33, 2.0);
    est_h = (target_h >= 360u) ? uint32_t(double(target_h) * scale + 0.5) : 0u;
  }
  if (est_h >= 2160u && raw_msaa > 2u) {
    return 2u;
  }
  const auto sy_str = rex::cvar::GetFlagByName("draw_resolution_scale_y");
  uint32_t scale_y = 1u;
  if (!sy_str.empty()) {
    try {
      scale_y = std::max(1u, uint32_t(std::stoul(sy_str)));
    } catch (...) {}
  }
  return (est_h == 0u && scale_y >= 3u && raw_msaa > 2u) ? 2u : raw_msaa;
}

struct PendingHudToast {
  uint32_t seq = 0u;
  uint8_t kind = 0u;  // 0=generic, 1=discount_sign, 2=sponsor, 3=barn_find
  uint8_t icon = 0u;  // 0=MiscIcon, 1=SponsorScaler, 2=MailIcon
  int32_t arg0 = 0;
  int32_t arg1 = 0;
  float age_s = 0.0f;
  float life_s = 4.5f;
  char title[96]{};
  char message[96]{};
  char tag[48]{};
};

std::mutex g_hud_toast_mutex;
constexpr uint32_t kMaxPendingHudToasts = 8u;
PendingHudToast g_hud_toast_queue[kMaxPendingHudToasts]{};
uint32_t g_hud_toast_head = 0u;
uint32_t g_hud_toast_count = 0u;
uint32_t g_hud_toast_seq = 0u;

void PushHudToast(uint8_t kind, uint8_t icon, int32_t arg0, int32_t arg1, float life_s,
                  const char* title, const char* message, const char* tag = "") {
  std::lock_guard<std::mutex> lk(g_hud_toast_mutex);
  PendingHudToast t{};
  t.seq = ++g_hud_toast_seq;
  t.kind = kind;
  t.icon = icon;
  t.arg0 = arg0;
  t.arg1 = arg1;
  t.age_s = 0.0f;
  t.life_s = (life_s > 0.2f) ? life_s : 4.5f;
  if (title) std::snprintf(t.title, sizeof(t.title), "%s", title);
  if (message) std::snprintf(t.message, sizeof(t.message), "%s", message);
  if (tag) std::snprintf(t.tag, sizeof(t.tag), "%s", tag);
  // If an identical discount-sign toast is already active at head, replace it so rapid
  // back-to-back smashes update immediately instead of lagging behind stale counts.
  if (kind == 1u && g_hud_toast_count > 0u &&
      g_hud_toast_queue[g_hud_toast_head].kind == 1u) {
    g_hud_toast_queue[g_hud_toast_head] = t;
    return;
  }
  if (g_hud_toast_count >= kMaxPendingHudToasts) {
    g_hud_toast_head = (g_hud_toast_head + 1u) % kMaxPendingHudToasts;
    --g_hud_toast_count;
  }
  const uint32_t tail = (g_hud_toast_head + g_hud_toast_count) % kMaxPendingHudToasts;
  g_hud_toast_queue[tail] = t;
  ++g_hud_toast_count;
}

void TickAndPopulateHudToast(float dt_sec, bool is_paused, ShiftDrivingHudState& hud) {
  std::lock_guard<std::mutex> lk(g_hud_toast_mutex);
  if (g_hud_toast_count == 0u) return;
  if (!is_paused) {
    const float clamped_dt = std::clamp(dt_sec, 0.0f, 0.1f);
    g_hud_toast_queue[g_hud_toast_head].age_s += clamped_dt;
    while (g_hud_toast_count > 0u &&
           g_hud_toast_queue[g_hud_toast_head].age_s >=
               g_hud_toast_queue[g_hud_toast_head].life_s) {
      g_hud_toast_head = (g_hud_toast_head + 1u) % kMaxPendingHudToasts;
      --g_hud_toast_count;
    }
  }
  if (g_hud_toast_count == 0u) return;
  const PendingHudToast& t = g_hud_toast_queue[g_hud_toast_head];
  hud.notify_active = 1u;
  hud.notify_kind = t.kind;
  hud.notify_icon = t.icon;
  hud.notify_seq = t.seq;
  hud.notify_arg0 = t.arg0;
  hud.notify_arg1 = t.arg1;
  hud.notify_age_s = t.age_s;
  hud.notify_life_s = t.life_s;
  std::snprintf(hud.notify_title, sizeof(hud.notify_title), "%s", t.title);
  std::snprintf(hud.notify_message, sizeof(hud.notify_message), "%s", t.message);
  std::snprintf(hud.notify_tag, sizeof(hud.notify_tag), "%s", t.tag);
}

struct FlyerSmashWatcher {
  uint32_t mgr = 0u;
  uint32_t beg = 0u;
  uint32_t end = 0u;
  int32_t prev_found = -1;
  std::vector<uint32_t> flyers;
  std::vector<uint32_t> barn_finds;

  void Reset() {
    mgr = 0u;
    beg = 0u;
    end = 0u;
    prev_found = -1;
    flyers.clear();
    barn_finds.clear();
  }

  void Update(rex::memory::Memory* mem, bool active, SceneSnapshot& out) {
    out.hidden_world_object_count = 0u;
    if (!mem || !active) {
      Reset();
      return;
    }
    const uint32_t cur_mgr = ResolveGameComponent(mem, FH1_ADDR(0x832FEE8Cu), 16u);
    if (!cur_mgr) {
      Reset();
      return;
    }
    const uint32_t cur_beg = ReadBeU32(mem, cur_mgr + 4u);
    const uint32_t cur_end = ReadBeU32(mem, cur_mgr + 8u);
    if (cur_end <= cur_beg || ((cur_end - cur_beg) & 3u) != 0u ||
        (cur_end - cur_beg) > 4096u * 4u || !GuestReadable(mem, cur_beg, cur_end - cur_beg)) {
      Reset();
      return;
    }
    const uint32_t flyer_vtable = FH1_ADDR(0x82078DE4u);
    const uint32_t barn_vtable = FH1_ADDR(0x82078B5Cu);
    bool rebaselined = false;
    if (cur_mgr != mgr || cur_beg != beg || cur_end != end) {
      mgr = cur_mgr;
      beg = cur_beg;
      end = cur_end;
      prev_found = -1;
      flyers.clear();
      barn_finds.clear();
      const uint32_t count = (cur_end - cur_beg) / 4u;
      flyers.reserve(128u);
      barn_finds.reserve(16u);
      for (uint32_t i = 0u; i < count; ++i) {
        const uint32_t act = ReadGuestPtr(mem, cur_beg + i * 4u, 152u);
        if (!act) continue;
        const uint32_t vt = ReadBeU32(mem, act);
        if (vt == flyer_vtable) {
          flyers.push_back(act);
        } else if (vt == barn_vtable) {
          barn_finds.push_back(act);
        }
      }
      rebaselined = true;
    }
    auto push_hidden = [&](float x, float y, float z, float r, int32_t rmb_filter) {
      if (out.hidden_world_object_count >= SceneSnapshot::kMaxHiddenWorldObjects) return;
      if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return;
      if (std::fabs(x) > 20000.0f || std::fabs(z) > 20000.0f) return;
      ShiftHiddenWorldObject& h = out.hidden_world_objects[out.hidden_world_object_count++];
      h = {};
      h.pos[0] = x;
      h.pos[1] = y;
      h.pos[2] = z;
      h.radius_m = r;
      h.rmb_member_filter = rmb_filter;
      h.persistent = 1u;
    };
    if (!flyers.empty()) {
      int32_t found = 0;
      const int32_t total = int32_t(flyers.size());
      for (uint32_t act : flyers) {
        if (!GuestReadable(mem, act, 152u)) continue;
        bool is_found = (ReadU8(mem, act + 140u) != 0u);
        if (!is_found) {
          const uint32_t st = ReadGuestPtr(mem, act + 148u, 48u);
          if (st && ReadU8(mem, st + 44u) != 0u) is_found = true;
        }
        if (is_found) {
          ++found;
          // Emit persistent hidden sphere at [CActivityFlyers+136]+112 so already-smashed
          // discount signs loaded from a save stay hidden even with no active Havok body.
          const uint32_t gobj = ReadGuestPtr(mem, act + 136u, 128u);
          if (gobj) {
            push_hidden(ReadBeF32(mem, gobj + 112u), ReadBeF32(mem, gobj + 116u),
                        ReadBeF32(mem, gobj + 120u), 2.5f, -1);
          }
        }
      }
      if (!rebaselined && prev_found >= 0 && found > prev_found) {
        char title[96]{};
        char message[96]{};
        std::snprintf(title, sizeof(title), "%d/%d DISCOUNT SIGNS SMASHED", found, total);
        std::snprintf(message, sizeof(message), "Total upgrades discount: %d%%", found);
        PushHudToast(/*kind=*/1u, /*icon=*/0u, found, total, 4.5f, title, message);
        pinyon_shift::native_audio::forzatech_audio_bridge::TriggerFreeroamStinger(0u);
        REXLOG_INFO("ForzaTech HUD toast: discount sign smashed ({}/{})", found, total);
      }
      prev_found = found;
    }
    // Sync CActivityBarnFind open/closed door & derelict car visibility (TU4 sub_82957770 / sub_82959038):
    // status in {0, 1, 2, 5} -> barn OPEN (hide closed doors rmb 1144);
    // status in {3, 4} -> barn CLOSED (hide open doors rmb 1145 + derelict car filter -2).
    for (uint32_t act : barn_finds) {
      if (!GuestReadable(mem, act, 432u)) continue;
      const uint32_t st = ReadGuestPtr(mem, act + 424u, 64u);
      if (!st) continue;
      const uint32_t status = ReadBeU32(mem, st + 56u);
      const float bx = ReadBeF32(mem, act + 112u);
      const float by = ReadBeF32(mem, act + 116u);
      const float bz = ReadBeF32(mem, act + 120u);
      const bool barn_open = (status == 0u || status == 1u || status == 2u || status == 5u);
      if (barn_open) {
        push_hidden(bx, by, bz, 12.0f, 1144);  // Hide BF_*_CLOSED doors
      } else {
        push_hidden(bx, by, bz, 12.0f, 1145);  // Hide BF_*_OPEN doors
        push_hidden(bx, by, bz, 12.0f, -2);    // Hide unspawned BARNFIND_* derelict car
      }
    }
  }
};

void ReadBeMat4(rex::memory::Memory* mem, uint32_t addr, float out_m[16]) {
  for (uint32_t i = 0u; i < 16u; ++i) {
    out_m[i] = ReadBeF32(mem, addr + i * 4u);
  }
}

void MulRowMat4(const float a[16], const float b[16], float out_m[16]) {
  for (uint32_t r = 0u; r < 4u; ++r) {
    for (uint32_t c = 0u; c < 4u; ++c) {
      out_m[r * 4u + c] = a[r * 4u + 0u] * b[0u * 4u + c] +
                          a[r * 4u + 1u] * b[1u * 4u + c] +
                          a[r * 4u + 2u] * b[2u * 4u + c] +
                          a[r * 4u + 3u] * b[3u * 4u + c];
    }
  }
}

uint32_t EmitRuntimeAnimSceneMeshes(rex::memory::Memory* mem, uint32_t rt_obj, const float m_scene[16],
                                    const char* obj_name, uint8_t sc_kind, float anim_t, bool push_audio,
                                    SceneSnapshot& out) {
  const uint32_t slot = ReadBeU32(mem, rt_obj + 44u);
  if (slot >= 3u) return 0u;
  const uint32_t model_hdr = ReadGuestPtr(mem, rt_obj + 0u, 72u);
  if (!model_hdr) return 0u;
  const uint32_t n_objs = ReadBeU32(mem, model_hdr + 60u);
  if (n_objs == 0u || n_objs > 256u) return 0u;
  const uint32_t obj_arr = ReadGuestPtr(mem, model_hdr + 64u, n_objs * 60u);
  const uint32_t rt_obj_arr = ReadGuestPtr(mem, rt_obj + 8u, n_objs * 100u);
  if (!obj_arr || !rt_obj_arr) return 0u;

  // Determine finest non-empty LOD bucket (bi = 0..2) across all objects so LOD0 & LOD1
  // are never rendered overlapping, while keeping group_idx incrementing across all valid
  // mesh descriptors in file order to stay 1:1 aligned with pgeo_anim_parser.cpp.
  bool bucket_has_meshes[3] = {false, false, false};
  for (uint32_t oi = 0u; oi < n_objs; ++oi) {
    for (uint32_t bi = 0u; bi < 3u; ++bi) {
      const uint32_t nm = ReadBeU32(mem, obj_arr + oi * 60u + bi * 16u + 20u);
      if (nm > 0u && nm <= 256u) bucket_has_meshes[bi] = true;
    }
  }
  const uint32_t emit_bi = bucket_has_meshes[0] ? 0u : (bucket_has_meshes[1] ? 1u : 2u);

  uint32_t group_idx = 0u;
  uint32_t emitted = 0u;
  bool pushed_audio = !push_audio;
  for (uint32_t oi = 0u; oi < n_objs; ++oi) {
    for (uint32_t bi = 0u; bi < 3u; ++bi) {
      const uint32_t n_meshes = ReadBeU32(mem, obj_arr + oi * 60u + bi * 16u + 20u);
      if (n_meshes == 0u || n_meshes > 256u) continue;
      const uint32_t mesh_desc_arr =
          ReadGuestPtr(mem, obj_arr + oi * 60u + bi * 16u + 24u, n_meshes * 68u);
      const uint32_t mesh_rt_arr =
          ReadGuestPtr(mem, rt_obj_arr + oi * 100u + 12u + bi * 4u, n_meshes * 416u);
      if (!mesh_desc_arr || !mesh_rt_arr) continue;

      for (uint32_t m = 0u; m < n_meshes; ++m) {
        const uint32_t nv = ReadBeU32(mem, mesh_desc_arr + m * 68u + 4u);
        const uint32_t ni = ReadBeU32(mem, mesh_desc_arr + m * 68u + 8u);
        if (nv == 0u || ni == 0u) continue;
        const uint32_t cur_group = group_idx++;
        if (bi != emit_bi) continue;
        if (out.animated_object_count >= SceneSnapshot::kMaxAnimatedObjects) {
          static bool warned_trunc = false;
          if (!warned_trunc) {
            warned_trunc = true;
            REXLOG_WARN("forzatech_bridge: animated_objects truncated at cap={} (object='{}')",
                        SceneSnapshot::kMaxAnimatedObjects, obj_name ? obj_name : "");
          }
          continue;
        }

        float m_comp[16]{};
        ReadBeMat4(mem, mesh_rt_arr + m * 416u + 16u + slot * 64u, m_comp);
        float m_world[16]{};
        MulRowMat4(m_comp, m_scene, m_world);
        bool all_finite = true;
        for (int i = 0; i < 16; ++i) {
          if (!std::isfinite(m_world[i])) {
            all_finite = false;
            break;
          }
        }
        if (!all_finite) continue;
        const float raw_rx[3] = {m_world[0], m_world[1], m_world[2]};
        const float raw_ry[3] = {m_world[4], m_world[5], m_world[6]};
        const float raw_rz[3] = {m_world[8], m_world[9], m_world[10]};
        float rx[3] = {raw_rx[0], raw_rx[1], raw_rx[2]};
        float ry[3] = {raw_ry[0], raw_ry[1], raw_ry[2]};
        float rz[3] = {raw_rz[0], raw_rz[1], raw_rz[2]};
        const float px = m_world[12], py = m_world[13], pz = m_world[14];
        const float sx = std::sqrt(rx[0] * rx[0] + rx[1] * rx[1] + rx[2] * rx[2]);
        const float sy = std::sqrt(ry[0] * ry[0] + ry[1] * ry[1] + ry[2] * ry[2]);
        const float sz = std::sqrt(rz[0] * rz[0] + rz[1] * rz[1] + rz[2] * rz[2]);
        const float max_s = std::max(sx, std::max(sy, sz));
        if (max_s < 0.01f || max_s > 100.0f) continue;  // Bone hidden by Granny2 (scale 0).
        const double pos_len2 = double(px) * px + double(py) * py + double(pz) * pz;
        if (pos_len2 < 1.0 || pos_len2 > 1.0e11) continue;
        if (sx > 1e-4f) { rx[0] /= sx; rx[1] /= sx; rx[2] /= sx; }
        if (sy > 1e-4f) { ry[0] /= sy; ry[1] /= sy; ry[2] /= sy; }
        if (sz > 1e-4f) { rz[0] /= sz; rz[1] /= sz; rz[2] /= sz; }

        ShiftAnimatedObjectState& ao = out.animated_objects[out.animated_object_count++];
        ao = {};
        ao.kind = sc_kind;
        ao.flags = SHIFT_ANIM_OBJ_FLAG_MESH_GROUP | SHIFT_ANIM_OBJ_FLAG_EXACT_XFORM |
                   SHIFT_ANIM_OBJ_FLAG_AFFINE_3X4;
        ao.mesh_group = uint16_t(cur_group);
        ao.instance_id = (uint64_t(rt_obj) << 16) | uint64_t(cur_group & 0xFFFFu);
        ao.scale = (sx + sy + sz) / 3.0f;
        ao.anim_time_s = anim_t;
        std::snprintf(ao.pgeo_name, sizeof(ao.pgeo_name), "%s", obj_name);
        ao.pos[0] = double(px);
        ao.pos[1] = double(py);
        ao.pos[2] = double(pz);
        BasisRowsToQuat(rx, ry, rz, ao.quat);
        ao.basis_3x3[0] = raw_rx[0]; ao.basis_3x3[1] = raw_rx[1]; ao.basis_3x3[2] = raw_rx[2];
        ao.basis_3x3[3] = raw_ry[0]; ao.basis_3x3[4] = raw_ry[1]; ao.basis_3x3[5] = raw_ry[2];
        ao.basis_3x3[6] = raw_rz[0]; ao.basis_3x3[7] = raw_rz[1]; ao.basis_3x3[8] = raw_rz[2];
        ++emitted;

        if (!pushed_audio) {
          pushed_audio = true;
          pinyon_shift::native_audio::forzatech_audio_bridge::ShowcaseAudioInput sai{};
          sai.active = true;
          sai.kind = (sc_kind == 1u) ? 4u
                                     : ((sc_kind == 2u) ? 3u : ((sc_kind == 4u) ? 1u : 0u));
          sai.position[0] = px;
          sai.position[1] = py;
          sai.position[2] = pz;
          const float cruise_mps = (sc_kind == 4u) ? 12.0f : ((sc_kind == 1u) ? 45.0f : 70.0f);
          sai.velocity[0] = rz[0] * cruise_mps;
          sai.velocity[1] = rz[1] * cruise_mps;
          sai.velocity[2] = rz[2] * cruise_mps;
          sai.speed_mps = cruise_mps;
          pinyon_shift::native_audio::forzatech_audio_bridge::PushShowcase(sai);
        }
      }
    }
  }
  return emitted;
}

bool ReadPgeoStemFromRuntimeObj(rex::memory::Memory* mem, uint32_t pgeo, char* out_stem, size_t out_size) {
  out_stem[0] = '\0';
  // Prefer internal OEGP header name at hdr+0x60 (e.g. "Anim_ANIM_FARM_WindmillMetal31")
  // over streaming filename stem ("__R00G00007") so world kind-4 dependencies match
  // SpectatorCatalog::find_pgeo identically to animatedobjects.zip assets.
  if (const uint32_t hdr = ReadGuestPtr(mem, pgeo + 4u, 0xA0u)) {
    if (ReadBeU32(mem, hdr) == 0x4F454750u) {  // "OEGP"
      const uint32_t nlen = ReadBeU32(mem, hdr + 0x3Cu);
      if (nlen > 0u && nlen < 128u && GuestReadable(mem, hdr + 0x60u, nlen)) {
        char raw_hdr[128]{};
        uint32_t k = 0u;
        for (; k < nlen && k + 1u < sizeof(raw_hdr); ++k) {
          const char ch = char(ReadU8(mem, hdr + 0x60u + k));
          if (ch == '\0') break;
          raw_hdr[k] = ch;
        }
        raw_hdr[k] = '\0';
        const char* src = raw_hdr;
        bool stripped_anim_prefix = false;
        if (k > 5u && (src[0] == 'A' || src[0] == 'a') && (src[1] == 'n' || src[1] == 'N') &&
            (src[2] == 'i' || src[2] == 'I') && (src[3] == 'm' || src[3] == 'M') && src[4] == '_') {
          src += 5u;
          stripped_anim_prefix = true;
        }
        std::snprintf(out_stem, out_size, "%s", src);
        if (stripped_anim_prefix) {
          size_t len = std::strlen(out_stem);
          while (len > 1u && out_stem[len - 1u] >= '0' && out_stem[len - 1u] <= '9') {
            out_stem[--len] = '\0';
          }
        }
        if (out_stem[0] != '\0') return true;
      }
    }
  }
  const uint32_t handle_wrap = ReadGuestPtr(mem, pgeo + 120u, 12u);
  if (!handle_wrap) return false;
  const uint32_t entry = ReadGuestPtr(mem, handle_wrap + 0u, 20u);
  if (!entry) return false;
  const uint32_t stream_item = ReadGuestPtr(mem, entry + 0u, 132u);
  if (!stream_item) return false;
  char raw[128]{};
  ReadGuestMsvcString(mem, stream_item + 80u, raw, sizeof(raw));
  if (raw[0] == '\0') return false;
  const char* base = raw;
  for (const char* p = raw; *p; ++p) {
    if (*p == '/' || *p == '\\') base = p + 1;
  }
  std::snprintf(out_stem, out_size, "%s", base);
  const size_t n = std::strlen(out_stem);
  if (n > 5u) {
    const char* ext = out_stem + (n - 5u);
    if (ext[0] == '.' && (ext[1] == 'p' || ext[1] == 'P') && (ext[2] == 'g' || ext[2] == 'G') &&
        (ext[3] == 'e' || ext[3] == 'E') && (ext[4] == 'o' || ext[4] == 'O')) {
      out_stem[n - 5u] = '\0';
    }
  }
  return out_stem[0] != '\0';
}

bool ProbeAirborneRuntimeMeshes(rex::memory::Memory* mem, uint32_t comp, const char* obj_name,
                                uint8_t sc_kind, float anim_t, uint32_t* out_scene_ptr,
                                SceneSnapshot& out) {
  const uint32_t ao_handle = ReadGuestPtr(mem, comp + 12u, 100u);
  if (!ao_handle) return false;
  if (ReadBeU32(mem, ao_handle + 84u) != 5u || ReadU8(mem, ao_handle + 92u) != 0u) return false;
  const uint32_t handle_wrap = ReadGuestPtr(mem, ao_handle + 88u, 16u);
  if (!handle_wrap) return false;
  const uint32_t scene = ReadGuestPtr(mem, handle_wrap + 8u, 144u);
  if (!scene) return false;
  const uint32_t query = ReadGuestPtr(mem, comp + 436u, 340u);
  if (!query) return false;
  const uint32_t idx = ReadBeU32(mem, query + 332u);
  const uint32_t inst_tbl = ReadGuestPtr(mem, scene + 132u, 24u);
  if (!inst_tbl || idx >= ReadBeU32(mem, inst_tbl + 0u)) return false;
  const uint32_t m_scene_base = ReadGuestPtr(mem, inst_tbl + 16u, (idx + 1u) * 128u);
  if (!m_scene_base) return false;
  const uint32_t rt_arr = ReadGuestPtr(mem, scene + 136u, (idx + 1u) * 80u);
  if (!rt_arr) return false;
  const uint32_t rt_obj = ReadGuestPtr(mem, rt_arr + idx * 80u + 32u, 112u);
  if (!rt_obj) return false;

  float m_scene[16]{};
  ReadBeMat4(mem, m_scene_base + idx * 128u, m_scene);
  for (int i = 0; i < 16; ++i) {
    if (!std::isfinite(m_scene[i])) return false;
  }
  const uint32_t emitted = EmitRuntimeAnimSceneMeshes(mem, rt_obj, m_scene, obj_name, sc_kind, anim_t, true, out);
  if (emitted > 0u && out_scene_ptr) *out_scene_ptr = scene;
  return emitted > 0u;
}

void ProbeWorldAnimatedScenes(rex::memory::Memory* mem, double focus_x, double focus_z,
                              uint32_t skip_airborne_scene, SceneSnapshot& out) {
  if (!mem) return;
  const uint32_t mgr_slot = pinyon_shift::fh1::kTitleUpdateV4 ? 0x833CAAD8u : 0x832DF018u;
  const uint32_t mgr = ReadGuestPtr(mem, mgr_slot, 464u);
  if (!mgr) return;
  const uint32_t view_head = ReadGuestPtr(mem, mgr + 416u, 20u);
  if (!view_head) return;
  out.frame_flags |= SHIFT_FRAME_FLAG_AUTH_ANIM_PGEO | SHIFT_FRAME_FLAG_AUTH_CROWDS;

  constexpr double kMaxDist2 = 1100.0 * 1100.0;
  constexpr double kCrowdMaxDist = 420.0;
  constexpr double kCrowdMaxDist2 = kCrowdMaxDist * kCrowdMaxDist;
  const bool show_extra_crowds = (ReadU8(mem, 0x835A2256u) != 0u);
  uint64_t crowd_hash = 14695981039346656037ull;
  auto hash_mix = [&](uint64_t v) {
    crowd_hash ^= v;
    crowd_hash *= 1099511628211ull;
  };
  auto half_to_float = [](uint16_t h) -> float {
    const uint32_t sign = uint32_t(h & 0x8000u) << 16u;
    const uint32_t exp = (h >> 10u) & 0x1Fu;
    const uint32_t mant = h & 0x03FFu;
    uint32_t bits = 0u;
    if (exp == 0u) {
      bits = sign;
    } else if (exp == 31u) {
      bits = sign | 0x7F800000u | (mant << 13u);
    } else {
      bits = sign | ((exp + 112u) << 23u) | (mant << 13u);
    }
    float f = 0.0f;
    std::memcpy(&f, &bits, sizeof(f));
    return f;
  };

  std::array<uint32_t, 1024> seen_scenes{};
  uint32_t seen_count = 0u;
  auto mark_seen = [&](uint32_t ptr) -> bool {
    if (!ptr || ptr == skip_airborne_scene) return false;
    for (uint32_t i = 0; i < seen_count; ++i) {
      if (seen_scenes[i] == ptr) return false;
    }
    if (seen_count < seen_scenes.size()) seen_scenes[seen_count++] = ptr;
    return true;
  };

  auto emit_kind3_crowd = [&](uint32_t crowd_pgeo) {
    if (!mark_seen(crowd_pgeo) || out.crowd_spectator_count >= SceneSnapshot::kMaxCrowdSpectators) return;
    // Exact TU4 visibility predicates: sub_8246EBF0 (state==1 && active!=0),
    // sub_82476A90 (ref_count>0 || visible!=0), and sub_82ECAB38 (pgeo+52 != 0).
    if (ReadBeU32(mem, crowd_pgeo + 48u) != 1u || ReadU8(mem, crowd_pgeo + 64u) == 0u) return;
    if (ReadBeU32(mem, crowd_pgeo + 108u) == 0u && ReadU8(mem, crowd_pgeo + 53u) == 0u) return;
    if (ReadU8(mem, crowd_pgeo + 52u) == 0u) return;
    const uint32_t data = ReadGuestPtr(mem, crowd_pgeo + 124u, 48u);
    if (!data) return;
    const float bmin_x = ReadBeF32(mem, data + 0u);
    const float bmin_y = ReadBeF32(mem, data + 4u);
    const float bmin_z = ReadBeF32(mem, data + 8u);
    const float bmax_x = ReadBeF32(mem, data + 16u);
    const float bmax_y = ReadBeF32(mem, data + 20u);
    const float bmax_z = ReadBeF32(mem, data + 24u);
    if (!std::isfinite(bmin_x) || !std::isfinite(bmax_x) || !std::isfinite(bmin_z) || !std::isfinite(bmax_z)) return;
    const double tdx = std::max({0.0, double(std::min(bmin_x, bmax_x)) - focus_x,
                                 focus_x - double(std::max(bmin_x, bmax_x))});
    const double tdz = std::max({0.0, double(std::min(bmin_z, bmax_z)) - focus_z,
                                 focus_z - double(std::max(bmin_z, bmax_z))});
    if (tdx * tdx + tdz * tdz > kCrowdMaxDist2) return;

    const float sx = (bmax_x - bmin_x) * (1.0f / 65535.0f);
    const float sy = (bmax_y - bmin_y) * (1.0f / 65535.0f);
    const float sz = (bmax_z - bmin_z) * (1.0f / 65535.0f);
    const uint32_t count = ReadBeU32(mem, data + 32u);
    if (count > 0u && count <= 4096u) {
      const uint32_t rec_ptr = ReadGuestPtr(mem, data + 36u, count * 12u);
      const uint32_t rt_arr = ReadGuestPtr(mem, crowd_pgeo + 148u, count * 12u);
      for (uint32_t j = 0u; rec_ptr && rt_arr && j < count && out.crowd_spectator_count < SceneSnapshot::kMaxCrowdSpectators; ++j) {
        const uint32_t rec = rec_ptr + j * 12u;
        const uint8_t extra_flag = ReadU8(mem, rec + 8u);
        if (extra_flag != 0u && !show_extra_crowds) continue;
        const float px = bmin_x + float(ReadBeU16(mem, rec + 0u)) * sx;
        const float py = bmin_y + float(ReadBeU16(mem, rec + 2u)) * sy;
        const float pz = bmin_z + float(ReadBeU16(mem, rec + 4u)) * sz;
        const double dx = double(px) - focus_x;
        const double dz = double(pz) - focus_z;
        if (dx * dx + dz * dz > kCrowdMaxDist2) continue;

        ShiftCrowdSpectatorState& dst = out.crowd_spectators[out.crowd_spectator_count++];
        dst = {};
        dst.pos[0] = px;
        dst.pos[1] = py;
        dst.pos[2] = pz;
        dst.yaw_rad = float(ReadU8(mem, rec + 6u)) * (6.28318530717958647692f / 255.0f);
        dst.crowd_class = ReadU8(mem, rec + 7u);
        dst.lm_rgb[0] = ReadU8(mem, rec + 9u);
        dst.lm_rgb[1] = ReadU8(mem, rec + 10u);
        dst.lm_rgb[2] = ReadU8(mem, rec + 11u);
        dst.scale = 1.0f;
        if (rt_arr) {
          const float sc = half_to_float(ReadBeU16(mem, rt_arr + j * 12u + 0u));
          if (std::isfinite(sc) && sc > 0.5f && sc < 1.6f) {
            dst.scale = sc;
            dst.flags |= SHIFT_CROWD_FLAG_HAS_SCALE;
          }
          dst.model_seed = ReadU8(mem, rt_arr + j * 12u + 4u);
        }
        hash_mix(uint64_t(std::llround(double(px) * 16.0)) ^ (uint64_t(std::llround(double(pz) * 16.0)) << 24u) ^
                 (uint64_t(dst.crowd_class) << 48u) ^ (uint64_t(dst.model_seed) << 56u));
      }
    }

    const uint32_t walker_count = ReadBeU32(mem, data + 40u);
    if (walker_count > 0u && walker_count <= 256u) {
      const uint32_t walkers = ReadGuestPtr(mem, crowd_pgeo + 152u, walker_count * 80u);
      for (uint32_t w = 0u; walkers && w < walker_count && out.crowd_spectator_count < SceneSnapshot::kMaxCrowdSpectators; ++w) {
        const uint32_t wp = walkers + w * 80u;
        const float wx = ReadBeF32(mem, wp + 0u);
        const float wy = ReadBeF32(mem, wp + 4u);
        const float wz = ReadBeF32(mem, wp + 8u);
        const float fx = ReadBeF32(mem, wp + 16u);
        const float fz = ReadBeF32(mem, wp + 24u);
        if (!std::isfinite(wx) || !std::isfinite(wy) || !std::isfinite(wz)) continue;
        const double dx = double(wx) - focus_x;
        const double dz = double(wz) - focus_z;
        if (dx * dx + dz * dz > kCrowdMaxDist2) continue;

        ShiftCrowdSpectatorState& dst = out.crowd_spectators[out.crowd_spectator_count++];
        dst = {};
        dst.pos[0] = wx;
        dst.pos[1] = wy;
        dst.pos[2] = wz;
        dst.yaw_rad = (std::isfinite(fx) && std::isfinite(fz) && (fx * fx + fz * fz) > 1e-6f) ? std::atan2(fx, fz) : 0.0f;
        dst.scale = 1.0f;
        dst.crowd_class = 3u;  // 004 Walkers (0-based index 3 in spectators.xml)
        dst.model_seed = uint8_t(w & 0xFFu);
        dst.flags = SHIFT_CROWD_FLAG_WALKER;
        hash_mix(uint64_t(std::llround(double(wx) * 16.0)) ^ (uint64_t(std::llround(double(wz) * 16.0)) << 24u) ^
                 (uint64_t(w) << 48u) ^ 0x57414C4Bull);
      }
    }
  };

  auto emit_kind5_scene = [&](uint32_t scene) {
    if (!mark_seen(scene)) return;
    const uint32_t inst_tbl = ReadGuestPtr(mem, scene + 132u, 24u);
    if (!inst_tbl) return;
    const uint32_t dep_arr = ReadGuestPtr(mem, scene + 28u, 4u);
    const uint32_t n_prim = std::min(ReadBeU32(mem, inst_tbl + 0u), 256u);
    const uint32_t prim_desc = (n_prim > 0u) ? ReadGuestPtr(mem, inst_tbl + 16u, n_prim * 128u) : 0u;
    const uint32_t rt_arr = (n_prim > 0u) ? ReadGuestPtr(mem, scene + 136u, n_prim * 80u) : 0u;
    for (uint32_t i = 0u; prim_desc && rt_arr && i < n_prim; ++i) {
      if (out.animated_object_count >= SceneSnapshot::kMaxAnimatedObjects) return;
      if (ReadU8(mem, rt_arr + i * 80u + 37u) != 0u) continue;  // hidden
      float m_scene[16]{};
      ReadBeMat4(mem, prim_desc + i * 128u, m_scene);
      if (!std::isfinite(m_scene[12]) || !std::isfinite(m_scene[14])) continue;
      const double dx = double(m_scene[12]) - focus_x;
      const double dz = double(m_scene[14]) - focus_z;
      if (dx * dx + dz * dz > kMaxDist2) continue;
      const uint32_t rt_obj = ReadGuestPtr(mem, rt_arr + i * 80u + 32u, 112u);
      if (!rt_obj) continue;
      const uint32_t dep_idx = ReadBeU32(mem, prim_desc + i * 128u + 64u);
      char stem[96]{};
      if (dep_arr && dep_idx < 256u) {
        const uint32_t dep_pgeo = ReadGuestPtr(mem, dep_arr + dep_idx * 4u, 128u);
        if (dep_pgeo) ReadPgeoStemFromRuntimeObj(mem, dep_pgeo, stem, sizeof(stem));
      }
      if (stem[0] == '\0') ReadPgeoStemFromRuntimeObj(mem, scene, stem, sizeof(stem));
      if (stem[0] == '\0') continue;
      if (IContainsAscii(stem, "barn_find_")) {
        out.skinned_cutscene_active = true;
        continue;
      }
      EmitRuntimeAnimSceneMeshes(mem, rt_obj, m_scene, stem, 0u, 0.0f, false, out);
    }

    const uint32_t n_sec = std::min(ReadBeU32(mem, inst_tbl + 4u), 256u);
    const uint32_t sec_desc = (n_sec > 0u) ? ReadGuestPtr(mem, inst_tbl + 20u, n_sec * 64u) : 0u;
    const uint32_t rt_arr2 = (n_sec > 0u) ? ReadGuestPtr(mem, scene + 140u, n_sec * 336u) : 0u;
    for (uint32_t i = 0u; sec_desc && rt_arr2 && i < n_sec; ++i) {
      if (out.animated_object_count >= SceneSnapshot::kMaxAnimatedObjects) return;
      const uint32_t rt_obj = ReadGuestPtr(mem, rt_arr2 + i * 336u + 292u, 112u);
      if (!rt_obj) continue;
      const uint32_t slot = ReadBeU32(mem, rt_obj + 44u);
      if (slot >= 3u) continue;
      float m_scene[16]{};
      ReadBeMat4(mem, rt_arr2 + i * 336u + slot * 112u, m_scene);
      if (!std::isfinite(m_scene[12]) || !std::isfinite(m_scene[14])) continue;
      const double dx = double(m_scene[12]) - focus_x;
      const double dz = double(m_scene[14]) - focus_z;
      if (dx * dx + dz * dz > kMaxDist2) continue;
      const uint32_t dep_idx = ReadBeU32(mem, sec_desc + i * 64u + 8u);
      char stem[96]{};
      if (dep_arr && dep_idx < 256u) {
        const uint32_t dep_pgeo = ReadGuestPtr(mem, dep_arr + dep_idx * 4u, 128u);
        if (dep_pgeo) ReadPgeoStemFromRuntimeObj(mem, dep_pgeo, stem, sizeof(stem));
      }
      if (stem[0] == '\0') continue;
      EmitRuntimeAnimSceneMeshes(mem, rt_obj, m_scene, stem, 0u, 0.0f, false, out);
    }
  };

  auto emit_kind4_object = [&](uint32_t obj_pgeo) {
    if (!mark_seen(obj_pgeo) || out.animated_object_count >= SceneSnapshot::kMaxAnimatedObjects) return;
    char stem[96]{};
    ReadPgeoStemFromRuntimeObj(mem, obj_pgeo, stem, sizeof(stem));
    if (stem[0] == '\0') return;
    if (IContainsAscii(stem, "barn_find_")) {
      out.skinned_cutscene_active = true;
      return;
    }
    const uint32_t rt_obj = ReadGuestPtr(mem, obj_pgeo + 132u, 112u);
    if (!rt_obj) return;
    float m_ident[16] = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
                         0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
    EmitRuntimeAnimSceneMeshes(mem, rt_obj, m_ident, stem, 0u, 0.0f, false, out);
  };

  uint32_t vnode = ReadGuestPtr(mem, view_head + 0u, 20u);
  for (uint32_t vguard = 0u; vnode && vnode != view_head && vguard < 8u; ++vguard) {
    const uint32_t scene_ctx = ReadGuestPtr(mem, vnode + 16u, 2940u);
    if (scene_ctx) {
      // Static world .pgeo tile vector (stride 20 B at scene_ctx + 2876..2880).
      const uint32_t beg = ReadGuestPtr(mem, scene_ctx + 2876u, 20u);
      const uint32_t end = ReadBeU32(mem, scene_ctx + 2880u);
      if (beg && end > beg && (end - beg) <= 4096u * 20u) {
        const uint32_t count = (end - beg) / 20u;
        for (uint32_t i = 0u; i < count; ++i) {
          const uint32_t ent = beg + i * 20u;
          if (ReadU8(mem, ent + 10u) == 0u) continue;
          const uint32_t pgeo = ReadGuestPtr(mem, ent + 16u, 156u);
          if (!pgeo) continue;
          const uint32_t hdr = ReadGuestPtr(mem, pgeo + 4u, 64u);
          if (!hdr) continue;
          const uint32_t kind = ReadBeU32(mem, hdr + 48u);
          if (kind == 5u) emit_kind5_scene(pgeo);
          else if (kind == 4u) emit_kind4_object(pgeo);
          else if (kind == 3u) emit_kind3_crowd(pgeo);
        }
      }
      // Dynamic animated-object handle list (sentinel at scene_ctx + 2916).
      const uint32_t dhead = ReadGuestPtr(mem, scene_ctx + 2916u, 12u);
      uint32_t dnode = dhead ? ReadGuestPtr(mem, dhead + 0u, 12u) : 0u;
      for (uint32_t dguard = 0u; dnode && dnode != dhead && dguard < 512u; ++dguard) {
        const uint32_t ao_h = ReadGuestPtr(mem, dnode + 8u, 100u);
        const uint32_t ao_kind = ao_h ? ReadBeU32(mem, ao_h + 84u) : 0u;
        if (ao_h && (ao_kind == 5u || ao_kind == 4u || ao_kind == 3u) && ReadU8(mem, ao_h + 92u) == 0u) {
          const uint32_t hwrap = ReadGuestPtr(mem, ao_h + 88u, 12u);
          const uint32_t pgeo = hwrap ? ReadGuestPtr(mem, hwrap + 8u, 156u) : 0u;
          const uint32_t hdr = pgeo ? ReadGuestPtr(mem, pgeo + 4u, 64u) : 0u;
          const uint32_t kind = hdr ? ReadBeU32(mem, hdr + 48u) : 0u;
          if (kind == 5u) emit_kind5_scene(pgeo);
          else if (kind == 4u) emit_kind4_object(pgeo);
          else if (kind == 3u) emit_kind3_crowd(pgeo);
        }
        dnode = ReadGuestPtr(mem, dnode + 0u, 12u);
      }
    }
    vnode = ReadGuestPtr(mem, vnode + 0u, 20u);
  }
  out.crowd_layout_hash = crowd_hash ^ (uint64_t(out.crowd_spectator_count) << 32u);
}

// TU4 CSkidMarks static global at 0x833D5D50:
//   +11192: vb_ptr (9000 verts x 28 B: pos[3], u, v, tc_z, D3DCOLOR argb)
//   +11212: ib_ptr (16000 uint16 indices, D3DPT_QUADLIST)
//   +75256: used_quad_count
//   +87484: ib_read (0..15996, step 4)
//   +87488: ib_write (0..15996, step 4)
void ProbeWorldSkidmarks(rex::memory::Memory* mem, SceneSnapshot& out) {
  out.skid_quad_count = 0u;
  out.skid_layout_hash = 0u;
  if (!mem || !pinyon_shift::fh1::kTitleUpdateV4) return;
  constexpr uint32_t kSkidBase = 0x833D5D50u;
  constexpr uint32_t kMaxVbVerts = 9000u;
  constexpr uint32_t kMaxIbIndices = 16000u;
  constexpr uint32_t kVbStride = 28u;
  if (!GuestReadable(mem, kSkidBase, 87492u)) return;
  const uint32_t vb_ptr = ReadGuestPtr(mem, kSkidBase + 11192u, kMaxVbVerts * kVbStride);
  const uint32_t ib_ptr = ReadGuestPtr(mem, kSkidBase + 11212u, kMaxIbIndices * 2u);
  if (!vb_ptr || !ib_ptr) return;

  out.frame_flags |= SHIFT_FRAME_FLAG_AUTH_SKIDMARKS;
  const uint32_t used_quads = ReadBeU32(mem, kSkidBase + 75256u);
  const uint32_t ib_read = ReadBeU32(mem, kSkidBase + 87484u);
  const uint32_t ib_write = ReadBeU32(mem, kSkidBase + 87488u);
  if (used_quads == 0u || ib_read > kMaxIbIndices || ib_write > kMaxIbIndices ||
      (ib_read & 3u) != 0u || (ib_write & 3u) != 0u) {
    return;
  }

  uint64_t h = 14695981039346656037ull;
  auto mix_u32 = [&](uint32_t v) {
    h ^= uint64_t(v);
    h *= 1099511628211ull;
  };
  auto emit_range = [&](uint32_t start_idx, uint32_t end_idx) {
    for (uint32_t idx = start_idx;
         idx + 4u <= end_idx && out.skid_quad_count < SceneSnapshot::kMaxSkidQuads; idx += 4u) {
      const uint16_t vi[4] = {
          ReadBeU16(mem, ib_ptr + (idx + 0u) * 2u),
          ReadBeU16(mem, ib_ptr + (idx + 1u) * 2u),
          ReadBeU16(mem, ib_ptr + (idx + 2u) * 2u),
          ReadBeU16(mem, ib_ptr + (idx + 3u) * 2u),
      };
      if (vi[0] >= kMaxVbVerts || vi[1] >= kMaxVbVerts || vi[2] >= kMaxVbVerts || vi[3] >= kMaxVbVerts) continue;
      ShiftSkidQuadState& q = out.skid_quads[out.skid_quad_count];
      bool ok = true;
      for (int k = 0; k < 4; ++k) {
        const uint32_t vaddr = vb_ptr + uint32_t(vi[k]) * kVbStride;
        q.v[k].pos[0] = ReadBeF32(mem, vaddr + 0u);
        q.v[k].pos[1] = ReadBeF32(mem, vaddr + 4u);
        q.v[k].pos[2] = ReadBeF32(mem, vaddr + 8u);
        q.v[k].u = ReadBeF32(mem, vaddr + 12u);
        q.v[k].v = ReadBeF32(mem, vaddr + 16u);
        q.v[k].argb = ReadBeU32(mem, vaddr + 24u);
        if (!std::isfinite(q.v[k].pos[0]) || !std::isfinite(q.v[k].pos[1]) || !std::isfinite(q.v[k].pos[2]) ||
            !std::isfinite(q.v[k].u) || !std::isfinite(q.v[k].v)) {
          ok = false;
          break;
        }
      }
      if (!ok) continue;
      mix_u32(uint32_t(vi[0]) | (uint32_t(vi[2]) << 16u));
      mix_u32(q.v[0].argb ^ q.v[2].argb);
      mix_u32(uint32_t(std::llround(double(q.v[0].pos[0]) * 100.0)) ^
              uint32_t(std::llround(double(q.v[0].pos[2]) * 100.0)));
      ++out.skid_quad_count;
    }
  };
  if (ib_read < ib_write) {
    emit_range(ib_read, ib_write);
  } else {
    emit_range(ib_read, kMaxIbIndices);
    if (ib_write > 0u) emit_range(0u, ib_write);
  }
  out.skid_layout_hash = h ^ (uint64_t(out.skid_quad_count) << 32u) ^ (uint64_t(ib_read) << 16u) ^ uint64_t(ib_write);
}

// TU4 CParticleManagerComponent -> embedded CParticleSystemManagerNew (+16) ->
std::atomic<uint32_t> g_observed_particle_mgr{0u};

// TU4 CParticleManagerComponent (8848 B, vtable 0x82001E8C / base 0x82256574):
//   Observed live from sub_82DCDA80 (CParticleSystemManagerNew update job, r4 = comp + 16)
//   and sub_82EAC430 (factory returning comp), cleared on sub_82EABD18 (~CParticleManagerComponent).
//   comp + 16: embedded CParticleSystemManagerNew -> +8032 std::map<std::string, CParticleEmitter*>
//   CParticleEmitter -> 64-byte CParticle ring buffer (+40..+56).
void ProbeWorldParticles(rex::memory::Memory* mem, SceneSnapshot& out) {
  out.particle_emitter_count = 0u;
  out.particle_count = 0u;
  out.particle_layout_hash = 0u;
  if (!mem || !pinyon_shift::fh1::kTitleUpdateV4) return;

  uint32_t pmgr = g_observed_particle_mgr.load(std::memory_order_acquire);
  uint32_t comp = 0u;
  if (pmgr >= 16u && GuestReadable(mem, pmgr - 16u, 8848u)) {
    const uint32_t cand_comp = pmgr - 16u;
    const uint32_t vt = ReadBeU32(mem, cand_comp + 0u);
    if (vt == 0x82001E8Cu || vt == 0x82256574u) {
      comp = cand_comp;
    } else {
      pmgr = 0u;
    }
  } else {
    pmgr = 0u;
  }
  if (!comp) {
    static uint32_t s_miss_logs = 0u;
    if (++s_miss_logs == 60u) {
      REXLOG_INFO("forzatech_bridge: ProbeWorldParticles waiting for observed CParticleSystemManagerNew (addr=0x{:08X})",
                  g_observed_particle_mgr.load(std::memory_order_relaxed));
    }
    return;
  }
  {
    static uint32_t s_logged_comp = 0u;
    if (s_logged_comp != comp) {
      s_logged_comp = comp;
      REXLOG_INFO("forzatech_bridge: ProbeWorldParticles bound CParticleManagerComponent=0x{:08X} (pmgr=0x{:08X}, vtable=0x{:08X})",
                  comp, pmgr, ReadBeU32(mem, comp + 0u));
    }
  }

  out.frame_flags |= SHIFT_FRAME_FLAG_AUTH_PARTICLES;
  const uint32_t em_head = ReadGuestPtr(mem, pmgr + 8036u, 48u);
  if (!em_head) return;
  const uint32_t em_root = ReadGuestPtr(mem, em_head + 4u, 48u);
  if (!em_root || em_root == em_head) return;

  auto half_to_float = [](uint16_t h) -> float {
    const uint32_t sign = uint32_t(h & 0x8000u) << 16u;
    const uint32_t exp = (h >> 10u) & 0x1Fu;
    const uint32_t mant = h & 0x03FFu;
    uint32_t bits = 0u;
    if (exp == 0u) {
      bits = sign;
    } else if (exp == 31u) {
      bits = sign | 0x7F800000u | (mant << 13u);
    } else {
      bits = sign | ((exp + 112u) << 23u) | (mant << 13u);
    }
    float f = 0.0f;
    std::memcpy(&f, &bits, sizeof(f));
    return f;
  };

  uint64_t h = 14695981039346656037ull;
  auto mix = [&](uint64_t v) {
    h ^= v;
    h *= 1099511628211ull;
  };

  uint32_t stack[128]{};
  uint32_t sp = 0u;
  stack[sp++] = em_root;
  for (uint32_t guard = 0u; sp > 0u && guard < 512u; ++guard) {
    const uint32_t node = stack[--sp];
    if (!node || node == em_head || ReadU8(mem, node + 45u) != 0u) continue;
    const uint32_t r = ReadGuestPtr(mem, node + 8u, 48u);
    const uint32_t l = ReadGuestPtr(mem, node + 0u, 48u);
    if (r && r != em_head && sp < 128u) stack[sp++] = r;
    if (l && l != em_head && sp < 128u) stack[sp++] = l;

    if (out.particle_emitter_count >= SceneSnapshot::kMaxParticleEmitters ||
        out.particle_count >= SceneSnapshot::kMaxParticles) {
      continue;
    }
    const uint32_t em = ReadGuestPtr(mem, node + 40u, 624u);
    if (!em) continue;
    if (!ReadGuestPtr(mem, em + 36u, 4u) || ReadBeU32(mem, em + 104u) == 0u) continue;
    const uint32_t data_ptr = ReadBeU32(mem, em + 40u);
    const uint32_t rb_head = ReadBeU32(mem, em + 48u);
    const uint32_t rb_cap = ReadBeU32(mem, em + 52u);
    const uint32_t rb_count = ReadBeU32(mem, em + 56u);
    if (!data_ptr || rb_cap == 0u || rb_cap > 4096u || rb_count == 0u) continue;
    if (!GuestReadable(mem, data_ptr, rb_cap * 64u)) continue;

    char eff_name[48]{};
    ReadGuestMsvcString(mem, node + 12u, eff_name, sizeof(eff_name));
    if (eff_name[0] == '\0') continue;

    const uint32_t first_p = out.particle_count;
    const uint32_t n_check = std::min(rb_count, rb_cap);
    for (uint32_t i = 0u; i < n_check && out.particle_count < SceneSnapshot::kMaxParticles; ++i) {
      const uint32_t slot = (rb_head + i) % rb_cap;
      const uint32_t paddr = data_ptr + slot * 64u;
      if ((ReadU8(mem, paddr + 60u) & 3u) != 3u) continue;
      ShiftParticleState ps{};
      ps.pos[0] = ReadBeF32(mem, paddr + 0u);
      ps.pos[1] = ReadBeF32(mem, paddr + 4u);
      ps.pos[2] = ReadBeF32(mem, paddr + 8u);
      ps.vel[0] = half_to_float(ReadBeU16(mem, paddr + 16u));
      ps.vel[1] = half_to_float(ReadBeU16(mem, paddr + 18u));
      ps.vel[2] = half_to_float(ReadBeU16(mem, paddr + 20u));
      ps.size_x = half_to_float(ReadBeU16(mem, paddr + 32u));
      ps.size_y = half_to_float(ReadBeU16(mem, paddr + 34u));
      ps.age_sec = half_to_float(ReadBeU16(mem, paddr + 36u));
      ps.rand_seed = half_to_float(ReadBeU16(mem, paddr + 38u));
      ps.lifetime_sec = half_to_float(ReadBeU16(mem, paddr + 40u));
      ps.rotation_rad = half_to_float(ReadBeU16(mem, paddr + 54u));
      if (!std::isfinite(ps.pos[0]) || !std::isfinite(ps.pos[1]) || !std::isfinite(ps.pos[2]) ||
          !std::isfinite(ps.lifetime_sec) || ps.lifetime_sec <= 1e-4f) {
        continue;
      }
      out.particles[out.particle_count++] = ps;
      mix(uint64_t(std::llround(double(ps.pos[0]) * 16.0)));
      mix(uint64_t(std::llround(double(ps.age_sec) * 256.0)));
    }
    const uint32_t emitted = out.particle_count - first_p;
    if (emitted > 0u) {
      ShiftParticleEmitterState& es = out.particle_emitters[out.particle_emitter_count++];
      es = {};
      std::memcpy(es.effect_name, eff_name, sizeof(es.effect_name));
      es.first_particle = first_p;
      es.particle_count = emitted;
      if (ReadU8(mem, em + 536u) != 0u) {
        es.flags |= SHIFT_PARTICLE_EMITTER_LOCAL_SPACE;
        ReadBeMat4(mem, em + 544u, es.world_mat);
      }
      mix(uint64_t(emitted) | (uint64_t(first_p) << 16u));
    }
  }
  out.particle_layout_hash =
      h ^ (uint64_t(out.particle_count) << 32u) ^ (uint64_t(out.particle_emitter_count) << 16u);
  {
    static uint32_t s_peak_particles = 0u;
    if (out.particle_count > s_peak_particles) {
      s_peak_particles = out.particle_count;
      REXLOG_INFO("forzatech_bridge: ProbeWorldParticles live peak={} across {} emitters (first={})",
                  out.particle_count, out.particle_emitter_count,
                  out.particle_emitter_count > 0u ? out.particle_emitters[0].effect_name : "");
    }
  }
}

bool ProbeAirborneShowcase(rex::memory::Memory* mem, uint32_t* out_scene_ptr, SceneSnapshot& out) {
  if (!mem || out.animated_object_count >= SceneSnapshot::kMaxAnimatedObjects) return false;
  const uint32_t comp_slot = pinyon_shift::fh1::kTitleUpdateV4 ? 0x833ED764u : 0x832FEBF4u;
  if (comp_slot == 0u) return false;
  const uint32_t comp = ReadGuestPtr(mem, comp_slot, 616u);
  if (!comp) return false;
  const int32_t active_event_id = int32_t(ReadBeU32(mem, comp + 600u));
  if (active_event_id < 0) return false;

  char obj_name[96]{};
  ReadGuestMsvcString(mem, comp + 380u, obj_name, sizeof(obj_name));
  // Strip trailing ".pgeo" (case-insensitive) for Shift Engine catalog lookup.
  const size_t nlen = std::strlen(obj_name);
  if (nlen > 5u) {
    const char* ext = obj_name + (nlen - 5u);
    if ((ext[0] == '.') && (ext[1] == 'p' || ext[1] == 'P') && (ext[2] == 'g' || ext[2] == 'G') &&
        (ext[3] == 'e' || ext[3] == 'E') && (ext[4] == 'o' || ext[4] == 'O')) {
      obj_name[nlen - 5u] = '\0';
    }
  }

  uint8_t sc_kind = 0u;
  if (IContainsAscii(obj_name, "biplane") || active_event_id == 172 || active_event_id == 246) {
    sc_kind = 2u;
  } else if (IContainsAscii(obj_name, "p51") || IContainsAscii(obj_name, "mustang") ||
             IContainsAscii(obj_name, "timed_event") || active_event_id == 101 ||
             active_event_id == 222) {
    sc_kind = 3u;
  } else if (IContainsAscii(obj_name, "heli") || IContainsAscii(obj_name, "chopper") ||
             active_event_id == 168 || active_event_id == 220) {
    sc_kind = 1u;
  } else if (IContainsAscii(obj_name, "balloon") || active_event_id == 223) {
    sc_kind = 4u;
  }
  if (sc_kind == 0u && obj_name[0] == '\0') return true;
  if (sc_kind == 0u) sc_kind = 3u;

  const float raw_anim_t = ReadBeF32(mem, comp + 520u);
  const float anim_t = (std::isfinite(raw_anim_t) && raw_anim_t >= 0.0f) ? raw_anim_t : 0.0f;

  // Primary path: read exact per-mesh Granny2 M_comp[m] * M_scene transforms from CRuntimeAnimatedScene.
  if (ProbeAirborneRuntimeMeshes(mem, comp, obj_name, sc_kind, anim_t, out_scene_ptr, out)) {
    return true;
  }

  // Fallback path if runtime scene is not populated yet: check comp + 448 world matrix.
  float rx[3] = {ReadBeF32(mem, comp + 448u), ReadBeF32(mem, comp + 452u),
                 ReadBeF32(mem, comp + 456u)};
  float ry[3] = {ReadBeF32(mem, comp + 464u), ReadBeF32(mem, comp + 468u),
                 ReadBeF32(mem, comp + 472u)};
  float rz[3] = {ReadBeF32(mem, comp + 480u), ReadBeF32(mem, comp + 484u),
                 ReadBeF32(mem, comp + 488u)};
  const float px = ReadBeF32(mem, comp + 496u);
  const float py = ReadBeF32(mem, comp + 500u);
  const float pz = ReadBeF32(mem, comp + 504u);
  auto finite3 = [](const float v[3]) {
    return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
  };
  auto norm_row = [](float v[3]) -> bool {
    const float l2 = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
    if (l2 < 1e-4f || l2 > 100.0f) return false;
    const float inv = 1.0f / std::sqrt(l2);
    v[0] *= inv;
    v[1] *= inv;
    v[2] *= inv;
    return true;
  };
  const double pos_len2 = double(px) * px + double(py) * py + double(pz) * pz;
  if (finite3(rx) && finite3(ry) && finite3(rz) && std::isfinite(px) && std::isfinite(py) &&
      std::isfinite(pz) && pos_len2 >= 1.0 && pos_len2 <= 1.0e11 &&
      norm_row(rx) && norm_row(ry) && norm_row(rz)) {
    ShiftAnimatedObjectState& ao = out.animated_objects[out.animated_object_count++];
    ao = {};
    ao.kind = sc_kind;
    ao.scale = 1.0f;
    ao.anim_time_s = anim_t;
    ao.instance_id = (uint64_t(comp) << 16);
    std::snprintf(ao.pgeo_name, sizeof(ao.pgeo_name), "%s", obj_name);
    ao.pos[0] = double(px);
    ao.pos[1] = double(py);
    ao.pos[2] = double(pz);
    BasisRowsToQuat(rx, ry, rz, ao.quat);

    pinyon_shift::native_audio::forzatech_audio_bridge::ShowcaseAudioInput sai{};
    sai.active = true;
    sai.kind = (sc_kind == 1u) ? 4u : ((sc_kind == 2u) ? 3u : ((sc_kind == 4u) ? 1u : 0u));
    sai.position[0] = px;
    sai.position[1] = py;
    sai.position[2] = pz;
    const float cruise_mps = (sc_kind == 4u) ? 12.0f : ((sc_kind == 1u) ? 45.0f : 70.0f);
    sai.velocity[0] = rz[0] * cruise_mps;
    sai.velocity[1] = rz[1] * cruise_mps;
    sai.velocity[2] = rz[2] * cruise_mps;
    sai.speed_mps = cruise_mps;
    pinyon_shift::native_audio::forzatech_audio_bridge::PushShowcase(sai);
  }
  // Always return true when an airborne challenge event is active so the CRaceStatistics
  // fallback never spawns a wrong Chopper during pre-race countdown.
  return true;
}

ShiftNativeGraphicsDesc BuildNativeGraphicsDesc() {
  ShiftNativeGraphicsDesc d{};
  d.struct_size = sizeof(ShiftNativeGraphicsDesc);
  const uint8_t q = uint8_t(REXCVAR_GET(pinyon_shift_native_renderer_quality));
  d.quality_preset = q;
  d.apply_overrides = (q == SHIFT_RENDER_QUALITY_CUSTOM) ? 1u : 0u;
  d.msaa = uint8_t(EffectiveNativeMsaa());
  d.shadow_size = REXCVAR_GET(pinyon_shift_native_renderer_shadow_size);
  d.shadow_cascades = uint8_t(REXCVAR_GET(pinyon_shift_native_renderer_shadow_cascades));
  d.anisotropy = float(REXCVAR_GET(pinyon_shift_native_anisotropy));
  d.mip_bias = float(REXCVAR_GET(pinyon_shift_native_mip_bias));
  d.texture_cap = uint8_t(REXCVAR_GET(pinyon_shift_native_texture_cap));
  d.ssao = uint8_t(REXCVAR_GET(pinyon_shift_native_ssao));
  d.contact_shadows = REXCVAR_GET(pinyon_shift_native_contact_shadows) ? 1u : 0u;
  d.ssr = uint8_t(REXCVAR_GET(pinyon_shift_native_ssr));
  d.volumetric_fog = uint8_t(REXCVAR_GET(pinyon_shift_native_volumetric_fog));
  d.shadow_pcss = REXCVAR_GET(pinyon_shift_native_shadow_pcss) ? 1u : 0u;
  d.shadow_distance = uint8_t(REXCVAR_GET(pinyon_shift_native_shadow_distance));
  d.velocity_blur = uint8_t(REXCVAR_GET(pinyon_shift_native_velocity_blur));
  d.vrs = REXCVAR_GET(pinyon_shift_native_vrs) ? 1u : 0u;
  d.tonemapper = uint8_t(REXCVAR_GET(pinyon_shift_native_tonemapper));
  d.car_detail = REXCVAR_GET(pinyon_shift_native_car_detail) ? 1u : 0u;
  d.hex_tiling = REXCVAR_GET(pinyon_shift_native_hex_tiling) ? 1u : 0u;
  d.model_lod = uint8_t(REXCVAR_GET(pinyon_shift_native_model_lod));
  d.draw_distance = uint8_t(REXCVAR_GET(pinyon_shift_native_draw_distance));
  d.max_lod = REXCVAR_GET(pinyon_shift_native_max_lod) ? 1u : 0u;
  d.rt_mode = uint8_t(REXCVAR_GET(pinyon_shift_native_renderer_rt));
  d.rt_bounces = uint8_t(REXCVAR_GET(pinyon_shift_native_rt_bounces));
  d.rt_spp = uint8_t(REXCVAR_GET(pinyon_shift_native_rt_spp));
  d.rt_denoise = REXCVAR_GET(pinyon_shift_native_rt_denoise) ? 1u : 0u;
  return d;
}

class BridgeState {
 public:
  static constexpr uint32_t kRingSize = 8;
  static constexpr uint32_t kTargetSlots = 3;

  void Install(rex::system::IGraphicsSystem* gs, const MountConfig& mount) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      mount_ = mount;
      graphics_system_ = gs;
    }
    if (!gs) return;
    rex::system::NativeSceneBridge bridge{};
    bridge.user = this;
    bridge.on_device_ready = &OnDeviceReadyThunk;
    bridge.on_device_shutdown = &OnDeviceShutdownThunk;
    bridge.on_prepare_swap = &OnPrepareSwapThunk;
    bridge.on_finish_swap = &OnFinishSwapThunk;
    gs->SetNativeSceneBridge(&bridge);
  }

  void Uninstall(rex::system::IGraphicsSystem* gs) {
    shutting_down_.store(true, std::memory_order_release);
    g_renderer_ready.store(false, std::memory_order_release);
    g_bypass_active.store(false, std::memory_order_release);
    g_full_bypass_active.store(false, std::memory_order_release);
    if (gs) {
      gs->SetNativeFullBypassActive(false);
      gs->SetNative3dBypassActive(false);
      gs->SetNativeSceneBridge(nullptr);
    }
    JoinInitThread();
    JoinPrimeThread();
    // Avoid blocking the UI thread in vkDeviceWaitIdle while VulkanPresenter
    // is still submitting FIFO presents against the live swapchain (which can
    // deadlock with Windows DWM during OnWindowCloseRequested). OnDeviceShutdown
    // tears down Vulkan objects once the command processor has stopped.
    if (!gs) {
      std::lock_guard<std::mutex> lock(mutex_);
      ShutdownRendererLocked();
    }
    graphics_system_ = nullptr;
    const uint64_t skipped_cb = g_bypassed_cmdbufs.load(std::memory_order_relaxed);
    if (skipped_cb > 0u) {
      REXLOG_INFO("ForzaTech native renderer bypassed {} guest RunCommandBuffer calls", skipped_cb);
    }
  }

  void ObserveVdSwap(uint64_t seq) {
    const bool cap_active = (dual_cap_state_.load(std::memory_order_acquire) != 0u);
    const uint32_t compare_mode = cap_active ? 3u : REXCVAR_GET(pinyon_shift_native_renderer_compare);
    const bool want_native =
        cap_active || (REXCVAR_GET(pinyon_shift_native_renderer) == "native") || compare_mode != 0u;
    const bool want_audio = REXCVAR_GET(pinyon_shift_native_audio);
    if (!want_native && !want_audio) {
      if (g_bypass_active.load(std::memory_order_acquire) && has_last_valid_snap_) {
        exit_hold_until_seq_.store(seq, std::memory_order_release);
        if (g_full_bypass_active.load(std::memory_order_acquire)) {
          stage4_exit_hold_seq_.store(seq, std::memory_order_release);
        }
      }
      SetBypassState(false, false);
      pinyon_shift::native_audio::forzatech_audio_bridge::NotifyNotDriving();
      pinyon_shift::diagnostics::RecordProfilerFrame(seq, 0.0f, false);
      return;
    }
    if (want_native && !g_renderer_ready.load(std::memory_order_acquire) &&
        !init_started_.load(std::memory_order_acquire) &&
        !shutting_down_.load(std::memory_order_acquire)) {
      MaybeStartAsyncInit();
    }
    if (want_native && g_renderer_ready.load(std::memory_order_acquire) &&
        !scene_primed_.load(std::memory_order_acquire)) {
      ProbeGuestSpawnForPriming();
    }
    MaybeReleaseHeldLoadingScreen();
    const uint32_t slot = ring_write_.load(std::memory_order_relaxed) & (kRingSize - 1u);
    SceneSnapshot& snap = ring_[slot];
    snap.ResetHeader(seq);
    const auto ct0 = std::chrono::steady_clock::now();
    CaptureGuestScene(snap);
    const double cap_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - ct0).count();
    last_capture_ms_.store(cap_ms, std::memory_order_relaxed);
    if (!want_native) {
      if (g_bypass_active.load(std::memory_order_acquire) && has_last_valid_snap_) {
        exit_hold_until_seq_.store(seq, std::memory_order_release);
        if (g_full_bypass_active.load(std::memory_order_acquire)) {
          stage4_exit_hold_seq_.store(seq, std::memory_order_release);
        }
      }
      SetBypassState(false, false);
      pinyon_shift::diagnostics::RecordProfilerFrame(seq, float(cap_ms), false);
      return;
    }
    ring_write_.fetch_add(1u, std::memory_order_release);

    // Background spawn priming: as soon as we know the real save world/XYZ/player car
    // (even while LoadGame != 22 is still fading/loading on Xenos), stream that exact
    // location and player car asynchronously so Native Frame 0 has zero void/pop-in.
    if (g_renderer_ready.load(std::memory_order_acquire) &&
        (snap.car_count > 0u || snap.valid_3d)) {
      bool want_showroom = false;
      bool want_thumb = false;
      const char* want_world = ResolveWorldName(snap.track_id, want_showroom, want_thumb);
      const bool world_mismatch = want_world && (snap.track_id != 0u) &&
                                  !active_world_name_.empty() && active_world_name_ != want_world;
      if (want_world && (!scene_primed_.load(std::memory_order_acquire) || world_mismatch)) {
        if (world_mismatch) {
          scene_primed_.store(false, std::memory_order_release);
        }
        const double fx = snap.car_count > 0u ? snap.cars[0].position[0] : snap.eye_d[0];
        const double fz = snap.car_count > 0u ? snap.cars[0].position[2] : snap.eye_d[2];
        const int32_t cid = snap.car_count > 0u ? snap.cars[0].car_id : 0;
        const char* mname = snap.car_count > 0u ? snap.cars[0].media_name : nullptr;
        const uint64_t sid = snap.car_count > 0u ? snap.cars[0].stable_id : 0u;
        MaybeStartPrimeSpawn(want_world, fx, fz, cid, mname, sid);
      }
    }

    // Once world chunks + player car are primed during the loading screen, switch
    // to Native on Frame 0 (entry_stable_frames_ >= 1) for zero Xenos Free-Roam frames.
    const bool ready_for_native = g_renderer_ready.load(std::memory_order_acquire) &&
                                  scene_primed_.load(std::memory_order_acquire);
    if (snap.valid_3d && ready_for_native) {
      if (entry_stable_frames_ < 4u) ++entry_stable_frames_;
    } else {
      entry_stable_frames_ = 0u;
    }
    const bool want_native_present =
        snap.valid_3d && ready_for_native && (entry_stable_frames_ >= 1u);
    const bool can_bypass =
        (compare_mode == 0u || compare_mode == 4u || compare_mode == 5u) && want_native_present;
    const bool was_bypass = g_bypass_active.load(std::memory_order_acquire);
    if (was_bypass && !can_bypass) {
      // Hold native presentation for the already-bypassed frame while Xenos draws a fresh
      // swap_texture_view on this frame, preventing a 1-frame stale/black Xenos flash.
      exit_hold_until_seq_.store(seq, std::memory_order_release);
    }
    if (!was_bypass && can_bypass) {
      if (!had_native_activation_yet_) {
        reset_exposure_on_reentry_.store(true, std::memory_order_release);
      }
      pinyon_shift::diagnostics::RecordEvent(
          "native_renderer.active",
          {{"frame_seq", std::to_string(seq)},
           {"xenos_3d_frames_before_native", std::to_string(xenos_3d_frames_before_native_)}});
    } else if (!can_bypass && snap.valid_3d && compare_mode == 0u &&
               !had_native_activation_yet_) {
      ++xenos_3d_frames_before_native_;
    }
    if (can_bypass) had_native_activation_yet_ = true;
    const bool stage4_eligible =
        can_bypass && (compare_mode == 0u) &&
        REXCVAR_GET(pinyon_shift_native_renderer_bypass_stage) >= 4u &&
        snap.pure_driving_stage4;
    // Wait 15 stable pure-driving frames before activating Stage 4 so the first
    // freeroam frame finishes guest D3D/UI4 initialization; exit Stage 4 in 0 frames
    // with a 1-frame Native HUD hold while Xenos refreshes hud_trans_view.
    if (stage4_eligible) {
      if (stage4_stable_frames_ < 15u) ++stage4_stable_frames_;
    } else {
      stage4_stable_frames_ = 0u;
    }
    const bool want_full_bypass = stage4_eligible && (stage4_stable_frames_ >= 15u);
    const bool was_full_bypass = g_full_bypass_active.load(std::memory_order_acquire);
    if (was_full_bypass && !want_full_bypass) {
      stage4_exit_hold_seq_.store(seq, std::memory_order_release);
    }
    SetBypassState(can_bypass, want_full_bypass);
    pinyon_shift::diagnostics::RecordProfilerFrame(seq, float(cap_ms), can_bypass);
  }

 private:
  void SetBypassState(bool active, bool full_bypass) {
    const bool prev = g_bypass_active.exchange(active, std::memory_order_acq_rel);
    if (prev != active && graphics_system_) {
      graphics_system_->SetNative3dBypassActive(active);
    }
    const bool eff_full = active && full_bypass;
    const bool prev_full = g_full_bypass_active.exchange(eff_full, std::memory_order_acq_rel);
    if (prev_full != eff_full && graphics_system_) {
      graphics_system_->SetNativeFullBypassActive(eff_full);
    }
  }

  void CaptureGuestScene(SceneSnapshot& out) {
    auto* ks = rex::system::kernel_state();
    auto* mem = ks ? ks->memory() : nullptr;
    if (!mem) return;
    const auto now = std::chrono::steady_clock::now();
    if (!has_clock_) {
      start_time_ = now;
      last_time_ = now;
      has_clock_ = true;
    }
    out.real_time_sec = std::chrono::duration<float>(now - start_time_).count();
    out.dt_sec = std::clamp(std::chrono::duration<float>(now - last_time_).count(), 0.001f, 0.25f);
    last_time_ = now;

    const bool map_active = g_map_view_active.load(std::memory_order_relaxed);
    const bool narrow_view = g_narrow_view.load(std::memory_order_relaxed);
    const bool game_view_active = g_game_view_active.load(std::memory_order_relaxed);
    const bool pause_open = g_pause_menu_open.load(std::memory_order_relaxed);
    if (map_active) {
      had_live_driving_frame_ = false;
      pinyon_shift::native_audio::forzatech_audio_bridge::NotifyNotDriving();
      return;
    }
    // Observe guest CAudioDynamics snapshots (+21244 Gameplay, +21256 VO, +21264 Radio, +21268 SatNav)
    // and CMulliganComponent (+176/+177) so Rewind (Option 4B) and VO/PreEvent ducking (Option 5B)
    // respond on Frame 0 without any extra PPC mid-function hooks.
    uint32_t gameplay_snap = 0u;
    uint32_t vo_snap = 27u;
    uint32_t radio_snap = 36u;
    uint32_t satnav_snap = 38u;
    int32_t all_dyn_snaps[9]{-1, -1, -1, -1, -1, -1, -1, -1, -1};
    bool have_dyn_snaps = false;
    constexpr uint32_t kDynSnapsOffset = pinyon_shift::fh1::kTitleUpdateV4 ? 24428u : 21236u;
    const uint32_t dyn_audio = ReadGuestPtr(mem, FH1_ADDR(0x83439490u) + 4u, kDynSnapsOffset + 40u);
    if (dyn_audio) {
      for (int g = 0; g < 9; ++g) {
        all_dyn_snaps[g] = int32_t(ReadBeU32(mem, dyn_audio + kDynSnapsOffset + uint32_t(g) * 4u));
      }
      have_dyn_snaps = true;
      gameplay_snap = uint32_t(all_dyn_snaps[2]);
      vo_snap = uint32_t(all_dyn_snaps[5]);
      radio_snap = uint32_t(all_dyn_snaps[7]);
      satnav_snap = uint32_t(all_dyn_snaps[8]);
    }
    bool mulligan_active = false;
    {
      constexpr uint32_t kMulliganAddr = pinyon_shift::fh1::kTitleUpdateV4 ? 0x833EDA3Cu : 0x832FEEACu;
      const uint32_t mulligan = ReadGuestPtr(mem, kMulliganAddr, 184u);
      if (mulligan) {
        mulligan_active = (ReadU8(mem, mulligan + 176u) != 0u) ||
                          (ReadU8(mem, mulligan + 177u) != 0u);
      }
    }
    const bool rewind_active = (gameplay_snap == 8u) || mulligan_active;
    const bool pre_event_active = (gameplay_snap == 5u);
    const bool vo_duck_active =
        (vo_snap == 26u || vo_snap == 28u || vo_snap == 29u || radio_snap == 34u ||
         radio_snap == 35u || satnav_snap == 37u);

    const uint32_t holder = ReadGuestPtr(mem, FH1_ADDR(0x832DF024u), 608u);
    const uint32_t manager = holder ? ReadGuestPtr(mem, holder + 4, 56) : 0;
    const uint32_t world = manager ? ReadGuestPtr(mem, manager + 4, 0x104) : 0;
    // Bridge live guest screen fade RGBA (render_thread + 5840 / 0x16D0) and COpenWorldReverb tunnel_blend.
    if (holder) {
      const uint32_t render_thread = ReadGuestPtr(mem, holder + 600u, 5856u);
      if (render_thread) {
        const float fr = ReadBeF32(mem, render_thread + 5840u);
        const float fg = ReadBeF32(mem, render_thread + 5844u);
        const float fb = ReadBeF32(mem, render_thread + 5848u);
        const float fa = ReadBeF32(mem, render_thread + 5852u);
        if (std::isfinite(fr) && std::isfinite(fg) && std::isfinite(fb) && std::isfinite(fa) &&
            fa >= 0.0f && fa <= 4.0f && fr >= 0.0f && fg >= 0.0f && fb >= 0.0f &&
            fr <= 16.0f && fg <= 16.0f && fb <= 16.0f) {
          out.screen_fade_rgba[0] = std::clamp(fr, 0.0f, 1.0f);
          out.screen_fade_rgba[1] = std::clamp(fg, 0.0f, 1.0f);
          out.screen_fade_rgba[2] = std::clamp(fb, 0.0f, 1.0f);
          out.screen_fade_rgba[3] = std::clamp(fa, 0.0f, 1.0f);
        }
      }
    }
    {
      float tb = (have_dyn_snaps && all_dyn_snaps[6] == 30) ? 1.0f : 0.0f;
      bool from_reverb_float = false;
      const uint32_t reverb_global =
          pinyon_shift::fh1::kTitleUpdateV4 ? 0x8342E320u : 0x83338DA8u;
      const uint32_t reverb = ReadGuestPtr(mem, reverb_global, 196u);
      if (reverb && ReadBeU32(mem, reverb + 188u) == 30u) {
        const float live_tb = ReadBeF32(mem, reverb + 4u);
        if (std::isfinite(live_tb) && live_tb >= 0.0f && live_tb <= 1.05f) {
          tb = std::clamp(live_tb, 0.0f, 1.0f);
          from_reverb_float = true;
        } else {
          tb = 1.0f;
        }
      }
      // Prevent 1-frame binary 0<->1 snaps when falling back to integer snapshot ID.
      if (from_reverb_float) {
        tunnel_blend_smooth_ = tb;
      } else {
        const float max_step = std::clamp(out.dt_sec * 3.5f, 0.01f, 0.25f);
        tunnel_blend_smooth_ += std::clamp(tb - tunnel_blend_smooth_, -max_step, max_step);
      }
      out.tunnel_blend = tunnel_blend_smooth_;
    }
    if (!world) {
      had_live_driving_frame_ = false;
      pinyon_shift::native_audio::forzatech_audio_bridge::NotifyNotDriving();
      return;
    }
    const uint32_t session = ReadGuestPtr(mem, world + 124, 68);
    if (!session) {
      had_live_driving_frame_ = false;
      pinyon_shift::native_audio::forzatech_audio_bridge::NotifyNotDriving();
      return;
    }
    const uint32_t mode = ReadBeU32(mem, session + 56);
    const uint32_t track_id = ReadBeU32(mem, session + 60);
    bool is_showroom_track = false;
    bool is_thumbnail_track = false;
    (void)ResolveWorldName(track_id, is_showroom_track, is_thumbnail_track);
    if (is_thumbnail_track) {
      had_live_driving_frame_ = false;
      pinyon_shift::native_audio::forzatech_audio_bridge::NotifyNotDriving();
      return;
    }
    const bool mode_ok =
        is_showroom_track || (mode == 3u || mode == 17u || mode == 18u || mode == 20u);
    if (!mode_ok) {
      had_live_driving_frame_ = false;
      pinyon_shift::native_audio::forzatech_audio_bridge::NotifyNotDriving();
      return;
    }
    const bool host_ui_open = rex::kernel::xam::xeXamIsUIActive();
    out.host_ui_open = host_ui_open;
    // Keep pause blur on Pause menus and Host UI (F6); Garage/Autoshow/Paintshop/Hub render crisp 3D.
    out.is_paused = pause_open || host_ui_open;
    out.is_showroom = is_showroom_track;
    out.is_rewinding = rewind_active;
    out.game_mode = mode;
    out.track_id = track_id;
    out.race_started = (mode != 3u && mode != 18u) || !pre_event_active;

    const uint32_t tod = ReadGuestPtr(mem, world + 232, 10512);
    if (tod) {
      const float sec = ReadBeF32(mem, tod + 10488);
      if (std::isfinite(sec) && sec >= 0.0f && sec <= 86400.0f) out.time_of_day_sec = sec;
    }

    const uint32_t controller = ReadGuestPtr(mem, world + 0xFC, 0x140);
    if (!controller) return;
    out.camera_mode = ReadBeU32(mem, controller + 8);
    float v_guest[16]{};
    for (int i = 0; i < 16; ++i) v_guest[i] = ReadBeF32(mem, controller + 0xF0 + uint32_t(i * 4));
    const float fov_rad = ReadBeF32(mem, controller + 0x130);
    out.fov_y = (std::isfinite(fov_rad) && fov_rad > 0.05f && fov_rad < 3.05f) ? fov_rad : 1.0472f;
    const float native_aspect = g_native_active_aspect.load(std::memory_order_relaxed);
    const float aspect = (native_aspect > 0.25f)
                             ? native_aspect
                             : ((16.0f / 9.0f) * g_aspect_scale.load(std::memory_order_relaxed));
    const double near_plane = (out.camera_mode == 2u) ? 0.08 : 0.25;
    out.near_plane = float(near_plane);
    BuildVulkanVpFromGuestView(v_guest, fov_rad, aspect, near_plane, out.view_proj_d, out.eye_d,
                               out.proj00, out.proj11);
    bool camera_valid = IsValidGuestViewMatrix(v_guest, out.eye_d);

    const uint32_t begin = ReadBeU32(mem, world + 128);
    const uint32_t end = ReadBeU32(mem, world + 132);
    if (end < begin || end - begin > 4u * 64u || !GuestReadable(mem, begin, end - begin)) return;

    // Retail FH1 dusk/night headlight & dash backlight threshold (sub_8249E340): < 29400s (08:10) or > 67800s (18:50).
    const bool night_lights =
        !is_showroom_track &&
        (out.time_of_day_sec < 29400.0f || out.time_of_day_sec > 67800.0f);
    uint32_t player_idx = UINT32_MAX;
    uint32_t player_car_addr = 0u;
    uint32_t player_dyn_addr = 0u;
    float car_real_rpm[SceneSnapshot::kMaxCars]{};
    uint8_t car_is_traffic[SceneSnapshot::kMaxCars]{};
    const bool force_max_lod = REXCVAR_GET(pinyon_shift_native_max_lod);
    float player_rx[3]{1.0f, 0.0f, 0.0f};
    float player_ry[3]{0.0f, 1.0f, 0.0f};
    float player_rz[3]{0.0f, 0.0f, 1.0f};
    for (uint32_t entry = begin; entry < end && out.car_count < SceneSnapshot::kMaxCars;
         entry += 4) {
      const uint32_t car = ReadGuestPtr(mem, entry, 12448u);
      if (!car) continue;
      constexpr uint32_t kWheelStride = pinyon_shift::fh1::kTitleUpdateV4 ? 1040u : 1024u;
      constexpr uint32_t kWheelContactOfs = pinyon_shift::fh1::kTitleUpdateV4 ? 800u : 796u;
      constexpr uint32_t kWheelRadiusOfs = pinyon_shift::fh1::kTitleUpdateV4 ? 832u : 816u;
      const uint32_t dyn = ReadGuestPtr(mem, car + 0x2D90u, 3936u + 4u * kWheelStride);
      if (!dyn) continue;
      constexpr uint32_t kBodyCgOfs = pinyon_shift::fh1::kTitleUpdateV4 ? 0x4EE0u : 0x4EA0u;
      const uint32_t body = dyn - 0xAD0u;
      if (!GuestReadable(mem, body, kBodyCgOfs + 0x20u)) continue;

      ShiftCarState& cs = out.cars[out.car_count];
      cs = {};
      cs.stable_id = car;
      cs.car_id = ReadBeU32(mem, car + 11856u);
      ReadGuestMsvcString(mem, car + 12388u, cs.media_name, sizeof(cs.media_name));
      const uint32_t driver_type = ReadBeU32(mem, car + 11728u);
      cs.is_player = (driver_type == 0u) ? 1u : 0u;
      cs.is_cockpit_view = (cs.is_player && out.camera_mode == 2u) ? 1u : 0u;
      const bool is_trf = (driver_type == 4u);
      car_is_traffic[out.car_count] = is_trf ? 1u : 0u;
      cs.prefer_slod = (is_trf && !force_max_lod) ? 1u : 0u;
      cs.fade_alpha = 1.0f;
      cs.paint_rgb[0] = 0.82f;
      cs.paint_rgb[1] = 0.14f;
      cs.paint_rgb[2] = 0.12f;
      ReadCarPaint(mem, car, cs);

      const uint32_t pres = ResolveCarPresentation(mem, car);
      const uint32_t car_model = ResolveCarModel(mem, pres);
      // TU4 CCarModel + 32888 (0x8078) = driver_hands_mode (0=Race red gloves/Driver02, 1=Free Roam bare, 2=Rally),
      // sanity-checked against CCarModel + 32884 (0x8074) == car_id.
      if (car_model && GuestReadable(mem, car_model + 32884u, 8u) &&
          ReadBeU32(mem, car_model + 32884u) == uint32_t(cs.car_id)) {
        const uint32_t hm = ReadBeU32(mem, car_model + 32888u);
        cs.driver_hands_mode = uint8_t(hm <= 2u ? hm : 1u);
      } else {
        cs.driver_hands_mode = (out.game_mode == 3u) ? 0u : 1u;
      }
      out.liveries[out.car_count] = {};
      out.car_damages[out.car_count] = {};
      {
        auto liv_it = captured_liveries_by_id_.find(cs.stable_id);
        const bool need_livery_read =
            (liv_it == captured_liveries_by_id_.end()) ||
            (((out.seq + out.car_count) & (cs.is_player ? 7u : 31u)) == 0u);
        if (need_livery_read) {
          ReadCarLiveryDescriptor(mem, car_model, cs.stable_id, out.liveries[out.car_count]);
          captured_liveries_by_id_[cs.stable_id] = out.liveries[out.car_count];
        } else {
          out.liveries[out.car_count] = liv_it->second;
        }
      }
      if (car_model && !cs.prefer_slod) {
        auto dmg_it = captured_damages_by_id_.find(cs.stable_id);
        const bool need_dmg_read =
            cs.is_player || (dmg_it == captured_damages_by_id_.end()) ||
            (((out.seq + out.car_count) & 7u) == 0u);
        if (need_dmg_read) {
          ReadPlayerDamageState(mem, pres, car_model, car, cs.stable_id, out.car_damages[out.car_count]);
          captured_damages_by_id_[cs.stable_id] = out.car_damages[out.car_count];
        } else {
          out.car_damages[out.car_count] = dmg_it->second;
        }
        if (cs.is_player) out.player_damage = out.car_damages[out.car_count];
      }

      const double cg_x = double(ReadBeF32(mem, body + kBodyCgOfs));
      const double cg_y = double(ReadBeF32(mem, body + kBodyCgOfs + 4u));
      const double cg_z = double(ReadBeF32(mem, body + kBodyCgOfs + 8u));
      if (!std::isfinite(cg_x) || !std::isfinite(cg_y) || !std::isfinite(cg_z)) {
        continue;
      }
      float rx[3] = {ReadBeF32(mem, body + 0x70u), ReadBeF32(mem, body + 0x74u),
                     ReadBeF32(mem, body + 0x78u)};
      float ry[3] = {ReadBeF32(mem, body + 0x80u), ReadBeF32(mem, body + 0x84u),
                     ReadBeF32(mem, body + 0x88u)};
      float rz[3] = {ReadBeF32(mem, body + 0x90u), ReadBeF32(mem, body + 0x94u),
                     ReadBeF32(mem, body + 0x98u)};
      BasisRowsToQuat(rx, ry, rz, cs.orientation_quat);
      const float cg_off_x = ReadBeF32(mem, body + 0x150u);
      const float cg_off_y = ReadBeF32(mem, body + 0x154u);
      const float cg_off_z = ReadBeF32(mem, body + 0x158u);
      const bool have_exact_origin =
          std::isfinite(cg_off_x) && std::isfinite(cg_off_y) && std::isfinite(cg_off_z) &&
          std::fabs(cg_off_x) < 3.0f && std::fabs(cg_off_y) < 3.0f && std::fabs(cg_off_z) < 3.0f;
      if (have_exact_origin) {
        // Retail CRigidBody::GetWorldTransform: P_chassis_model = CG + R * [body + 0x150].
        cs.position[0] =
            cg_x + double(cg_off_x) * rx[0] + double(cg_off_y) * ry[0] + double(cg_off_z) * rz[0];
        cs.position[1] =
            cg_y + double(cg_off_x) * rx[1] + double(cg_off_y) * ry[1] + double(cg_off_z) * rz[1];
        cs.position[2] =
            cg_z + double(cg_off_x) * rx[2] + double(cg_off_y) * ry[2] + double(cg_off_z) * rz[2];
        cs.exact_chassis_transform = 1u;
      } else {
        cs.position[0] = cg_x;
        cs.position[1] = cg_y;
        cs.position[2] = cg_z;
        cs.exact_chassis_transform = 0u;
      }
      cs.velocity[0] = ReadBeF32(mem, body + 0xC0u);
      cs.velocity[1] = ReadBeF32(mem, body + 0xC4u);
      cs.velocity[2] = ReadBeF32(mem, body + 0xC8u);

      const float speed_mps = ReadBeF32(mem, dyn + 3128u);
      const float gas_in = ReadBeF32(mem, dyn + 3904u);
      const float brake_in = ReadBeF32(mem, dyn + 3904u + 4u);
      const float steer_in = ReadBeF32(mem, dyn + 3904u + 8u);
      // dyn+3904 controls: +0 throttle, +4 brake, +8 steer, +12 clutch, +16 handbrake.
      const float handbrake_in = ReadBeF32(mem, dyn + 3904u + 16u);
      const uint8_t gear = ReadU8(mem, dyn + 2240u);
      const float rpm_rads = ReadBeF32(mem, dyn + 324u);
      const float red_rads = ReadBeF32(mem, dyn + 452u);
      const float real_rpm =
          (std::isfinite(rpm_rads) && rpm_rads > 0.0f) ? (rpm_rads * 9.5492966f) : 900.0f;
      const float red_rpm =
          (std::isfinite(red_rads) && red_rads > 100.0f) ? (red_rads * 9.5492966f) : 7000.0f;
      car_real_rpm[out.car_count] = real_rpm;
      cs.speed_mps = std::isfinite(speed_mps) ? std::fabs(speed_mps) : 0.0f;
      cs.throttle = std::isfinite(gas_in) ? std::clamp(gas_in, 0.0f, 1.0f) : 0.0f;
      cs.rpm_norm = std::clamp(real_rpm / std::max(red_rpm, 1000.0f), 0.0f, 1.05f);
      cs.gear = (gear == 0u) ? int8_t(-1) : ((gear == 9u) ? int8_t(0) : int8_t(gear));
      cs.handbrake = (std::isfinite(handbrake_in) && handbrake_in > 0.25f) ? 1u : 0u;
      {
        auto& bf = car_backfire_state_[cs.stable_id];
        const bool gear_changed = (bf.prev_gear > 0 && cs.gear != bf.prev_gear);
        const bool gear_upshift = (bf.prev_gear > 0 && cs.gear > bf.prev_gear);
        const bool high_rpm_lift =
            (bf.prev_throttle > 0.65f && cs.throttle < 0.15f && cs.rpm_norm > 0.62f);
        const uint32_t gbx_st = GuestReadable(mem, dyn + 3932u, 4u) ? ReadBeU32(mem, dyn + 3932u) : 0u;
        cs.shifting = (gear_changed || (gbx_st >= 3u && gbx_st <= 6u)) ? 1u : 0u;
        cs.backfire_pulse = (gear_upshift || high_rpm_lift) ? 1u : 0u;
        bf.prev_gear = cs.gear;
        bf.prev_throttle = cs.throttle;
      }
      if (!cs.prefer_slod) {
        const float aero = ReadActiveAeroDeploy(mem, car);
        if (aero >= 0.0f) cs.active_aero_deploy = aero;
      }
      cs.steer_wheel_rad = steer_in * 1.57f;
      cs.has_lamp_vectors = 1u;
      if (is_showroom_track) {
        // Retail Showroom rule: force all dynamic lamps off in Autoshow/Workshop/Paintshop.
        for (int li = 0; li < 4; ++li) {
          cs.dynamic_lights_amount[li] = 0.0f;
          cs.dynamic_lights_2[li] = 0.0f;
          cs.dynamic_lights_3[li] = 0.0f;
        }
      } else {
        const bool head_on = night_lights || (out.tunnel_blend > 0.25f);
        // Retail FH1 physics holds dyn brake_in=1.0 automatically when parked idle after
        // fast-travel/spawn; illuminate brake lamps while moving with brake applied.
        cs.dynamic_lights_amount[0] =
            (std::isfinite(brake_in) && brake_in > 0.08f && cs.speed_mps > 0.25f)
                ? 1.0f
                : 0.0f;
        cs.dynamic_lights_amount[1] = (gear == 0u) ? 1.0f : 0.0f;
        cs.dynamic_lights_2[0] = head_on ? 1.0f : 0.0f;
        cs.dynamic_lights_2[2] = 1.0f;                    // DRL
        cs.dynamic_lights_3[2] = head_on ? 1.0f : 0.0f;   // SideLightsOn (CAR_LAMPS.md §2.4/§2.6)
        cs.dynamic_lights_3[3] = 0.0f;                    // Unused (numplate reads dynamic_lights_2[0])
      }
      // Smooth thermal decay for brake rotors so discs cool gradually instead of snapping off.
      auto& rotor_heat = car_rotor_heat_[cs.stable_id];
      const float rotor_dt = out.is_paused ? 0.0f : std::clamp(out.dt_sec, 0.0f, 0.1f);
      const float target_heat =
          (std::isfinite(brake_in) && brake_in > 0.15f && cs.speed_mps > 12.0f)
              ? std::clamp(brake_in * (cs.speed_mps / 45.0f), 0.0f, 1.0f)
              : 0.0f;
      if (target_heat > rotor_heat) {
        rotor_heat = std::min(target_heat, rotor_heat + rotor_dt * 1.4f);
      } else {
        rotor_heat *= std::exp(-rotor_dt * 0.45f);
        if (rotor_heat < 0.01f) rotor_heat = 0.0f;
      }
      cs.brake_glow_front = rotor_heat;
      cs.brake_glow_rear = rotor_heat * 0.45f;

      double cg_ground_sum = 0.0;
      double cg_fwd_sum = 0.0;
      uint32_t cg_ground_count = 0u;
      auto& spin_angles = car_wheel_spin_[cs.stable_id];
      const float wheel_dt = out.is_paused ? 0.0f : std::clamp(out.dt_sec, 0.0f, 0.1f);
      // FH1 guest wheel order is [0=FL, 1=FR, 2=RR, 3=RL]; Shift Engine expects
      // [0=FL, 1=FR, 2=RL, 3=RR]. Remap rear corners so spin, slip, skids, smoke,
      // and tyre audio land on the correct side of the car.
      static constexpr uint32_t kGuestWheelForShift[4] = {0u, 1u, 3u, 2u};
      float front_steer_sum = 0.0f;
      uint32_t front_steer_n = 0u;
      uint32_t valid_vis_hubs = 0u;
      for (uint32_t w = 0; w < 4u; ++w) {
        const uint32_t gw = kGuestWheelForShift[w];
        const uint32_t wb = dyn + 3936u + gw * kWheelStride;
        const float omega = ReadBeF32(mem, wb + 12u);
        cs.wheels[w].omega_rad_s = std::isfinite(omega) ? omega : 0.0f;
        const float guest_spin = ReadBeF32(mem, wb + 8u);
        if (std::isfinite(guest_spin) && std::fabs(guest_spin) < 1e6f) {
          spin_angles[w] = std::fmod(guest_spin, 6.2831853f);
        } else {
          spin_angles[w] = std::fmod(spin_angles[w] + cs.wheels[w].omega_rad_s * wheel_dt, 6.2831853f);
        }
        cs.wheels[w].spin_rad = spin_angles[w];
        // Read visual pre-spin forward vector (wb + 320, fallback physical wb + 272) projected onto
        // body rx/rz for smooth live steering without dyn+3912 jitter.
        float steer_rad = 0.0f;
        if (w < 2u) {
          float wfx = ReadBeF32(mem, wb + 320u);
          float wfy = ReadBeF32(mem, wb + 324u);
          float wfz = ReadBeF32(mem, wb + 328u);
          float wlen2 = wfx * wfx + wfy * wfy + wfz * wfz;
          if (!std::isfinite(wlen2) || wlen2 <= 0.25f || wlen2 >= 2.25f) {
            wfx = ReadBeF32(mem, wb + 272u);
            wfy = ReadBeF32(mem, wb + 276u);
            wfz = ReadBeF32(mem, wb + 280u);
            wlen2 = wfx * wfx + wfy * wfy + wfz * wfz;
          }
          if (std::isfinite(wlen2) && wlen2 > 0.25f && wlen2 < 2.25f) {
            const float local_x = wfx * rx[0] + wfy * rx[1] + wfz * rx[2];
            const float local_z = wfx * rz[0] + wfy * rz[1] + wfz * rz[2];
            steer_rad = std::clamp(std::atan2(local_x, std::max(std::fabs(local_z), 0.1f)), -0.75f, 0.75f);
            front_steer_sum += steer_rad;
            ++front_steer_n;
          } else {
            steer_rad = steer_in * 0.65f;
          }
        }
        cs.wheels[w].steer_rad = steer_rad;
        const float guest_rad = ReadBeF32(mem, wb + kWheelRadiusOfs);
        cs.wheels[w].radius =
            (std::isfinite(guest_rad) && guest_rad > 0.18f && guest_rad < 0.85f) ? guest_rad : 0.33f;
        cs.wheels[w].right_side = (w == 1u || w == 3u) ? 1u : 0u;
        cs.wheels[w].surface_index = ReadU8(mem, wb + 337u);
        // Average the 5-slot slip ratio ring buffer (wb + 496..+512) for smooth tyre slip.
        float slip_sum = 0.0f;
        uint32_t slip_n = 0u;
        for (uint32_t si = 0u; si < 5u; ++si) {
          const float sv = ReadBeF32(mem, wb + 496u + si * 4u);
          if (std::isfinite(sv)) {
            slip_sum += sv;
            ++slip_n;
          }
        }
        cs.wheels[w].slip_ratio = (slip_n > 0u) ? (slip_sum / float(slip_n)) : 0.0f;
        cs.wheels[w].slip_angle = ReadBeF32(mem, wb + 520u);
        cs.wheels[w].contact = ReadU8(mem, wb + kWheelContactOfs);
        if (cs.wheels[w].contact != 0u) {
          // Exact guest Havok tire-road contact point (wb + 208..216, verified TU4 sub_82621998).
          const double cpx = double(ReadBeF32(mem, wb + 208u));
          const double cpy = double(ReadBeF32(mem, wb + 212u));
          const double cpz = double(ReadBeF32(mem, wb + 216u));
          if (std::isfinite(cpx) && std::isfinite(cpy) && std::isfinite(cpz)) {
            const double cdx = cpx - cs.position[0], cdy = cpy - cs.position[1], cdz = cpz - cs.position[2];
            if (cdx * cdx + cdy * cdy + cdz * cdz < 16.0) {
              cs.wheels[w].contact_pos[0] = float(cpx);
              cs.wheels[w].contact_pos[1] = float(cpy);
              cs.wheels[w].contact_pos[2] = float(cpz);
              cs.wheels[w].has_contact_pos = 1u;
            }
          }
        }
        if (have_exact_origin) {
          const double vhx = double(ReadBeF32(mem, wb + 224u));
          const double vhy = double(ReadBeF32(mem, wb + 228u));
          const double vhz = double(ReadBeF32(mem, wb + 232u));
          if (std::isfinite(vhx) && std::isfinite(vhy) && std::isfinite(vhz)) {
            const double dx = vhx - cs.position[0];
            const double dy = vhy - cs.position[1];
            const double dz = vhz - cs.position[2];
            if (dx * dx + dy * dy + dz * dz < 16.0) {
              cs.wheels[w].local_centre[0] = float(dx * rx[0] + dy * rx[1] + dz * rx[2]);
              cs.wheels[w].local_centre[1] = float(dx * ry[0] + dy * ry[1] + dz * ry[2]);
              cs.wheels[w].local_centre[2] = float(dx * rz[0] + dy * rz[1] + dz * rz[2]);
              ++valid_vis_hubs;
            }
          }
        } else if (cs.wheels[w].contact != 0u) {
          const double wx = double(ReadBeF32(mem, wb + 208u));
          const double wy = double(ReadBeF32(mem, wb + 212u));
          const double wz = double(ReadBeF32(mem, wb + 216u));
          if (std::isfinite(wx) && std::isfinite(wy) && std::isfinite(wz)) {
            const double dx = cs.position[0] - wx;
            const double dy = cs.position[1] - wy;
            const double dz = cs.position[2] - wz;
            const double d2 = dx * dx + dy * dy + dz * dz;
            const double h_up = dx * double(ry[0]) + dy * double(ry[1]) + dz * double(ry[2]);
            const double h_fwd = dx * double(rz[0]) + dy * double(rz[1]) + dz * double(rz[2]);
            if (d2 < 12.25 && h_up > -0.25 && h_up < 1.15) {
              cg_ground_sum += h_up;
              cg_fwd_sum += h_fwd;
              ++cg_ground_count;
            }
          }
        }
      }
      if (front_steer_n > 0u) {
        cs.steer_wheel_rad = std::clamp((front_steer_sum / float(front_steer_n)) * 2.4f, -4.4f, 4.4f);
      }
      if (!have_exact_origin) {
        // Fallback when [body + 0x150] is invalid: subtract CG-to-hub height; Shift drops by tyre radius.
        double cg_height = 0.25;
        double cg_fwd = 0.0;
        if (cg_ground_count >= 2u) {
          cg_height = cg_ground_sum / double(cg_ground_count);
          car_cg_height_[cs.stable_id] = cg_height;
        } else if (auto it = car_cg_height_.find(cs.stable_id); it != car_cg_height_.end()) {
          cg_height = it->second;
        }
        if (cg_ground_count == 4u) {
          cg_fwd = std::clamp(cg_fwd_sum / 4.0, -0.35, 0.35);
          car_cg_fwd_[cs.stable_id] = cg_fwd;
        } else if (auto it = car_cg_fwd_.find(cs.stable_id); it != car_cg_fwd_.end()) {
          cg_fwd = it->second;
        }
        cs.position[0] -= double(ry[0]) * cg_height + double(rz[0]) * cg_fwd;
        cs.position[1] -= double(ry[1]) * cg_height + double(rz[1]) * cg_fwd;
        cs.position[2] -= double(ry[2]) * cg_height + double(rz[2]) * cg_fwd;
        cs.has_wheel_suspension = 0u;
      } else {
        cs.has_wheel_suspension = (valid_vis_hubs == 4u) ? 1u : 0u;
      }

      if (cs.is_player) {
        player_idx = out.car_count;
        player_car_addr = car;
        player_dyn_addr = dyn;
        std::memcpy(player_rx, rx, sizeof(rx));
        std::memcpy(player_ry, ry, sizeof(ry));
        std::memcpy(player_rz, rz, sizeof(rz));
      }
      ++out.car_count;
    }

    // In Autoshow/Workshop/Paintshop showrooms, promote car 0 if no driver_type==0 player exists.
    if (player_idx == UINT32_MAX && is_showroom_track && out.car_count > 0u) {
      player_idx = 0u;
      out.cars[0].is_player = 1u;
    }
    // SceneHost expects player car at index 0.
    if (player_idx != UINT32_MAX && player_idx != 0u) {
      std::swap(out.cars[0], out.cars[player_idx]);
      std::swap(out.liveries[0], out.liveries[player_idx]);
      std::swap(out.car_damages[0], out.car_damages[player_idx]);
      std::swap(car_real_rpm[0], car_real_rpm[player_idx]);
      std::swap(car_is_traffic[0], car_is_traffic[player_idx]);
    }
    if (player_idx != UINT32_MAX) {
      if (out.camera_mode == 2u || out.camera_mode == 3u || out.camera_mode == 4u) {
        out.rearview_mirror_enabled = true;
        BuildRearviewMirrorVp(player_rx, player_ry, player_rz, out.cars[0].position,
                              out.mirror_vp, out.mirror_eye);
      }
      ReadPlayerCheckpoints(mem, player_car_addr, out);
      ReadDrivingLine(mem, out.cars[0].position, out);
      ReadGuestSmashables(mem, guest_smashable_tracker_, out);
      uint32_t airborne_scene_ptr = 0u;
      const bool has_airborne_component = ProbeAirborneShowcase(mem, &airborne_scene_ptr, out);
      ProbeWorldAnimatedScenes(mem, out.cars[0].position[0], out.cars[0].position[2],
                               airborne_scene_ptr, out);
      ProbeWorldSkidmarks(mem, out);
      ProbeWorldParticles(mem, out);
      if (out.skinned_cutscene_active) {
        had_live_driving_frame_ = false;
        return;
      }

      // Populate native driving HUD telemetry & minimap blips for Stage 4 bypass.
      if (player_dyn_addr != 0u) {
        ShiftDrivingHudState& hud = out.hud;
        hud = {};
        const float rpm_rads = ReadBeF32(mem, player_dyn_addr + 324u);
        const float red_rads = ReadBeF32(mem, player_dyn_addr + 452u);
        const float max_rads = ReadBeF32(mem, player_dyn_addr + 456u);
        hud.rpm = std::isfinite(rpm_rads) ? std::max(0.0f, rpm_rads * 9.5492966f) : 900.0f;
        hud.redline_rpm =
            (std::isfinite(red_rads) && red_rads > 100.0f) ? (red_rads * 9.5492966f) : 7000.0f;
        hud.max_rpm =
            (std::isfinite(max_rads) && max_rads > 100.0f) ? (max_rads * 9.5492966f) : 8500.0f;
        const float spd = ReadBeF32(mem, player_dyn_addr + 3128u);
        hud.speed_mps = std::isfinite(spd) ? std::fabs(spd) : 0.0f;
        const uint8_t raw_gear = ReadU8(mem, player_dyn_addr + 2240u);
        hud.gear = (raw_gear == 0u) ? int8_t(-1) : ((raw_gear == 9u) ? int8_t(0) : int8_t(raw_gear));
        GuestProfileHudSettings psets{};
        {
          std::lock_guard<std::mutex> plk(g_race_stats_mutex);
          psets = g_profile_hud_settings;
        }
        hud.abs_active = (int32_t(ReadBeU32(mem, player_dyn_addr + 3020u)) != 0) ? 1u : 0u;
        hud.abs_enabled = (int32_t(ReadBeU32(mem, player_dyn_addr + 3436u)) != 0) ? 1u : 0u;
        const float tcs_f = ReadBeF32(mem, player_dyn_addr + 3004u);
        hud.tcs_active = (std::isfinite(tcs_f) && tcs_f >= 0.1f) ? 1u : 0u;
        hud.tcs_enabled = psets.valid ? psets.tcs_enabled : 1u;
        hud.stm_active = (int32_t(ReadBeU32(mem, player_dyn_addr + 3016u)) != 0) ? 1u : 0u;
        hud.stm_enabled = psets.valid ? psets.stm_enabled : 1u;
        hud.metric_units = psets.valid ? psets.metric_units : 1u;
        hud.show_minimap = 1u;
        hud.player_x = out.cars[0].position[0];
        hud.player_z = out.cars[0].position[2];
        // Use vehicle forward heading (player_rz) so Look-Back camera never flips the minimap.
        if (player_rz[0] * player_rz[0] + player_rz[2] * player_rz[2] > 1e-4f) {
          hud.player_heading_rad = std::atan2(player_rz[0], player_rz[2]);
        } else {
          hud.player_heading_rad = std::atan2(v_guest[2], v_guest[10]);
        }
        const bool race_started = ReadU8(mem, manager + 14u) != 0u;
        out.race_started = race_started;
        hud.in_race = (mode == 3u || mode == 18u || (race_started && out.checkpoint_count > 0u)) ? 1u : 0u;
        // HorizonFeats.xml driving skill chain tracker (SPEC-SKILLS-POPULARITY) driven by live
        // guest wheel dynamics so Stage 4 947_HUD::DrivingSkill matches retail free-roam chains.
        if (mode == 17u && !out.is_paused && !is_showroom_track) {
          const float sdt = std::clamp(out.dt_sec, 0.0f, 0.1f);
          const auto& pcar = out.cars[0];
          const float rear_spin =
              std::max(std::fabs(pcar.wheels[2].omega_rad_s), std::fabs(pcar.wheels[3].omega_rad_s));
          const float spd_mph = pcar.speed_mps * 2.2369363f;
          const float max_slip =
              std::max(std::fabs(pcar.wheels[2].slip_ratio), std::fabs(pcar.wheels[3].slip_ratio));
          if (skill_burnout_cd_ > 0.0f) skill_burnout_cd_ = std::max(0.0f, skill_burnout_cd_ - sdt);
          if (skill_drift_cd_ > 0.0f) skill_drift_cd_ = std::max(0.0f, skill_drift_cd_ - sdt);
          if (skill_speed_cd_ > 0.0f) skill_speed_cd_ = std::max(0.0f, skill_speed_cd_ - sdt);
          // Burnout: WheelSpinThreshold=10 rad/s (or high wheel slip under throttle) at low speed, 0.5s -> 100.
          const bool spinning =
              (pcar.throttle > 0.55f) && (spd_mph < 18.0f) &&
              (rear_spin > 10.0f || max_slip > 0.45f);
          if (spinning && skill_burnout_cd_ <= 0.0f) {
            skill_burnout_s_ += sdt;
            if (skill_burnout_s_ >= 0.45f) {
              skill_chain_pts_ += 100;
              skill_chain_count_ += 1;
              skill_chain_timer_ = 4.5f;
              skill_burnout_cd_ = 5.0f;
              skill_burnout_s_ = 0.0f;
              std::snprintf(skill_last_label_, sizeof(skill_last_label_), "BURNOUT");
              std::snprintf(skill_last_pts_, sizeof(skill_last_pts_), "100");
            }
          } else if (!spinning) {
            skill_burnout_s_ = std::max(0.0f, skill_burnout_s_ - sdt * 2.0f);
          }
          // CleanSpeed: >= 100 mph over 450 m -> 100.
          if (spd_mph >= 100.0f && skill_speed_cd_ <= 0.0f) {
            skill_speed_dist_ += pcar.speed_mps * sdt;
            if (skill_speed_dist_ >= 450.0f) {
              skill_chain_pts_ += 100;
              skill_chain_count_ += 1;
              skill_chain_timer_ = 4.5f;
              skill_speed_cd_ = 4.0f;
              skill_speed_dist_ = 0.0f;
              std::snprintf(skill_last_label_, sizeof(skill_last_label_), "SPEED");
              std::snprintf(skill_last_pts_, sizeof(skill_last_pts_), "100");
            }
          } else if (spd_mph < 95.0f) {
            skill_speed_dist_ = 0.0f;
          }
          if (skill_chain_timer_ > 0.0f) {
            skill_chain_timer_ = std::max(0.0f, skill_chain_timer_ - sdt);
            if (skill_chain_timer_ <= 0.0f) {
              skill_chain_pts_ = 0;
              skill_chain_count_ = 0;
              skill_last_label_[0] = '\0';
              skill_last_pts_[0] = '\0';
            }
          }
          if (skill_chain_pts_ > 0 && skill_chain_timer_ > 0.0f) {
            hud.skill_active = 1u;
            hud.skill_points = skill_chain_pts_;
            hud.skill_mult = (skill_chain_count_ >= 6) ? 3.0f : ((skill_chain_count_ >= 3) ? 2.0f : 1.0f);
            std::snprintf(hud.skill_label, sizeof(hud.skill_label), "%s", skill_last_label_);
            std::snprintf(hud.skill_label_2, sizeof(hud.skill_label_2), "%s", skill_last_pts_);
          }
        } else if (mode != 17u) {
          skill_chain_pts_ = 0;
          skill_chain_count_ = 0;
          skill_chain_timer_ = 0.0f;
          skill_burnout_s_ = 0.0f;
          skill_speed_dist_ = 0.0f;
        }
        if (hud.in_race) {
          GuestRaceStatsSnapshot rstats{};
          {
            std::lock_guard<std::mutex> rlk(g_race_stats_mutex);
            rstats = g_race_stats_snapshot;
          }
          double rtime = -1.0;
          if (rstats.valid && std::isfinite(rstats.race_time_s) && rstats.race_time_s >= 0.0 &&
              rstats.race_time_s < 86400.0) {
            rtime = rstats.race_time_s;
            if (rstats.place > 0u && rstats.total_cars > 0u) {
              hud.place = rstats.place;
              hud.total_cars = rstats.total_cars;
            }
            if (std::isfinite(rstats.progress_01) && rstats.progress_01 >= 0.0f &&
                rstats.progress_01 <= 1.05f) {
              hud.progress_01 = std::clamp(rstats.progress_01, 0.0f, 1.0f);
            }
          } else if (race_started) {
            const double mgr_t = ReadBeF64(mem, manager + 32u);
            if (std::isfinite(mgr_t) && mgr_t >= 0.0 && mgr_t < 86400.0) rtime = mgr_t;
          }
          if (rtime >= 0.0) {
            hud.race_time_s = rtime;
            out.race_time_s = float(rtime);
          }
          // Primary source: live guest CCar::GetProgress ([car + 11776] -> +20 f32, sub_824A37C8)
          // with fallback to CLapProgress ([car + 11740]: +104 P2P / +80 circuit) + CRaceStatistics.
          const uint32_t lp = ReadGuestPtr(mem, player_car_addr + 11740u, 160u);
          bool is_p2p = false;
          if (lp) {
            const float start_l = ReadBeF32(mem, lp + 64u);
            const float fin_l = ReadBeF32(mem, lp + 68u);
            is_p2p = (std::isfinite(start_l) && std::isfinite(fin_l) &&
                      (std::fabs(start_l) > 1e-4f || std::fabs(fin_l - 1.0f) > 1e-4f));
            hud.circuit = is_p2p ? 0u : 1u;
          }
          float live_prog = -1.0f;
          const uint32_t prog_obj = ReadGuestPtr(mem, player_car_addr + 11776u, 32u);
          if (prog_obj) {
            const float p20 = ReadBeF32(mem, prog_obj + 20u);
            if (std::isfinite(p20) && p20 >= 0.0f && p20 <= 1.05f) {
              live_prog = std::clamp(p20, 0.0f, 1.0f);
            }
          }
          if (live_prog < 0.0f && lp) {
            const float start_l = ReadBeF32(mem, lp + 64u);
            const float fin_l = ReadBeF32(mem, lp + 68u);
            const double p_raw = ReadBeF64(mem, lp + (is_p2p ? 104u : 80u));
            const double p_alt = ReadBeF64(mem, lp + (is_p2p ? 80u : 104u));
            const double p_use = (std::isfinite(p_raw) && p_raw > 0.0 && p_raw <= 100.0)
                                     ? p_raw
                                     : ((std::isfinite(p_alt) && p_alt >= 0.0 && p_alt <= 100.0) ? p_alt : -1.0);
            if (p_use >= 0.0) {
              if (is_p2p) {
                double frac = p_use;
                if (fin_l > start_l + 0.001f && p_use >= double(start_l) - 0.02 &&
                    p_use <= double(fin_l) + 0.02 && (start_l > 0.01f || fin_l < 0.99f)) {
                  frac = (p_use - double(start_l)) / double(fin_l - start_l);
                }
                live_prog = std::clamp(float(frac), 0.0f, 1.0f);
              } else {
                live_prog = std::clamp(float(p_use - std::floor(p_use)), 0.0f, 1.0f);
              }
            }
          }
          if (out.race_time_s < 0.5f || out.is_rewinding) {
            race_progress_hwm_ = (live_prog >= 0.0f) ? live_prog : 0.0f;
          } else if (live_prog > 0.0005f) {
            if (is_p2p) {
              race_progress_hwm_ = std::max(race_progress_hwm_, live_prog);
            } else {
              race_progress_hwm_ = live_prog;
            }
          }
          hud.progress_01 = race_progress_hwm_;
          const uint32_t stats = ReadGuestPtr(mem, FH1_ADDR(0x832FF1D8u), 872u);
          if (stats) {
            const uint32_t sb = ReadBeU32(mem, stats + 864u);
            const uint32_t se = ReadBeU32(mem, stats + 868u);
            if (se > sb && ((se - sb) & 3u) == 0u && (se - sb) <= 128u &&
                GuestReadable(mem, sb, se - sb)) {
              const uint32_t rec_cnt = (se - sb) / 4u;
              uint32_t lb_n = 0u;
              double rec_times[SceneSnapshot::kMaxCars]{};
              uint32_t rec_cars[SceneSnapshot::kMaxCars]{};
              for (uint32_t ri = 0u; ri < rec_cnt; ++ri) {
                const uint32_t rec = ReadGuestPtr(mem, sb + ri * 4u, 176u);
                if (!rec) continue;
                const uint32_t rec_car = ReadBeU32(mem, rec + 16u);
                const uint8_t rec_place = ReadU8(mem, rec + 136u);
                const uint8_t rec_total = ReadU8(mem, rec + 137u);
                const uint32_t place_val = rec_place ? uint32_t(rec_place) : (ri + 1u);
                const uint32_t total_val = rec_total ? uint32_t(rec_total) : rec_cnt;
                const bool is_me = (rec_car != 0u && rec_car == player_car_addr);
                const double rt = ReadBeF64(mem, rec + 72u);
                if (is_me) {
                  hud.place = int32_t(place_val);
                  hud.total_cars = int32_t(total_val);
                  if (std::isfinite(rt) && rt >= 0.0 && rt < 86400.0) {
                    hud.race_time_s = rt;
                    out.race_time_s = float(rt);
                  }
                  const double cur_l = ReadBeF64(mem, rec + 104u);
                  const double best_l = ReadBeF64(mem, rec + 112u);
                  if (std::isfinite(cur_l) && cur_l >= 0.0 && cur_l < 86400.0) hud.current_lap_s = cur_l;
                  if (std::isfinite(best_l) && best_l > 0.0 && best_l < 86400.0) hud.best_lap_s = best_l;
                  const uint32_t laps_done = ReadBeU32(mem, rec + 124u);
                  if (laps_done < 100u) hud.lap = int32_t(laps_done + 1u);
                }
                if (lb_n < SceneSnapshot::kMaxCars) {
                  const uint32_t row_idx = lb_n++;
                  ShiftHudLeaderboardRow& row = out.hud_leaderboard[row_idx];
                  row = {};
                  row.place = int32_t(place_val);
                  row.is_player = is_me ? 1u : 0u;
                  rec_times[row_idx] = (std::isfinite(rt) && rt >= 0.0 && rt < 86400.0) ? rt : -1.0;
                  rec_cars[row_idx] = rec_car;
                  char drv_name[48]{};
                  const bool has_drv = ReadGuestDriverName(mem, rec, rec_car, drv_name, sizeof(drv_name));
                  const char* car_label = nullptr;
                  for (uint32_t ci = 0u; ci < out.car_count; ++ci) {
                    if (uint32_t(out.cars[ci].stable_id) == rec_car) {
                      if (out.cars[ci].media_name[0]) car_label = out.cars[ci].media_name;
                      break;
                    }
                  }
                  if (has_drv) {
                    std::snprintf(row.name, sizeof(row.name), "%s", drv_name);
                  } else if (is_me) {
                    std::snprintf(row.name, sizeof(row.name), "Player");
                  } else if (car_label) {
                    std::snprintf(row.name, sizeof(row.name), "%s", car_label);
                  } else {
                    std::snprintf(row.name, sizeof(row.name), "Rival %u", unsigned(place_val));
                  }
                }
              }
              // Fill time gaps relative to leader (or runner-up when player is P1).
              if (lb_n > 0u && rec_times[0] >= 0.0) {
                for (uint32_t k = 0u; k < lb_n; ++k) {
                  if (rec_times[k] < 0.0) continue;
                  if (k == 0u) {
                    if (out.hud_leaderboard[0].is_player && lb_n > 1u && rec_times[1] >= 0.0) {
                      out.hud_leaderboard[0].gap_s = float(rec_times[0] - rec_times[1]);
                    }
                  } else {
                    out.hud_leaderboard[k].gap_s = float(rec_times[k] - rec_times[0]);
                  }
                }
              }
              hud.leaderboard_count = lb_n;
              if (hud.total_cars == 0 && lb_n > 0u) hud.total_cars = int32_t(lb_n);
            }
          }
          // Fallback: street/nemesis checkpoint tracker standings when CRaceStatistics is empty.
          if (hud.leaderboard_count == 0u) {
            struct RacerProg {
              uint32_t ci;
              float prog;
            };
            RacerProg racers[SceneSnapshot::kMaxCars]{};
            uint32_t racer_count = 0u;
            for (uint32_t ci = 0u; ci < out.car_count; ++ci) {
              const ShiftCarState& rc = out.cars[ci];
              if (car_is_traffic[ci]) continue;  // skip civilian traffic
              float prog = 0.0f;
              if (ComputeCarCheckpointProgress(mem, uint32_t(rc.stable_id), rc.position, prog)) {
                racers[racer_count++] = {ci, prog};
              }
            }
            if (racer_count > 0u) {
              std::stable_sort(racers, racers + racer_count,
                               [](const RacerProg& a, const RacerProg& b) { return a.prog > b.prog; });
              hud.total_cars = int32_t(racer_count);
              uint32_t lb_n = 0u;
              for (uint32_t ri = 0u; ri < racer_count && lb_n < SceneSnapshot::kMaxCars; ++ri) {
                const ShiftCarState& rc = out.cars[racers[ri].ci];
                if (rc.is_player) {
                  hud.place = int32_t(ri + 1u);
                  if (hud.progress_01 <= 0.0001f) hud.progress_01 = racers[ri].prog;
                }
                ShiftHudLeaderboardRow& row = out.hud_leaderboard[lb_n++];
                row = {};
                row.place = int32_t(ri + 1u);
                row.is_player = rc.is_player;
                if (rc.is_player) {
                  std::snprintf(row.name, sizeof(row.name), "Player");
                } else if (rc.media_name[0] != '\0') {
                  std::snprintf(row.name, sizeof(row.name), "%s", rc.media_name);
                } else {
                  std::snprintf(row.name, sizeof(row.name), "Rival %u", unsigned(ri + 1u));
                }
              }
              hud.leaderboard_count = lb_n;
            }
          }
        }
        // Populate retail 947_HUD statuses from CHudInterfaceComponent (HorizonFeats, Radio, Countdown)
        // plus guest CCar::IsWrongWay and native audio radio metadata.
        const uint32_t feat_iface_idx = pinyon_shift::fh1::kTitleUpdateV4 ? 0x833EDA24u : 0x832FEE94u;
        const bool has_guest_hud_iface = feat_iface_idx && ResolveGameComponent(mem, feat_iface_idx, 8u) != 0u;
        if (has_guest_hud_iface) {
          hud.skill_active = 0u;
          hud.skill_points = 0;
          hud.skill_mult = 1.0f;
          hud.skill_label[0] = '\0';
          hud.skill_label_2[0] = '\0';
        }
        const HudInterfaceProbeResult hud_iface = ProbeHudInterfaceStatuses(mem, hud);
        if (!hud_iface.has_feat_chain || hud.skill_label[0] == '\0') {
          // Direct CRaceFeatComponent lookup for chain total + newest ActiveFeatHUDEntry / PendingFeat.
          const uint32_t feat_ptr_addr = pinyon_shift::fh1::kTitleUpdateV4 ? 0x833EDA4Cu : 0x832FEEBCu;
          const uint32_t feat_comp = feat_ptr_addr ? ReadGuestPtr(mem, feat_ptr_addr, 0x560u) : 0u;
          if (feat_comp) {
            if (!hud_iface.has_feat_chain) {
              const int32_t cpts = int32_t(ReadBeU32(mem, feat_comp + 0x554u));
              const float cmult = ReadBeF32(mem, feat_comp + 0x558u);
              if (cpts > 0 && cpts < 10000000) {
                hud.skill_active = 1u;
                hud.skill_points = cpts;
                hud.skill_mult = (std::isfinite(cmult) && cmult >= 1.0f && cmult <= 20.0f) ? cmult : 1.0f;
              }
            }
            auto resolve_feat_tid = [&](int32_t tid, int32_t pts) -> bool {
              if (tid < 0 || tid >= 54 || tid == 26 || tid == 27) return false;
              const uint32_t table_addr = pinyon_shift::fh1::kTitleUpdateV4 ? 0x82026FE8u : 0x8201FA48u;
              if (!table_addr) return false;
              char nm[48]{};
              if (const uint32_t nptr = ReadGuestPtr(mem, table_addr + uint32_t(tid) * 8u, 4u)) {
                for (size_t k = 0u; k < sizeof(nm) - 1u; ++k) {
                  const char ch = char(ReadU8(mem, nptr + uint32_t(k)));
                  if (ch == '\0') break;
                  nm[k] = (ch == '_') ? ' ' : ch;
                }
              }
              if (!nm[0]) return false;
              for (char* p = nm; *p; ++p) *p = char(std::toupper(static_cast<unsigned char>(*p)));
              std::snprintf(hud.skill_label, sizeof(hud.skill_label), "%s", nm);
              const int32_t show_pts = (pts > 0 && pts < 1000000) ? pts : hud.skill_points;
              std::snprintf(hud.skill_label_2, sizeof(hud.skill_label_2), "%d", show_pts);
              return true;
            };
            if (hud.skill_active && hud.skill_label[0] == '\0') {
              const uint32_t fbeg = ReadBeU32(mem, feat_comp + 8u);
              const uint32_t fend = ReadBeU32(mem, feat_comp + 12u);
              if (fend > fbeg && ((fend - fbeg) % 20u) == 0u && (fend - fbeg) <= 64u * 20u &&
                  GuestReadable(mem, fbeg, fend - fbeg)) {
                const uint32_t fn = (fend - fbeg) / 20u;
                for (int32_t fi = int32_t(fn) - 1; fi >= 0; --fi) {
                  const uint32_t ent = fbeg + uint32_t(fi) * 20u;
                  const int32_t tid = int32_t(ReadBeU32(mem, ent + 0u));
                  if (tid == 26 || tid == 27) continue;
                  const uint32_t st_ptr = ReadGuestPtr(mem, ent + 8u, 48u);
                  const int32_t epts = int32_t(ReadBeU32(mem, ent + 16u));
                  char nm[48]{};
                  if (st_ptr) {
                    if (const uint32_t sh = ReadGuestPtr(mem, st_ptr + 16u, 16u)) {
                      ReadGuestStringHandle(mem, sh, nm, sizeof(nm));
                    }
                  }
                  if (nm[0]) {
                    for (char* p = nm; *p; ++p) *p = char(std::toupper(static_cast<unsigned char>(*p)));
                    std::snprintf(hud.skill_label, sizeof(hud.skill_label), "%s", nm);
                    const int32_t show_pts = (epts > 0 && epts < 1000000) ? epts : hud.skill_points;
                    std::snprintf(hud.skill_label_2, sizeof(hud.skill_label_2), "%d", show_pts);
                    break;
                  }
                  if (resolve_feat_tid(tid, epts)) break;
                }
              }
            }
            // Check PendingFeat vector (+0x30..+0x34, stride 16 B: +0 feat_type_id, +8 remaining_bank_timer).
            if (hud.skill_active && hud.skill_label[0] == '\0') {
              const uint32_t pbeg = ReadBeU32(mem, feat_comp + 0x30u);
              const uint32_t pend = ReadBeU32(mem, feat_comp + 0x34u);
              if (pend > pbeg && ((pend - pbeg) % 16u) == 0u && (pend - pbeg) <= 64u * 16u &&
                  GuestReadable(mem, pbeg, pend - pbeg)) {
                const uint32_t pn = (pend - pbeg) / 16u;
                for (int32_t pi = int32_t(pn) - 1; pi >= 0; --pi) {
                  const int32_t tid = int32_t(ReadBeU32(mem, pbeg + uint32_t(pi) * 16u));
                  if (resolve_feat_tid(tid, hud.skill_points)) break;
                }
              }
            }
          }
        }
        if (hud.skill_active) {
          if (hud.skill_label[0] != '\0') {
            std::snprintf(skill_last_label_, sizeof(skill_last_label_), "%s", hud.skill_label);
            std::snprintf(skill_last_pts_, sizeof(skill_last_pts_), "%s", hud.skill_label_2);
          } else if (skill_last_label_[0] != '\0') {
            std::snprintf(hud.skill_label, sizeof(hud.skill_label), "%s", skill_last_label_);
            std::snprintf(hud.skill_label_2, sizeof(hud.skill_label_2), "%s", skill_last_pts_);
          }
        } else if (has_guest_hud_iface) {
          skill_last_label_[0] = '\0';
          skill_last_pts_[0] = '\0';
        }
        if (hud.in_race && player_car_addr != 0u && GuestReadable(mem, player_car_addr + 0x3C04u, 8u)) {
          const float ww_s = ReadBeF32(mem, player_car_addr + 0x3C04u);
          const float cw_s = ReadBeF32(mem, player_car_addr + 0x3C08u);
          if (std::isfinite(ww_s) && std::isfinite(cw_s) && ww_s >= 2.0f && cw_s < 2.0f) {
            hud.wrong_way = 1u;
          }
        }
        {
          pinyon_shift::native_audio::forzatech_audio_bridge::RadioHudSnapshot rh{};
          if (pinyon_shift::native_audio::forzatech_audio_bridge::GetRadioHudSnapshot(rh)) {
            hud.radio_station_id = (rh.station_id >= 0 && rh.station_id <= 7) ? uint8_t(rh.station_id) : 3u;
            hud.radio_off = rh.off ? 1u : 0u;
            // Sync auto-track radio popup lifetime to guest CHudStatusRadio when available so no
            // stale ghost popup lingers when guest HUD already dismissed it (keep manual station presses).
            const bool allow_popup = !hud_iface.component_valid || hud_iface.has_radio_status || rh.is_press;
            hud.radio_popup_visible = (allow_popup && rh.popup_visible) ? 1u : 0u;
            hud.radio_popup_alpha = allow_popup ? rh.popup_alpha : 0.0f;
            std::snprintf(hud.radio_track, sizeof(hud.radio_track), "%s", rh.track);
            std::snprintf(hud.radio_artist, sizeof(hud.radio_artist), "%s", rh.artist);
          } else if (hud_iface.has_radio_status) {
            hud.radio_station_id = (hud_iface.radio_station_id >= 0 && hud_iface.radio_station_id <= 7)
                                       ? uint8_t(hud_iface.radio_station_id)
                                       : 3u;
            hud.radio_off = (hud_iface.radio_station_id < 0 || hud_iface.radio_station_id >= 3) ? 1u : 0u;
            hud.radio_popup_visible = 1u;
            hud.radio_popup_alpha = 1.0f;
            std::snprintf(hud.radio_track, sizeof(hud.radio_track), "%s", hud_iface.radio_track);
            std::snprintf(hud.radio_artist, sizeof(hud.radio_artist), "%s", hud_iface.radio_artist);
          }
        }
        {
          constexpr uint32_t kLoadGameReadyState = pinyon_shift::fh1::kTitleUpdateV4 ? 24u : 22u;
          const uint32_t cur_loader = ReadGuestPtr(mem, FH1_ADDR(0x832E6364u), 4u);
          const bool cur_loaded = cur_loader && (ReadBeU32(mem, cur_loader) == kLoadGameReadyState);
          flyer_smash_watcher_.Update(mem, !is_showroom_track && cur_loaded, out);
        }
        TickAndPopulateHudToast(out.dt_sec, out.is_paused, hud);
        uint32_t blips = 0u;
        for (uint32_t ci = 1u; ci < out.car_count && blips < SceneSnapshot::kMaxCars; ++ci) {
          const ShiftCarState& oc = out.cars[ci];
          ShiftMinimapBlip& b = out.hud_blips[blips++];
          b = {};
          b.world_x = oc.position[0];
          b.world_z = oc.position[2];
          b.world_y = float(oc.position[1]);
          b.kind = car_is_traffic[ci] ? 0u : (hud.in_race ? 2u : 1u);
          b.color_rgba = car_is_traffic[ci] ? 0xE8D8D8D8u : 0xFF6400F9u;
          if (!car_is_traffic[ci] && oc.stable_id != 0u) {
            (void)ReadGuestDriverName(mem, 0u, uint32_t(oc.stable_id), b.label, sizeof(b.label));
          }
        }
        ReadSatNavRoute(mem, out.cars[0].position, out.seq, satnav_route_cache_, out);
        out.hud_barn_find_zone_count = 0u;
        if (!hud.in_race) {
          const bool got_retail_map = ProbeRetailMapEntitiesAndBarnFinds(
              mem, out.cars[0].position, out.hud_blips, blips, SceneSnapshot::kMaxBlips,
              out.hud_barn_find_zones, out.hud_barn_find_zone_count, SceneSnapshot::kMaxBarnFindZones);
          uint32_t fallback_blips = 0u;
          ProbeNearestActivityPrompt(mem, out.cars[0].position, out.seq, activity_prompt_cache_,
                                     hud, got_retail_map ? nullptr : out.hud_blips,
                                     got_retail_map ? fallback_blips : blips, SceneSnapshot::kMaxBlips,
                                     !hud_iface.has_activation_prompt, hud_iface.activation_prompt_status);
        }
        hud.blip_count = blips;
      }

      // Pure-driving Stage 4 gate: require CGameControl owner == 0 (no Pause,
      // World Map, Photo Mode, Garage, Rewind, or modal UI4 dialog) and normal
      // LoadGame::IsReady state (TU4 sub_8259A4D8 == 24, base == 22).
      constexpr uint32_t kLoadGameReadyState = pinyon_shift::fh1::kTitleUpdateV4 ? 24u : 22u;
      const uint32_t gc = ReadGuestPtr(mem, FH1_ADDR(0x832E4A9Cu), 8u);
      const uint32_t game_ctrl_owner = gc ? ReadBeU32(mem, gc) : 1u;
      const uint32_t loader = ReadGuestPtr(mem, FH1_ADDR(0x832E6364u), 4u);
      const bool load_game_ready = loader && (ReadBeU32(mem, loader) == kLoadGameReadyState);
      out.load_game_ready = load_game_ready;
      bool hud_hidden = false;
      if (GuestReadable(mem, FH1_ADDR(0x833023C1u), 1u)) {
        hud_hidden = (ReadU8(mem, FH1_ADDR(0x833023C1u)) != 0u);
      }
      out.hud.enabled = (!hud_hidden && !out.is_paused) ? 1u : 0u;
      const bool in_supported_mode =
          (mode == 3u || mode == 17u || mode == 18u || mode == 20u);
      // Exclude v4 Rally (mode 20) from Stage 4 until HUDCoDriver / RallySplitTime are wired.
      const bool in_stage4_hud_mode = (mode == 3u || mode == 17u || mode == 18u);
      out.pure_driving_stage4 = !map_active && !narrow_view && !is_showroom_track && !pause_open &&
                                !out.host_ui_open && !rewind_active && !pre_event_active &&
                                (game_ctrl_owner == 0u) && load_game_ready &&
                                (out.camera_mode <= 4u) && in_stage4_hud_mode;
      out.suppress_motion_blur = (game_ctrl_owner != 0u) || pre_event_active || !out.race_started ||
                                 map_active || narrow_view || is_showroom_track ||
                                 (out.camera_mode > 4u && out.camera_mode != 6u);
      // Keep native audio active during free roam AND the entire pre-start race
      // sequence (grid flyby, revving on grid, 3-2-1-GO countdown), handing audio
      // back to Retail FMOD on Frame 0 during Rewind (Option 4B) so TapeStart +
      // RewindDSPConfig play 1:1.
      const bool audio_driving = !map_active && !narrow_view && !is_showroom_track &&
                                 !pause_open && !rewind_active && load_game_ready &&
                                 in_supported_mode &&
                                 ((game_ctrl_owner == 0u) || (mode == 3u) || (mode == 18u));

      // Push live vehicle, homespace, & AI telemetry to Stage 3b native audio engine.
      if ((player_dyn_addr != 0u || is_showroom_track) && (!narrow_view || pause_open || rewind_active || is_showroom_track)) {
        pinyon_shift::native_audio::forzatech_audio_bridge::DrivingAudioInput ai{};
        ai.valid_driving = !is_showroom_track;
        ai.pure_driving = audio_driving;
        ai.pre_event = pre_event_active;
        ai.vo_ducking = vo_duck_active;
        ai.is_paused = out.is_paused;
        ai.is_rewinding = out.is_rewinding;
        ai.in_race = out.hud.in_race != 0u;
        ai.is_cockpit = (out.camera_mode == 2u);
        ai.camera_view = (out.camera_mode == 2u)
                             ? 1u
                             : ((out.camera_mode == 3u) ? 2u
                                                        : ((out.camera_mode == 4u) ? 3u : 0u));
        ai.track_id = out.track_id;
        ai.time_of_day_sec = out.time_of_day_sec;
        ai.dt_sec = out.dt_sec;
        ai.has_dyn_snapshots = have_dyn_snaps;
        for (int g = 0; g < 9; ++g) ai.dyn_snapshots[g] = all_dyn_snaps[g];
        ai.car_media = out.cars[0].media_name;
        ai.engine_damage = out.player_damage.overall_damage;
        ai.drivetrain_damage = out.player_damage.overall_damage * 0.85f;
        ai.is_electric = (IContainsAscii(ai.car_media.c_str(), "nis_leaf") ||
                          IContainsAscii(ai.car_media.c_str(), "tes_roadster") ||
                          IContainsAscii(ai.car_media.c_str(), "electric"));
        const float aero_spd = std::fabs(out.hud.speed_mps);
        ai.active_aero_deploy = (out.cars[0].active_aero_deploy > 0.001f)
                                    ? out.cars[0].active_aero_deploy
                                    : ((aero_spd > 36.0f) ? std::clamp((aero_spd - 36.0f) / 28.0f, 0.0f, 1.0f) : 0.0f);
        for (int k = 0; k < 3; ++k) {
          ai.position[k] = float(out.cars[0].position[k]);
          ai.velocity[k] = out.cars[0].velocity[k];
          ai.right[k] = player_rx[k];
          ai.forward[k] = player_rz[k];
        }
        if (camera_valid) {
          ai.has_camera_pose = true;
          ai.camera_position[0] = float(out.eye_d[0]);
          ai.camera_position[1] = float(out.eye_d[1]);
          ai.camera_position[2] = float(out.eye_d[2]);
          ai.camera_right[0] = v_guest[0];
          ai.camera_right[1] = v_guest[4];
          ai.camera_right[2] = v_guest[8];
          ai.camera_forward[0] = v_guest[2];
          ai.camera_forward[1] = v_guest[6];
          ai.camera_forward[2] = v_guest[10];
        }
        ai.rpm = double(out.hud.rpm);
        ai.idle_rpm = 850.0;
        ai.redline_rpm = double(out.hud.redline_rpm);
        const float thr = player_dyn_addr ? ReadBeF32(mem, player_dyn_addr + 3904u) : 0.0f;
        ai.throttle = std::isfinite(thr) ? std::clamp(double(thr), 0.0, 1.0) : 0.0;
        ai.speed_mps = double(out.hud.speed_mps);
        ai.gear = int32_t(out.hud.gear);
        // Real 9-state gearbox FSM at dyn + 3932 (states 3..6 are active shift phases) +
        // real physics clutch at dyn + 2220 and forced-induction boost PSI at dyn + 3132.
        const uint32_t gbx_state = player_dyn_addr ? ReadBeU32(mem, player_dyn_addr + 3932u) : 0u;
        ai.shifting = (out.cars[0].shifting != 0u) || (gbx_state >= 3u && gbx_state <= 6u);
        const float raw_clutch = player_dyn_addr ? ReadBeF32(mem, player_dyn_addr + 2220u) : 0.0f;
        ai.clutch_pos = std::isfinite(raw_clutch) ? std::clamp(raw_clutch, 0.0f, 1.0f) : 0.0f;
        const float raw_boost = player_dyn_addr ? ReadBeF32(mem, player_dyn_addr + 3132u) : 0.0f;
        const float boost_psi =
            (std::isfinite(raw_boost) && raw_boost > 0.1f && raw_boost < 80.0f) ? raw_boost : 0.0f;
        const float fi_rpm_norm = std::clamp(
            float((ai.rpm - ai.idle_rpm) / std::max(500.0, ai.redline_rpm - ai.idle_rpm)), 0.0f, 1.2f);
        if (boost_psi > 0.5f) {
          ai.has_turbo = true;
          ai.turbo_psi = boost_psi;
          ai.turbo_norm_rpm = std::clamp(boost_psi / 18.0f, 0.0f, 1.2f);
          ai.bov_open = (prev_player_boost_psi_ > 4.5f &&
                         (ai.throttle < 0.15 || ai.shifting) && boost_psi < prev_player_boost_psi_);
        }
        prev_player_boost_psi_ = boost_psi;
        // dynamics.idle_angvel is at dyn + 1228 (base & v4).
        const float min_rads = player_dyn_addr ? ReadBeF32(mem, player_dyn_addr + 1228u) : 0.0f;
        if (std::isfinite(min_rads) && min_rads > 40.0f && min_rads < 400.0f) {
          ai.idle_rpm = double(min_rads * 9.5492966f);
        }
        auto map_fh1_surface_group = [](uint8_t sid) -> uint8_t {
          if (sid == 0u || sid == 28u || sid == 64u) return 0u;  // OnRoad (Asphalt/Concrete)
          if (sid == 2u || (sid >= 15u && sid <= 19u)) return 2u;  // Grass
          if (sid >= 20u && sid <= 22u) return 5u;  // Mud
          if (sid == 6u || sid == 46u || (sid >= 29u && sid <= 35u)) return 3u;  // Brick/Curb/Cobble
          if (sid >= 40u && sid <= 45u) return 4u;  // Trackway/Wood/Bridge
          if (sid == 1u || sid == 23u || sid == 24u || (sid >= 7u && sid <= 14u)) return 1u;  // Dirt/Gravel/Sand
          return 0u;
        };
        static constexpr uint32_t kGuestWheelForShiftAudio[4] = {0u, 1u, 3u, 2u};
        constexpr uint32_t kAudioWheelStride = pinyon_shift::fh1::kTitleUpdateV4 ? 1040u : 1024u;
        for (int w = 0; w < 4; ++w) {
          ai.wheels[w].slip_ratio = out.cars[0].wheels[w].slip_ratio;
          ai.wheels[w].slip_angle = out.cars[0].wheels[w].slip_angle;
          ai.wheels[w].wheel_rpm = out.cars[0].wheels[w].omega_rad_s * 9.5492966f;
          float wload = out.cars[0].wheels[w].contact ? 1.0f : 0.0f;
          float wpen = 0.0f;
          float wsvel = 0.0f;
          if (player_dyn_addr) {
            const uint32_t wb = player_dyn_addr + 3936u + kGuestWheelForShiftAudio[w] * kAudioWheelStride;
            const float fz = ReadBeF32(mem, wb + 676u);
            if (std::isfinite(fz) && fz >= 0.0f && fz < 120000.0f && out.cars[0].wheels[w].contact) {
              wload = std::clamp(fz / 3500.0f, 0.05f, 3.0f);
            }
            const float pen = ReadBeF32(mem, wb + 724u);
            if (std::isfinite(pen) && pen > 0.0f && pen < 0.5f) {
              wpen = std::clamp(pen, 0.0f, 0.15f);
              wsvel = (wpen - prev_wheel_pen_[w]) / std::max(out.dt_sec, 0.004f);
              prev_wheel_pen_[w] = wpen;
            }
          }
          ai.wheels[w].load = wload;
          ai.wheels[w].bottom_out_force = (wpen > 0.001f) ? wpen : 0.0f;
          ai.wheels[w].susp_vel = wsvel;
          ai.wheels[w].surface_index = int16_t(out.cars[0].wheels[w].surface_index);
          ai.wheels[w].surface_group = map_fh1_surface_group(out.cars[0].wheels[w].surface_index);
          ai.wheels[w].contact = out.cars[0].wheels[w].contact;
        }
        ai.other_cars.reserve(out.car_count > 1u ? out.car_count - 1u : 0u);
        for (uint32_t ci = 1u; ci < out.car_count; ++ci) {
          const ShiftCarState& oc = out.cars[ci];
          pinyon_shift::native_audio::forzatech_audio_bridge::OtherCarInput o{};
          o.car_id = oc.car_id;
          for (int k = 0; k < 3; ++k) {
            o.position[k] = float(oc.position[k]);
            o.velocity[k] = oc.velocity[k];
          }
          const float v = std::sqrt(oc.velocity[0] * oc.velocity[0] +
                                    oc.velocity[1] * oc.velocity[1] +
                                    oc.velocity[2] * oc.velocity[2]);
          o.speed_mph = v * 2.2369363f;
          const float real_ai_rpm = car_real_rpm[ci];
          o.rpm = (std::isfinite(real_ai_rpm) && real_ai_rpm >= 500.0f)
                      ? std::clamp(real_ai_rpm, 650.0f, 9500.0f)
                      : std::clamp(1100.0f + o.speed_mph * 65.0f, 900.0f, 7500.0f);
          o.throttle = std::clamp(oc.throttle, 0.0f, 1.0f);
          o.is_traffic = car_is_traffic[ci];
          o.archetype = car_is_traffic[ci] ? 6u : uint8_t(uint32_t(std::abs(oc.car_id)) % 5u);
          o.slip = std::clamp(std::fabs(oc.wheels[0].slip_ratio) +
                              std::fabs(oc.wheels[2].slip_ratio), 0.0f, 2.0f);
          o.surface_group = map_fh1_surface_group(oc.wheels[0].surface_index);
          o.media_name = oc.media_name;
          o.idle_rpm = 850.0f;
          o.redline_rpm = 7000.0f;
          ai.other_cars.push_back(o);
        }
        pinyon_shift::native_audio::forzatech_audio_bridge::UpdateFromGuestScene(ai);
      } else {
        pinyon_shift::native_audio::forzatech_audio_bridge::NotifyNotDriving();
      }

      // Guard against stale/uninitialized camera matrices far from the player car
      // (e.g. during pre-race lobby or loading cuts before narrow_view settles).
      if (camera_valid) {
        const double cdx = out.eye_d[0] - out.cars[0].position[0];
        const double cdy = out.eye_d[1] - out.cars[0].position[1];
        const double cdz = out.eye_d[2] - out.cars[0].position[2];
        const double cdist2 = cdx * cdx + cdy * cdy + cdz * cdz;
        if (!std::isfinite(cdist2) || cdist2 > 2500.0 * 2500.0) camera_valid = false;
      }

      // In Bumper camera (camera_mode == 4), keep cars[0] as the player car for
      // velocity/motion-space/audio/SH probes and hide only its exterior chassis.
      if (out.camera_mode == 4u && out.car_count > 0u) {
        out.cars[0].fade_alpha = 0.0f;
      }
    }
    const bool showroom_or_hub_ok = is_showroom_track || (narrow_view && camera_valid);
    out.valid_3d = (player_idx != UINT32_MAX) && out.load_game_ready && camera_valid &&
                   (game_view_active || pause_open || rewind_active || showroom_or_hub_ok);
    if (out.valid_3d && !narrow_view && !is_showroom_track && !pause_open) {
      had_live_driving_frame_ = true;
    } else {
      had_live_driving_frame_ = false;
    }
  }

  static void OnDeviceReadyThunk(void* user, const rex::system::NativeVulkanDeviceInfo& info) {
    static_cast<BridgeState*>(user)->OnDeviceReady(info);
  }
  static void OnDeviceShutdownThunk(void* user) {
    static_cast<BridgeState*>(user)->OnDeviceShutdown();
  }
  static bool OnPrepareSwapThunk(void* user, const rex::system::NativePreSwapRequest& req,
                                 rex::system::NativePreSwapResult& out) {
    return static_cast<BridgeState*>(user)->OnPrepareSwap(req, out);
  }
  static void OnFinishSwapThunk(void* user, uint64_t seq) {
    static_cast<BridgeState*>(user)->OnFinishSwap(seq);
  }

  void OnDeviceReady(const rex::system::NativeVulkanDeviceInfo& info) {
    std::lock_guard<std::mutex> lock(mutex_);
    dev_info_ = info;
    have_device_ = true;
    auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(info.get_instance_proc_addr);
    auto inst = reinterpret_cast<VkInstance>(info.instance);
    auto dev = reinterpret_cast<VkDevice>(info.device);
    if (gipa && inst && dev) {
      vkGetPhysicalDeviceMemoryProperties_ =
          reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
              gipa(inst, "vkGetPhysicalDeviceMemoryProperties"));
      auto gdpa =
          reinterpret_cast<PFN_vkGetDeviceProcAddr>(gipa(inst, "vkGetDeviceProcAddr"));
      if (gdpa) {
        vkCreateImage_ = reinterpret_cast<PFN_vkCreateImage>(gdpa(dev, "vkCreateImage"));
        vkDestroyImage_ = reinterpret_cast<PFN_vkDestroyImage>(gdpa(dev, "vkDestroyImage"));
        vkGetImageMemoryRequirements_ = reinterpret_cast<PFN_vkGetImageMemoryRequirements>(
            gdpa(dev, "vkGetImageMemoryRequirements"));
        vkAllocateMemory_ = reinterpret_cast<PFN_vkAllocateMemory>(gdpa(dev, "vkAllocateMemory"));
        vkFreeMemory_ = reinterpret_cast<PFN_vkFreeMemory>(gdpa(dev, "vkFreeMemory"));
        vkBindImageMemory_ =
            reinterpret_cast<PFN_vkBindImageMemory>(gdpa(dev, "vkBindImageMemory"));
        vkCreateImageView_ =
            reinterpret_cast<PFN_vkCreateImageView>(gdpa(dev, "vkCreateImageView"));
        vkDestroyImageView_ =
            reinterpret_cast<PFN_vkDestroyImageView>(gdpa(dev, "vkDestroyImageView"));
        vkDeviceWaitIdle_ = reinterpret_cast<PFN_vkDeviceWaitIdle>(gdpa(dev, "vkDeviceWaitIdle"));
      }
    }
    if (REXCVAR_GET(pinyon_shift_native_renderer) == "native" ||
        REXCVAR_GET(pinyon_shift_native_renderer_compare) != 0u) {
      StartAsyncInitLocked();
    }
  }

  void OnDeviceShutdown() {
    if (shutting_down_.exchange(true, std::memory_order_acq_rel)) {
      return;
    }
    g_renderer_ready.store(false, std::memory_order_release);
    g_bypass_active.store(false, std::memory_order_release);
    g_full_bypass_active.store(false, std::memory_order_release);
    JoinInitThread();
    JoinPrimeThread();
    std::lock_guard<std::mutex> lock(mutex_);
    ShutdownRendererLocked();
    have_device_ = false;
  }

  void MaybeStartAsyncInit() {
    std::lock_guard<std::mutex> lock(mutex_);
    StartAsyncInitLocked();
  }

  void StartAsyncInitLocked() {
    if (ctx_ || !have_device_ || shutting_down_.load(std::memory_order_acquire)) return;
    if (init_started_.exchange(true, std::memory_order_acq_rel)) return;
    const auto dev_copy = dev_info_;
    const auto mount_copy = mount_;
    init_thread_ = std::thread([this, dev_copy, mount_copy]() {
      InitRendererBackground(dev_copy, mount_copy);
    });
  }

  void JoinInitThread() {
    std::thread to_join;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      to_join = std::move(init_thread_);
    }
    if (to_join.joinable()) to_join.join();
  }

  void JoinPrimeThread() {
    std::thread to_join;
    {
      std::lock_guard<std::mutex> lock(prime_mutex_);
      to_join = std::move(prime_thread_);
    }
    if (to_join.joinable()) to_join.join();
    prime_running_.store(false, std::memory_order_release);
  }

  void ProbeGuestSpawnForPriming() {
    auto* ks = rex::system::kernel_state();
    auto* mem = ks ? ks->memory() : nullptr;
    if (!mem) return;
    const uint32_t holder = ReadGuestPtr(mem, FH1_ADDR(0x832DF024u), 8u);
    const uint32_t manager = holder ? ReadGuestPtr(mem, holder + 4u, 56u) : 0u;
    const uint32_t world = manager ? ReadGuestPtr(mem, manager + 4u, 0x104u) : 0u;
    if (!world) return;
    const uint32_t session = ReadGuestPtr(mem, world + 124u, 68u);
    if (!session) return;
    const uint32_t mode = ReadBeU32(mem, session + 56u);
    if (mode != 3u && mode != 17u && mode != 18u && mode != 20u) return;
    const uint32_t track_id = ReadBeU32(mem, session + 60u);
    const uint32_t begin = ReadBeU32(mem, world + 128u);
    const uint32_t end = ReadBeU32(mem, world + 132u);
    if (end <= begin || end - begin > 4u * 64u || !GuestReadable(mem, begin, end - begin)) return;
    for (uint32_t entry = begin; entry < end; entry += 4u) {
      const uint32_t car = ReadGuestPtr(mem, entry, 12448u);
      if (!car) continue;
      if (ReadBeU32(mem, car + 11728u) != 0u) continue;  // player only
      const int32_t cid = int32_t(ReadBeU32(mem, car + 11856u));
      char mname[64]{};
      ReadGuestMsvcString(mem, car + 12388u, mname, sizeof(mname));
      if (cid > 0 || mname[0] != '\0') {
        PrewarmPlayerCar(cid, mname[0] ? mname : nullptr, car);
      }
      const uint32_t dyn = ReadGuestPtr(mem, car + 0x2D90u, 3936u);
      if (!dyn) return;
      const uint32_t body = dyn - 0xAD0u;
      constexpr uint32_t kBodyCgOfs = pinyon_shift::fh1::kTitleUpdateV4 ? 0x4EE0u : 0x4EA0u;
      if (!GuestReadable(mem, body + kBodyCgOfs, 12u)) return;
      const double fx = double(ReadBeF32(mem, body + kBodyCgOfs));
      const double fz = double(ReadBeF32(mem, body + kBodyCgOfs + 8u));
      if (std::isfinite(fx) && std::isfinite(fz) && (std::fabs(fx) > 0.1 || std::fabs(fz) > 0.1)) {
        bool p_showroom = false;
        bool p_thumb = false;
        const char* want_world = ResolveWorldName(track_id, p_showroom, p_thumb);
        if (want_world) {
          char world_spec[96]{};
          std::snprintf(world_spec, sizeof(world_spec), "%s@%u:%u", want_world, track_id, mode);
          MaybeStartPrimeSpawn(world_spec, fx, fz, cid, mname[0] ? mname : nullptr, car);
        }
      }
      return;
    }
  }

 public:
  void PrewarmPlayerCar(int32_t car_id, const char* media_name, uint64_t stable_id) {
    if (car_id <= 0 && (!media_name || !*media_name)) return;
    if (prewarmed_car_id_.load(std::memory_order_relaxed) == car_id && car_id > 0) return;
    if (!g_renderer_ready.load(std::memory_order_acquire)) {
      pending_prewarm_car_id_.store(car_id, std::memory_order_release);
      return;
    }
    std::lock_guard<std::mutex> cl(ctx_mutex_);
    if (ctx_ && api_.prewarm_car) {
      (void)api_.prewarm_car(ctx_, car_id, media_name, stable_id);
      if (car_id > 0) prewarmed_car_id_.store(car_id, std::memory_order_relaxed);
    }
  }

  void NotifySaveDecrypted() { save_decrypted_.store(true, std::memory_order_release); }

  bool ShouldHoldLoadingScreenForPriming() const {
    if (REXCVAR_GET(pinyon_shift_native_renderer) != "native") return false;
    if (REXCVAR_GET(pinyon_shift_native_renderer_compare) != 0u) return false;
    if (!save_decrypted_.load(std::memory_order_acquire)) return false;
    if (scene_primed_.load(std::memory_order_acquire)) return false;
    if (g_bypass_active.load(std::memory_order_acquire)) return false;
    return true;
  }

  void RegisterLoadingScreenDeadline(uint32_t renderer_guest_addr) {
    if (!renderer_guest_addr) return;
    const uint64_t now_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                         std::chrono::steady_clock::now().time_since_epoch())
                                         .count());
    held_loading_renderer_.store(renderer_guest_addr, std::memory_order_release);
    held_loading_start_ns_.store(now_ns, std::memory_order_release);
  }

  void TriggerCollisionVfx(const double pos[3], const float normal[3], const float vel[3],
                           float rel_speed_mps, bool should_spark, bool glass_shatter) {
    if (!g_renderer_ready.load(std::memory_order_acquire) || !api_.trigger_collision_vfx) return;
    std::lock_guard<std::mutex> lock(ctx_mutex_);
    if (!ctx_) return;
    api_.trigger_collision_vfx(ctx_, pos, normal, vel, rel_speed_mps, should_spark ? 1u : 0u,
                               glass_shatter ? 1u : 0u);
  }

 private:

  void MaybeReleaseHeldLoadingScreen() {
    uint32_t renderer = held_loading_renderer_.load(std::memory_order_acquire);
    if (!renderer) return;
    const uint64_t start_ns = held_loading_start_ns_.load(std::memory_order_acquire);
    const uint64_t prime_ns = held_prime_start_ns_.load(std::memory_order_acquire);
    const uint64_t now_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                         std::chrono::steady_clock::now().time_since_epoch())
                                         .count());
    const bool ready = scene_primed_.load(std::memory_order_acquire);
    const bool prime_cap = (prime_ns != 0ull) && (now_ns > prime_ns) &&
                           (now_ns - prime_ns >= 1'500'000'000ull);
    const bool outer_cap = (now_ns > start_ns) && (now_ns - start_ns >= 4'000'000'000ull);
    if (!ready && !prime_cap && !outer_cap) return;
    if (!held_loading_renderer_.compare_exchange_strong(renderer, 0u, std::memory_order_acq_rel)) {
      return;
    }
    held_prime_start_ns_.store(0ull, std::memory_order_release);
    auto* ks = rex::system::kernel_state();
    auto* mem = ks ? ks->memory() : nullptr;
    if (!mem || !GuestReadable(mem, renderer + 2088u, 8u)) return;
    // Clear FH1 loading screen minimum-time deadline (-1.0) so it exits immediately.
    constexpr uint64_t kNoDeadline = 0xBFF0000000000000ull;
    *mem->TranslateVirtual<rex::be_u64*>(renderer + 2088u) = kNoDeadline;
    const double hold_ms = double(now_ns - start_ns) / 1e6;
    const char* why = ready ? "primed" : (prime_cap ? "prime_cap" : "outer_cap");
    REXLOG_INFO("ForzaTech loading screen hold released ({}, {:.1f} ms)", why, hold_ms);
    pinyon_shift::diagnostics::RecordEvent(
        "native_renderer.loading_hold_released",
        {{"reason", why}, {"hold_ms", fmt::format("{:.1f}", hold_ms)}});
  }

  void MaybeStartPrimeSpawn(const char* world_name, double fx, double fz, int32_t car_id,
                            const char* media_name, uint64_t stable_id) {
    if (shutting_down_.load(std::memory_order_acquire)) return;
    if (prime_running_.exchange(true, std::memory_order_acq_rel)) return;
    const uint64_t now_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                         std::chrono::steady_clock::now().time_since_epoch())
                                         .count());
    held_prime_start_ns_.store(now_ns, std::memory_order_release);
    std::string wname = (world_name && *world_name) ? std::string(world_name) : "colorado";
    std::string mname = (media_name && *media_name) ? std::string(media_name) : std::string();
    std::lock_guard<std::mutex> plock(prime_mutex_);
    if (prime_thread_.joinable()) prime_thread_.join();
    prime_thread_ = std::thread([this, wname = std::move(wname), fx, fz, car_id,
                                 mname = std::move(mname), stable_id]() {
      const auto t0 = std::chrono::steady_clock::now();
      if (!shutting_down_.load(std::memory_order_acquire)) {
        char err[256]{};
        uint8_t ready = 0u;
        bool has_prime_api = false;
        for (int attempt = 0; attempt < 150 && !shutting_down_.load(std::memory_order_acquire);
             ++attempt) {
          {
            // Lock ctx_mutex_ ONLY for the brief prime_spawn poll; release BEFORE sleeping
            // so the Vulkan record thread never blocks on a 1.5s prime wait.
            std::lock_guard<std::mutex> cl(ctx_mutex_);
            if (!ctx_) break;
            if (!api_.prime_spawn) {
              active_world_name_ = wname;
              scene_primed_.store(true, std::memory_order_release);
              break;
            }
            has_prime_api = true;
            if (api_.prime_spawn(ctx_, wname.c_str(), fx, fz, car_id,
                                 mname.empty() ? nullptr : mname.c_str(), stable_id, &ready, err,
                                 sizeof(err)) != 0) {
              REXLOG_WARN("ForzaTech prime_spawn failed ({}): {}", wname, err);
              break;
            }
          }
          if (ready != 0u) break;
          std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        if (has_prime_api && !shutting_down_.load(std::memory_order_acquire)) {
          {
            std::lock_guard<std::mutex> cl(ctx_mutex_);
            if (ctx_) {
              active_world_name_ = wname;
              if (api_.reset_auto_exposure) api_.reset_auto_exposure(ctx_);
              scene_primed_.store(true, std::memory_order_release);
            }
          }
          const double prime_ms =
              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                  .count();
          REXLOG_INFO("ForzaTech prime_spawn complete ({}, ready={}) in {:.1f} ms", wname,
                      ready != 0u, prime_ms);
          pinyon_shift::diagnostics::RecordEvent(
              "native_renderer.prime_complete",
              {{"world", wname},
               {"ready", ready != 0u ? "1" : "0"},
               {"prime_ms", fmt::format("{:.1f}", prime_ms)}});
        }
      }
      prime_running_.store(false, std::memory_order_release);
    });
  }

  void InitRendererBackground(const rex::system::NativeVulkanDeviceInfo& dev_copy,
                              const MountConfig& mount_copy) {
    RenderApi local_api{};
    if (!local_api.Load()) return;
    ShiftBorrowedVulkanDesc desc{};
    desc.abi_version = SHIFT_FORZATECH_RENDER_ABI_VERSION;
    desc.instance = dev_copy.instance;
    desc.physical_device = dev_copy.physical_device;
    desc.device = dev_copy.device;
    desc.get_instance_proc_addr =
        reinterpret_cast<ShiftVkGetInstanceProcAddrFn>(dev_copy.get_instance_proc_addr);
    desc.graphics_queue_family = dev_copy.graphics_queue_family;
    desc.graphics_queue = dev_copy.graphics_queue;
    desc.transfer_queue = dev_copy.transfer_queue;
    desc.queue_lock_user = dev_copy.queue_lock_user;
    desc.lock_queue = dev_copy.lock_queue;
    desc.unlock_queue = dev_copy.unlock_queue;
    desc.enabled_features = dev_copy.enabled_feature_bits;
    desc.msaa = EffectiveNativeMsaa();
    desc.shadow_size = REXCVAR_GET(pinyon_shift_native_renderer_shadow_size);
    desc.shadow_cascades = REXCVAR_GET(pinyon_shift_native_renderer_shadow_cascades);
    desc.anisotropy = 16.0f;
    desc.rt_mode = uint8_t(REXCVAR_GET(pinyon_shift_native_renderer_rt));
    desc.quality_preset = uint8_t(REXCVAR_GET(pinyon_shift_native_renderer_quality));
    desc.reverse_z = 1u;
    std::string pcache_u8;
    const auto& state_root = pinyon_shift::diagnostics::StateRoot();
    if (!state_root.empty()) {
      const auto cache_path = state_root / "cache" / "shift_forzatech_vk_cache.bin";
      pcache_u8 = cache_path.string();
      desc.pipeline_cache_path = pcache_u8.c_str();
    }

    ShiftRenderContext* local_ctx = nullptr;
    char err[512]{};
    if (local_api.create(&desc, &local_ctx, err, sizeof(err)) != 0 || !local_ctx) {
      REXLOG_ERROR("ForzaTech native renderer create failed: {}", err);
      local_api.Unload();
      return;
    }
    const ShiftNativeGraphicsDesc init_gfx = BuildNativeGraphicsDesc();
    if (local_api.set_graphics) {
      if (local_api.set_graphics(local_ctx, &init_gfx, err, sizeof(err)) != 0) {
        REXLOG_WARN("ForzaTech init set_graphics warning: {}", err);
      }
    }
    {
      std::lock_guard<std::mutex> lock(fmv_mutex_);
      fmv_ctx_ = local_ctx;
      fmv_open_file_ = local_api.fmv_open_file;
      fmv_close_ = local_api.fmv_close;
      fmv_update_ = local_api.fmv_update;
      fmv_read_audio_stereo_ = local_api.fmv_read_audio_stereo;
      fmv_record_frame_ = local_api.fmv_record_frame;
      if (!pending_fmv_guest_path_.empty()) {
        const std::string pending = std::move(pending_fmv_guest_path_);
        pending_fmv_guest_path_.clear();
        (void)TryOpenNativeFmvLocked(pending);
      }
    }
    if (!shutting_down_.load(std::memory_order_acquire) && !mount_copy.game_root.empty()) {
      const std::string game_u8 = mount_copy.game_root.string();
      const std::string tu_u8 = mount_copy.tu_path.string();
      const std::string dlc_u8 = mount_copy.dlc_dir.string();
      std::vector<std::string> mod_u8;
      std::vector<const char*> mod_ptrs;
      for (const auto& m : mount_copy.mod_roots) {
        if (mod_u8.size() >= SHIFT_RENDER_MAX_EXTRA_ROOTS) break;
        mod_u8.push_back(m.string());
      }
      for (const auto& s : mod_u8) mod_ptrs.push_back(s.c_str());

      ShiftContentMountDesc mdesc{};
      mdesc.game_root = game_u8.c_str();
      mdesc.tu_path = tu_u8.empty() ? nullptr : tu_u8.c_str();
      mdesc.dlc_dir = dlc_u8.empty() ? nullptr : dlc_u8.c_str();
      mdesc.mod_root_count = uint32_t(mod_ptrs.size());
      for (uint32_t i = 0; i < mdesc.mod_root_count; ++i) mdesc.mod_roots[i] = mod_ptrs[i];
      // Defer initial world chunk streaming until the first save/player XYZ arrives via
      // shift_render_prime_spawn so we never waste seconds streaming default_spawn (0,0).
      mdesc.world_name = local_api.prime_spawn ? nullptr : "colorado";
      mdesc.stream_radius_m = 0.0f;
      if (local_api.mount_content(local_ctx, &mdesc, err, sizeof(err)) != 0) {
        REXLOG_WARN("ForzaTech content mount warning ({}): {}", game_u8, err);
      } else {
        REXLOG_INFO("ForzaTech native renderer mounted FH1 content from {} (async)", game_u8);
      }
      if (!shutting_down_.load(std::memory_order_acquire)) {
        const uint32_t tw = REXCVAR_GET(pinyon_shift_native_target_width);
        const uint32_t th = REXCVAR_GET(pinyon_shift_native_target_height);
        const auto sx_str = rex::cvar::GetFlagByName("draw_resolution_scale_x");
        const auto sy_str = rex::cvar::GetFlagByName("draw_resolution_scale_y");
        const uint32_t sx = std::clamp(sx_str.empty() ? 1u : uint32_t(std::atoi(sx_str.c_str())), 1u, 3u);
        const uint32_t sy = std::clamp(sy_str.empty() ? 1u : uint32_t(std::atoi(sy_str.c_str())), 1u, 3u);
        const uint32_t pw = (tw >= 640u && th >= 360u) ? tw : (1280u * sx);
        const uint32_t ph = (tw >= 640u && th >= 360u) ? th : (720u * sy);
        const uint8_t want_mv = IsTemporalUpscalerActive() ? 1u : 0u;
        if (local_api.prewarm_ex) {
          (void)local_api.prewarm_ex(local_ctx, pw, ph,
                                     uint32_t(VK_FORMAT_A2B10G10R10_UNORM_PACK32), want_mv, err,
                                     sizeof(err));
        } else if (local_api.prewarm) {
          (void)local_api.prewarm(local_ctx, pw, ph,
                                  uint32_t(VK_FORMAT_A2B10G10R10_UNORM_PACK32), err, sizeof(err));
        }
      }
    }
    if (shutting_down_.load(std::memory_order_acquire)) {
      {
        std::lock_guard<std::mutex> flock(fmv_mutex_);
        CloseNativeFmvLocked();
        fmv_ctx_ = nullptr;
      }
      local_api.destroy(local_ctx);
      local_api.Unload();
      return;
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      api_ = local_api;
      ctx_ = local_ctx;
      applied_msaa_ = init_gfx.msaa;
      applied_shadow_size_ = init_gfx.shadow_size;
      applied_shadow_cascades_ = init_gfx.shadow_cascades;
      applied_rt_ = init_gfx.rt_mode;
      applied_quality_ = init_gfx.quality_preset;
      applied_gfx_desc_ = init_gfx;
      has_applied_gfx_desc_ = true;
    }
    g_renderer_ready.store(true, std::memory_order_release);
    const int32_t queued_car = pending_prewarm_car_id_.exchange(0, std::memory_order_acq_rel);
    if (queued_car > 0) {
      PrewarmPlayerCar(queued_car, nullptr, 0u);
    }
  }

  bool EnsureRendererInitializedLocked() {
    if (ctx_) return true;
    if (!have_device_ || !api_.Load()) return false;

    ShiftBorrowedVulkanDesc desc{};
    desc.abi_version = SHIFT_FORZATECH_RENDER_ABI_VERSION;
    desc.instance = dev_info_.instance;
    desc.physical_device = dev_info_.physical_device;
    desc.device = dev_info_.device;
    desc.get_instance_proc_addr =
        reinterpret_cast<ShiftVkGetInstanceProcAddrFn>(dev_info_.get_instance_proc_addr);
    desc.graphics_queue_family = dev_info_.graphics_queue_family;
    desc.graphics_queue = dev_info_.graphics_queue;
    desc.transfer_queue = dev_info_.transfer_queue;
    desc.queue_lock_user = dev_info_.queue_lock_user;
    desc.lock_queue = dev_info_.lock_queue;
    desc.unlock_queue = dev_info_.unlock_queue;
    desc.enabled_features = dev_info_.enabled_feature_bits;
    desc.msaa = EffectiveNativeMsaa();
    desc.shadow_size = REXCVAR_GET(pinyon_shift_native_renderer_shadow_size);
    desc.shadow_cascades = REXCVAR_GET(pinyon_shift_native_renderer_shadow_cascades);
    desc.anisotropy = 16.0f;
    desc.rt_mode = uint8_t(REXCVAR_GET(pinyon_shift_native_renderer_rt));
    desc.quality_preset = uint8_t(REXCVAR_GET(pinyon_shift_native_renderer_quality));
    desc.reverse_z = 1u;
    std::string pcache_u8;
    const auto& state_root = pinyon_shift::diagnostics::StateRoot();
    if (!state_root.empty()) {
      const auto cache_path = state_root / "cache" / "shift_forzatech_vk_cache.bin";
      pcache_u8 = cache_path.string();
      desc.pipeline_cache_path = pcache_u8.c_str();
    }

    char err[512]{};
    if (api_.create(&desc, &ctx_, err, sizeof(err)) != 0 || !ctx_) {
      REXLOG_ERROR("ForzaTech native renderer create failed: {}", err);
      ctx_ = nullptr;
      return false;
    }
    if (!mount_.game_root.empty()) {
      const std::string game_u8 = mount_.game_root.string();
      const std::string tu_u8 = mount_.tu_path.string();
      const std::string dlc_u8 = mount_.dlc_dir.string();
      std::vector<std::string> mod_u8;
      std::vector<const char*> mod_ptrs;
      for (const auto& m : mount_.mod_roots) {
        if (mod_u8.size() >= SHIFT_RENDER_MAX_EXTRA_ROOTS) break;
        mod_u8.push_back(m.string());
      }
      for (const auto& s : mod_u8) mod_ptrs.push_back(s.c_str());

      ShiftContentMountDesc mdesc{};
      mdesc.game_root = game_u8.c_str();
      mdesc.tu_path = tu_u8.empty() ? nullptr : tu_u8.c_str();
      mdesc.dlc_dir = dlc_u8.empty() ? nullptr : dlc_u8.c_str();
      mdesc.mod_root_count = uint32_t(mod_ptrs.size());
      for (uint32_t i = 0; i < mdesc.mod_root_count; ++i) mdesc.mod_roots[i] = mod_ptrs[i];
      mdesc.world_name = "colorado";
      mdesc.stream_radius_m = 0.0f;
      if (api_.mount_content(ctx_, &mdesc, err, sizeof(err)) != 0) {
        REXLOG_WARN("ForzaTech content mount warning ({}): {}", game_u8, err);
      } else {
        REXLOG_INFO("ForzaTech native renderer mounted FH1 content from {}", game_u8);
      }
    }
    return true;
  }

  void WaitDeviceIdleLocked() {
    auto dev = reinterpret_cast<VkDevice>(dev_info_.device);
    if (!dev || !vkDeviceWaitIdle_) return;
    if (dev_info_.lock_queue) dev_info_.lock_queue(dev_info_.queue_lock_user, 0u);
    vkDeviceWaitIdle_(dev);
    if (dev_info_.unlock_queue) dev_info_.unlock_queue(dev_info_.queue_lock_user, 0u);
  }

  void DestroyTargetsLocked() {
    auto dev = reinterpret_cast<VkDevice>(dev_info_.device);
    if (!dev) return;
    for (auto& t : targets_) {
      if (t.view && vkDestroyImageView_) vkDestroyImageView_(dev, t.view, nullptr);
      if (t.image && vkDestroyImage_) vkDestroyImage_(dev, t.image, nullptr);
      if (t.memory && vkFreeMemory_) vkFreeMemory_(dev, t.memory, nullptr);
      t = {};
    }
  }

  bool EnsureTargetLocked(TargetSlot& t, uint32_t w, uint32_t h) {
    if (t.image && t.width == w && t.height == h) return true;
    auto dev = reinterpret_cast<VkDevice>(dev_info_.device);
    auto phys = reinterpret_cast<VkPhysicalDevice>(dev_info_.physical_device);
    if (!dev || !phys || !vkCreateImage_ || !vkAllocateMemory_ || !vkBindImageMemory_ ||
        !vkCreateImageView_ || !vkGetImageMemoryRequirements_ ||
        !vkGetPhysicalDeviceMemoryProperties_) {
      return false;
    }
    if (t.image) WaitDeviceIdleLocked();
    if (t.view && vkDestroyImageView_) vkDestroyImageView_(dev, t.view, nullptr);
    if (t.image && vkDestroyImage_) vkDestroyImage_(dev, t.image, nullptr);
    if (t.memory && vkFreeMemory_) vkFreeMemory_(dev, t.memory, nullptr);
    t = {};

    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    ici.extent = {w, h, 1};
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage_(dev, &ici, nullptr, &t.image) != VK_SUCCESS) return false;
    VkMemoryRequirements mr{};
    vkGetImageMemoryRequirements_(dev, t.image, &mr);
    VkPhysicalDeviceMemoryProperties mp{};
    vkGetPhysicalDeviceMemoryProperties_(phys, &mp);
    uint32_t mem_idx = UINT32_MAX;
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i) {
      if ((mr.memoryTypeBits & (1u << i)) &&
          (mp.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
        mem_idx = i;
        break;
      }
    }
    if (mem_idx == UINT32_MAX) return false;
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = mem_idx;
    if (vkAllocateMemory_(dev, &mai, nullptr, &t.memory) != VK_SUCCESS) return false;
    if (vkBindImageMemory_(dev, t.image, t.memory, 0) != VK_SUCCESS) return false;
    VkImageViewCreateInfo ivci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    ivci.image = t.image;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    ivci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView_(dev, &ivci, nullptr, &t.view) != VK_SUCCESS) return false;
    t.width = w;
    t.height = h;
    return true;
  }

  void ShutdownRendererLocked() {
    {
      std::lock_guard<std::mutex> flock(fmv_mutex_);
      CloseNativeFmvLocked();
      fmv_ctx_ = nullptr;
    }
    WaitDeviceIdleLocked();
    DestroyTargetsLocked();
    if (ctx_ && api_.destroy) {
      api_.destroy(ctx_);
      ctx_ = nullptr;
    }
    api_.Unload();
    last_depth_view_.store(0u, std::memory_order_relaxed);
    last_motion_view_.store(0u, std::memory_order_relaxed);
    last_depth_w_.store(0u, std::memory_order_relaxed);
    last_depth_h_.store(0u, std::memory_order_relaxed);
  }

  struct RecordPayload {
    BridgeState* self = nullptr;
    SceneSnapshot snap{};
    TargetSlot target{};
    bool want_motion = false;
    bool is_fmv = false;
    bool draw_native_hud = false;
    bool hud_only_diff = false;
    bool camera_cut = false;
    bool exposure_reset = false;
    float jitter_x = 0.0f;
    float jitter_y = 0.0f;
  };

  static int ReadNativeFmvAudioThunk(void* user, float* lr, int frames) {
    auto* self = static_cast<BridgeState*>(user);
    if (!self || !self->fmv_ctx_ || !self->fmv_read_audio_stereo_) return 0;
    return self->fmv_read_audio_stereo_(self->fmv_ctx_, lr, frames);
  }

  void CloseNativeFmvLocked() {
    pinyon_shift::guest_native::SetNativeFmvAudioSource(nullptr, nullptr);
    g_native_fmv_active.store(false, std::memory_order_release);
    g_native_fmv_finished.store(false, std::memory_order_release);
    pending_fmv_guest_path_.clear();
    if (fmv_ctx_ && fmv_close_) fmv_close_(fmv_ctx_);
    has_fmv_clock_ = false;
  }

  bool TryOpenNativeFmvLocked(std::string_view guest_path) {
    if (!fmv_ctx_ || !fmv_open_file_ || !fmv_update_ || !fmv_record_frame_) return false;
    if (mount_.game_root.empty()) return false;
    std::string rel(guest_path);
    const auto colon = rel.find(':');
    if (colon != std::string::npos) rel = rel.substr(colon + 1);
    while (!rel.empty() && (rel.front() == '\\' || rel.front() == '/')) rel.erase(rel.begin());
    std::replace(rel.begin(), rel.end(), '\\', '/');
    std::filesystem::path host_path = mount_.game_root / std::filesystem::path(rel);
    std::error_code ec;
    if (!std::filesystem::exists(host_path, ec)) return false;
    const std::string host_u8 = host_path.string();
    char err[256]{};
    if (fmv_open_file_(fmv_ctx_, host_u8.c_str(), "EN", 1280u, 720u, 0u, err, sizeof(err)) != 0) {
      REXLOG_WARN("ForzaTech native FMV open failed ({}): {}", host_u8, err);
      return false;
    }
    g_native_fmv_finished.store(false, std::memory_order_release);
    g_native_fmv_active.store(true, std::memory_order_release);
    has_fmv_clock_ = false;
    pinyon_shift::guest_native::SetNativeFmvAudioSource(&ReadNativeFmvAudioThunk, this);
    REXLOG_INFO("ForzaTech native FMV started: {}", host_u8);
    return true;
  }

  static void RecordCallbackThunk(void* vk_cmd, void* user) {
    auto* p = static_cast<RecordPayload*>(user);
    if (!p || !p->self) return;
    if (p->is_fmv) {
      p->self->ExecuteRecordFmv(vk_cmd, *p);
      return;
    }
    p->self->ExecuteRecord(vk_cmd, *p);
  }

  void ExecuteRecordFmv(void* vk_cmd, const RecordPayload& p) {
    std::lock_guard<std::mutex> flock(fmv_mutex_);
    if (!fmv_ctx_ || !fmv_record_frame_) return;
    ShiftRenderTargetDesc td{};
    td.cmd = vk_cmd;
    td.color_image = reinterpret_cast<ShiftVkObject>(p.target.image);
    td.color_view = reinterpret_cast<ShiftVkObject>(p.target.view);
    td.color_format = uint32_t(VK_FORMAT_A2B10G10R10_UNORM_PACK32);
    td.color_final_layout = uint32_t(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    td.width = p.target.width;
    td.height = p.target.height;
    char err[256]{};
    if (fmv_record_frame_(fmv_ctx_, &td, err, sizeof(err)) != 0) {
      REXLOG_WARN("ForzaTech native FMV record_frame failed: {}", err);
    }
  }

  void ExecuteRecord(void* vk_cmd, const RecordPayload& p) {
    const auto t_lock0 = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> cl(ctx_mutex_);
    const auto t_lock1 = std::chrono::steady_clock::now();
    if (!ctx_ || !api_.record_frame) return;
    SyncHotReloadAndLiveryLocked(p.snap);
    const auto t_sync1 = std::chrono::steady_clock::now();
    if ((p.exposure_reset || reset_exposure_on_reentry_.exchange(false, std::memory_order_acq_rel)) &&
        api_.reset_auto_exposure) {
      api_.reset_auto_exposure(ctx_);
    }
    ShiftFrameDesc fd{};
    fd.frame_seq = p.snap.seq;
    std::memcpy(fd.view_proj_d, p.snap.view_proj_d, sizeof(fd.view_proj_d));
    std::memcpy(fd.eye_d, p.snap.eye_d, sizeof(fd.eye_d));
    fd.near_plane = p.snap.near_plane;
    fd.far_plane = p.snap.far_plane;
    fd.proj00 = p.snap.proj00;
    fd.proj11 = p.snap.proj11;
    if (p.target.width > 0u && p.target.height > 0u) {
      fd.jitter_uv_x = p.jitter_x / float(p.target.width);
      fd.jitter_uv_y = p.jitter_y / float(p.target.height);
    }
    // Advance real_time_sec continuously on every presented host frame (144 Hz smooth)
    // when unpaused so animated props, flags, foliage, and crowds never step at 30 Hz.
    const auto anim_now = std::chrono::steady_clock::now();
    float smooth_dt = p.snap.dt_sec;
    if (has_host_anim_clock_ && !p.snap.is_paused && !p.snap.is_rewinding) {
      const float host_dt = std::clamp(
          std::chrono::duration<float>(anim_now - last_host_anim_tp_).count(), 0.001f, 0.1f);
      host_anim_time_s_ += host_dt;
      smooth_dt = host_dt;
    } else if (!has_host_anim_clock_) {
      host_anim_time_s_ = p.snap.real_time_sec;
      has_host_anim_clock_ = true;
    }
    last_host_anim_tp_ = anim_now;
    fd.time_of_day_sec = p.snap.time_of_day_sec;
    fd.real_time_sec = host_anim_time_s_;
    fd.dt_sec = smooth_dt;
    fd.tunnel_blend = p.snap.tunnel_blend;
    std::memcpy(fd.screen_fade_rgba, p.snap.screen_fade_rgba, sizeof(fd.screen_fade_rgba));
    fd.is_paused = p.snap.is_paused ? 1u : 0u;
    fd.is_showroom = p.snap.is_showroom ? 1u : 0u;
    fd.want_motion_vectors = p.want_motion ? 1u : 0u;
    fd.track_id = p.snap.track_id;
    fd.game_mode = p.snap.game_mode;
    fd.camera_mode = p.snap.camera_mode;
    fd.is_rewinding = p.snap.is_rewinding ? 1u : 0u;
    fd.race_started = p.snap.race_started ? 1u : 0u;
    if (api_.trigger_world_vfx && (p.snap.game_mode == 3u || p.snap.game_mode == 18u)) {
      if (p.snap.race_started && !prev_race_started_vfx_ && p.snap.car_count > 0u) {
        const float up_dir[3] = {0.0f, 1.0f, 0.0f};
        if (p.snap.checkpoint_count > 0u) {
          const auto& cp = p.snap.checkpoints[0];
          const double pa[3] = {cp.indicator_a[0], cp.indicator_a[1], cp.indicator_a[2]};
          const double pb[3] = {cp.indicator_b[0], cp.indicator_b[1], cp.indicator_b[2]};
          api_.trigger_world_vfx(ctx_, 1u, pa, up_dir, 1.0f);
          api_.trigger_world_vfx(ctx_, 1u, pb, up_dir, 1.0f);
          api_.trigger_world_vfx(ctx_, 2u, pa, up_dir, 1.0f);
          api_.trigger_world_vfx(ctx_, 2u, pb, up_dir, 1.0f);
        } else {
          api_.trigger_world_vfx(ctx_, 1u, p.snap.cars[0].position, up_dir, 1.0f);
        }
      }
      prev_race_started_vfx_ = p.snap.race_started;
    } else {
      prev_race_started_vfx_ = false;
    }
    uint8_t pfx = 0u;
    if (REXCVAR_GET(disable_motion_blur) || p.snap.suppress_motion_blur || p.snap.is_paused ||
        p.snap.is_rewinding || p.snap.is_showroom) {
      pfx |= SHIFT_POST_FX_DISABLE_MOTION_BLUR;
    }
    if (!REXCVAR_GET(pinyon_shift_native_bloom)) pfx |= SHIFT_POST_FX_DISABLE_BLOOM;
    if (!REXCVAR_GET(pinyon_shift_native_dof)) pfx |= SHIFT_POST_FX_DISABLE_DOF;
    if (p.want_motion) pfx |= SHIFT_POST_FX_TEMPORAL_UPSCALER;
    if (p.camera_cut) pfx |= SHIFT_POST_FX_CAMERA_CUT;
    fd.post_fx_flags = pfx;
    fd.hud_only_diff_mode = p.hud_only_diff ? 1u : 0u;
    fd.race_time_s = p.snap.race_time_s;
    fd.rearview_mirror_enabled =
        (p.snap.camera_mode == 2u || (p.snap.rearview_mirror_enabled && p.draw_native_hud)) ? 1u : 0u;
    std::memcpy(fd.mirror_vp, p.snap.mirror_vp, sizeof(fd.mirror_vp));
    std::memcpy(fd.mirror_eye, p.snap.mirror_eye, sizeof(fd.mirror_eye));
    fd.car_count = p.snap.car_count;
    fd.cars = p.snap.cars;
    fd.checkpoint_count = p.snap.checkpoint_count;
    fd.checkpoints = p.snap.checkpoints;
    fd.driving_line_vertex_count = p.snap.driving_line_count;
    fd.driving_line_vertices = p.snap.driving_line;
    fd.animated_object_count = p.snap.animated_object_count;
    fd.animated_objects = p.snap.animated_objects;
    fd.smashable_body_count = p.snap.smashable_body_count;
    fd.smashable_bodies = p.snap.smashable_bodies;
    fd.guest_smashables_authoritative = p.snap.guest_smashables_authoritative ? 1u : 0u;
    fd.wristband_tier = g_wristband_tier.load(std::memory_order_relaxed);
    fd.hidden_world_object_count = p.snap.hidden_world_object_count;
    fd.hidden_world_objects = p.snap.hidden_world_objects;
    fd.frame_flags = p.snap.frame_flags;
    fd.crowd_spectator_count = p.snap.crowd_spectator_count;
    fd.crowd_spectators = p.snap.crowd_spectators;
    fd.crowd_layout_hash = p.snap.crowd_layout_hash;
    fd.skid_quad_count = p.snap.skid_quad_count;
    fd.skid_quads = p.snap.skid_quads;
    fd.skid_layout_hash = p.snap.skid_layout_hash;
    fd.particle_emitter_count = p.snap.particle_emitter_count;
    fd.particle_emitters = p.snap.particle_emitters;
    fd.particle_count = p.snap.particle_count;
    fd.particles = p.snap.particles;
    fd.particle_layout_hash = p.snap.particle_layout_hash;
    ShiftDrivingHudState hud_local{};
    if (p.draw_native_hud) {
      hud_local = p.snap.hud;
      hud_local.blips = p.snap.hud_blips;
      hud_local.leaderboard = p.snap.hud_leaderboard;
      hud_local.gps_route = p.snap.hud_gps_route;
      hud_local.gps_route_count = p.snap.hud_gps_route_count;
      hud_local.barn_find_zones = p.snap.hud_barn_find_zones;
      hud_local.barn_find_zone_count = p.snap.hud_barn_find_zone_count;
      fd.hud = &hud_local;
    }

    ShiftRenderTargetDesc td{};
    td.cmd = vk_cmd;
    td.color_image = reinterpret_cast<ShiftVkObject>(p.target.image);
    td.color_view = reinterpret_cast<ShiftVkObject>(p.target.view);
    td.color_format = uint32_t(VK_FORMAT_A2B10G10R10_UNORM_PACK32);
    td.color_final_layout = uint32_t(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    td.width = p.target.width;
    td.height = p.target.height;

    ShiftRenderFrameOutput info{};
    char err[256]{};
    if (api_.record_frame(ctx_, &fd, &td, &info, err, sizeof(err)) != 0) {
      REXLOG_WARN("ForzaTech record_frame failed: {}", err);
    } else {
      if (info.adapted_luminance > 0.0f) {
        last_adapted_lum_.store(info.adapted_luminance, std::memory_order_relaxed);
      }
      for (uint32_t fw = 0u; fw < info.firework_detonations; ++fw) {
        pinyon_shift::native_audio::forzatech_audio_bridge::TriggerFirework(240.0f, 0.0f, 0.85f);
      }
      last_depth_view_.store(info.depth_view, std::memory_order_release);
      last_motion_view_.store(info.motion_view, std::memory_order_release);
      last_depth_w_.store(info.depth_width, std::memory_order_release);
      last_depth_h_.store(info.depth_height, std::memory_order_release);
      pinyon_shift::diagnostics::NativeRecordSample ns{};
      ns.frame_seq = p.snap.seq;
      ns.capture_guest_ms = float(last_capture_ms_.load(std::memory_order_relaxed));
      ns.mutex_wait_ms = float(std::chrono::duration<double, std::milli>(t_lock1 - t_lock0).count());
      ns.livery_sync_ms = float(std::chrono::duration<double, std::milli>(t_sync1 - t_lock1).count());
      ns.tod_lut_ms = info.cpu_ms.tod_lut_ms;
      ns.stream_poll_ms = info.cpu_ms.stream_poll_ms;
      ns.car_drain_ms = info.cpu_ms.car_drain_ms;
      ns.world_life_ms = info.cpu_ms.world_life_ms;
      ns.hud_build_ms = info.cpu_ms.hud_build_ms;
      ns.vk_record_ms = info.cpu_ms.vk_record_ms;
      ns.total_native_cpu_ms = info.cpu_ms.total_ms;
      ns.native_gpu_ms = info.gpu_frame_ms;
      ns.gpu_pass_count = std::min<uint32_t>(info.gpu_pass_count, 16u);
      for (uint32_t pi = 0; pi < ns.gpu_pass_count; ++pi) {
        std::memcpy(ns.gpu_passes[pi].name, info.gpu_passes[pi].name,
                    sizeof(ns.gpu_passes[pi].name));
        ns.gpu_passes[pi].gpu_ms = info.gpu_passes[pi].gpu_ms;
      }
      pinyon_shift::diagnostics::RecordNativeRenderSample(ns);
      if (api_.get_debug_stats) {
        const uint64_t now_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                             std::chrono::steady_clock::now().time_since_epoch())
                                             .count());
        const uint64_t active_until = debug_overlay_active_until_ns_.load(std::memory_order_relaxed);
        const bool need_initial = !has_debug_stats_atomic_.load(std::memory_order_relaxed);
        const bool need_once = poll_stats_once_.exchange(false, std::memory_order_acq_rel);
        const bool overlay_vis = debug_overlay_visible_.load(std::memory_order_relaxed);
        if (need_initial || need_once ||
            ((overlay_vis || now_ns <= active_until) &&
             now_ns - last_debug_stats_poll_ns_ >= 100'000'000ull)) {
          ShiftRenderDebugStats ds{};
          if (api_.get_debug_stats(ctx_, &ds) == 0) {
            std::lock_guard<std::mutex> dlock(debug_stats_mutex_);
            last_debug_stats_ = ds;
            has_debug_stats_ = true;
            has_debug_stats_atomic_.store(true, std::memory_order_relaxed);
            last_debug_stats_poll_ns_ = now_ns;
          }
        }
      }
    }
  }

  void SyncHotReloadAndLiveryLocked(const SceneSnapshot& latest) {
    if (!has_applied_gfx_desc_ || (++gfx_poll_counter_ & 15u) == 0u) {
      const ShiftNativeGraphicsDesc gfx = BuildNativeGraphicsDesc();
      if (api_.set_graphics &&
          (!has_applied_gfx_desc_ ||
           std::memcmp(&gfx, &applied_gfx_desc_, sizeof(gfx)) != 0)) {
        WaitDeviceIdleLocked();
        char err[256]{};
        if (api_.set_graphics(ctx_, &gfx, err, sizeof(err)) == 0) {
          applied_gfx_desc_ = gfx;
          has_applied_gfx_desc_ = true;
          applied_msaa_ = gfx.msaa;
          applied_shadow_size_ = gfx.shadow_size;
          applied_shadow_cascades_ = gfx.shadow_cascades;
          applied_rt_ = gfx.rt_mode;
          applied_quality_ = gfx.quality_preset;
          last_depth_view_.store(0u, std::memory_order_relaxed);
          last_motion_view_.store(0u, std::memory_order_relaxed);
        } else {
          REXLOG_WARN("ForzaTech set_graphics failed: {}", err);
        }
      } else if (!api_.set_graphics && api_.set_quality &&
                 (gfx.msaa != applied_msaa_ || gfx.shadow_size != applied_shadow_size_ ||
                  gfx.shadow_cascades != applied_shadow_cascades_ || gfx.rt_mode != applied_rt_ ||
                  gfx.quality_preset != applied_quality_)) {
        WaitDeviceIdleLocked();
        char err[256]{};
        if (api_.set_quality(ctx_, gfx.msaa, gfx.shadow_size, gfx.shadow_cascades, gfx.rt_mode,
                             gfx.quality_preset, err, sizeof(err)) == 0) {
          applied_msaa_ = gfx.msaa;
          applied_shadow_size_ = gfx.shadow_size;
          applied_shadow_cascades_ = gfx.shadow_cascades;
          applied_rt_ = gfx.rt_mode;
          applied_quality_ = gfx.quality_preset;
          last_depth_view_.store(0u, std::memory_order_relaxed);
          last_motion_view_.store(0u, std::memory_order_relaxed);
        } else {
          REXLOG_WARN("ForzaTech set_quality failed: {}", err);
        }
      }
    }

    if (api_.set_car_damage_ex || api_.set_car_damage) {
      auto* ks = rex::system::kernel_state();
      auto* mem = ks ? ks->memory() : nullptr;
      static thread_local std::vector<float> voxel_scratch;
      for (uint32_t ci = 0u; ci < latest.car_count; ++ci) {
        const DamageMirrorState& dmg = latest.car_damages[ci];
        if (!dmg.valid || !dmg.stable_id) continue;
        if (api_.has_car_asset && api_.has_car_asset(ctx_, dmg.stable_id) == 0) continue;
        const auto it = last_damage_by_id_.find(dmg.stable_id);
        const DamageMirrorState prev = (it != last_damage_by_id_.end()) ? it->second : DamageMirrorState{};
        bool glass_changed = false;
        for (int g = 0; g < 5; ++g) {
          if (std::fabs(dmg.glass_damage[g] - prev.glass_damage[g]) > 0.005f) glass_changed = true;
        }
        if (!prev.valid || dmg.voxel_hash != prev.voxel_hash || dmg.has_voxel_grid != prev.has_voxel_grid ||
            std::fabs(dmg.overall_damage - prev.overall_damage) > 0.005f ||
            dmg.detached_mask != prev.detached_mask || dmg.glass_broken_mask != prev.glass_broken_mask ||
            glass_changed || std::fabs(dmg.body_dirt - prev.body_dirt) > 0.02f ||
            std::fabs(dmg.tyre_dirt - prev.tyre_dirt) > 0.02f) {
          if (api_.set_car_damage_ex) {
            ShiftCarDamageDesc desc{};
            desc.body_dirt = dmg.body_dirt;
            desc.tyre_dirt = dmg.tyre_dirt;
            desc.overall_damage = dmg.overall_damage;
            desc.detached_mask = dmg.detached_mask;
            desc.glass_broken_mask = dmg.glass_broken_mask;
            for (int g = 0; g < 5; ++g) desc.glass_damage[g] = dmg.glass_damage[g];
            if (dmg.has_voxel_grid && dmg.voxel_guest_addr && mem &&
                GuestReadable(mem, dmg.voxel_guest_addr, 32000u)) {
              voxel_scratch.resize(8000u);
              for (size_t wi = 0; wi < 8000u; ++wi) {
                const float fv = ReadBeF32(mem, dmg.voxel_guest_addr + uint32_t(wi * 4u));
                voxel_scratch[wi] = (std::isfinite(fv) && fv >= 0.0f && fv <= 4.0f) ? fv : 0.0f;
              }
              desc.has_voxel_grid = 1u;
              for (int k = 0; k < 3; ++k) {
                desc.bbox_min[k] = dmg.bbox_min[k];
                desc.bbox_max[k] = dmg.bbox_max[k];
              }
              desc.voxel_grid_8000 = voxel_scratch.data();
            }
            api_.set_car_damage_ex(ctx_, dmg.stable_id, &desc);
          } else if (api_.set_car_damage) {
            api_.set_car_damage(ctx_, dmg.stable_id, dmg.body_dirt, dmg.tyre_dirt,
                                dmg.overall_damage, dmg.detached_mask);
          }
          last_damage_by_id_[dmg.stable_id] = dmg;
        }
      }
    }

    if ((api_.set_car_livery_blocks || api_.set_car_livery_rgba) && latest.car_count > 0u) {
      auto* ks = rex::system::kernel_state();
      auto* mem = ks ? ks->memory() : nullptr;
      uint32_t uploads_this_frame = 0u;
      for (uint32_t ci = 0; ci < latest.car_count && uploads_this_frame < 1u; ++ci) {
        const LiveryMirrorEntry& liv = latest.liveries[ci];
        if (!liv.stable_id) continue;
        const auto it = last_liveries_by_id_.find(liv.stable_id);
        const LiveryMirrorEntry prev = (it != last_liveries_by_id_.end()) ? it->second : LiveryMirrorEntry{};
        const bool changed = (liv.has_baked != prev.has_baked || liv.base_addr != prev.base_addr ||
                              liv.data_format != prev.data_format || liv.width != prev.width ||
                              liv.height != prev.height || liv.pitch_px != prev.pitch_px ||
                              liv.tiled != prev.tiled);
        if (!changed) continue;
        if (liv.has_baked) {
          // Skip expensive CPU Xenos untiling while this car's async .carbin bake is still in flight.
          if (api_.has_car_asset && api_.has_car_asset(ctx_, liv.stable_id) == 0) continue;
          char err[256]{};
          uint32_t fmt = SHIFT_LIVERY_FMT_RGBA8;
          if (api_.set_car_livery_blocks &&
              ExtractGuestLiveryBlocks(mem, liv, livery_scratch_, fmt)) {
            if (api_.set_car_livery_blocks(ctx_, liv.stable_id, livery_scratch_.data(),
                                           livery_scratch_.size(), liv.width, liv.height, fmt, err,
                                           sizeof(err)) == 0) {
              last_liveries_by_id_[liv.stable_id] = liv;
              ++uploads_this_frame;
            }
          } else if (api_.set_car_livery_rgba &&
                     DecodeGuestLiveryToRgba(mem, liv, livery_scratch_)) {
            if (api_.set_car_livery_rgba(ctx_, liv.stable_id, livery_scratch_.data(), liv.width,
                                         liv.height, err, sizeof(err)) == 0) {
              last_liveries_by_id_[liv.stable_id] = liv;
              ++uploads_this_frame;
            }
          }
        } else if (api_.clear_car_livery && prev.has_baked) {
          api_.clear_car_livery(ctx_, liv.stable_id);
          last_liveries_by_id_[liv.stable_id] = liv;
        }
      }
    }
  }

  bool OnPrepareSwap(const rex::system::NativePreSwapRequest& req,
                     rex::system::NativePreSwapResult& out) {
    if (g_native_fmv_active.load(std::memory_order_acquire)) {
      std::lock_guard<std::mutex> flock(fmv_mutex_);
      if (fmv_ctx_ && fmv_update_ && fmv_record_frame_) {
        const auto now = std::chrono::steady_clock::now();
        double dt = 1.0 / 60.0;
        if (has_fmv_clock_) {
          dt = std::clamp(std::chrono::duration<double>(now - last_fmv_time_).count(), 0.001, 0.1);
        }
        last_fmv_time_ = now;
        has_fmv_clock_ = true;
        uint8_t finished = 0u;
        (void)fmv_update_(fmv_ctx_, dt, 1u, &finished);
        if (finished != 0u) g_native_fmv_finished.store(true, std::memory_order_release);
        std::lock_guard<std::mutex> lock(mutex_);
        const uint32_t slot = target_index_++ % kTargetSlots;
        if (EnsureTargetLocked(targets_[slot], req.width, req.height)) {
          RecordPayload& payload = payloads_[slot];
          payload.self = this;
          payload.target = targets_[slot];
          payload.is_fmv = true;
          out.active = true;
          out.record_callback = &RecordCallbackThunk;
          out.record_user = &payload;
          out.color_image = reinterpret_cast<uint64_t>(targets_[slot].image);
          out.color_view = reinterpret_cast<uint64_t>(targets_[slot].view);
          out.adapted_luminance = 0.5f;
          out.compare_mode = 0u;
          return true;
        }
      }
    }
    const uint32_t cap_st = dual_cap_state_.load(std::memory_order_acquire);
    const uint32_t cvar_compare = REXCVAR_GET(pinyon_shift_native_renderer_compare);
    const bool renderer_native = (REXCVAR_GET(pinyon_shift_native_renderer) == "native");
    const bool hold_exit = !renderer_native && cvar_compare == 0u && cap_st == 0u &&
                           (req.frame_sequence <= exit_hold_until_seq_.load(std::memory_order_acquire));
    if (!renderer_native && cvar_compare == 0u && cap_st == 0u && !hold_exit) return false;
    if (!g_renderer_ready.load(std::memory_order_acquire)) return false;
    if (!scene_primed_.load(std::memory_order_acquire)) return false;
    const uint32_t wr = ring_write_.load(std::memory_order_acquire);
    if (wr == 0u) return false;
    uint32_t compare_mode = cvar_compare;
    if (cap_st == 1u) {
      if (dual_cap_warmup_left_ > 1u) {
        --dual_cap_warmup_left_;
        return false;  // Let Xenos execute clean 3D + shadows + envmaps on warmup frames.
      }
      if (dual_cap_warmup_left_ == 1u) {
        --dual_cap_warmup_left_;
        compare_mode = 3u;  // Arms hud_snapshot_view for the next lockstep frame.
        poll_stats_once_.store(true, std::memory_order_release);
      } else {
        compare_mode = 3u;
        dual_cap_target_seq_.store(req.frame_sequence, std::memory_order_release);
        dual_cap_state_.store(2u, std::memory_order_release);
        poll_stats_once_.store(true, std::memory_order_release);
      }
    } else if (cap_st >= 2u) {
      compare_mode = 3u;
    }

    // Match req.frame_sequence in ring_ so CP never reads ahead of the frame being swapped.
    // Xenos HUD telemetry (compare_mode 4/5) trails physics by 1 frame, whereas 3D (compare_mode 3) matches N.
    const uint64_t target_seq =
        ((compare_mode == 4u || compare_mode == 5u) && req.frame_sequence > 0u)
            ? (req.frame_sequence - 1u)
            : req.frame_sequence;
    const uint32_t avail = std::min(wr, kRingSize);
    const SceneSnapshot* chosen = nullptr;
    const SceneSnapshot* best_le = nullptr;
    for (uint32_t k = 0; k < avail; ++k) {
      const SceneSnapshot& s = ring_[(wr - 1u - k) & (kRingSize - 1u)];
      if (s.seq == target_seq) {
        chosen = &s;
        break;
      }
      if (s.seq <= target_seq && (!best_le || s.seq > best_le->seq)) {
        best_le = &s;
      }
    }
    const SceneSnapshot& latest =
        chosen ? *chosen : (best_le ? *best_le : ring_[(wr - 1u) & (kRingSize - 1u)]);
    const bool host_ui_open = rex::kernel::xam::xeXamIsUIActive();
    const bool holding_exit =
        ((req.frame_sequence <= exit_hold_until_seq_.load(std::memory_order_acquire)) ||
         host_ui_open) &&
        has_last_valid_snap_;
    const SceneSnapshot& use_snap_ref =
        (!latest.valid_3d && holding_exit) ? last_valid_snap_ : latest;
    if (!use_snap_ref.valid_3d) return false;
    if (latest.valid_3d) {
      last_valid_snap_.CopyFrom(latest);
      has_last_valid_snap_ = true;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (!ctx_) return false;

    const NativeFrameSizing sizing = ComputeNativeFrameSizing(req, compare_mode);
    g_native_live_render_w.store(sizing.render_w, std::memory_order_relaxed);
    g_native_live_render_h.store(sizing.render_h, std::memory_order_relaxed);
    g_native_live_output_w.store(sizing.display_w, std::memory_order_relaxed);
    g_native_live_output_h.store(sizing.display_h, std::memory_order_relaxed);
    g_native_active_aspect.store(
        compare_mode == 0u ? (float(sizing.display_w) / float(std::max(sizing.display_h, 1u)))
                           : 0.0f,
        std::memory_order_relaxed);

    const uint32_t slot = target_index_++ % kTargetSlots;
    if (!EnsureTargetLocked(targets_[slot], sizing.render_w, sizing.render_h)) return false;

    RecordPayload& payload = payloads_[slot];
    payload.self = this;
    payload.snap.CopyFrom(use_snap_ref);
    if (host_ui_open) {
      payload.snap.is_paused = true;
      payload.snap.host_ui_open = true;
    }
    const SceneSnapshot& use_snap = payload.snap;
    payload.target = targets_[slot];
    payload.want_motion = req.want_motion_vectors;
    payload.is_fmv = false;
    const bool holding_stage4_exit =
        (req.frame_sequence <= stage4_exit_hold_seq_.load(std::memory_order_acquire));
    payload.hud_only_diff = (compare_mode == 4u || compare_mode == 5u);
    payload.draw_native_hud =
        ((compare_mode == 4u || compare_mode == 5u) && use_snap.hud.enabled != 0u) ||
        ((compare_mode == 0u) &&
         (g_full_bypass_active.load(std::memory_order_acquire) || holding_stage4_exit) &&
         use_snap.pure_driving_stage4 && !req.has_hud && use_snap.hud.enabled != 0u);
    payload.jitter_x = req.jitter_x;
    payload.jitter_y = req.jitter_y;

    const double dx = use_snap.eye_d[0] - prev_eye_d_[0];
    const double dy = use_snap.eye_d[1] - prev_eye_d_[1];
    const double dz = use_snap.eye_d[2] - prev_eye_d_[2];
    const bool camera_cut = !has_prev_eye_ || (dx * dx + dy * dy + dz * dz > 100.0) ||
                            use_snap.camera_mode != prev_camera_mode_ ||
                            use_snap.is_rewinding != prev_rewinding_ ||
                            use_snap.is_showroom != prev_showroom_;
    // Only snap auto-exposure on genuine teleports (>100 m) or showroom/world transitions;
    // camera-mode switches, rewind, pause, and brief hitches adapt smoothly via ToneMapeDelay.
    const bool exposure_reset = !has_prev_eye_ || (dx * dx + dy * dy + dz * dz > 10000.0) ||
                                use_snap.is_showroom != prev_showroom_;
    payload.camera_cut = camera_cut;
    payload.exposure_reset = exposure_reset;
    prev_eye_d_[0] = use_snap.eye_d[0];
    prev_eye_d_[1] = use_snap.eye_d[1];
    prev_eye_d_[2] = use_snap.eye_d[2];
    prev_camera_mode_ = use_snap.camera_mode;
    prev_rewinding_ = use_snap.is_rewinding;
    prev_showroom_ = use_snap.is_showroom;
    has_prev_eye_ = true;

    out.active = true;
    out.skip_hud_composite = host_ui_open;
    out.record_callback = &RecordCallbackThunk;
    out.record_user = &payload;
    out.color_image = reinterpret_cast<uint64_t>(targets_[slot].image);
    out.color_view = reinterpret_cast<uint64_t>(targets_[slot].view);
    out.render_width = sizing.render_w;
    out.render_height = sizing.render_h;
    out.display_width = sizing.display_w;
    out.display_height = sizing.display_h;
    out.pre_scaled_render = sizing.pre_scaled;
    out.suppress_swap_post_aa = IsTemporalUpscalerActive();
    out.adapted_luminance = last_adapted_lum_.load(std::memory_order_relaxed);
    out.near_plane = use_snap.near_plane;
    out.far_plane = use_snap.far_plane;
    out.fov_y = use_snap.fov_y;
    out.jitter_x = -req.jitter_x;
    out.jitter_y = -req.jitter_y;
    out.cut = camera_cut;
    out.compare_mode = compare_mode;
    out.compare_split =
        float(std::clamp(REXCVAR_GET(pinyon_shift_native_renderer_compare_split), 0.05, 0.95));
    if (compare_mode == 0u && req.want_motion_vectors &&
        last_depth_w_.load(std::memory_order_acquire) == sizing.render_w &&
        last_depth_h_.load(std::memory_order_acquire) == sizing.render_h) {
      out.depth_view = last_depth_view_.load(std::memory_order_acquire);
      out.motion_view = last_motion_view_.load(std::memory_order_acquire);
    }
    if (dual_cap_state_.load(std::memory_order_acquire) == 2u) {
      std::lock_guard<std::mutex> dlk(dual_cap_mutex_);
      dual_cap_meta_ = {};
      dual_cap_meta_.frame_seq = req.frame_sequence;
      dual_cap_meta_.track_id = use_snap.track_id;
      dual_cap_meta_.game_mode = use_snap.game_mode;
      dual_cap_meta_.camera_mode = use_snap.camera_mode;
      dual_cap_meta_.width = req.width;
      dual_cap_meta_.height = req.height;
      dual_cap_meta_.time_of_day_sec = use_snap.time_of_day_sec;
      dual_cap_meta_.is_paused = use_snap.is_paused;
      dual_cap_meta_.is_showroom = use_snap.is_showroom;
      dual_cap_meta_.valid = true;
      std::memcpy(dual_cap_meta_.eye_world, use_snap.eye_d, sizeof(dual_cap_meta_.eye_world));
      if (use_snap.car_count > 0u) {
        dual_cap_meta_.car_id = uint32_t(use_snap.cars[0].car_id);
        std::memcpy(dual_cap_meta_.car_world, use_snap.cars[0].position, sizeof(dual_cap_meta_.car_world));
        std::snprintf(dual_cap_meta_.car_media_name, sizeof(dual_cap_meta_.car_media_name), "%s",
                      use_snap.cars[0].media_name);
      }
      std::snprintf(dual_cap_meta_.world_name, sizeof(dual_cap_meta_.world_name), "%s",
                    active_world_name_.c_str());
      std::snprintf(dual_cap_meta_.prior_renderer, sizeof(dual_cap_meta_.prior_renderer), "%s",
                    dual_cap_prior_renderer_.c_str());
      {
        std::lock_guard<std::mutex> dslk(debug_stats_mutex_);
        if (has_debug_stats_) {
          dual_cap_meta_.resident_draws = last_debug_stats_.resident_draws;
          dual_cap_meta_.draws_drawn = last_debug_stats_.draws_drawn;
          dual_cap_meta_.draws_culled = last_debug_stats_.draws_culled;
          dual_cap_meta_.hiz_culled = last_debug_stats_.hiz_culled;
          dual_cap_meta_.shadow_draws = last_debug_stats_.shadow_draws;
          dual_cap_meta_.world_chunks = last_debug_stats_.world_chunks;
          dual_cap_meta_.world_tex_count = last_debug_stats_.world_tex_count;
          dual_cap_meta_.upload_queue = last_debug_stats_.upload_queue;
          dual_cap_meta_.loaded_cars = last_debug_stats_.loaded_cars;
          dual_cap_meta_.msaa = last_debug_stats_.msaa;
          dual_cap_meta_.vram_used_bytes = last_debug_stats_.vram_used_bytes;
          dual_cap_meta_.vram_budget_bytes = last_debug_stats_.vram_budget_bytes;
          dual_cap_meta_.adapted_luminance = last_debug_stats_.adapted_luminance;
          dual_cap_meta_.gpu_frame_ms = last_debug_stats_.gpu_frame_ms;
          std::snprintf(dual_cap_meta_.device_name, sizeof(dual_cap_meta_.device_name), "%s",
                        last_debug_stats_.device_name);
        }
      }
    }
    return true;
  }

  void OnFinishSwap(uint64_t seq) {
    if (dual_cap_state_.load(std::memory_order_acquire) == 2u &&
        seq >= dual_cap_target_seq_.load(std::memory_order_acquire)) {
      dual_cap_state_.store(3u, std::memory_order_release);
      dual_cap_cv_.notify_all();
    }
  }

 public:
  bool BeginDualCapture(std::string* reason_out) {
    if (!have_device_) {
      if (reason_out) *reason_out = "Vulkan device not initialized";
      return false;
    }
    if (IsNativeFmvActive()) {
      if (reason_out) *reason_out = "Cannot capture during video playback";
      return false;
    }
    if (g_map_view_active.load(std::memory_order_acquire)) {
      if (reason_out) *reason_out = "Close world map before capturing";
      return false;
    }
    uint32_t expected = 0u;
    if (!dual_cap_state_.compare_exchange_strong(expected, 1u, std::memory_order_acq_rel)) {
      if (reason_out) *reason_out = "Dual capture already in progress";
      return false;
    }
    {
      std::lock_guard<std::mutex> dlk(dual_cap_mutex_);
      dual_cap_prior_renderer_ = REXCVAR_GET(pinyon_shift_native_renderer);
      dual_cap_meta_ = {};
    }
    dual_cap_warmup_left_ = 3u;
    dual_cap_target_seq_.store(0u, std::memory_order_release);
    return true;
  }

  bool WaitForDualCaptureReady(DualCaptureMeta& out_meta, uint32_t timeout_ms) {
    std::unique_lock<std::mutex> lk(dual_cap_mutex_);
    const bool ok = dual_cap_cv_.wait_for(lk, std::chrono::milliseconds(timeout_ms), [this] {
      const uint32_t st = dual_cap_state_.load(std::memory_order_acquire);
      return st == 3u || st == 0u;
    });
    if (ok && dual_cap_state_.load(std::memory_order_acquire) == 3u && dual_cap_meta_.valid) {
      out_meta = dual_cap_meta_;
      return true;
    }
    return false;
  }

  void EndDualCapture() {
    dual_cap_state_.store(0u, std::memory_order_release);
    dual_cap_cv_.notify_all();
  }

  bool IsDualCaptureActive() const {
    return dual_cap_state_.load(std::memory_order_acquire) != 0u;
  }

  void GetUiSnapshot(NativeRenderUiSnapshot& out) {
    out = {};
    out.dll_loaded = g_renderer_ready.load(std::memory_order_acquire);
    out.renderer_ready = g_renderer_ready.load(std::memory_order_acquire);
    out.native_active = g_bypass_active.load(std::memory_order_acquire);
    out.full_bypass = g_full_bypass_active.load(std::memory_order_acquire);
    out.capture_ms = last_capture_ms_.load(std::memory_order_relaxed);
    std::lock_guard<std::mutex> dlock(debug_stats_mutex_);
    out.has_stats = has_debug_stats_;
    if (has_debug_stats_) {
      out.streaming_active = last_debug_stats_.streaming_active != 0u;
      out.has_tod = last_debug_stats_.has_tod != 0u;
      out.has_lut = last_debug_stats_.has_lut != 0u;
      out.render_w = last_debug_stats_.render_w;
      out.render_h = last_debug_stats_.render_h;
      out.output_w = last_debug_stats_.output_w;
      out.output_h = last_debug_stats_.output_h;
      out.msaa = last_debug_stats_.msaa;
      out.resident_draws = last_debug_stats_.resident_draws;
      out.draws_drawn = last_debug_stats_.draws_drawn;
      out.draws_culled = last_debug_stats_.draws_culled;
      out.hiz_culled = last_debug_stats_.hiz_culled;
      out.shadow_draws = last_debug_stats_.shadow_draws;
      out.world_triangles = last_debug_stats_.world_triangles;
      out.world_chunks = last_debug_stats_.world_chunks;
      out.world_tex_count = last_debug_stats_.world_tex_count;
      out.upload_queue = last_debug_stats_.upload_queue;
      out.loaded_cars = last_debug_stats_.loaded_cars;
      out.live_particles = last_debug_stats_.live_particles;
      out.skid_segments = last_debug_stats_.skid_segments;
      out.crowd_spectators = last_debug_stats_.crowd_spectators;
      out.active_debris = last_debug_stats_.active_debris;
      out.broken_props = last_debug_stats_.broken_props;
      out.vram_used_bytes = last_debug_stats_.vram_used_bytes;
      out.vram_budget_bytes = last_debug_stats_.vram_budget_bytes;
      out.world_tex_bytes = last_debug_stats_.world_tex_bytes;
      out.tod_hours = last_debug_stats_.tod_hours;
      out.adapted_luminance = last_debug_stats_.adapted_luminance;
      out.gpu_frame_ms = last_debug_stats_.gpu_frame_ms;
      std::memcpy(out.world_pos, last_debug_stats_.world_pos, sizeof(out.world_pos));
      std::snprintf(out.device_name, sizeof(out.device_name), "%s", last_debug_stats_.device_name);
      std::snprintf(out.features, sizeof(out.features), "%s", last_debug_stats_.features);
    }
  }

  void SetDebugOverlayVisible(bool visible) {
    debug_overlay_visible_.store(visible, std::memory_order_relaxed);
  }

 public:
  void ObserveMovieOpened(std::string_view guest_path, bool skip_requested) {
    std::lock_guard<std::mutex> flock(fmv_mutex_);
    CloseNativeFmvLocked();
    if (skip_requested || !REXCVAR_GET(pinyon_shift_native_fmv)) return;
    const bool is_fullscreen = (guest_path.find("splash_intros") != std::string_view::npos) ||
                               (guest_path.find("fmv_") != std::string_view::npos);
    if (!is_fullscreen) return;
    if (!fmv_ctx_) {
      pending_fmv_guest_path_ = std::string(guest_path);
      return;
    }
    (void)TryOpenNativeFmvLocked(guest_path);
  }

  void CloseNativeFmv() {
    std::lock_guard<std::mutex> flock(fmv_mutex_);
    CloseNativeFmvLocked();
  }

  void DrawDebugOverlaySection() {
    const uint64_t now_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                         std::chrono::steady_clock::now().time_since_epoch())
                                         .count());
    debug_overlay_active_until_ns_.store(now_ns + 500'000'000ull, std::memory_order_relaxed);
    ShiftRenderDebugStats ds{};
    bool valid = false;
    {
      std::lock_guard<std::mutex> dlock(debug_stats_mutex_);
      ds = last_debug_stats_;
      valid = has_debug_stats_;
    }
    const bool ready = g_renderer_ready.load(std::memory_order_acquire);
    const bool active = g_bypass_active.load(std::memory_order_acquire);
    const bool full_bypass = g_full_bypass_active.load(std::memory_order_acquire);
    const uint32_t cmp = REXCVAR_GET(pinyon_shift_native_renderer_compare);
    ImGui::Separator();
    ImGui::TextColored(active ? ImVec4(0.35f, 0.92f, 0.52f, 1.0f) : ImVec4(0.95f, 0.75f, 0.30f, 1.0f),
                       "Shift Engine Native 3D [%s%s]",
                       active ? (cmp == 1u ? "SPLIT"
                                           : (cmp == 2u ? "SBS"
                                                        : (full_bypass ? "STAGE4 ZERO-XENOS"
                                                                       : "ACTIVE")))
                              : (ready ? "STANDBY" : "UNLOADED"),
                       ds.streaming_active ? " STREAM" : "");
    if (!valid) {
      ImGui::TextUnformatted("  Waiting for native 3D frame...");
      return;
    }
    const double vram_used_mb = double(ds.vram_used_bytes) / (1024.0 * 1024.0);
    const double vram_bud_mb = double(ds.vram_budget_bytes) / (1024.0 * 1024.0);
    const double wtex_mb = double(ds.world_tex_bytes) / (1024.0 * 1024.0);
    const int tod_h = int(ds.tod_hours) % 24;
    const int tod_m = int((ds.tod_hours - float(int(ds.tod_hours))) * 60.0f) % 60;
    ImGui::Text("  %ux%u -> %ux%u  %s", ds.render_w, ds.render_h, ds.output_w, ds.output_h,
                ds.features[0] ? ds.features : "STD");
    if (ds.vram_budget_bytes > 0u) {
      ImGui::Text("  VRAM %.0f / %.0f MiB  Tex %u (%.0f MiB) Q:%u", vram_used_mb, vram_bud_mb,
                  ds.world_tex_count, wtex_mb, ds.upload_queue);
    } else {
      ImGui::Text("  VRAM %.0f MiB  Tex %u (%.0f MiB) Q:%u", vram_used_mb, ds.world_tex_count,
                  wtex_mb, ds.upload_queue);
    }
    ImGui::Text("  Draws %u / %u (Cull %u HiZ %u) Shdw %u", ds.draws_drawn, ds.resident_draws,
                ds.draws_culled, ds.hiz_culled, ds.shadow_draws);
    ImGui::Text("  Tris %.1fK  Chunks %u  Cars %u  Cap %.2fms",
                double(ds.world_triangles) * 0.001, ds.world_chunks, ds.loaded_cars,
                last_capture_ms_.load(std::memory_order_relaxed));
    ImGui::Text("  VFX:%u Skids:%u Crowds:%u Debris:%u Smashed:%u", ds.live_particles,
                ds.skid_segments, ds.crowd_spectators, ds.active_debris, ds.broken_props);
    ImGui::Text("  ToD %02d:%02d%s%s  Lum %.3f  XYZ %.0f, %.0f, %.0f", tod_h, tod_m,
                ds.has_tod ? " TOD" : "", ds.has_lut ? " LUT" : "", ds.adapted_luminance,
                ds.world_pos[0], ds.world_pos[1], ds.world_pos[2]);
    // 1-click quality preset switcher including Retail Pure (zero extra post-FX / zero VRS).
    const uint32_t cur_q = REXCVAR_GET(pinyon_shift_native_renderer_quality);
    static constexpr struct {
      uint32_t id;
      const char* label;
    } kPresets[] = {
        {4u, "Retail Pure"}, {0u, "Low"}, {1u, "Med"}, {2u, "High"}, {3u, "Ultra"},
    };
    ImGui::TextUnformatted("  Preset:");
    for (const auto& pr : kPresets) {
      ImGui::SameLine();
      const bool sel = (cur_q == pr.id);
      if (sel) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.56f, 0.34f, 1.0f));
      if (ImGui::SmallButton(pr.label)) {
        REXCVAR_SET(pinyon_shift_native_renderer_quality, pr.id);
      }
      if (sel) ImGui::PopStyleColor();
    }
  }

 private:
  std::mutex mutex_;
  std::mutex ctx_mutex_;
  std::mutex prime_mutex_;
  std::mutex fmv_mutex_;
  ShiftRenderContext* fmv_ctx_ = nullptr;
  decltype(&shift_fmv_open_file) fmv_open_file_ = nullptr;
  decltype(&shift_fmv_close) fmv_close_ = nullptr;
  decltype(&shift_fmv_update) fmv_update_ = nullptr;
  decltype(&shift_fmv_read_audio_stereo) fmv_read_audio_stereo_ = nullptr;
  decltype(&shift_fmv_record_frame) fmv_record_frame_ = nullptr;
  std::string pending_fmv_guest_path_;
  std::mutex debug_stats_mutex_;
  ShiftRenderDebugStats last_debug_stats_{};
  bool has_debug_stats_ = false;
  std::atomic<bool> has_debug_stats_atomic_{false};
  std::atomic<bool> debug_overlay_visible_{false};
  std::atomic<bool> poll_stats_once_{false};
  std::atomic<bool> reset_exposure_on_reentry_{false};
  float tunnel_blend_smooth_ = 0.0f;
  std::atomic<uint32_t> dual_cap_state_{0u};
  std::atomic<uint64_t> dual_cap_target_seq_{0u};
  uint32_t dual_cap_warmup_left_ = 0u;
  std::mutex dual_cap_mutex_;
  std::condition_variable dual_cap_cv_;
  DualCaptureMeta dual_cap_meta_{};
  std::string dual_cap_prior_renderer_;
  std::atomic<uint64_t> debug_overlay_active_until_ns_{0};
  uint64_t last_debug_stats_poll_ns_ = 0;
  std::thread init_thread_;
  std::thread prime_thread_;
  std::atomic<bool> init_started_{false};
  std::atomic<bool> prime_running_{false};
  std::atomic<bool> scene_primed_{false};
  std::atomic<bool> shutting_down_{false};
  std::atomic<bool> save_decrypted_{false};
  std::atomic<int32_t> pending_prewarm_car_id_{0};
  std::atomic<int32_t> prewarmed_car_id_{0};
  std::atomic<uint32_t> held_loading_renderer_{0u};
  std::atomic<uint64_t> held_loading_start_ns_{0ull};
  std::atomic<uint64_t> held_prime_start_ns_{0ull};
  uint32_t xenos_3d_frames_before_native_ = 0u;
  bool had_native_activation_yet_ = false;
  rex::system::IGraphicsSystem* graphics_system_ = nullptr;
  MountConfig mount_{};
  rex::system::NativeVulkanDeviceInfo dev_info_{};
  bool have_device_ = false;
  RenderApi api_{};
  ShiftRenderContext* ctx_ = nullptr;
  std::string active_world_name_;
  TargetSlot targets_[kTargetSlots]{};
  RecordPayload payloads_[kTargetSlots]{};
  uint32_t target_index_ = 0;

  SceneSnapshot ring_[kRingSize]{};
  std::atomic<uint32_t> ring_write_{0};
  SceneSnapshot last_valid_snap_{};
  bool has_last_valid_snap_ = false;
  std::atomic<uint64_t> exit_hold_until_seq_{0u};
  std::atomic<uint64_t> stage4_exit_hold_seq_{0u};
  uint32_t entry_stable_frames_ = 0u;
  std::atomic<float> last_adapted_lum_{0.5f};
  std::atomic<double> last_capture_ms_{0.0};
  std::atomic<uint64_t> last_depth_view_{0u};
  std::atomic<uint64_t> last_motion_view_{0u};
  std::atomic<uint32_t> last_depth_w_{0u};
  std::atomic<uint32_t> last_depth_h_{0u};
  uint32_t applied_msaa_ = 4u;
  uint32_t applied_shadow_size_ = 2048u;
  uint32_t applied_shadow_cascades_ = 2u;
  uint8_t applied_rt_ = 0u;
  uint8_t applied_quality_ = 4u;
  ShiftNativeGraphicsDesc applied_gfx_desc_{};
  bool has_applied_gfx_desc_ = false;
  uint32_t gfx_poll_counter_ = 0u;
  std::unordered_map<uint64_t, LiveryMirrorEntry> last_liveries_by_id_;
  std::unordered_map<uint64_t, LiveryMirrorEntry> captured_liveries_by_id_;
  std::vector<uint8_t> livery_scratch_;
  std::unordered_map<uint64_t, DamageMirrorState> last_damage_by_id_;
  std::unordered_map<uint64_t, DamageMirrorState> captured_damages_by_id_;
  SatNavRouteCache satnav_route_cache_{};
  ActivityPromptCache activity_prompt_cache_{};
  FlyerSmashWatcher flyer_smash_watcher_{};
  GuestSmashableTracker guest_smashable_tracker_{};
  std::unordered_map<uint64_t, double> car_cg_height_;
  std::unordered_map<uint64_t, double> car_cg_fwd_;
  std::unordered_map<uint64_t, std::array<float, 4>> car_wheel_spin_;
  struct CarBackfireState {
    int8_t prev_gear = 0;
    float prev_throttle = 0.0f;
  };
  std::unordered_map<uint64_t, CarBackfireState> car_backfire_state_;
  bool prev_race_started_vfx_ = false;
  std::unordered_map<uint64_t, float> car_rotor_heat_;
  int8_t prev_player_gear_ = 0;
  float prev_player_throttle_ = 0.0f;
  float prev_player_boost_psi_ = 0.0f;
  int32_t skill_chain_pts_ = 0;
  int32_t skill_chain_count_ = 0;
  float skill_chain_timer_ = 0.0f;
  float skill_burnout_s_ = 0.0f;
  float skill_burnout_cd_ = 0.0f;
  float skill_drift_cd_ = 0.0f;
  float skill_speed_dist_ = 0.0f;
  float skill_speed_cd_ = 0.0f;
  char skill_last_label_[32]{};
  char skill_last_pts_[16]{};
  float race_progress_hwm_ = 0.0f;
  uint64_t last_prompt_probe_seq_ = 0u;
  bool cached_prompt_active_ = false;
  ShiftDrivingHudState cached_prompt_hud_{};
  std::chrono::steady_clock::time_point last_host_anim_tp_{};
  float host_anim_time_s_ = 0.0f;
  bool has_host_anim_clock_ = false;
  float prev_wheel_pen_[4]{};
  double prev_eye_d_[3]{};
  uint32_t prev_camera_mode_ = 0u;
  bool prev_rewinding_ = false;
  bool prev_showroom_ = false;
  bool has_prev_eye_ = false;
  bool had_live_driving_frame_ = false;
  uint32_t stage4_stable_frames_ = 0u;
  bool has_clock_ = false;
  bool has_fmv_clock_ = false;
  std::chrono::steady_clock::time_point start_time_{};
  std::chrono::steady_clock::time_point last_time_{};
  std::chrono::steady_clock::time_point last_fmv_time_{};

  PFN_vkGetPhysicalDeviceMemoryProperties vkGetPhysicalDeviceMemoryProperties_ = nullptr;
  PFN_vkCreateImage vkCreateImage_ = nullptr;
  PFN_vkDestroyImage vkDestroyImage_ = nullptr;
  PFN_vkGetImageMemoryRequirements vkGetImageMemoryRequirements_ = nullptr;
  PFN_vkAllocateMemory vkAllocateMemory_ = nullptr;
  PFN_vkFreeMemory vkFreeMemory_ = nullptr;
  PFN_vkBindImageMemory vkBindImageMemory_ = nullptr;
  PFN_vkCreateImageView vkCreateImageView_ = nullptr;
  PFN_vkDestroyImageView vkDestroyImageView_ = nullptr;
  PFN_vkDeviceWaitIdle vkDeviceWaitIdle_ = nullptr;
};

BridgeState& State() {
  static BridgeState state;
  return state;
}

#endif  // PINYON_SHIFT_HAS_FORZATECH_RENDER

}  // namespace

void Install(rex::system::IGraphicsSystem* graphics_system, const MountConfig& mount) {
  pinyon_shift::diagnostics::InstallFrameProfiler();
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
  State().Install(graphics_system, mount);
  rex::ui::RegisterDebugOverlaySection("shift_engine", [] { State().DrawDebugOverlaySection(); });
#else
  (void)graphics_system;
  (void)mount;
#endif
}

void Uninstall(rex::system::IGraphicsSystem* graphics_system) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
  rex::ui::UnregisterDebugOverlaySection("shift_engine");
  State().Uninstall(graphics_system);
#else
  (void)graphics_system;
#endif
  pinyon_shift::diagnostics::UninstallFrameProfiler();
}

void ObserveVdSwap(uint64_t source_frame_seq) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
  State().ObserveVdSwap(source_frame_seq);
#else
  (void)source_frame_seq;
#endif
}

bool ShouldBypassGuest3dDisplayLists() {
  return g_bypass_active.load(std::memory_order_acquire) &&
         REXCVAR_GET(pinyon_shift_native_renderer_bypass_stage) >= 2u;
}

bool ShouldBypassGuestDirect3dDraws() {
  return g_bypass_active.load(std::memory_order_acquire) &&
         REXCVAR_GET(pinyon_shift_native_renderer_bypass_stage) >= 3u;
}

void SetViewportAspectScale(float scale) {
  g_aspect_scale.store(std::clamp(scale, 0.5f, 4.0f), std::memory_order_relaxed);
}

void SetNarrowView(bool narrow) { g_narrow_view.store(narrow, std::memory_order_relaxed); }

void SetGameViewActive(bool active) {
  g_game_view_active.store(active, std::memory_order_relaxed);
}

void SetMapViewActive(bool active) { g_map_view_active.store(active, std::memory_order_relaxed); }

void SetPauseMenuOpen(bool open) { g_pause_menu_open.store(open, std::memory_order_relaxed); }

void ObserveMovieOpened(std::string_view guest_path, bool skip_requested) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
  State().ObserveMovieOpened(guest_path, skip_requested);
#else
  (void)guest_path;
  (void)skip_requested;
#endif
}

bool IsNativeFmvActive() { return g_native_fmv_active.load(std::memory_order_acquire); }

bool ConsumeNativeFmvFinished() {
  if (!g_native_fmv_finished.exchange(false, std::memory_order_acq_rel)) return false;
  CloseNativeFmv();
  return true;
}

void CloseNativeFmv() {
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
  State().CloseNativeFmv();
#endif
}

bool IsDllLoaded() { return g_renderer_ready.load(std::memory_order_acquire); }

bool IsNativeActive() { return g_bypass_active.load(std::memory_order_acquire); }

bool IsNativeFullBypassActive() { return g_full_bypass_active.load(std::memory_order_acquire); }

bool BeginDualCapture(std::string* reason_out) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
  return State().BeginDualCapture(reason_out);
#else
  if (reason_out) *reason_out = "Native ForzaTech renderer not built";
  return false;
#endif
}

bool WaitForDualCaptureReady(DualCaptureMeta& out_meta, uint32_t timeout_ms) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
  return State().WaitForDualCaptureReady(out_meta, timeout_ms);
#else
  (void)out_meta;
  (void)timeout_ms;
  return false;
#endif
}

void EndDualCapture() {
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
  State().EndDualCapture();
#endif
}

bool IsDualCaptureActive() {
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
  return State().IsDualCaptureActive();
#else
  return false;
#endif
}

void GetNativeRenderUiSnapshot(NativeRenderUiSnapshot& out) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
  State().GetUiSnapshot(out);
  const uint32_t rw = g_native_live_render_w.load(std::memory_order_relaxed);
  const uint32_t rh = g_native_live_render_h.load(std::memory_order_relaxed);
  const uint32_t ow = g_native_live_output_w.load(std::memory_order_relaxed);
  const uint32_t oh = g_native_live_output_h.load(std::memory_order_relaxed);
  if (rw > 0u && rh > 0u) {
    out.render_w = rw;
    out.render_h = rh;
  }
  if (ow > 0u && oh > 0u) {
    out.output_w = ow;
    out.output_h = oh;
  }
#else
  out = {};
#endif
}

void NotifyDebugOverlayVisible(bool visible) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
  State().SetDebugOverlayVisible(visible);
#else
  (void)visible;
#endif
}

void NotifySaveDecrypted() {
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
  State().NotifySaveDecrypted();
#endif
}

void PrewarmPlayerCar(int32_t car_id, const char* media_name, uint64_t stable_id) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
  State().PrewarmPlayerCar(car_id, media_name, stable_id);
#else
  (void)car_id;
  (void)media_name;
  (void)stable_id;
#endif
}

bool ShouldHoldLoadingScreenForPriming() {
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
  return State().ShouldHoldLoadingScreenForPriming();
#else
  return false;
#endif
}

void RegisterLoadingScreenDeadline(uint32_t renderer_guest_addr) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
  State().RegisterLoadingScreenDeadline(renderer_guest_addr);
#else
  (void)renderer_guest_addr;
#endif
}

void TriggerCollisionVfx(const double pos[3], const float normal[3], const float vel[3],
                         float rel_speed_mps, bool should_spark, bool glass_shatter) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
  State().TriggerCollisionVfx(pos, normal, vel, rel_speed_mps, should_spark, glass_shatter);
#else
  (void)pos;
  (void)normal;
  (void)vel;
  (void)rel_speed_mps;
  (void)should_spark;
  (void)glass_shatter;
#endif
}

void PublishGuestRaceStats(const GuestRaceStatsSnapshot& stats) {
  std::lock_guard<std::mutex> lock(g_race_stats_mutex);
  g_race_stats_snapshot = stats;
}

void PublishGuestProfileSettings(const GuestProfileHudSettings& settings) {
  std::lock_guard<std::mutex> lock(g_race_stats_mutex);
  g_profile_hud_settings = settings;
}

void PublishGuestWristbandTier(uint8_t tier) {
  g_wristband_tier.store(tier, std::memory_order_relaxed);
}

namespace {

bool ShouldSkipDeviceDrawState(uint32_t device, const uint8_t* base) {
  if (!device || !base) return false;
  // Never skip while recording into a parent command buffer (bit 7) or during
  // an active occlusion query (bit 0).
  const uint8_t record_flags = base[device + 11068u];
  if ((record_flags & 0x81u) != 0u) return false;
  if (g_full_bypass_active.load(std::memory_order_acquire)) return true;
  auto load32 = [&](uint32_t off) -> uint32_t {
    uint32_t be = 0;
    std::memcpy(&be, base + device + off, sizeof(be));
    return rex::byte_swap(be);
  };
  // RB_MODECONTROL shadow (0x2208 -> device + 10580): only kColorDepth (4) or
  // depth-only stencil masks (kDepthOnly == 5 with stencil_enable) can draw HUD or UI4 RTTs.
  const uint32_t edram_mode = load32(10580u) & 0x7u;
  const uint32_t depth_ctrl = load32(10548u);
  const bool stencil_enable = (depth_ctrl & 0x1u) != 0u;
  const bool allow_mode = (edram_mode == 4u) || (edram_mode == 5u && stencil_enable);
  if (!allow_mode) return true;
  // RB_COLOR_INFO[0] shadow (0x2001 -> device + 10372).
  const uint32_t fmt = (load32(10372u) >> 16) & 0xFu;
  if (fmt == 10u) return false;  // Main HUD overlay (k_2_10_10_10_AS_10_10_10_10).
  if (fmt == 0u || fmt == 1u) {
    // Preserve UI4 custom renderer RTTs (circular minimap & badges) with color,
    // stencil, or depth writes enabled.
    const uint32_t rt0_mask = load32(10460u) & 0xFu;
    const bool stencil_or_zwrite = (depth_ctrl & 0x5u) != 0u;
    if (rt0_mask != 0u || stencil_or_zwrite) return false;
  }
  return true;
}

}  // namespace

bool ShouldSkipRunCommandBuffer(uint32_t device, uint32_t cmdbuf, const uint8_t* base) {
  if (!ShouldBypassGuest3dDisplayLists() || !device || !cmdbuf || !base) return false;
  // In Stage 2/3 (Pause, Map, Photo Mode, HUD compare), Anark UI4 runs HUD/menu
  // passes through D3DDevice_RunCommandBuffer whose own packets set RB_COLOR_INFO
  // while the device shadow still holds a prior 3D format. PinyonShiftSceneWalkEarlyReturn
  // already elides 3D scene-walk submission in Stage 2/3, so only skip RunCommandBuffer
  // in Stage 4 (g_full_bypass_active) when Native owns both 3D and HUD.
  if (!g_full_bypass_active.load(std::memory_order_acquire)) return false;
  // Never skip asynchronous command-buffer calls (resource type 10).
  uint32_t cb_flags_be = 0;
  std::memcpy(&cb_flags_be, base + cmdbuf, sizeof(cb_flags_be));
  if ((rex::byte_swap(cb_flags_be) & 0xFu) == 10u) return false;
  if (!ShouldSkipDeviceDrawState(device, base)) return false;
  g_bypassed_cmdbufs.fetch_add(1u, std::memory_order_relaxed);
  return true;
}

bool ShouldSkipDirect3dDraw(uint32_t device, const uint8_t* base) {
  if (!ShouldBypassGuestDirect3dDraws()) return false;
  return ShouldSkipDeviceDrawState(device, base);
}

void ObserveParticleSystemManager(uint32_t pmgr_guest_addr) {
  if (pmgr_guest_addr >= 16u) {
    g_observed_particle_mgr.store(pmgr_guest_addr, std::memory_order_release);
  }
}

void ClearParticleSystemManager(uint32_t pmgr_guest_addr) {
  uint32_t expected = pmgr_guest_addr;
  g_observed_particle_mgr.compare_exchange_strong(expected, 0u, std::memory_order_acq_rel);
}

}  // namespace pinyon_shift::native_renderer::forzatech_bridge
