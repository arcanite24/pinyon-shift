#include "native_renderer/forzatech_bridge/forzatech_bridge.h"

#include "diagnostics/cpu_profiler.h"
#include "diagnostics/frame_profiler.h"
#include "fh1_guest_address.h"
#include "guest_native/guest_native.h"
#include "guest_native/loading_screen.h"
#include "native_audio/forzatech_audio_bridge.h"
#include "native_renderer/forzatech_bridge/bridge_probe_throttle.h"
#include "native_renderer/forzatech_bridge/bridge_view_policy.h"
#include "native_renderer/forzatech_bridge/coherent_pose_snapshot.h"
#include "native_renderer/forzatech_bridge/parity_bundle_writer.h"
#include "native_renderer/forzatech_bridge/presentation_showroom.h"
#include "native_renderer/forzatech_bridge/readable_page_cache.h"
#include "native_renderer/forzatech_bridge/ui4_stream_latch.h"
#include "native_renderer/ui4_bridge/ui4_passive_hooks.h"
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
#include "native_renderer/forzatech_bridge/xb1_abi_compat.h"
#include <shift/forzatech_session_api.h>
static_assert(SHIFT_FORZATECH_RENDER_ABI_VERSION >= 30u,
              "horizon1-recomp native render bridge requires ForzaTech Render ABI v29+");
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
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#endif
#endif

REXCVAR_DECLARE(double, pinyon_shift_fov_scale);
REXCVAR_DECLARE(bool, pinyon_shift_native_audio);
REXCVAR_DECLARE(bool, pinyon_shift_ui4_native_elide);

REXCVAR_DEFINE_STRING(
    pinyon_shift_native_renderer, "native", "Graphics",
    "3D world/car renderer backend: 'native' (default Shift Engine native Vulkan 1.3 ForzaTech "
    "renderer on the borrowed VkDevice, with automatic fallback to Xenos for menus/World Map/"
    "Photo Mode/Stage 3 hybrid UI4/lockstep compare) or 'xenos' (legacy Xenos PM4 executor)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
#if defined(__ANDROID__)
constexpr uint32_t kDefaultNativeMsaa = 1;
constexpr uint32_t kDefaultNativeShadowSize = 1024;
constexpr uint32_t kDefaultNativeShadowCascades = 2;
constexpr uint32_t kDefaultNativeAnisotropy = 4;
constexpr bool kDefaultNativeVrs = true;
constexpr bool kDefaultNativeCarDetail = false;
constexpr uint32_t kDefaultNativeLod = 2;
constexpr bool kDefaultNativeMaxLod = false;
#else
constexpr uint32_t kDefaultNativeMsaa = 4;
constexpr uint32_t kDefaultNativeShadowSize = 2048;
constexpr uint32_t kDefaultNativeShadowCascades = 3;
constexpr uint32_t kDefaultNativeAnisotropy = 16;
constexpr bool kDefaultNativeVrs = false;
constexpr bool kDefaultNativeCarDetail = true;
constexpr uint32_t kDefaultNativeLod = 3;
constexpr bool kDefaultNativeMaxLod = false;
#endif

REXCVAR_DEFINE_UINT32(pinyon_shift_native_renderer_msaa, kDefaultNativeMsaa, "Graphics",
                      "MSAA sample count for native ForzaTech renderer (1, 2, or 4)")
    .range(1, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_renderer_shadow_size, kDefaultNativeShadowSize, "Graphics",
                      "Sun shadow cascade resolution for native ForzaTech renderer")
    .range(0, 4096)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_renderer_shadow_cascades, kDefaultNativeShadowCascades, "Graphics",
                      "Sun shadow cascade count for native ForzaTech renderer (2 or 3)")
    .range(2, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(
    pinyon_shift_native_renderer_quality, 4, "Graphics",
    "Native ForzaTech renderer quality preset (0=Low, 1=Medium, 2=High, 3=Ultra, 4=Retail Pure, "
    "5=Custom, 6=Next-Gen, 7=Retail Next-Gen)")
    .range(0, 7)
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
REXCVAR_DEFINE_UINT32(pinyon_shift_native_anisotropy, kDefaultNativeAnisotropy, "Graphics",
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
                      "Native ForzaTech GTAO/SSAO quality (0=Off, 1=Low, 2=Medium, 3=High, 4=Ultra, 5=VB-GTAO)")
    .range(0, 5)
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
#if defined(__ANDROID__)
constexpr uint32_t kDefaultNativeVelocityBlur = 0u;
#else
constexpr uint32_t kDefaultNativeVelocityBlur = 3u;
#endif
REXCVAR_DEFINE_UINT32(pinyon_shift_native_velocity_blur, kDefaultNativeVelocityBlur, "Graphics",
                      "Native ForzaTech motion blur (0=Off, 1=SOTA Low, 2=SOTA High, 3=Retail)")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pinyon_shift_native_vrs, kDefaultNativeVrs, "Graphics",
                    "Native ForzaTech variable rate shading (2x2 peripheral VRS)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_tonemapper, 0, "Graphics",
                      "Native ForzaTech tonemapper (0=Hable, 1=AgX, 2=GTFilmic, 3=PbrNeutral)")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pinyon_shift_native_car_detail, kDefaultNativeCarDetail, "Graphics",
                    "Native ForzaTech ultra car LOD detail")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pinyon_shift_native_hex_tiling, false, "Graphics",
                    "Native ForzaTech stochastic hex-tiling anti-repetition")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_model_lod, kDefaultNativeLod, "Graphics",
                      "Native ForzaTech model LOD quality (0=Low, 1=Medium, 2=High, 3=Ultra)")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_draw_distance, kDefaultNativeLod, "Graphics",
                      "Native ForzaTech draw distance quality (0=Low, 1=Medium, 2=High, 3=Ultra)")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pinyon_shift_native_max_lod, kDefaultNativeMaxLod, "Graphics",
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
REXCVAR_DEFINE_UINT32(pinyon_shift_native_weather, 0, "Graphics",
                      "Native ForzaTech dynamic weather (0=Off/Retail, 1=WetnessOnly, 2=DynamicPuddles, 3=Full)")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_weather_preset, 1, "Graphics",
                      "Native ForzaTech weather preset (0=Dry, 1=Dynamic, 2=Overcast, 3=Rain, 4=Storm)")
    .range(0, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(pinyon_shift_native_wetness_override, -1.0, "Graphics",
                      "Native ForzaTech manual wetness override (<0=weather-driven, 0..1=pinned)")
    .range(-1.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_atmosphere, 0, "Graphics",
                      "Native ForzaTech atmosphere sky (0=Retail, 1=RayleighMie, 2=Full)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_cloud_shadows, 0, "Graphics",
                      "Native ForzaTech projected cloud shadows (0=Off, 1=SingleLayer, 2=DualLayer)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_pbr_ibl, 0, "Graphics",
                      "Native ForzaTech PBR/IBL tier (0=Retail, 1=ShadowClampFresnel, 2=Full)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_foliage, 0, "Graphics",
                      "Native ForzaTech foliage tier (0=Retail, 1=BacklitSSS, 2=SSS+Wind)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_hdr_aa, 0, "Graphics",
                      "Native ForzaTech HDR AA resolve (0=LinearMSAA, 1=TonemapMSAA, 2=TAA, 3=UpscalerNativeAA)")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_bloom_grading, 0, "Graphics",
                      "Native ForzaTech bloom & grading (0=Retail, 1=DualBandHueCap, 2=Full)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_headlight_shadows, 0, "Graphics",
                      "Native ForzaTech headlight spot shadows (0=Off, 1=PlayerOnly, 2=PlayerAndNearest)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_water, 0, "Graphics",
                      "Native ForzaTech water shading (0=Retail, 1=Enhanced 4-octave)")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_hd_cliffs, 0, "Graphics",
                      "Native ForzaTech HD cliffs & hillsides (0=Retail, 1=XB1 2K rock + extended normals)")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(
    pinyon_shift_xb1_assets_root, "", "Graphics",
    "Optional mounted FH2 Xbox One HD Asset Pack root directory (sets SHIFT_XB1_ASSETS_ROOT when non-empty)")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(pinyon_shift_native_xb1_sky_luts, true, "Graphics",
                    "Enable XB1 HD sky LUTs, 4K clouds, moons, and lens flare when Next-Gen is active")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pinyon_shift_native_xb1_car_pbr_vfx, true, "Graphics",
                    "Enable XB1 HD car PBR maps, cubemaps, and particles when Next-Gen is active")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pinyon_shift_native_xb1_world_textures, true, "Graphics",
                    "Enable XB1 HD world textures (PGZP 1K-2K BC7/BC5) when Next-Gen is active")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pinyon_shift_native_xb1_car_models, true, "Graphics",
                    "Enable XB1 high-poly car geometry (.modelbin/.materialbin) when Next-Gen is active")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_BOOL(pinyon_shift_native_xb1_audio, true, "Graphics",
                    "Enable XB1 HD weather, tire, and ambience audio when Next-Gen is active")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_UINT32(
    pinyon_shift_native_renderer_compare, 0, "Graphics",
    "Lockstep Xenos vs Native ForzaTech visual comparison (0=Off, 1=Half-Half Xenos|Native, "
    "2=Xenos|Diff Heatmap, 3=Full-Res Side-by-Side 2xW, 4=HUD-Only Lockstep Diff, "
    "5=HUD-Only Side-by-Side 2xW)")
    .range(0, 5)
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
std::atomic<bool> g_pure_driving_active{false};
std::atomic<bool> g_renderer_ready{false};
std::atomic<bool> g_phase1_ready{false};
#ifdef SHIFT_VK_FEAT_DEFER_3D_INIT
constexpr uint32_t kShiftVkFeatDefer3dInit = SHIFT_VK_FEAT_DEFER_3D_INIT;
#else
constexpr uint32_t kShiftVkFeatDefer3dInit = (1u << 7);
#endif
std::atomic<bool> g_native_fmv_active{false};
std::atomic<bool> g_native_fmv_finished{false};
std::atomic<bool> g_native_fmv_guest_poll_seen{false};
std::atomic<uint64_t> g_native_fmv_last_poll_ns{0u};
std::atomic<uint64_t> g_bypassed_cmdbufs{0};
std::atomic<uint8_t> g_wristband_tier{0};
// Bit 0: sampled from guest thread; bit 1: racecentral NEW badge active (TU4 sub_82A682A8).
std::atomic<uint8_t> g_race_central_new_state{0};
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
  decltype(&shift_render_record_hud_overlay) record_hud_overlay = nullptr;
  decltype(&shift_render_submit_ui4_stream) submit_ui4_stream = nullptr;
  decltype(&shift_render_car_thumbnail_rgba) car_thumbnail_rgba = nullptr;
  decltype(&shift_render_set_quality) set_quality = nullptr;
  decltype(&shift_render_set_graphics) set_graphics = nullptr;
  decltype(&shift_render_trim_caches) trim_caches = nullptr;
  decltype(&shift_render_get_debug_stats) get_debug_stats = nullptr;
  decltype(&shift_render_get_parity_summary) get_parity_summary = nullptr;
  decltype(&shift_render_dump_frame_manifest) dump_frame_manifest = nullptr;
  decltype(&shift_render_set_session_recording) set_session_recording = nullptr;
  decltype(&shift_render_drain_missing_events) drain_missing_events = nullptr;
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
#if defined(__APPLE__)
    {
      char exe_buf[4096]{};
      uint32_t exe_sz = sizeof(exe_buf);
      if (_NSGetExecutablePath(exe_buf, &exe_sz) == 0) {
        std::error_code ec;
        const auto exe_dir = std::filesystem::weakly_canonical(exe_buf, ec).parent_path();
        if (!exe_dir.empty()) candidates.push_back(exe_dir / "libshift_forzatech_render.dylib");
      }
    }
#endif
    if (const char* env = std::getenv("PINYON_SHIFT_FORZATECH_RENDER_DLL"); env && *env) {
      candidates.emplace_back(env);
    }
#if defined(__ANDROID__)
    candidates.emplace_back("libshift_forzatech_render.so");
#else
#if defined(PINYON_SHIFT_FORZATECH_RENDER_DEFAULT_DLL)
    candidates.emplace_back(PINYON_SHIFT_FORZATECH_RENDER_DEFAULT_DLL);
#endif
#if defined(__APPLE__)
    candidates.emplace_back("libshift_forzatech_render.dylib");
#else
    candidates.emplace_back("libshift_forzatech_render.so");
#endif
#endif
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
#if !defined(_WIN32)
        if (const char* err = dlerror()) {
          REXLOG_WARN("ForzaTech native renderer dlopen({}) failed: {}", path.string(), err);
        }
#endif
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
    record_hud_overlay =
        reinterpret_cast<decltype(record_hud_overlay)>(sym("shift_render_record_hud_overlay"));
    submit_ui4_stream =
        reinterpret_cast<decltype(submit_ui4_stream)>(sym("shift_render_submit_ui4_stream"));
    car_thumbnail_rgba =
        reinterpret_cast<decltype(car_thumbnail_rgba)>(sym("shift_render_car_thumbnail_rgba"));
    set_quality = reinterpret_cast<decltype(set_quality)>(sym("shift_render_set_quality"));
    set_graphics = reinterpret_cast<decltype(set_graphics)>(sym("shift_render_set_graphics"));
    trim_caches = reinterpret_cast<decltype(trim_caches)>(sym("shift_render_trim_caches"));
    get_debug_stats =
        reinterpret_cast<decltype(get_debug_stats)>(sym("shift_render_get_debug_stats"));
    get_parity_summary =
        reinterpret_cast<decltype(get_parity_summary)>(sym("shift_render_get_parity_summary"));
    dump_frame_manifest =
        reinterpret_cast<decltype(dump_frame_manifest)>(sym("shift_render_dump_frame_manifest"));
    set_session_recording = reinterpret_cast<decltype(set_session_recording)>(
        sym("shift_render_set_session_recording"));
    drain_missing_events = reinterpret_cast<decltype(drain_missing_events)>(
        sym("shift_render_drain_missing_events"));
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
    record_hud_overlay = nullptr;
    submit_ui4_stream = nullptr;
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
  uint64_t generation = 0;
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
  static constexpr uint32_t kMaxAnimBones = 16384;
  static constexpr uint32_t kMaxCrowdSpectators = 4096;
  static constexpr uint32_t kMaxSkidQuads = 4000;
  static constexpr uint32_t kMaxParticleEmitters = 128;
  static constexpr uint32_t kMaxParticles = 2400;
  static constexpr uint32_t kMaxSmashables = 384;
  static constexpr uint32_t kMaxHiddenWorldObjects = 160;
  static constexpr uint32_t kMaxHiddenWorldOids = 8192;
  uint64_t seq = 0;
  uint32_t frame_flags = 0;
  bool valid_3d = false;
  bool is_showroom = false;
  bool is_cutscene = false;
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
  double cam_fwd_d[3]{0.0, 0.0, 1.0};
  float near_plane = 0.25f;
  float far_plane = 20000.0f;
  float fov_y = 1.0472f;
  float proj00 = 1.0f;
  float proj11 = -1.0f;
  float time_of_day_sec = 45000.0f;
  uint8_t tod_preset_b_active = 0;
  uint8_t tod_transition_active = 0;
  float tod_rate_sec_per_s = 0.0f;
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
  uint32_t anim_bone_count = 0;
  ShiftAnimBone32 anim_bones[kMaxAnimBones]{};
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
  std::shared_ptr<const std::vector<ShiftSkidQuadState>> skid_quads_ptr;
  uint32_t particle_emitter_count = 0;
  uint32_t particle_count = 0;
  uint64_t particle_layout_hash = 0;
  ShiftParticleEmitterState particle_emitters[kMaxParticleEmitters]{};
  ShiftParticleState particles[kMaxParticles]{};
  uint32_t hidden_world_oid_count = 0;
  uint64_t hidden_world_oids_hash = 0;
  uint32_t hidden_world_oids[kMaxHiddenWorldOids]{};
  ShiftAuthLightingState auth_lighting{};

  void ResetHeader(uint64_t new_seq) {
    seq = new_seq;
    frame_flags = 0;
    valid_3d = false;
    is_showroom = false;
    is_cutscene = false;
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
    cam_fwd_d[0] = 0.0;
    cam_fwd_d[1] = 0.0;
    cam_fwd_d[2] = 1.0;
    near_plane = 0.25f;
    far_plane = 20000.0f;
    fov_y = 1.0472f;
    proj00 = 1.0f;
    proj11 = -1.0f;
    time_of_day_sec = 45000.0f;
    tod_preset_b_active = 0;
    tod_transition_active = 0;
    tod_rate_sec_per_s = 0.0f;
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
    anim_bone_count = 0;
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
    skid_quads_ptr.reset();
    particle_emitter_count = 0;
    particle_count = 0;
    particle_layout_hash = 0;
    hidden_world_oid_count = 0;
    hidden_world_oids_hash = 0;
    auth_lighting = {};
  }

  void CopyFrom(const SceneSnapshot& src) {
    seq = src.seq;
    frame_flags = src.frame_flags;
    valid_3d = src.valid_3d;
    is_showroom = src.is_showroom;
    is_cutscene = src.is_cutscene;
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
    std::memcpy(cam_fwd_d, src.cam_fwd_d, sizeof(cam_fwd_d));
    near_plane = src.near_plane;
    far_plane = src.far_plane;
    fov_y = src.fov_y;
    proj00 = src.proj00;
    proj11 = src.proj11;
    time_of_day_sec = src.time_of_day_sec;
    tod_preset_b_active = src.tod_preset_b_active;
    tod_transition_active = src.tod_transition_active;
    tod_rate_sec_per_s = src.tod_rate_sec_per_s;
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
    anim_bone_count = std::min(src.anim_bone_count, kMaxAnimBones);
    if (anim_bone_count > 0u) {
      std::memcpy(anim_bones, src.anim_bones, anim_bone_count * sizeof(ShiftAnimBone32));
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
    skid_quads_ptr = src.skid_quads_ptr;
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
    hidden_world_oid_count = std::min(src.hidden_world_oid_count, kMaxHiddenWorldOids);
    hidden_world_oids_hash = src.hidden_world_oids_hash;
    if (hidden_world_oid_count > 0u) {
      std::memcpy(hidden_world_oids, src.hidden_world_oids,
                  hidden_world_oid_count * sizeof(uint32_t));
    }
    auth_lighting = src.auth_lighting;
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
thread_local ReadablePageCache g_tl_page_cache;

bool GuestReadable(rex::memory::Memory* mem, uint32_t addr, uint32_t size) {
  if (!mem) return false;
  return g_tl_page_cache.CheckReadable(addr, size, [mem](uint32_t low, uint32_t high) {
    auto* heap = mem->LookupHeap(low);
    return heap && heap->QueryRangeAccess(low, high) != rex::memory::PageAccess::kNoAccess;
  });
}

inline uint32_t ReadHostBeU32(const uint8_t* p) {
  uint32_t raw = 0u;
  std::memcpy(&raw, p, sizeof(raw));
  return rex::byte_swap(raw);
}

inline uint16_t ReadHostBeU16(const uint8_t* p) {
  uint16_t raw = 0u;
  std::memcpy(&raw, p, sizeof(raw));
  return rex::byte_swap(raw);
}

inline float ReadHostBeF32(const uint8_t* p) {
  const uint32_t bits = ReadHostBeU32(p);
  float v = 0.0f;
  std::memcpy(&v, &bits, sizeof(v));
  return v;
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
  const size_t max_chars = std::min<size_t>(out_size - 1u, 127u);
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
    if (ch == 0x2018u || ch == 0x2019u) {
      out[n++] = '\'';
    } else if (ch == 0x201Cu || ch == 0x201Du) {
      out[n++] = '"';
    } else if (ch == 0x00A0u) {
      out[n++] = ' ';
    } else if (ch == 0x2013u || ch == 0x2014u) {
      out[n++] = '-';
    } else if (ch >= 0x20u && ch <= 0x7Eu) {
      out[n++] = static_cast<char>(ch);
    } else if (ch > 0x7Eu && ch <= 0x024Fu) {
      out[n++] = '?';
    } else {
      return false;
    }
  }
  out[n] = '\0';
  return n >= 1u;
}

bool ReadGuestLocalisedString(rex::memory::Memory* mem, uint32_t handle, char* out, size_t out_size) {
  // TU4 CLocalisedString (vtable 0x82243360, sub_82D6D678 / sub_82D6D730 / sub_82D6D330):
  // +4 uint8_t table_idx (255 = unset), +8 uint32_t key_id (low 16 bits).
  // g_StringTableManager at 0x8357CFB8 (sub_82D6D730: lis -31912; lwz -12360) -> table ptr at mgr + 96 + table_idx * 4.
  const uint8_t table_idx = ReadU8(mem, handle + 4u);
  if (table_idx == 255u) return false;
  const uint16_t key_id = uint16_t(ReadBeU32(mem, handle + 8u) & 0xFFFFu);
  const uint32_t mgr = ReadGuestPtr(mem, 0x8357CFB8u, 1120u);
  if (!mgr) return false;
  const uint32_t tbl = ReadGuestPtr(mem, mgr + 96u + uint32_t(table_idx) * 4u, 16u);
  if (!tbl || ReadBeU32(mem, tbl + 12u) != 0u) return false;
  const uint32_t hdr = ReadGuestPtr(mem, tbl + 0u, 8u);
  if (!hdr) return false;
  const uint32_t count = ReadBeU32(mem, hdr + 4u);
  if (count == 0u || count > 65536u) return false;
  const uint32_t entries = ReadGuestPtr(mem, tbl + 4u, count * 6u);
  const uint32_t pool = ReadBeU32(mem, tbl + 8u);
  if (!entries || !pool) return false;
  uint32_t lo = 0u;
  uint32_t hi = count;
  while (lo < hi) {
    const uint32_t mid = lo + (hi - lo) / 2u;
    const uint32_t ea = entries + mid * 6u;
    const uint16_t mk = ReadBeU16(mem, ea);
    if (mk == key_id) {
      uint32_t raw_off = 0u;
      std::memcpy(&raw_off, mem->TranslateVirtual<const uint8_t*>(ea + 2u), 4u);
      const uint32_t wchar_off = rex::byte_swap(raw_off);
      if (wchar_off > 0x01000000u) return false;
      return ReadGuestUtf16ToAscii(mem, pool + wchar_off * 2u, out, out_size);
    }
    if (mk < key_id) lo = mid + 1u;
    else hi = mid;
  }
  return false;
}

bool ReadGuestStringHandle(rex::memory::Memory* mem, uint32_t handle, char* out, size_t out_size) {
  if (!handle || !out || out_size < 2u || !GuestReadable(mem, handle, 16u)) return false;
  out[0] = '\0';
  const uint32_t vt = ReadBeU32(mem, handle);
  if (vt == 0x82243360u) {
    return ReadGuestLocalisedString(mem, handle, out, out_size);
  }
  // FH1 CWideString / intrusive wide-string handle (sub_82D6E3D8 / vtable 0x82001674):
  // +0 vtable, +4 UTF-16BE wchar_t* buffer, +8 length/capacity, +12 refcount.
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
  // TU4 CRaceStatRecord + 40 (copied via sub_826D9BE0/sub_826DE910/sub_826CF010 from CCar + 12484,
  // or driver_ptr->vt[32]() via sub_826DD450) holds the driver display-name StringHandle.
  // rec + 44 / CCar + 12476 hold the car ModelShort name (never a driver name), and CCar + 12472 is unused.
  if (rec_addr) {
    const uint32_t h = ReadGuestPtr(mem, rec_addr + 40u, 16u);
    if (h && ReadGuestStringHandle(mem, h, out, out_size)) return true;
  }
  if (car_addr) {
    const uint32_t h = ReadGuestPtr(mem, car_addr + 12484u, 16u);
    if (h && ReadGuestStringHandle(mem, h, out, out_size)) return true;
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
      const uint32_t st = ReadGuestPtr(mem, rec.act + 180u, 40u);
      if (!st || ReadBeU32(mem, st) != 0x8201E728u) continue;
      if (ReadU8(mem, st + 12u) != 0u || ReadU8(mem, st + 32u) != 0u || ReadU8(mem, st + 34u) == 0u) continue;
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
      if (!has_pipe && !loc_title[0] && !loc_sub[0]) {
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
    if (icon_id == 0u) {
      // TU4 CMapRenderProfileLayerCareerIcon::vt[+28] (sub_82A682A8) Branch 3 governs
      // racecentral NEW via g_users ([0x833F4A80]+40==2), sub_824AC908 (resume+88==0),
      // and sub_824B9718()->vt[+40](&count) <= 0 rather than ent+92/cs+16/pr+4.
      const uint8_t rc_state = g_race_central_new_state.load(std::memory_order_acquire);
      is_new = ((rc_state & 1u) != 0u && (rc_state & 2u) != 0u) ? 1u : 0u;
    } else {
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
  bool has_combined_notification = false;
  uint32_t activation_prompt_status = 0u;
  uint32_t notify_status_ptr = 0u;
  uint8_t notify_icon = 0u;
  uint8_t notify_raw_type = 0u;
  float notify_life_s = 4.5f;
  char notify_title[96]{};
  char notify_message[96]{};
  char notify_tag[48]{};
  int32_t radio_station_id = -1;
  char radio_track[64]{};
  char radio_artist[64]{};
};

HudInterfaceProbeResult ProbeHudInterfaceStatuses(rex::memory::Memory* mem, ShiftDrivingHudState& hud) {
  HudInterfaceProbeResult res{};
  hud.prompt_icon_id = 0xFFu;
  hud.prompt_has_ring = 0u;
  hud.prompt_locked = 0u;
  hud.prompt_ring_rgba = 0u;
  hud.prompt_raw_icon_type = 0u;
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
  const uint32_t vt_notify = 0x8201E768u;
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
      // +20 subtitle, +24 call_to_action, +28 icon_type, +32 is_locked_prompt, +34 is_shown.
      if (ReadU8(mem, st + 12u) == 0u && ReadU8(mem, st + 32u) == 0u && ReadU8(mem, st + 34u) != 0u) {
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
          const bool has_two_lines = (loc_title[0] && loc_sub[0] && std::strcmp(loc_title, loc_sub) != 0);
          std::snprintf(hud.prompt_action, sizeof(hud.prompt_action), "%s",
                        loc_act[0] ? loc_act : (has_two_lines ? "SIGN ME UP!" : "ENTER NOW"));
          hud.prompt_raw_icon_type = ReadBeU32(mem, st + 28u);
          hud.prompt_locked = ReadU8(mem, st + 32u);
          res.has_activation_prompt = true;
          res.activation_prompt_status = st;
        }
      }
    } else if (vt == vt_notify) {
      // CHudStatusCombinedNotification (TU4 0x8201E768, 52B, sub_8259E5F0 / sub_825C4BF0):
      // +12 dismiss_requested, +16 notification_type (0=Misc, 1=Sponsor, 9=Mail),
      // +20 title StringHandle*, +24 message StringHandle*, +28 tag StringHandle*,
      // +32 credits StringHandle*, +36 duration_s.
      if (ReadU8(mem, st + 12u) == 0u) {
        char nt[96]{};
        char nm[96]{};
        char ntag[48]{};
        char ncr[32]{};
        if (const uint32_t th = ReadGuestPtr(mem, st + 20u, 16u)) {
          ReadGuestStringHandle(mem, th, nt, sizeof(nt));
        }
        if (const uint32_t mh = ReadGuestPtr(mem, st + 24u, 16u)) {
          ReadGuestStringHandle(mem, mh, nm, sizeof(nm));
        }
        if (const uint32_t gh = ReadGuestPtr(mem, st + 28u, 16u)) {
          ReadGuestStringHandle(mem, gh, ntag, sizeof(ntag));
        }
        if (const uint32_t ch = ReadGuestPtr(mem, st + 32u, 16u)) {
          ReadGuestStringHandle(mem, ch, ncr, sizeof(ncr));
        }
        if (nt[0] || nm[0] || ncr[0]) {
          const uint32_t ntype = ReadBeU32(mem, st + 16u);
          const float dur = ReadBeF32(mem, st + 36u);
          res.has_combined_notification = true;
          res.notify_status_ptr = st;
          res.notify_icon = (ntype == 1u) ? 1u : ((ntype == 9u) ? 2u : 0u);
          res.notify_raw_type = uint8_t(std::min<uint32_t>(ntype, 255u));
          res.notify_life_s = (std::isfinite(dur) && dur >= 0.5f && dur <= 15.0f) ? dur : 4.5f;
          std::snprintf(res.notify_title, sizeof(res.notify_title), "%s", nt[0] ? nt : nm);
          if (nt[0] && nm[0] && ncr[0]) {
            std::snprintf(res.notify_message, sizeof(res.notify_message), "%s\n%s", nm, ncr);
          } else if (nt[0] && nm[0]) {
            std::snprintf(res.notify_message, sizeof(res.notify_message), "%s", nm);
          } else if (ncr[0]) {
            std::snprintf(res.notify_message, sizeof(res.notify_message), "%s", ncr);
          }
          std::snprintf(res.notify_tag, sizeof(res.notify_tag), "%s", ntag);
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

void ReadCarPaint(rex::memory::Memory* mem, uint32_t car, uint32_t car_model, ShiftCarState& cs) {
  // M0.1 confirmed chain (base & v4): car+12292 (CCarLiveryResource*) -> +148 (CLivery* livery_data)
  // -> +56 + 4*region (region 0 = body): +8 has_primary, +9 has_secondary, +12 primary ARGB,
  // +16 secondary ARGB, +36 finish (0=Normal, 1=Metallic, 2=Normal/Carbon, 3=Matte).
  // TU4 sub_825B9FA8 also populates CLivery+208..+220 (float4 RGBA) with Combo_Colors_Exceptions /
  // StripeColors ColorStripe (RGB/255, alpha=1.0f when striped; 0,0,0,0 when unstriped).
  // TU4 sub_82550920 stores the exact retail Combo_Colors.Sequence (1..N) at CCar + 12276.
  if (GuestReadable(mem, car + 12276u, 4u)) {
    const uint32_t oem_seq = ReadBeU32(mem, car + 12276u);
    if (oem_seq >= 1u && oem_seq <= 255u) {
      cs.reserved_v12 = uint8_t(oem_seq);
    }
  }
  const uint32_t livery_res = ReadGuestPtr(mem, car + 12292u, 168u);
  if (livery_res) {
    const uint32_t livery_data = ReadGuestPtr(mem, livery_res + 148u, 224u);
    const uint32_t body_region = livery_data ? ReadGuestPtr(mem, livery_data + 56u, 40u) : 0u;
    if (body_region) {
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
    if (cs.has_stripe_override == 0u && livery_data != 0u) {
      const float sr = ReadBeF32(mem, livery_data + 208u);
      const float sg = ReadBeF32(mem, livery_data + 212u);
      const float sb = ReadBeF32(mem, livery_data + 216u);
      const float sa = ReadBeF32(mem, livery_data + 220u);
      if (std::isfinite(sa) && sa > 0.5f && std::isfinite(sr) && std::isfinite(sg) &&
          std::isfinite(sb) && sr >= 0.0f && sr <= 1.0f && sg >= 0.0f && sg <= 1.0f &&
          sb >= 0.0f && sb <= 1.0f) {
        cs.stripe_rgb[0] = sr;
        cs.stripe_rgb[1] = sg;
        cs.stripe_rgb[2] = sb;
        cs.has_stripe_override = 2u;
      }
    }
  }
  (void)car_model;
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
  const uint32_t f0 = ReadBeU32(mem, d3dtex + 28u);
  const uint32_t f1 = ReadBeU32(mem, d3dtex + 32u);
  const uint32_t f2 = ReadBeU32(mem, d3dtex + 36u);
  const uint32_t phys = f1 & 0x1FFFF000u;
  const uint32_t base_addr = (f1 & 0xE0000000u) ? (f1 & ~0xFFFu) : (0xA0000000u | phys);
  const uint32_t fmt = f1 & 0x3Fu;
  const uint32_t w = (f2 & 0x1FFFu) + 1u;
  const uint32_t h = ((f2 >> 13u) & 0x1FFFu) + 1u;
  if (!phys || w < 32u || h < 32u || w > 2048u || h > 2048u) return;
  out.has_baked = true;
  out.generation = GetGuestLiveryBakeGeneration();
  out.base_addr = base_addr;
  out.data_format = fmt;
  out.width = w;
  out.height = h;
  out.pitch_px = ((f0 >> 22u) & 0x1FFu) * 32u;
  out.endian = (f1 >> 6u) & 3u;
  out.tiled = (f0 >> 31u) != 0u;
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
  const uint32_t phys = desc.base_addr & 0x1FFFF000u;
  const bool is_dxt1 = (desc.data_format == 0x12u || desc.data_format == 0x33u);
  const bool is_dxt5 = (desc.data_format == 0x14u || desc.data_format == 0x35u);
  const bool is_rgba8 = (desc.data_format == 0x06u || desc.data_format == 0x32u);
  if (is_dxt1 || is_dxt5) {
    const uint32_t bw = (desc.width + 3u) / 4u;
    const uint32_t bh = (desc.height + 3u) / 4u;
    const uint32_t pitch_hint_b = (desc.pitch_px >= desc.width) ? ((desc.pitch_px + 3u) / 4u) : bw;
    const uint32_t pitch_b = desc.tiled ? ((pitch_hint_b + 31u) & ~31u) : pitch_hint_b;
    const uint32_t h_b = desc.tiled ? ((bh + 31u) & ~31u) : bh;
    const uint32_t bpb = is_dxt5 ? 16u : 8u;
    const uint32_t log2_bpb = is_dxt5 ? 4u : 3u;
    const uint64_t bytes = uint64_t(pitch_b) * uint64_t(h_b) * bpb;
    if (phys == 0u || uint64_t(phys) + bytes > 0x20000000ull) return false;
    const auto* src = mem->TranslatePhysical<const uint8_t*>(phys);
    if (!src) return false;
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
  if (is_rgba8) {
    const uint32_t pitch_hint = (desc.pitch_px >= desc.width) ? desc.pitch_px : desc.width;
    const uint32_t pitch = desc.tiled ? ((pitch_hint + 31u) & ~31u) : pitch_hint;
    const uint32_t h_al = desc.tiled ? ((desc.height + 31u) & ~31u) : desc.height;
    const uint64_t bytes = uint64_t(pitch) * uint64_t(h_al) * 4ull;
    if (phys == 0u || uint64_t(phys) + bytes > 0x20000000ull) return false;
    const auto* src = mem->TranslatePhysical<const uint32_t*>(phys);
    if (!src) return false;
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
  // Xbox 360 D3DFMT codes: 0x12/0x33=DXT1 (8 B/blk), 0x14/0x35=DXT5 (16 B/blk),
  // 0x06/0x32=A8R8G8B8 (4 B/px).
  const bool is_dxt1 = (desc.data_format == 0x12u || desc.data_format == 0x33u);
  const bool is_dxt5 = (desc.data_format == 0x14u || desc.data_format == 0x35u);
  const bool is_rgba8 = (desc.data_format == 0x06u || desc.data_format == 0x32u);
  if (!is_dxt1 && !is_dxt5 && !is_rgba8) {
    return false;
  }
  const uint32_t phys = desc.base_addr & 0x1FFFF000u;
  rgba_out.assign(size_t(desc.width) * size_t(desc.height) * 4u, 255u);
  if (is_rgba8) {
    const uint32_t pitch_hint = (desc.pitch_px >= desc.width) ? desc.pitch_px : desc.width;
    const uint32_t pitch = desc.tiled ? ((pitch_hint + 31u) & ~31u) : pitch_hint;
    const uint32_t h_al = desc.tiled ? ((desc.height + 31u) & ~31u) : desc.height;
    const uint64_t bytes = uint64_t(pitch) * uint64_t(h_al) * 4ull;
    if (phys == 0u || uint64_t(phys) + bytes > 0x20000000ull) return false;
    const auto* src = mem->TranslatePhysical<const uint32_t*>(phys);
    if (!src) return false;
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
  const uint32_t bw = (desc.width + 3u) / 4u;
  const uint32_t bh = (desc.height + 3u) / 4u;
  const uint32_t pitch_hint_b = (desc.pitch_px >= desc.width) ? ((desc.pitch_px + 3u) / 4u) : bw;
  const uint32_t pitch_b = desc.tiled ? ((pitch_hint_b + 31u) & ~31u) : pitch_hint_b;
  const uint32_t h_b = desc.tiled ? ((bh + 31u) & ~31u) : bh;
  const uint32_t bpb = is_dxt5 ? 16u : 8u;
  const uint32_t log2_bpb = is_dxt5 ? 4u : 3u;
  const uint64_t bytes = uint64_t(pitch_b) * uint64_t(h_b) * bpb;
  if (phys == 0u || uint64_t(phys) + bytes > 0x20000000ull) return false;
  const auto* src = mem->TranslatePhysical<const uint8_t*>(phys);
  if (!src) return false;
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
  // Retail FH1 Draw #845/#996 (cam_2_cockpit/xenos.fh1frame, vp=384x128):
  //   mirror basis matches car chassis with 0.0 deg relative pitch (vc16=-rx, vc17=ry, vc18=-rz),
  //   cabin mirror eye (~+1.08 m above hub plane, +0.25 m aft),
  //   exact single-camera mirror frustum proj00 = 1.68795 (tx=0.59244), proj11 = 7.59576 (ty=0.13165), zn = 0.20 m.
  const double ex = car_pos[0] + ry[0] * 1.08 + rz[0] * 0.25;
  const double ey = car_pos[1] + ry[1] * 1.08 + rz[1] * 0.25;
  const double ez = car_pos[2] + ry[2] * 1.08 + rz[2] * 0.25;
  out_eye[0] = float(ex);
  out_eye[1] = float(ey);
  out_eye[2] = float(ez);
  // Right-handed rear-facing camera (det = +1 so world triangles are not backface-culled;
  // car_cockpit_family.glsl mirrors horizontal U via 1.0 - u_loc).
  const double r[3] = {-rx[0], -rx[1], -rx[2]};
  const double f[3] = {-rz[0], -rz[1], -rz[2]};
  const double u[3] = {ry[0], ry[1], ry[2]};
  double view[16]{};
  view[0] = r[0]; view[4] = r[1]; view[8] = r[2];
  view[12] = -(r[0] * ex + r[1] * ey + r[2] * ez);
  view[1] = u[0]; view[5] = u[1]; view[9] = u[2];
  view[13] = -(u[0] * ex + u[1] * ey + u[2] * ez);
  view[2] = -f[0]; view[6] = -f[1]; view[10] = -f[2];
  view[14] = (f[0] * ex + f[1] * ey + f[2] * ez);
  view[15] = 1.0;
  const double zn = 0.20, zf = 2500.0;
  double proj[16]{};
  proj[0] = 1.68795;
  proj[5] = -7.59576;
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

bool HasActiveCheckpointTracker(rex::memory::Memory* mem, uint32_t player_car) {
  const uint32_t tracker = ReadGuestPtr(mem, player_car + 11744u, 112u);
  if (!tracker || ReadU8(mem, tracker + 97u) == 0u) return false;
  const uint32_t begin = ReadBeU32(mem, tracker + 20u);
  const uint32_t end = ReadBeU32(mem, tracker + 24u);
  if (end <= begin || (end - begin) % 96u != 0u) return false;
  const uint32_t total = (end - begin) / 96u;
  return total > 0u && total <= 256u;
}

void ReadPlayerCheckpoints(rex::memory::Memory* mem, uint32_t player_car, SceneSnapshot& out) {
  out.checkpoint_count = 0;
  const uint32_t tracker = ReadGuestPtr(mem, player_car + 11744u, 112u);
  if (!tracker || ReadU8(mem, tracker + 97u) == 0u) return;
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
  std::vector<uint32_t> active_broken_oids;
  uint64_t active_broken_oids_hash = 0u;
};

// Reads active Havok smashable rigid bodies from CWorldCollObjMan (384-slot pool).
// Layout: coll_mgr = [[0x832FE790]+72] (v4 [[0x833ECF6C]+72]), u32[12] active mask at +49184,
// active count at +49232, CPhysicsDefinitionList* at +49304, 128 B CWorldCollObj at +32+128*slot
// (+4 render_inst, +32/+48/+64 3x3 rows, +80 pos, +120 flags, +122 u16 global_index, +124 u16 child_index).
void ReadGuestSmashables(rex::memory::Memory* mem, GuestSmashableTracker& tracker, SceneSnapshot& out) {
  out.smashable_body_count = 0u;
  out.guest_smashables_authoritative = false;
  tracker.active_broken_oids.clear();
  tracker.active_broken_oids_hash = 14695981039346656037ull;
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

      // TU4 CWorldCollObj (sub_82A59F40 / sub_82A5ADE8):
      // +104 holds the static .pvsz OID on root bodies (or base_dyn + slot on shards),
      // while +108 holds parent_world_object_id (the original static .pvsz OID on child shards).
      const uint32_t self_world_oid = ReadBeU32(mem, obj + 104u);
      const uint32_t static_oid = (is_child_shard && parent_world_id < 131072u)
                                      ? parent_world_id
                                      : ((self_world_oid < 131072u) ? self_world_oid : parent_world_id);
      if (static_oid < 131072u) {
        tracker.active_broken_oids.push_back(static_oid);
        tracker.active_broken_oids_hash ^= uint64_t(static_oid);
        tracker.active_broken_oids_hash *= 1099511628211ull;
      }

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

struct PresentCvarCache {
  std::atomic<uint64_t> last_refresh_ns{0};
  std::atomic<bool> temporal_upscaler{false};
  std::atomic<bool> motion_fg{false};
  std::atomic<bool> any_fg{false};

  void RefreshIfStale() {
    const uint64_t now_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                         std::chrono::steady_clock::now().time_since_epoch())
                                         .count());
    const uint64_t prev_ns = last_refresh_ns.load(std::memory_order_relaxed);
    // Refresh at most ~10 Hz (every 100 ms) so live settings changes propagate
    // immediately without 5x per-frame mutex-locked GetFlagByName() lookups.
    if (prev_ns != 0u && now_ns > prev_ns && (now_ns - prev_ns) < 100'000'000ull) {
      return;
    }
    last_refresh_ns.store(now_ns, std::memory_order_relaxed);
    const std::string eff = rex::cvar::GetFlagByName("present_effect");
    bool tu = false;
    if (eff == "dlss" || eff == "fsr2" || eff == "fsr3" || eff == "fsr4" || eff == "xess" ||
        eff == "taa" || eff == "sgsr2" || eff == "qnn_sr" || eff == "anf_sr") {
      tu = rex::ui::IsUpscalerAvailable(eff) ||
           ((eff == "qnn_sr" || eff == "anf_sr") && rex::ui::IsUpscalerAvailable("sgsr2"));
    }
    const std::string fg = rex::cvar::GetFlagByName("present_frame_generation");
    bool mfg = false;
    bool afg = false;
    if (!fg.empty() && fg != "off") {
      const bool fg_avail =
          rex::ui::IsFrameGeneratorAvailable(fg) ||
          ((fg == "qnn_fg" || fg == "anf_fg") && rex::ui::IsFrameGeneratorAvailable("mvfg"));
      afg = fg_avail;
      if (fg_avail && (fg == "fsr3" || fg == "dlss" || fg == "mvfg" || fg == "qnn_fg" ||
                       fg == "anf_fg")) {
        mfg = true;
      }
    }
    temporal_upscaler.store(tu, std::memory_order_relaxed);
    motion_fg.store(mfg, std::memory_order_relaxed);
    any_fg.store(afg, std::memory_order_relaxed);
  }
};

PresentCvarCache& GetPresentCvarCache() {
  static PresentCvarCache cache;
  return cache;
}

bool IsTemporalUpscalerActive() {
  auto& cache = GetPresentCvarCache();
  cache.RefreshIfStale();
  return cache.temporal_upscaler.load(std::memory_order_relaxed);
}

bool IsMotionFrameGenActive() {
  auto& cache = GetPresentCvarCache();
  cache.RefreshIfStale();
  return cache.motion_fg.load(std::memory_order_relaxed);
}

bool IsAnyFrameGenActive() {
  auto& cache = GetPresentCvarCache();
  cache.RefreshIfStale();
  return cache.any_fg.load(std::memory_order_relaxed);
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
  const std::string aspect_str = REXCVAR_GET(pinyon_shift_native_aspect);
  const uint32_t surf_w =
      (req.display_surface_width >= 640u && req.display_surface_height >= 360u)
          ? req.display_surface_width
          : req.width;
  const uint32_t surf_h =
      (req.display_surface_width >= 640u && req.display_surface_height >= 360u)
          ? req.display_surface_height
          : req.height;
  ResolveNativeOutputAspectSizing(out_w, out_h, surf_w, surf_h, aspect_str);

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

NativeFrameSizing ComputeInitialPrewarmSizing() {
  const uint32_t tw = REXCVAR_GET(pinyon_shift_native_target_width);
  const uint32_t th = REXCVAR_GET(pinyon_shift_native_target_height);
  const auto sx_str = rex::cvar::GetFlagByName("draw_resolution_scale_x");
  const auto sy_str = rex::cvar::GetFlagByName("draw_resolution_scale_y");
  const uint32_t sx = std::clamp(sx_str.empty() ? 1u : uint32_t(std::atoi(sx_str.c_str())), 1u, 3u);
  const uint32_t sy = std::clamp(sy_str.empty() ? 1u : uint32_t(std::atoi(sy_str.c_str())), 1u, 3u);
  rex::system::NativePreSwapRequest fake_req{};
  fake_req.width = (tw >= 640u && th >= 360u) ? tw : (1280u * sx);
  fake_req.height = (tw >= 640u && th >= 360u) ? th : (720u * sy);
  fake_req.display_surface_width = fake_req.width;
  fake_req.display_surface_height = fake_req.height;
  return ComputeNativeFrameSizing(fake_req, REXCVAR_GET(pinyon_shift_native_renderer_compare));
}

uint32_t EffectiveNativeMsaa() {
  const uint32_t raw_msaa = REXCVAR_GET(pinyon_shift_native_renderer_msaa);
  const uint32_t quality = REXCVAR_GET(pinyon_shift_native_renderer_quality);
  if (IsTemporalUpscalerActive()) {
#if defined(__ANDROID__)
    // Android defaults kDefaultNativeMsaa=1, so any 2x/4x value is an explicit
    // user choice to combine hardware MSAA with an upscaler (SGSR 2 / QNN SR / FSR).
#else
    // On desktop, non-Custom presets default kDefaultNativeMsaa=4; keep 1x when
    // a temporal upscaler owns AA unless the user switched to Custom quality.
    if (quality != SHIFT_RENDER_QUALITY_CUSTOM) {
      return 1u;
    }
#endif
  }
  (void)quality;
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
  uint32_t raw[16]{};
  std::memcpy(raw, mem->TranslateVirtual<const uint8_t*>(addr), sizeof(raw));
  for (uint32_t i = 0u; i < 16u; ++i) {
    raw[i] = rex::byte_swap(raw[i]);
  }
  std::memcpy(out_m, raw, sizeof(raw));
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

struct CachedBonePalette {
  uint64_t last_seq = 0u;
  std::vector<ShiftAnimBone32> bones;
};

using AnimBoneFallbackMap = std::unordered_map<uint64_t, CachedBonePalette>;

uint32_t EmitRuntimeAnimSceneMeshes(rex::memory::Memory* mem, uint32_t rt_obj, const float m_scene[16],
                                    const char* obj_name, uint8_t sc_kind, float anim_t, bool push_audio,
                                    SceneSnapshot& out, AnimBoneFallbackMap* bone_fallback = nullptr,
                                    uint32_t instance_salt = 0u) {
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
  const uint32_t render_slot = ReadBeU32(mem, rt_obj + 48u);
  for (uint32_t oi = 0u; oi < n_objs; ++oi) {
    // Check TU4 sub_82ED2940 skinned bone palette on rt_obj_arr[oi] (stride 100B):
    //   +0  : model_obj_wrapper ([wrapper + 84] != 0 means skinned)
    //   +24 + s*8 : uint32_t bone_count
    //   +28 + s*8 : guest ptr to bone_count * 32B (be float32[3] trans + be f16[9] rot + u16 pad)
    uint32_t obj_bone_off = 0u;
    uint32_t obj_bone_count = 0u;
    const uint32_t rt_entry = rt_obj_arr + oi * 100u;
    const uint32_t wrapper = ReadGuestPtr(mem, rt_entry + 0u, 88u);
    if (wrapper && ReadU8(mem, wrapper + 84u) != 0u) {
      const uint32_t try_slots[2] = {(render_slot < 3u) ? render_slot : slot, slot};
      for (uint32_t si = 0u; si < 2u && obj_bone_count == 0u; ++si) {
        const uint32_t bs = try_slots[si];
        if (bs >= 3u) continue;
        const uint32_t bc = ReadBeU32(mem, rt_entry + 24u + bs * 8u);
        if (bc == 0u) continue;
        if (bc > 512u || out.anim_bone_count + bc > SceneSnapshot::kMaxAnimBones) {
          static uint32_t s_bone_cap_warns = 0u;
          if (s_bone_cap_warns < 8u) {
            ++s_bone_cap_warns;
            REXLOG_WARN("ForzaTech skinned pgeo '{}' bone budget exceeded (bc={}, used={}/{})",
                        obj_name ? obj_name : "?", bc, out.anim_bone_count,
                        SceneSnapshot::kMaxAnimBones);
          }
          continue;
        }
        const uint32_t bptr = ReadGuestPtr(mem, rt_entry + 28u + bs * 8u, bc * 32u);
        if (!bptr) continue;
        const uint8_t* raw_bones = mem->TranslateVirtual<const uint8_t*>(bptr);
        const uint32_t dst_off = out.anim_bone_count;
        bool bones_ok = true;
        for (uint32_t bi = 0u; bi < bc; ++bi) {
          const uint8_t* sb = raw_bones + size_t(bi) * 32u;
          ShiftAnimBone32& db = out.anim_bones[dst_off + bi];
          uint32_t tw[3]{};
          std::memcpy(tw, sb, 12u);
          for (int k = 0; k < 3; ++k) {
            tw[k] = rex::byte_swap(tw[k]);
            std::memcpy(&db.trans[k], &tw[k], 4u);
            if (!std::isfinite(db.trans[k])) bones_ok = false;
          }
          for (int k = 0; k < 9; ++k) {
            db.rot_f16[k] = ReadHostBeU16(sb + 12u + size_t(k) * 2u);
          }
          db.pad = 0u;
        }
        if (bones_ok) {
          obj_bone_off = dst_off;
          obj_bone_count = bc;
          out.anim_bone_count += bc;
          if (bone_fallback) {
            const uint64_t bkey = (uint64_t(rt_obj) << 16u) | uint64_t(oi & 0xFFFFu);
            auto& ent = (*bone_fallback)[bkey];
            ent.last_seq = out.seq;
            ent.bones.assign(out.anim_bones + dst_off, out.anim_bones + dst_off + bc);
          }
        }
      }
      // 2-frame last-valid bone palette fallback during guest ring-slot flips (bc == 0)
      // so skinned cutscene rigs never flash invisible or drop to bind-pose.
      if (obj_bone_count == 0u && bone_fallback) {
        const uint64_t bkey = (uint64_t(rt_obj) << 16u) | uint64_t(oi & 0xFFFFu);
        if (const auto it = bone_fallback->find(bkey); it != bone_fallback->end()) {
          const uint32_t bc = uint32_t(it->second.bones.size());
          if (bc > 0u && out.seq >= it->second.last_seq && (out.seq - it->second.last_seq) <= 2u &&
              out.anim_bone_count + bc <= SceneSnapshot::kMaxAnimBones) {
            const uint32_t dst_off = out.anim_bone_count;
            std::memcpy(out.anim_bones + dst_off, it->second.bones.data(),
                        bc * sizeof(ShiftAnimBone32));
            obj_bone_off = dst_off;
            obj_bone_count = bc;
            out.anim_bone_count += bc;
          }
        }
      }
    }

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

        const uint32_t vfmt = ReadBeU32(mem, mesh_desc_arr + m * 68u + 64u);
        const bool mesh_is_skinned = (vfmt <= 3u);
        float m_world[16]{};
        if (mesh_is_skinned) {
          if (obj_bone_count == 0u) continue;
          std::memcpy(m_world, m_scene, sizeof(m_world));
        } else {
          float m_comp[16]{};
          ReadBeMat4(mem, mesh_rt_arr + m * 416u + 16u + slot * 64u, m_comp);
          MulRowMat4(m_comp, m_scene, m_world);
        }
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
        if ((!mesh_is_skinned && pos_len2 < 1.0) || pos_len2 > 1.0e11) continue;
        if (sx > 1e-4f) { rx[0] /= sx; rx[1] /= sx; rx[2] /= sx; }
        if (sy > 1e-4f) { ry[0] /= sy; ry[1] /= sy; ry[2] /= sy; }
        if (sz > 1e-4f) { rz[0] /= sz; rz[1] /= sz; rz[2] /= sz; }

        ShiftAnimatedObjectState& ao = out.animated_objects[out.animated_object_count++];
        ao = {};
        ao.kind = sc_kind;
        ao.flags = SHIFT_ANIM_OBJ_FLAG_MESH_GROUP | SHIFT_ANIM_OBJ_FLAG_EXACT_XFORM |
                   SHIFT_ANIM_OBJ_FLAG_AFFINE_3X4 |
                   (mesh_is_skinned ? SHIFT_ANIM_OBJ_FLAG_SKINNED : 0u);
        ao.mesh_group = uint16_t(cur_group);
        const uint64_t salt_mix =
            instance_salt ? (uint64_t(instance_salt) * 0x9E3779B97F4A7C15ull) : 0ull;
        ao.instance_id = ((uint64_t(rt_obj) << 16) | uint64_t(cur_group & 0xFFFFu)) ^ salt_mix;
        if (mesh_is_skinned) {
          ao.bone_offset = obj_bone_off;
          ao.bone_count = uint16_t(obj_bone_count);
        }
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
  // TU4 sub_82ECBB08 -> sub_82EBAC70 fixes up the OEGP header in place:
  // on disk [hdr+0x3C] is name_len, and in live RAM sub_82EBAC70 overwrites
  // [hdr+0x3C] with the guest char* pointing to hdr+0x60 (or hdr+0x98 when
  // [hdr+0x58] != 0), holding e.g. "Anim_ANIM_MainStage_Lights21".
  // Preserve the exact OEGP name (without stripping trailing digits) so
  // shift-engine's PgeoLookupCache::resolve() performs lossless matching.
  if (const uint32_t hdr = ReadGuestPtr(mem, pgeo + 4u, 0x60u)) {
    const uint32_t magic = ReadBeU32(mem, hdr);
    if (magic == 0x4F454750u || magic == 0x5047454Fu) {  // "OEGP" / swapped "PGEO"
      const uint32_t name_field = ReadBeU32(mem, hdr + 0x3Cu);
      uint32_t str_addr = 0u;
      uint32_t max_len = 127u;
      if (name_field >= 0x10000u && GuestReadable(mem, name_field, 1u)) {
        str_addr = name_field;
      } else if (name_field > 0u && name_field < 128u) {
        const uint32_t off = (ReadBeU32(mem, hdr + 0x58u) != 0u) ? 0x98u : 0x60u;
        if (GuestReadable(mem, hdr + off, name_field)) {
          str_addr = hdr + off;
          max_len = name_field;
        }
      }
      if (str_addr != 0u) {
        char raw_hdr[128]{};
        uint32_t k = 0u;
        for (; k < max_len && k + 1u < sizeof(raw_hdr); ++k) {
          if (!GuestReadable(mem, str_addr + k, 1u)) break;
          const char ch = char(ReadU8(mem, str_addr + k));
          if (ch == '\0') break;
          raw_hdr[k] = ch;
        }
        raw_hdr[k] = '\0';
        if (raw_hdr[0] != '\0') {
          std::snprintf(out_stem, out_size, "%s", raw_hdr);
          return true;
        }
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

struct GuestHiddenWorldOidCache {
  uint64_t last_scan_seq = 0u;
  uint32_t last_game_mode = 0xFFFFFFFFu;
  uint32_t last_track_id = 0xFFFFFFFFu;
  uint32_t last_hidden_obj_count = 0xFFFFFFFFu;
  uint64_t last_broken_oids_hash = 0u;
  bool valid = false;
  uint64_t hash = 0u;
  std::vector<uint32_t> oids;
};

// Reads TU4 CPVSManager ([0x83539DB0]) -> CTrackScene (g_pvs_manager - 55304,
// self-checked via [scene + 44044] == g_pvs_manager) to collect every OID
// currently marked hidden by TU4 CTrackScene::SetObjectHidden (sub_82E19878, vtable +160):
//   - CWorldCollObj smashables (sub_82A5ADE8, both has_extra and !has_extra props)
//   - CActivityFlyers discount signs (sub_82972A38 / save-load hide via sub_8258B720)
//   - CActivityBarnFind barn doors 1144/1145 & derelict cars (sub_82959038)
//   - CPVSCallbackManager route / GameplayID / link callbacks
// ([oid_rec + 0] & 1 || [CTrackRenderModelInstance + 8] & 1), merged with live
// broken CWorldCollObjMan static OIDs for zero-latency frame-0 hiding.
void ProbeGuestHiddenWorldOids(rex::memory::Memory* mem, uint64_t seq, uint32_t game_mode,
                               uint32_t track_id, bool force_scan,
                               const GuestSmashableTracker& smash_tracker,
                               GuestHiddenWorldOidCache& cache, SceneSnapshot& out) {
  out.hidden_world_oid_count = 0u;
  out.hidden_world_oids_hash = 0u;
  if (!mem || !pinyon_shift::fh1::kTitleUpdateV4) return;
  const bool need_scan = force_scan || !cache.valid || game_mode != cache.last_game_mode ||
                         track_id != cache.last_track_id ||
                         out.hidden_world_object_count != cache.last_hidden_obj_count ||
                         smash_tracker.active_broken_oids_hash != cache.last_broken_oids_hash ||
                         (seq - cache.last_scan_seq) >= 60u;
  if (need_scan) {
    cache.valid = false;
    cache.oids.clear();
    cache.hash = 14695981039346656037ull;
    const uint32_t g_pvs_manager = ReadBeU32(mem, 0x83539DB0u);
    if (g_pvs_manager >= 0x10000u + 55304u) {
      const uint32_t scene = g_pvs_manager - 55304u;
      if (GuestReadable(mem, scene + 44044u, 4u) &&
          ReadBeU32(mem, scene + 44044u) == g_pvs_manager &&
          GuestReadable(mem, scene + 2556u, 8u) &&
          GuestReadable(mem, g_pvs_manager + 52u, 4u)) {
        const uint32_t inst_beg = ReadBeU32(mem, scene + 2556u);
        const uint32_t inst_end = ReadBeU32(mem, scene + 2560u);
        if (inst_beg >= 0x10000u && inst_end > inst_beg && ((inst_end - inst_beg) & 3u) == 0u) {
          const uint32_t oid_count = (inst_end - inst_beg) / 4u;
          const uint32_t oid_arr = ReadGuestPtr(mem, g_pvs_manager + 52u, oid_count * 28u);
          if (oid_count > 0u && oid_count <= 131072u && oid_arr != 0u &&
              GuestReadable(mem, inst_beg, oid_count * 4u)) {
            cache.oids.reserve(512u);
            const auto* oid_base = mem->TranslateVirtual<const uint8_t*>(oid_arr);
            const auto* inst_base = mem->TranslateVirtual<const uint32_t*>(inst_beg);
            for (uint32_t oid = 0u; oid < oid_count && cache.oids.size() < SceneSnapshot::kMaxHiddenWorldOids; ++oid) {
              const uint8_t* rec_p = oid_base + size_t(oid) * 28u;
              uint32_t w0 = 0u;
              std::memcpy(&w0, rec_p, sizeof(w0));
              // sub_82E19878 sets bit 0 on [oid_rec + 0] and [inst + 8] for every hidden OID.
              bool hidden = (rex::byte_swap(w0) & 1u) != 0u;
              if (!hidden) {
                uint16_t flags18 = 0u;
                std::memcpy(&flags18, rec_p + 18u, sizeof(flags18));
                if (flags18 != 0u) {
                  const uint32_t inst = rex::byte_swap(inst_base[oid]);
                  if (inst >= 0x10000u && GuestReadable(mem, inst + 8u, 4u) &&
                      (ReadBeU32(mem, inst + 8u) & 1u) != 0u) {
                    hidden = true;
                  }
                }
              }
              if (hidden) {
                cache.oids.push_back(oid);
              }
            }
            for (uint32_t boid : smash_tracker.active_broken_oids) {
              if (boid < oid_count && cache.oids.size() < SceneSnapshot::kMaxHiddenWorldOids) {
                cache.oids.push_back(boid);
              }
            }
            if (!cache.oids.empty()) {
              std::sort(cache.oids.begin(), cache.oids.end());
              cache.oids.erase(std::unique(cache.oids.begin(), cache.oids.end()), cache.oids.end());
              for (uint32_t oid : cache.oids) {
                cache.hash ^= uint64_t(oid);
                cache.hash *= 1099511628211ull;
              }
            }
            cache.hash ^= uint64_t(cache.oids.size()) << 32u;
            cache.valid = true;
          }
        }
      }
    }
    cache.last_scan_seq = seq;
    cache.last_game_mode = game_mode;
    cache.last_track_id = track_id;
    cache.last_hidden_obj_count = out.hidden_world_object_count;
    cache.last_broken_oids_hash = smash_tracker.active_broken_oids_hash;
  }
  if (!cache.valid) return;
  out.frame_flags |= SHIFT_FRAME_FLAG_AUTH_WORLD_OIDS;
  out.hidden_world_object_count = 0u;  // Retired: spatial hide-spheres replaced by exact guest OIDs.
  out.hidden_world_oids_hash = cache.hash;
  out.hidden_world_oid_count =
      std::min<uint32_t>(uint32_t(cache.oids.size()), SceneSnapshot::kMaxHiddenWorldOids);
  if (out.hidden_world_oid_count > 0u) {
    std::memcpy(out.hidden_world_oids, cache.oids.data(),
                out.hidden_world_oid_count * sizeof(uint32_t));
  }
}

struct WorldAnimProbeCache {
  bool crowd_valid = false;
  uint64_t last_crowd_ns = 0u;
  double last_crowd_x = 0.0;
  double last_crowd_z = 0.0;
  uint32_t last_crowd_track = 0u;
  uint32_t last_crowd_mode = 0u;
  uint8_t last_show_extra_crowds = 0u;
  uint64_t cached_crowd_hash = 0u;
  std::vector<ShiftCrowdSpectatorState> cached_crowds;

  bool anim_valid = false;
  uint64_t last_anim_ns = 0u;
  double last_anim_x = 0.0;
  double last_anim_z = 0.0;
  uint32_t last_anim_track = 0u;
  uint32_t last_anim_mode = 0u;
  uint32_t last_skip_airborne = 0u;
  std::vector<ShiftAnimatedObjectState> cached_anims;
  std::vector<ShiftAnimBone32> cached_anim_bones;
  AnimBoneFallbackMap bone_fallbacks;
};

struct RetailMapPoiCache {
  bool valid = false;
  bool got_retail_map = false;
  uint64_t last_ns = 0u;
  double last_x = 0.0;
  double last_z = 0.0;
  uint32_t last_track = 0u;
  uint32_t last_mode = 0u;
  uint8_t last_rc_state = 0u;
  std::vector<ShiftMinimapBlip> cached_poib;
  std::vector<ShiftMinimapBarnFindZone> cached_zones;
};

void ProbeWorldAnimatedScenes(rex::memory::Memory* mem, double focus_x, double focus_z,
                              uint32_t skip_airborne_scene, WorldAnimProbeCache& cache,
                              SceneSnapshot& out) {
  if (!mem) return;
  const uint32_t mgr_slot = pinyon_shift::fh1::kTitleUpdateV4 ? 0x833CAAD8u : 0x832DF018u;
  const uint32_t mgr = ReadGuestPtr(mem, mgr_slot, 464u);
  if (!mgr) return;
  const uint32_t view_head = ReadGuestPtr(mem, mgr + 416u, 20u);
  if (!view_head) return;
  out.frame_flags |= SHIFT_FRAME_FLAG_AUTH_ANIM_PGEO | SHIFT_FRAME_FLAG_AUTH_CROWDS;

  const uint64_t now_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                       std::chrono::steady_clock::now().time_since_epoch())
                                       .count());
  const uint8_t show_extra_byte = (ReadU8(mem, 0x835A2256u) != 0u) ? 1u : 0u;
  const bool refresh_crowds = ShouldRefreshCrowdProbe(
      cache.crowd_valid, now_ns, cache.last_crowd_ns, focus_x, focus_z, cache.last_crowd_x,
      cache.last_crowd_z, out.track_id, cache.last_crowd_track, out.game_mode,
      cache.last_crowd_mode, show_extra_byte, cache.last_show_extra_crowds, out.is_showroom);
  const bool refresh_anims = ShouldRefreshAnimSceneProbe(
      cache.anim_valid, now_ns, cache.last_anim_ns, focus_x, focus_z, cache.last_anim_x,
      cache.last_anim_z, out.track_id, cache.last_anim_track, out.game_mode, cache.last_anim_mode,
      skip_airborne_scene, cache.last_skip_airborne, out.is_showroom, out.is_cutscene);

  // Fast path: on intermediate 144 Hz frames where both 33 Hz crowds and 71 Hz
  // animated scenes are still fresh, copy cached snapshots without re-walking up
  // to 4,096 world tile slots + 4,300 spectators, keeping crowd_layout_hash steady.
  if (!refresh_crowds && !refresh_anims) {
    const uint32_t nc = uint32_t(std::min<size_t>(cache.cached_crowds.size(),
                                                  SceneSnapshot::kMaxCrowdSpectators));
    if (nc > 0u) {
      std::memcpy(out.crowd_spectators, cache.cached_crowds.data(),
                  nc * sizeof(ShiftCrowdSpectatorState));
    }
    out.crowd_spectator_count = nc;
    out.crowd_layout_hash = cache.cached_crowd_hash;

    const uint32_t base_anim = out.animated_object_count;
    const uint32_t room =
        (base_anim < SceneSnapshot::kMaxAnimatedObjects)
            ? (SceneSnapshot::kMaxAnimatedObjects - base_anim)
            : 0u;
    const uint32_t na = uint32_t(std::min<size_t>(cache.cached_anims.size(), room));
    const uint32_t bone_base = out.anim_bone_count;
    const uint32_t bone_room =
        (bone_base < SceneSnapshot::kMaxAnimBones) ? (SceneSnapshot::kMaxAnimBones - bone_base) : 0u;
    const uint32_t nb = uint32_t(std::min<size_t>(cache.cached_anim_bones.size(), bone_room));
    if (nb > 0u) {
      std::memcpy(out.anim_bones + bone_base, cache.cached_anim_bones.data(),
                  nb * sizeof(ShiftAnimBone32));
      out.anim_bone_count = bone_base + nb;
    }
    if (na > 0u) {
      uint32_t emitted_cached = 0u;
      for (uint32_t i = 0u; i < na; ++i) {
        ShiftAnimatedObjectState ao = cache.cached_anims[i];
        if ((ao.flags & SHIFT_ANIM_OBJ_FLAG_SKINNED) != 0u && ao.bone_count > 0u) {
          if (uint64_t(ao.bone_offset) + uint64_t(ao.bone_count) <= uint64_t(nb)) {
            ao.bone_offset = uint32_t(bone_base + ao.bone_offset);
          } else {
            static uint32_t s_replay_bone_overflow_warns = 0u;
            if (s_replay_bone_overflow_warns < 8u) {
              ++s_replay_bone_overflow_warns;
              REXLOG_WARN("ForzaTech cached skinned pgeo '{}' skipped on bone overflow (off={} cnt={} avail={})",
                          ao.pgeo_name, ao.bone_offset, ao.bone_count, nb);
            }
            continue;  // Never silently downgrade a skinned pgeo into a static T-pose.
          }
        }
        out.animated_objects[base_anim + emitted_cached++] = ao;
      }
      out.animated_object_count = base_anim + emitted_cached;
    }
    return;
  }

  const uint32_t anim_base_before = out.animated_object_count;
  const uint32_t bone_base_before = out.anim_bone_count;
  constexpr double kMaxDist2 = 1100.0 * 1100.0;
  constexpr double kCrowdMaxDist = 420.0;
  constexpr double kCrowdMaxDist2 = kCrowdMaxDist * kCrowdMaxDist;
  const bool show_extra_crowds = (show_extra_byte != 0u);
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

  std::array<uint32_t, 2048> seen_scenes{};
  auto mark_seen = [&](uint32_t ptr) -> bool {
    if (!ptr || ptr == skip_airborne_scene) return false;
    size_t idx = (size_t(ptr) ^ (size_t(ptr) >> 11) ^ (size_t(ptr) >> 20)) & (seen_scenes.size() - 1u);
    for (size_t probe = 0u; probe < 16u; ++probe) {
      uint32_t& slot = seen_scenes[(idx + probe) & (seen_scenes.size() - 1u)];
      if (slot == ptr) return false;
      if (slot == 0u) {
        slot = ptr;
        return true;
      }
    }
    return false;
  };

  auto emit_kind3_crowd = [&](uint32_t crowd_pgeo, uint32_t hdr) {
    if (!mark_seen(crowd_pgeo) || out.crowd_spectator_count >= SceneSnapshot::kMaxCrowdSpectators) return;
    // Exact TU4 visibility predicates: sub_8246EBF0 (state==1 && active!=0),
    // sub_82476A90 (ref_count>0 || visible!=0), sub_82ECAB38 (pgeo+52 != 0),
    // sub_8246F4B8 / sub_8246BE48 / sub_82EBA558 (hidden +55 == 0, force_hidden +56 == 0,
    // and switchable route-tagged hdr+88 != 0 must have completed sub_82E41818 with +112 != 0).
    if (ReadBeU32(mem, crowd_pgeo + 48u) != 1u || ReadU8(mem, crowd_pgeo + 64u) == 0u) return;
    if (ReadBeU32(mem, crowd_pgeo + 108u) == 0u && ReadU8(mem, crowd_pgeo + 53u) == 0u) return;
    if (ReadU8(mem, crowd_pgeo + 52u) == 0u) return;
    if (ReadU8(mem, crowd_pgeo + 55u) != 0u || ReadU8(mem, crowd_pgeo + 56u) != 0u) return;
    if (hdr != 0u && ReadBeU32(mem, hdr + 88u) != 0u && ReadU8(mem, crowd_pgeo + 112u) == 0u) return;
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
      const uint8_t* rec_base =
          rec_ptr ? mem->TranslateVirtual<const uint8_t*>(rec_ptr) : nullptr;
      const uint8_t* rt_base =
          rt_arr ? mem->TranslateVirtual<const uint8_t*>(rt_arr) : nullptr;
      for (uint32_t j = 0u;
           rec_base && rt_base && j < count && out.crowd_spectator_count < SceneSnapshot::kMaxCrowdSpectators;
           ++j) {
        const uint8_t* rec = rec_base + size_t(j) * 12u;
        const uint8_t extra_flag = rec[8];
        if (extra_flag != 0u && !show_extra_crowds) continue;
        const float px = bmin_x + float(ReadHostBeU16(rec + 0u)) * sx;
        const float py = bmin_y + float(ReadHostBeU16(rec + 2u)) * sy;
        const float pz = bmin_z + float(ReadHostBeU16(rec + 4u)) * sz;
        const double dx = double(px) - focus_x;
        const double dz = double(pz) - focus_z;
        if (dx * dx + dz * dz > kCrowdMaxDist2) continue;

        ShiftCrowdSpectatorState& dst = out.crowd_spectators[out.crowd_spectator_count++];
        dst = {};
        dst.pos[0] = px;
        dst.pos[1] = py;
        dst.pos[2] = pz;
        dst.yaw_rad = float(rec[6]) * (6.28318530717958647692f / 255.0f);
        dst.crowd_class = rec[7];
        dst.lm_rgb[0] = rec[9];
        dst.lm_rgb[1] = rec[10];
        dst.lm_rgb[2] = rec[11];
        dst.scale = 1.0f;
        const uint8_t* rt_ent = rt_base + size_t(j) * 12u;
        const float sc = half_to_float(ReadHostBeU16(rt_ent + 0u));
        if (std::isfinite(sc) && sc > 0.5f && sc < 1.6f) {
          dst.scale = sc;
          dst.flags |= SHIFT_CROWD_FLAG_HAS_SCALE;
        }
        dst.model_seed = rt_ent[4];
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
    if (ReadBeU32(mem, scene + 48u) != 1u || ReadU8(mem, scene + 64u) == 0u) return;
    if (ReadU8(mem, scene + 55u) != 0u || ReadU8(mem, scene + 56u) != 0u) return;
    const uint32_t inst_tbl = ReadGuestPtr(mem, scene + 132u, 24u);
    if (!inst_tbl) return;
    const uint32_t dep_arr = ReadGuestPtr(mem, scene + 28u, 4u);
    const uint32_t n_prim = std::min(ReadBeU32(mem, inst_tbl + 0u), 256u);
    const uint32_t prim_desc = (n_prim > 0u) ? ReadGuestPtr(mem, inst_tbl + 16u, n_prim * 128u) : 0u;
    const uint32_t rt_arr = (n_prim > 0u) ? ReadGuestPtr(mem, scene + 136u, n_prim * 80u) : 0u;
    for (uint32_t i = 0u; prim_desc && rt_arr && i < n_prim; ++i) {
      if (out.animated_object_count >= SceneSnapshot::kMaxAnimatedObjects) return;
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
        if (dep_pgeo) {
          (void)mark_seen(dep_pgeo);
          ReadPgeoStemFromRuntimeObj(mem, dep_pgeo, stem, sizeof(stem));
        }
      }
      if (stem[0] == '\0') ReadPgeoStemFromRuntimeObj(mem, scene, stem, sizeof(stem));
      if (stem[0] == '\0') continue;
      EmitRuntimeAnimSceneMeshes(mem, rt_obj, m_scene, stem, 0u, 0.0f, false, out,
                                 &cache.bone_fallbacks);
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
        if (dep_pgeo) {
          (void)mark_seen(dep_pgeo);
          ReadPgeoStemFromRuntimeObj(mem, dep_pgeo, stem, sizeof(stem));
        }
      }
      if (stem[0] == '\0') continue;
      EmitRuntimeAnimSceneMeshes(mem, rt_obj, m_scene, stem, 0u, 0.0f, false, out,
                                 &cache.bone_fallbacks);
    }
  };

  auto emit_kind4_object = [&](uint32_t obj_pgeo, uint32_t ao_handle) {
    // Distinct dynamic handles (e.g. multiple cutscene actors or laser checkpoints sharing a .pgeo)
    // deduplicate by handle address rather than collapsing onto a single obj_pgeo.
    const uint32_t dedup_key = ao_handle ? (ao_handle ^ 0xA5A50001u) : obj_pgeo;
    if (!mark_seen(dedup_key) || out.animated_object_count >= SceneSnapshot::kMaxAnimatedObjects) {
      return;
    }
    if (ReadBeU32(mem, obj_pgeo + 48u) != 1u || ReadU8(mem, obj_pgeo + 64u) == 0u) return;
    if (ReadU8(mem, obj_pgeo + 55u) != 0u || ReadU8(mem, obj_pgeo + 56u) != 0u) return;
    char stem[96]{};
    ReadPgeoStemFromRuntimeObj(mem, obj_pgeo, stem, sizeof(stem));
    if (stem[0] == '\0') return;
    // TU4 sub_82ED9328 (loc_82ED965C): CProceduralAnimatedObject shared rt_obj lives at +144.
    const uint32_t rt_obj = ReadGuestPtr(mem, obj_pgeo + 144u, 112u);
    if (!rt_obj) return;
    // TU4 sub_82536DF0 / sub_82EE5568 / sub_82EE63A8: dynamic handles (vtable 0x8225712C, e.g.
    // ANIM_GPLY_Laser_Checkpoint) store 144-byte per-instance records at [ao_h+52..+56) with
    // a row-major 4x4 world matrix at +32..+95.
    if (ao_handle && GuestReadable(mem, ao_handle, 100u)) {
      const uint32_t inst_beg = ReadBeU32(mem, ao_handle + 52u);
      const uint32_t inst_end = ReadBeU32(mem, ao_handle + 56u);
      if (inst_beg >= 0x10000u && inst_end > inst_beg && (inst_end - inst_beg) % 144u == 0u) {
        const uint32_t inst_cnt = (inst_end - inst_beg) / 144u;
        if (inst_cnt >= 1u && inst_cnt <= 64u && GuestReadable(mem, inst_beg, inst_end - inst_beg)) {
          for (uint32_t ii = 0u; ii < inst_cnt; ++ii) {
            if (out.animated_object_count >= SceneSnapshot::kMaxAnimatedObjects) break;
            float m_inst[16]{};
            ReadBeMat4(mem, inst_beg + ii * 144u + 32u, m_inst);
            if (!std::isfinite(m_inst[12]) || !std::isfinite(m_inst[14])) continue;
            const double dx = double(m_inst[12]) - focus_x;
            const double dz = double(m_inst[14]) - focus_z;
            if (dx * dx + dz * dz > kMaxDist2) continue;
            const uint32_t salt = ao_handle ^ ((ii + 1u) * 0x01000193u);
            EmitRuntimeAnimSceneMeshes(mem, rt_obj, m_inst, stem, 0u, 0.0f, false, out,
                                       &cache.bone_fallbacks, salt);
          }
          return;
        }
      }
    }
    float m_ident[16] = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
                         0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
    EmitRuntimeAnimSceneMeshes(mem, rt_obj, m_ident, stem, 0u, 0.0f, false, out,
                               &cache.bone_fallbacks, ao_handle);
  };

  uint32_t vnode = ReadGuestPtr(mem, view_head + 0u, 20u);
  for (uint32_t vguard = 0u; vnode && vnode != view_head && vguard < 8u; ++vguard) {
    const uint32_t scene_ctx = ReadGuestPtr(mem, vnode + 16u, 2940u);
    if (scene_ctx) {
      // Static world .pgeo tile vector (stride 20 B at scene_ctx + 2876..2880).
      const uint32_t beg = ReadGuestPtr(mem, scene_ctx + 2876u, 20u);
      const uint32_t end = ReadBeU32(mem, scene_ctx + 2880u);
      if (beg && end > beg && (end - beg) <= 4096u * 20u && GuestReadable(mem, beg, end - beg)) {
        const uint32_t count = (end - beg) / 20u;
        const uint8_t* ent_base = mem->TranslateVirtual<const uint8_t*>(beg);
        for (uint32_t i = 0u; i < count; ++i) {
          const uint8_t* ent = ent_base + size_t(i) * 20u;
          if (ent[10] == 0u) continue;
          const uint32_t pgeo = ReadHostBeU32(ent + 16u);
          if ((pgeo & 3u) != 0u || !pgeo || !GuestReadable(mem, pgeo, 156u)) continue;
          const uint32_t hdr = ReadGuestPtr(mem, pgeo + 4u, 96u);
          if (!hdr) continue;
          const uint32_t kind = ReadBeU32(mem, hdr + 48u);
          if (refresh_anims && kind == 5u) emit_kind5_scene(pgeo);
          else if (refresh_anims && kind == 4u) emit_kind4_object(pgeo, 0u);
          else if (refresh_crowds && kind == 3u) emit_kind3_crowd(pgeo, hdr);
        }
      }
      // Dynamic animated-object handle list (sentinel at scene_ctx + 2916).
      const uint32_t dhead = ReadGuestPtr(mem, scene_ctx + 2916u, 12u);
      uint32_t dnode = dhead ? ReadGuestPtr(mem, dhead + 0u, 12u) : 0u;
      for (uint32_t dguard = 0u; dnode && dnode != dhead && dguard < 512u; ++dguard) {
        const uint32_t ao_h = ReadGuestPtr(mem, dnode + 8u, 100u);
        const uint32_t ao_vt = ao_h ? ReadBeU32(mem, ao_h + 0u) : 0u;
        const uint32_t ao_kind = ao_h ? ReadBeU32(mem, ao_h + 84u) : 0u;
        const bool is_instanced_dyn_handle =
            pinyon_shift::fh1::kTitleUpdateV4 && (ao_vt == 0x8225712Cu);
        if (ao_h &&
            (ao_kind == 5u || ao_kind == 4u || ao_kind == 3u ||
             (ao_kind == 0u && is_instanced_dyn_handle)) &&
            ReadU8(mem, ao_h + 92u) == 0u) {
          const uint32_t hwrap = ReadGuestPtr(mem, ao_h + 88u, 12u);
          const uint32_t pgeo = hwrap ? ReadGuestPtr(mem, hwrap + 8u, 156u) : 0u;
          const uint32_t hdr = pgeo ? ReadGuestPtr(mem, pgeo + 4u, 96u) : 0u;
          const uint32_t kind = hdr ? ReadBeU32(mem, hdr + 48u) : 0u;
          if (refresh_anims && kind == 5u) emit_kind5_scene(pgeo);
          else if (refresh_anims && kind == 4u) emit_kind4_object(pgeo, ao_h);
          else if (refresh_crowds && kind == 3u) emit_kind3_crowd(pgeo, hdr);
        }
        dnode = ReadGuestPtr(mem, dnode + 0u, 12u);
      }
    }
    vnode = ReadGuestPtr(mem, vnode + 0u, 20u);
  }
  if (refresh_crowds) {
    out.crowd_layout_hash = crowd_hash ^ (uint64_t(out.crowd_spectator_count) << 32u);
    cache.crowd_valid = true;
    cache.last_crowd_ns = now_ns;
    cache.last_crowd_x = focus_x;
    cache.last_crowd_z = focus_z;
    cache.last_crowd_track = out.track_id;
    cache.last_crowd_mode = out.game_mode;
    cache.last_show_extra_crowds = show_extra_byte;
    cache.cached_crowd_hash = out.crowd_layout_hash;
    cache.cached_crowds.assign(out.crowd_spectators,
                               out.crowd_spectators + out.crowd_spectator_count);
  } else {
    const uint32_t nc = uint32_t(std::min<size_t>(cache.cached_crowds.size(),
                                                  SceneSnapshot::kMaxCrowdSpectators));
    if (nc > 0u) {
      std::memcpy(out.crowd_spectators, cache.cached_crowds.data(),
                  nc * sizeof(ShiftCrowdSpectatorState));
    }
    out.crowd_spectator_count = nc;
    out.crowd_layout_hash = cache.cached_crowd_hash;
  }
  if (refresh_anims) {
    cache.anim_valid = true;
    cache.last_anim_ns = now_ns;
    cache.last_anim_x = focus_x;
    cache.last_anim_z = focus_z;
    cache.last_anim_track = out.track_id;
    cache.last_anim_mode = out.game_mode;
    cache.last_skip_airborne = skip_airborne_scene;
    const uint32_t added =
        (out.animated_object_count >= anim_base_before)
            ? (out.animated_object_count - anim_base_before)
            : 0u;
    const uint32_t added_bones =
        (out.anim_bone_count >= bone_base_before)
            ? (out.anim_bone_count - bone_base_before)
            : 0u;
    cache.cached_anims.assign(out.animated_objects + anim_base_before,
                              out.animated_objects + anim_base_before + added);
    cache.cached_anim_bones.assign(out.anim_bones + bone_base_before,
                                   out.anim_bones + bone_base_before + added_bones);
    for (auto& ao : cache.cached_anims) {
      if ((ao.flags & SHIFT_ANIM_OBJ_FLAG_SKINNED) != 0u && ao.bone_count > 0u &&
          ao.bone_offset >= bone_base_before) {
        ao.bone_offset = uint32_t(ao.bone_offset - bone_base_before);
      }
    }
  } else {
    const uint32_t room =
        (anim_base_before < SceneSnapshot::kMaxAnimatedObjects)
            ? (SceneSnapshot::kMaxAnimatedObjects - anim_base_before)
            : 0u;
    const uint32_t na = uint32_t(std::min<size_t>(cache.cached_anims.size(), room));
    const uint32_t bone_base = out.anim_bone_count;
    const uint32_t bone_room =
        (bone_base < SceneSnapshot::kMaxAnimBones) ? (SceneSnapshot::kMaxAnimBones - bone_base) : 0u;
    const uint32_t nb = uint32_t(std::min<size_t>(cache.cached_anim_bones.size(), bone_room));
    if (nb > 0u) {
      std::memcpy(out.anim_bones + bone_base, cache.cached_anim_bones.data(),
                  nb * sizeof(ShiftAnimBone32));
      out.anim_bone_count = bone_base + nb;
    }
    if (na > 0u) {
      uint32_t emitted_cached = 0u;
      for (uint32_t i = 0u; i < na; ++i) {
        ShiftAnimatedObjectState ao = cache.cached_anims[i];
        if ((ao.flags & SHIFT_ANIM_OBJ_FLAG_SKINNED) != 0u && ao.bone_count > 0u) {
          if (uint64_t(ao.bone_offset) + uint64_t(ao.bone_count) <= uint64_t(nb)) {
            ao.bone_offset = uint32_t(bone_base + ao.bone_offset);
          } else {
            static uint32_t s_replay_bone_overflow_warns2 = 0u;
            if (s_replay_bone_overflow_warns2 < 8u) {
              ++s_replay_bone_overflow_warns2;
              REXLOG_WARN("ForzaTech cached skinned pgeo '{}' skipped on bone overflow (off={} cnt={} avail={})",
                          ao.pgeo_name, ao.bone_offset, ao.bone_count, nb);
            }
            continue;
          }
        }
        out.animated_objects[anim_base_before + emitted_cached++] = ao;
      }
      out.animated_object_count = anim_base_before + emitted_cached;
    }
  }
}

// TU4 CSkidMarks static global at 0x833D5D50:
//   +11192: vb_ptr (9000 verts x 28 B: pos[3], u, v, tc_z, D3DCOLOR argb)
//   +11212: ib_ptr (16000 uint16 indices, D3DPT_QUADLIST)
//   +75256: used_quad_count
//   +87484: ib_read (0..15996, step 4)
//   +87488: ib_write (0..15996, step 4)
struct SkidmarkRingCache {
  bool valid = false;
  uint32_t vb_ptr = 0u;
  uint32_t ib_ptr = 0u;
  uint32_t used_quads = 0u;
  uint32_t ib_read = 0u;
  uint32_t ib_write = 0u;
  uint32_t quad_count = 0u;
  uint64_t layout_hash = 0u;
  std::shared_ptr<const std::vector<ShiftSkidQuadState>> quads;
};

void ProbeWorldSkidmarks(rex::memory::Memory* mem, SkidmarkRingCache& cache, SceneSnapshot& out) {
  out.skid_quad_count = 0u;
  out.skid_layout_hash = 0u;
  out.skid_quads_ptr.reset();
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
    cache.valid = false;
    cache.quads.reset();
    return;
  }
  if (cache.valid && cache.vb_ptr == vb_ptr && cache.ib_ptr == ib_ptr &&
      cache.used_quads == used_quads && cache.ib_read == ib_read && cache.ib_write == ib_write) {
    out.skid_quad_count = cache.quad_count;
    out.skid_layout_hash = cache.layout_hash;
    out.skid_quads_ptr = cache.quads;
    return;
  }

  const uint8_t* vb_host = mem->TranslateVirtual<const uint8_t*>(vb_ptr);
  const uint8_t* ib_host = mem->TranslateVirtual<const uint8_t*>(ib_ptr);
  auto built = std::make_shared<std::vector<ShiftSkidQuadState>>();
  const uint32_t est_quads = (ib_read < ib_write)
                                 ? ((ib_write - ib_read) >> 2u)
                                 : (((kMaxIbIndices - ib_read) + ib_write) >> 2u);
  built->reserve(std::min(est_quads, SceneSnapshot::kMaxSkidQuads));
  uint64_t h = 14695981039346656037ull;
  auto mix_u32 = [&](uint32_t v) {
    h ^= uint64_t(v);
    h *= 1099511628211ull;
  };
  auto emit_range = [&](uint32_t start_idx, uint32_t end_idx) {
    for (uint32_t idx = start_idx;
         idx + 4u <= end_idx && built->size() < SceneSnapshot::kMaxSkidQuads; idx += 4u) {
      const uint8_t* ib_p = ib_host + size_t(idx) * 2u;
      const uint16_t vi[4] = {
          ReadHostBeU16(ib_p + 0u),
          ReadHostBeU16(ib_p + 2u),
          ReadHostBeU16(ib_p + 4u),
          ReadHostBeU16(ib_p + 6u),
      };
      if (vi[0] >= kMaxVbVerts || vi[1] >= kMaxVbVerts || vi[2] >= kMaxVbVerts || vi[3] >= kMaxVbVerts) continue;
      ShiftSkidQuadState q{};
      uint32_t px0_bits = 0u, pz0_bits = 0u;
      bool ok = true;
      for (int k = 0; k < 4; ++k) {
        const uint8_t* vp = vb_host + size_t(vi[k]) * kVbStride;
        const uint32_t bx = ReadHostBeU32(vp + 0u);
        const uint32_t by = ReadHostBeU32(vp + 4u);
        const uint32_t bz = ReadHostBeU32(vp + 8u);
        const uint32_t bu = ReadHostBeU32(vp + 12u);
        const uint32_t bv = ReadHostBeU32(vp + 16u);
        if (((bx & 0x7F800000u) == 0x7F800000u) || ((by & 0x7F800000u) == 0x7F800000u) ||
            ((bz & 0x7F800000u) == 0x7F800000u) || ((bu & 0x7F800000u) == 0x7F800000u) ||
            ((bv & 0x7F800000u) == 0x7F800000u)) {
          ok = false;
          break;
        }
        std::memcpy(&q.v[k].pos[0], &bx, 4u);
        std::memcpy(&q.v[k].pos[1], &by, 4u);
        std::memcpy(&q.v[k].pos[2], &bz, 4u);
        std::memcpy(&q.v[k].u, &bu, 4u);
        std::memcpy(&q.v[k].v, &bv, 4u);
        q.v[k].argb = ReadHostBeU32(vp + 24u);
        if (k == 0) px0_bits = bx, pz0_bits = bz;
      }
      if (!ok) continue;
      mix_u32(uint32_t(vi[0]) | (uint32_t(vi[2]) << 16u));
      mix_u32(q.v[0].argb ^ q.v[2].argb);
      mix_u32(px0_bits ^ pz0_bits);
      built->push_back(q);
    }
  };
  if (ib_read < ib_write) {
    emit_range(ib_read, ib_write);
  } else {
    emit_range(ib_read, kMaxIbIndices);
    if (ib_write > 0u) emit_range(0u, ib_write);
  }
  const uint32_t qcount = uint32_t(built->size());
  out.skid_quad_count = qcount;
  out.skid_layout_hash = h ^ (uint64_t(qcount) << 32u) ^ (uint64_t(ib_read) << 16u) ^ uint64_t(ib_write);
  out.skid_quads_ptr = built;
  cache.valid = true;
  cache.vb_ptr = vb_ptr;
  cache.ib_ptr = ib_ptr;
  cache.used_quads = used_quads;
  cache.ib_read = ib_read;
  cache.ib_write = ib_write;
  cache.quad_count = qcount;
  cache.layout_hash = out.skid_layout_hash;
  cache.quads = std::move(built);
}

// TU4 CParticleManagerComponent -> embedded CParticleSystemManagerNew (+16) ->
std::atomic<uint32_t> g_observed_particle_mgr{0u};
std::mutex g_observed_auth_lighting_mutex;
ShiftAuthLightingState g_observed_auth_lighting{};
uint32_t g_observed_auth_lighting_dctx = 0u;
uint64_t g_observed_auth_lighting_seq = 0u;
float g_observed_auth_lighting_tod_sec = -1.0f;
uint32_t g_observed_auth_lighting_track_id = 0u;
CoherentPoseRing<CoherentSimPoseSnapshot> g_coherent_pose_ring{};
std::atomic<uint64_t> g_coherent_sim_step_seq{0u};
std::atomic<uint64_t> g_observed_world_pass9_count{0u};
std::atomic<uint64_t> g_livery_bake_generation{0u};
std::atomic<bool> g_host_ui_suppress_guest_ui4{false};
std::atomic<bool> g_host_ui_live_preview{false};

// Reads TU4 live main-view lighting/fog/emissive constants snapshotted by value
// inside sub_82469B18 (pass_id == 9 && sub_pass == 0, right after sub_82443D50).
void ProbeGuestAuthLighting(rex::memory::Memory* mem, bool is_showroom, SceneSnapshot& out) {
  out.auth_lighting = {};
  if (!mem || !pinyon_shift::fh1::kTitleUpdateV4) return;
  ShiftAuthLightingState s{};
  uint32_t dctx = 0u;
  uint64_t seq = 0u;
  float obs_tod = -1.0f;
  uint32_t obs_track_id = 0u;
  {
    std::lock_guard<std::mutex> lock(g_observed_auth_lighting_mutex);
    s = g_observed_auth_lighting;
    dctx = g_observed_auth_lighting_dctx;
    seq = g_observed_auth_lighting_seq;
    obs_tod = g_observed_auth_lighting_tod_sec;
    obs_track_id = g_observed_auth_lighting_track_id;
  }
  if (!s.valid || seq == 0u) return;
  // Reject stale CDrawContext captured from a previous track or a different ToD across
  // race/menu/fast-travel loads before sub_82469B18(pass_id=9) runs on the new scene.
  if (is_showroom) {
    if (obs_track_id == 0u || obs_track_id != out.track_id) return;
  } else {
    if (obs_track_id != 0u && out.track_id != 0u && obs_track_id != out.track_id) return;
    if (obs_tod >= 0.0f && std::isfinite(out.time_of_day_sec)) {
      const float raw_diff = std::fabs(obs_tod - out.time_of_day_sec);
      const float circ_diff = std::min(raw_diff, 86400.0f - raw_diff);
      const float tol_sec = AuthLightingTodToleranceSec(
          out.tod_transition_active != 0u, out.tod_rate_sec_per_s);
      if (circ_diff > tol_sec) return;
    }
  }
  out.auth_lighting = s;
  out.frame_flags |= SHIFT_FRAME_FLAG_AUTH_LIGHTING;
  static int32_t s_logged_tod_bucket = -1;
  static uint32_t s_logged_dctx = 0u;
  const int32_t tod_bucket = int32_t(std::floor(out.time_of_day_sec / 1800.0f));
  if (s_logged_dctx != dctx || s_logged_tod_bucket != tod_bucket) {
    s_logged_dctx = dctx;
    s_logged_tod_bucket = tod_bucket;
    REXLOG_INFO(
        "forzatech_bridge: ProbeGuestAuthLighting dctx=0x{:08X} tod={:.0f}s "
        "sunDir=({:.3f},{:.3f},{:.3f}) sunCol=({:.3f},{:.3f},{:.3f}) "
        "sky=({:.3f},{:.3f},{:.3f}) gnd=({:.3f},{:.3f},{:.3f}) amb=({:.3f},{:.3f},{:.3f}) "
        "fog=({:.1f},{:.5f}) sc=({:.0f},{:.0f}) c213=({:.2f},{:.2f})",
        dctx, out.time_of_day_sec, s.sun_dir[0], s.sun_dir[1], s.sun_dir[2],
        s.sun_color[0], s.sun_color[1], s.sun_color[2],
        s.sky_color[0], s.sky_color[1], s.sky_color[2],
        s.ground_color[0], s.ground_color[1], s.ground_color[2],
        s.amb_color[0], s.amb_color[1], s.amb_color[2],
        s.fog_consts[0], s.fog_consts[3], s.fog_color[3], s.fog_color2[3],
        s.emissive_switch[0], s.emissive_switch[1]);
  }
}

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
    // Do not skip em+104 == 0 (post-cull visible count) when rb_count > 0 so frame-0 bursts
    // spawned after CParticleSystemManagerNew::Update (e.g. 0.10s Backfire0..21) are preserved.
    if (!ReadGuestPtr(mem, em + 36u, 4u)) continue;
    const uint32_t data_ptr = ReadBeU32(mem, em + 40u);
    const uint32_t rb_head = ReadBeU32(mem, em + 48u);
    const uint32_t rb_cap = ReadBeU32(mem, em + 52u);
    const uint32_t rb_count = ReadBeU32(mem, em + 56u);
    if (!data_ptr || rb_cap == 0u || rb_cap > 4096u || rb_count == 0u) continue;
    if (!GuestReadable(mem, data_ptr, rb_cap * 64u)) continue;

    char eff_name[48]{};
    ReadGuestMsvcString(mem, node + 12u, eff_name, sizeof(eff_name));
    if (eff_name[0] == '\0') continue;
    // Playground registers 22 numbered backfire clones ("Backfire0".."Backfire21").
    // Normalize trailing digits after "Backfire" (case-insensitive) to "Backfire".
    {
      auto tolower_ascii = [](char c) -> char {
        return (c >= 'A' && c <= 'Z') ? char(c + ('a' - 'A')) : c;
      };
      constexpr char kPrefix[] = "backfire";
      bool is_backfire = true;
      for (size_t k = 0u; k < 8u; ++k) {
        if (tolower_ascii(eff_name[k]) != kPrefix[k]) {
          is_backfire = false;
          break;
        }
      }
      if (is_backfire && eff_name[8] >= '0' && eff_name[8] <= '9') {
        bool all_digits = true;
        for (size_t k = 9u; eff_name[k] != '\0'; ++k) {
          if (eff_name[k] < '0' || eff_name[k] > '9') {
            all_digits = false;
            break;
          }
        }
        if (all_digits) {
          eff_name[8] = '\0';
        }
      }
    }

    const uint32_t first_p = out.particle_count;
    const uint32_t n_check = std::min(rb_count, rb_cap);
    const uint8_t* p_base = mem->TranslateVirtual<const uint8_t*>(data_ptr);
    for (uint32_t i = 0u; i < n_check && out.particle_count < SceneSnapshot::kMaxParticles; ++i) {
      const uint32_t slot = (rb_head + i) % rb_cap;
      const uint8_t* p = p_base + size_t(slot) * 64u;
      if ((p[60] & 3u) != 3u) continue;
      ShiftParticleState ps{};
      ps.pos[0] = ReadHostBeF32(p + 0u);
      ps.pos[1] = ReadHostBeF32(p + 4u);
      ps.pos[2] = ReadHostBeF32(p + 8u);
      ps.vel[0] = half_to_float(ReadHostBeU16(p + 16u));
      ps.vel[1] = half_to_float(ReadHostBeU16(p + 18u));
      ps.vel[2] = half_to_float(ReadHostBeU16(p + 20u));
      // Keep raw retail half-extents (shift-engine applies 2.0x once for [-1,+1] quads).
      ps.size_x = half_to_float(ReadHostBeU16(p + 32u));
      ps.size_y = half_to_float(ReadHostBeU16(p + 34u));
      // p+36 is normalized age_u in [0.0, 1.0), not seconds.
      const float age_u = half_to_float(ReadHostBeU16(p + 36u));
      ps.rand_seed = half_to_float(ReadHostBeU16(p + 38u));
      ps.lifetime_sec = half_to_float(ReadHostBeU16(p + 40u));
      ps.rotation_rad = half_to_float(ReadHostBeU16(p + 54u));
      if (!std::isfinite(ps.pos[0]) || !std::isfinite(ps.pos[1]) || !std::isfinite(ps.pos[2]) ||
          !std::isfinite(age_u) || age_u < 0.0f || age_u >= 1.0f ||
          !std::isfinite(ps.lifetime_sec) || ps.lifetime_sec <= 1e-4f) {
        continue;
      }
      ps.age_sec = age_u * ps.lifetime_sec;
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
      float em_mat[16]{};
      ReadBeMat4(mem, em + 544u, em_mat);
      bool mat_finite = true;
      bool mat_is_identity = true;
      bool mat_nonzero = false;
      for (uint32_t k = 0u; k < 16u; ++k) {
        if (!std::isfinite(em_mat[k])) {
          mat_finite = false;
          break;
        }
        const float expected = (k % 5u == 0u) ? 1.0f : 0.0f;
        if (std::fabs(em_mat[k] - expected) > 1e-4f) {
          mat_is_identity = false;
        }
        if (std::fabs(em_mat[k]) > 1e-6f) {
          mat_nonzero = true;
        }
      }
      // Playground cull/render test em+544 != Identity (Backfire0..21 set em+544 without em+536).
      if (mat_finite && mat_nonzero && (ReadU8(mem, em + 536u) != 0u || !mat_is_identity)) {
        es.flags |= SHIFT_PARTICLE_EMITTER_LOCAL_SPACE;
        std::memcpy(es.world_mat, em_mat, sizeof(es.world_mat));
      }
      mix(uint64_t(emitted) | (uint64_t(first_p) << 16u));
    }
  }
  out.particle_layout_hash =
      h ^ (uint64_t(out.particle_count) << 32u) ^ (uint64_t(out.particle_emitter_count) << 16u);
  {
    static uint32_t s_peak_particles = 0u;
    if (out.particle_count > 0u &&
        (s_peak_particles == 0u || out.particle_count >= s_peak_particles * 2u)) {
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
  float mip_bias = float(REXCVAR_GET(pinyon_shift_native_mip_bias));
  const uint32_t live_rw = g_native_live_render_w.load(std::memory_order_relaxed);
  const uint32_t live_ow = g_native_live_output_w.load(std::memory_order_relaxed);
  if (IsTemporalUpscalerActive() && live_rw > 0u && live_ow > live_rw) {
    // Spec-exact negative texture mip LOD bias for DLSS / FSR / XeSS:
    // log2(render_width / output_width), clamped to [-2.0, 0.0].
    mip_bias += std::clamp(std::log2(float(live_rw) / float(live_ow)), -2.0f, 0.0f);
  }
  d.mip_bias = std::clamp(mip_bias, -2.0f, 0.5f);
  d.texture_cap = uint8_t(REXCVAR_GET(pinyon_shift_native_texture_cap));
  d.ssao = uint8_t(REXCVAR_GET(pinyon_shift_native_ssao));
  d.contact_shadows = REXCVAR_GET(pinyon_shift_native_contact_shadows) ? 1u : 0u;
  d.ssr = uint8_t(REXCVAR_GET(pinyon_shift_native_ssr));
  d.volumetric_fog = uint8_t(REXCVAR_GET(pinyon_shift_native_volumetric_fog));
  d.shadow_pcss = REXCVAR_GET(pinyon_shift_native_shadow_pcss) ? 1u : 0u;
  d.shadow_distance = uint8_t(REXCVAR_GET(pinyon_shift_native_shadow_distance));
  d.velocity_blur = uint8_t(REXCVAR_GET(pinyon_shift_native_velocity_blur));
  d.vrs = REXCVAR_GET(pinyon_shift_native_vrs) ? 1u : 0u;
  d.tonemapper = ResolveNativeTonemapperForPreset(
      q, uint8_t(REXCVAR_GET(pinyon_shift_native_tonemapper)));
  d.car_detail = REXCVAR_GET(pinyon_shift_native_car_detail) ? 1u : 0u;
  d.hex_tiling = REXCVAR_GET(pinyon_shift_native_hex_tiling) ? 1u : 0u;
  d.model_lod = uint8_t(REXCVAR_GET(pinyon_shift_native_model_lod));
  d.draw_distance = uint8_t(REXCVAR_GET(pinyon_shift_native_draw_distance));
  d.max_lod = ResolveNativeMaxLodForPreset(q, REXCVAR_GET(pinyon_shift_native_max_lod));
  d.rt_mode = uint8_t(REXCVAR_GET(pinyon_shift_native_renderer_rt));
  d.rt_bounces = uint8_t(REXCVAR_GET(pinyon_shift_native_rt_bounces));
  d.rt_spp = uint8_t(REXCVAR_GET(pinyon_shift_native_rt_spp));
  d.rt_denoise = REXCVAR_GET(pinyon_shift_native_rt_denoise) ? 1u : 0u;
  if (q == SHIFT_RENDER_QUALITY_RETAIL) {
    // Strict Retail Pure isolation: never pass Next-Gen tiers, weather overrides,
    // tonemapper/max_lod overrides, or XB1 assets to the backend.
    d.tonemapper = 0u;
    d.max_lod = 0u;
    d.weather_quality = 0u;
    d.weather_preset = 0u;
    d.atmosphere_quality = 0u;
    d.cloud_shadows = 0u;
    d.pbr_ibl_quality = 0u;
    d.foliage_quality = 0u;
    d.hdr_aa_mode = 0u;
    d.bloom_grading_mode = 0u;
    d.headlight_shadows = 0u;
    d.water_quality = 0u;
    SetShiftXb1AssetMask(d, 0u);
    SetShiftTerrainCliffsQuality(d, 0u);
    d.wetness_override = -1.0f;
  } else {
    d.weather_quality = uint8_t(REXCVAR_GET(pinyon_shift_native_weather));
    d.weather_preset = uint8_t(REXCVAR_GET(pinyon_shift_native_weather_preset));
    d.atmosphere_quality = uint8_t(REXCVAR_GET(pinyon_shift_native_atmosphere));
    d.cloud_shadows = uint8_t(REXCVAR_GET(pinyon_shift_native_cloud_shadows));
    d.pbr_ibl_quality = uint8_t(REXCVAR_GET(pinyon_shift_native_pbr_ibl));
    d.foliage_quality = uint8_t(REXCVAR_GET(pinyon_shift_native_foliage));
    d.hdr_aa_mode = uint8_t(REXCVAR_GET(pinyon_shift_native_hdr_aa));
    d.bloom_grading_mode = uint8_t(REXCVAR_GET(pinyon_shift_native_bloom_grading));
    d.headlight_shadows = uint8_t(REXCVAR_GET(pinyon_shift_native_headlight_shadows));
    d.water_quality = uint8_t(REXCVAR_GET(pinyon_shift_native_water));
    SetShiftTerrainCliffsQuality(d, uint8_t(REXCVAR_GET(pinyon_shift_native_hd_cliffs)));
    if (q == SHIFT_RENDER_QUALITY_CUSTOM || q == SHIFT_RENDER_QUALITY_NEXTGEN ||
        q == kShiftQualityRetailNextGen) {
      uint8_t xb1_mask = kShiftXb1AssetsCustomMask;
      if (REXCVAR_GET(pinyon_shift_native_xb1_sky_luts)) xb1_mask |= kShiftXb1AssetSkyLuts;
      if (REXCVAR_GET(pinyon_shift_native_xb1_car_pbr_vfx)) xb1_mask |= kShiftXb1AssetCarPbrVfx;
      if (REXCVAR_GET(pinyon_shift_native_xb1_world_textures)) xb1_mask |= kShiftXb1AssetWorldTex;
      if (REXCVAR_GET(pinyon_shift_native_xb1_car_models)) xb1_mask |= kShiftXb1AssetCarModels;
      if (REXCVAR_GET(pinyon_shift_native_xb1_audio)) xb1_mask |= kShiftXb1AssetAudio;
      SetShiftXb1AssetMask(d, xb1_mask);
    } else {
      SetShiftXb1AssetMask(d, 0u);
    }
    d.wetness_override = float(REXCVAR_GET(pinyon_shift_native_wetness_override));
  }
  if (IsParityStrictRetailEnabled()) {
    ApplyStrictRetailGraphics(d);
  }
  return d;
}

class BridgeState {
 public:
  ~BridgeState() { StopAudioThread(); }
  static constexpr uint32_t kRingSize = 8;
  static constexpr uint32_t kTargetSlots = 3;

  void Install(rex::system::IGraphicsSystem* gs, const MountConfig& mount) {
    const std::string xb1_root = REXCVAR_GET(pinyon_shift_xb1_assets_root);
    if (!xb1_root.empty()) {
#if defined(_WIN32)
      _putenv_s("SHIFT_XB1_ASSETS_ROOT", xb1_root.c_str());
#else
      setenv("SHIFT_XB1_ASSETS_ROOT", xb1_root.c_str(), 1);
#endif
    }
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
    g_phase1_ready.store(false, std::memory_order_release);
    g_bypass_active.store(false, std::memory_order_release);
    g_full_bypass_active.store(false, std::memory_order_release);
    g_pure_driving_active.store(false, std::memory_order_release);
    g_coherent_pose_ring.Reset();
    g_coherent_sim_step_seq.store(0u, std::memory_order_release);
    g_observed_world_pass9_count.store(0u, std::memory_order_release);
    last_seen_pass9_count_ = 0u;
    last_pass9_seq_ = 0u;
    if (gs) {
      gs->SetNativeFullBypassActive(false);
      gs->SetNative3dBypassActive(false);
      gs->SetNativeSceneBridge(nullptr);
    }
    JoinInitThread();
    JoinPrimeThread();
    StopAudioThread();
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
    const bool parity_force = ShouldForceLockstepForParity(seq);
    const uint32_t compare_mode =
        (cap_active || parity_force) ? 3u : REXCVAR_GET(pinyon_shift_native_renderer_compare);
    const bool want_native =
        cap_active || parity_force || (REXCVAR_GET(pinyon_shift_native_renderer) == "native") ||
        compare_mode != 0u;
    const bool want_audio = REXCVAR_GET(pinyon_shift_native_audio);
    if (!want_native && !want_audio) {
      if (g_bypass_active.load(std::memory_order_acquire) && has_last_valid_snap_) {
        exit_hold_until_seq_.store(seq + 2u, std::memory_order_release);
        if (g_full_bypass_active.load(std::memory_order_acquire)) {
          stage4_exit_hold_seq_.store(seq + 1u, std::memory_order_release);
        }
      }
      SetBypassState(false, false);
      EnqueueAudioNotDriving();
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
    const auto vd_t0 = std::chrono::steady_clock::now();
    if (bfp_has_last_finish_.exchange(false, std::memory_order_acquire)) {
      const int64_t last_fin_ns = bfp_last_finish_ns_.load(std::memory_order_relaxed);
      const int64_t vd_t0_ns =
          std::chrono::duration_cast<std::chrono::nanoseconds>(vd_t0.time_since_epoch()).count();
      const double gap_ms = double(vd_t0_ns - last_fin_ns) * 1e-6;
      if (gap_ms >= 0.0 && gap_ms < 250.0) {
        bfp_gap_ns_.fetch_add(uint64_t(vd_t0_ns - last_fin_ns), std::memory_order_relaxed);
      }
    }
    const uint32_t slot = ring_write_.load(std::memory_order_relaxed) & (kRingSize - 1u);
    SceneSnapshot& snap = ring_[slot];
    snap.ResetHeader(seq);
    const auto ct0 = std::chrono::steady_clock::now();
    CaptureGuestScene(snap);
    const auto ct1 = std::chrono::steady_clock::now();
    const double cap_ms = std::chrono::duration<double, std::milli>(ct1 - ct0).count();
    last_capture_ms_.store(cap_ms, std::memory_order_relaxed);
    if (snap.valid_3d) {
      last_valid_ring_slot_ = slot;
      has_last_valid_snap_ = false;
      bfp_last_vd_start_ns_.store(
          std::chrono::duration_cast<std::chrono::nanoseconds>(vd_t0.time_since_epoch()).count(),
          std::memory_order_relaxed);
      bfp_last_cap_end_ns_.store(
          std::chrono::duration_cast<std::chrono::nanoseconds>(ct1.time_since_epoch()).count(),
          std::memory_order_relaxed);
      bfp_last_cap_ms_.store(cap_ms, std::memory_order_relaxed);
      bfp_active_seq_.store(seq, std::memory_order_release);
    } else if (last_valid_ring_slot_ != UINT32_MAX && !has_last_valid_snap_ &&
               last_valid_ring_slot_ != slot) {
      last_valid_snap_.CopyFrom(ring_[last_valid_ring_slot_]);
      has_last_valid_snap_ = true;
    }
    if (!want_native) {
      if (g_bypass_active.load(std::memory_order_acquire) && has_last_valid_snap_) {
        exit_hold_until_seq_.store(seq + 2u, std::memory_order_release);
        if (g_full_bypass_active.load(std::memory_order_acquire)) {
          stage4_exit_hold_seq_.store(seq + 1u, std::memory_order_release);
        }
      }
      SetBypassState(false, false);
      if (pinyon_shift::diagnostics::IsCpuProfilerEnabled()) {
        PublishCpuProfilerWorldFromSnap(snap);
      }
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
      const bool use_eye_focus =
          snap.is_cutscene && snap.car_count > 0u && std::isfinite(snap.eye_d[0]) &&
          std::isfinite(snap.eye_d[2]) &&
          std::hypot(snap.eye_d[0] - snap.cars[0].position[0],
                     snap.eye_d[2] - snap.cars[0].position[2]) > 15.0;
      const double fx =
          (use_eye_focus || snap.car_count == 0u) ? snap.eye_d[0] : snap.cars[0].position[0];
      const double fz =
          (use_eye_focus || snap.car_count == 0u) ? snap.eye_d[2] : snap.cars[0].position[2];
      const bool valid_xz = std::isfinite(fx) && std::isfinite(fz) && std::hypot(fx, fz) > 2.0;
      const bool teleported_far =
          !want_showroom && valid_xz && has_primed_focus_.load(std::memory_order_acquire) &&
          std::hypot(fx - last_primed_x_.load(std::memory_order_relaxed),
                     fz - last_primed_z_.load(std::memory_order_relaxed)) > 250.0;
      const bool ready_to_prime =
          want_showroom || snap.valid_3d ||
          (snap.car_count > 0u && (snap.cars[0].car_id > 0 || snap.cars[0].media_name[0] != '\0'));
      if (want_world && ready_to_prime &&
          (!scene_primed_.load(std::memory_order_acquire) || world_mismatch || teleported_far)) {
        // When a loading screen armed re-priming for a potential teleport, do not prime the old
        // pre-teleport coordinates until either the car moved >250 m, world changed, or 3D resumed.
        const bool waiting_for_teleport_move =
            loading_reprime_armed_.load(std::memory_order_acquire) && !snap.valid_3d &&
            !world_mismatch && !teleported_far && !want_showroom;
        if (!waiting_for_teleport_move) {
          if (loading_reprime_armed_.load(std::memory_order_acquire) && snap.valid_3d &&
              !world_mismatch && !teleported_far && has_primed_focus_.load(std::memory_order_acquire)) {
            loading_reprime_armed_.store(false, std::memory_order_release);
            scene_primed_.store(true, std::memory_order_release);
          } else {
            if (world_mismatch || teleported_far) {
              if (teleported_far && !prime_running_.load(std::memory_order_acquire)) {
                REXLOG_INFO(
                    "ForzaTech re-priming after teleport ({:.1f},{:.1f}) -> ({:.1f},{:.1f}) world={}",
                    last_primed_x_.load(std::memory_order_relaxed),
                    last_primed_z_.load(std::memory_order_relaxed), fx, fz, want_world);
              }
              if (world_mismatch || !snap.valid_3d || !has_primed_focus_.load(std::memory_order_acquire)) {
                scene_primed_.store(false, std::memory_order_release);
              }
            }
            loading_reprime_armed_.store(false, std::memory_order_release);
            if (want_showroom || valid_xz) {
              const int32_t cid = snap.car_count > 0u ? snap.cars[0].car_id : 0;
              const char* mname = snap.car_count > 0u ? snap.cars[0].media_name : nullptr;
              const uint64_t sid = snap.car_count > 0u ? snap.cars[0].stable_id : 0u;
              MaybeStartPrimeSpawn(want_world, fx, fz, cid, mname, sid);
            }
          }
        }
      } else if (snap.valid_3d && scene_primed_.load(std::memory_order_acquire) && valid_xz &&
                 !want_showroom) {
        last_primed_x_.store(fx, std::memory_order_relaxed);
        last_primed_z_.store(fz, std::memory_order_relaxed);
        has_primed_focus_.store(true, std::memory_order_release);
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
    // Under native UI4 ownership (compare=0), keep Zero-Xenos bypass active
    // unconditionally across loading screens, menus, and SELECT World Map so
    // Xenos PM4 never wakes up or flashes EDRAM during transitions.
    const bool ui4_zero_xenos = ShouldEnableUi4ZeroXenosBypass(
        REXCVAR_GET(pinyon_shift_native_renderer) == "native",
        g_renderer_ready.load(std::memory_order_acquire) ||
            g_phase1_ready.load(std::memory_order_acquire),
        ui4_bridge::Ui4PassiveBridge::Instance().IsNativeElideEnabled(),
        compare_mode, cap_active, parity_force);
    const bool want_native_present =
        snap.valid_3d && ready_for_native && (entry_stable_frames_ >= 1u);
    const bool can_bypass =
        ui4_zero_xenos ||
        ((compare_mode == 0u || compare_mode == 4u || compare_mode == 5u) && want_native_present);
    const bool was_bypass = g_bypass_active.load(std::memory_order_acquire);
    if (was_bypass && !can_bypass) {
      // Hold native presentation across the 1-frame CPU lead + Xenos double-buffered swap
      // (seq, seq+1, seq+2) while Xenos renders and resolves its first clean non-bypassed
      // World Map / menu frontbuffer, preventing stale-EDRAM pink/depth flashes.
      exit_hold_until_seq_.store(seq + 2u, std::memory_order_release);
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
    g_pure_driving_active.store(
        stage4_eligible && !g_narrow_view.load(std::memory_order_relaxed),
        std::memory_order_release);
    // Wait 15 stable pure-driving frames before activating Stage 4 so the first
    // freeroam frame finishes guest D3D/UI4 initialization; exit Stage 4 in 0 frames
    // with a 1-frame Native HUD hold while Xenos refreshes hud_trans_view.
    if (stage4_eligible) {
      if (stage4_stable_frames_ < 15u) ++stage4_stable_frames_;
    } else {
      stage4_stable_frames_ = 0u;
    }
    const bool want_full_bypass =
        ui4_zero_xenos || (stage4_eligible && (stage4_stable_frames_ >= 15u));
    const bool was_full_bypass = g_full_bypass_active.load(std::memory_order_acquire);
    if (was_full_bypass && !want_full_bypass) {
      stage4_exit_hold_seq_.store(seq, std::memory_order_release);
    }
    SetBypassState(can_bypass, want_full_bypass);
    OnVdSwapParity(seq, snap.valid_3d,
                   cap_active || (REXCVAR_GET(pinyon_shift_native_renderer_compare) == 3u));
    if (pinyon_shift::diagnostics::IsCpuProfilerEnabled()) {
      PublishCpuProfilerWorldFromSnap(snap);
    }
    pinyon_shift::diagnostics::RecordProfilerFrame(seq, float(cap_ms), can_bypass);
  }

 private:
  void PublishCpuProfilerWorldFromSnap(const SceneSnapshot& snap) {
    pinyon_shift::diagnostics::CpuProfilerWorldContext wctx{};
    wctx.capture_sub = last_capture_sub_;
    if (snap.car_count > 0u && std::isfinite(snap.cars[0].position[0]) &&
        std::isfinite(snap.cars[0].position[1]) && std::isfinite(snap.cars[0].position[2])) {
      wctx.world_pos[0] = snap.cars[0].position[0];
      wctx.world_pos[1] = snap.cars[0].position[1];
      wctx.world_pos[2] = snap.cars[0].position[2];
      wctx.has_world_pos = true;
    } else if (snap.valid_3d && std::isfinite(snap.eye_d[0]) && std::isfinite(snap.eye_d[1]) &&
               std::isfinite(snap.eye_d[2])) {
      wctx.world_pos[0] = snap.eye_d[0];
      wctx.world_pos[1] = snap.eye_d[1];
      wctx.world_pos[2] = snap.eye_d[2];
      wctx.has_world_pos = true;
    }
    wctx.loaded_cars = snap.car_count;
    wctx.prop_count = snap.crowd_spectator_count + snap.animated_object_count +
                      snap.smashable_body_count + snap.particle_count;
    {
      std::lock_guard<std::mutex> dlock(debug_stats_mutex_);
      if (has_debug_stats_) {
        wctx.world_chunks = last_debug_stats_.world_chunks;
        if (last_debug_stats_.loaded_cars > wctx.loaded_cars) {
          wctx.loaded_cars = last_debug_stats_.loaded_cars;
        }
        wctx.prop_count += last_debug_stats_.active_debris + last_debug_stats_.broken_props;
        wctx.draw_count = last_debug_stats_.draws_drawn;
        wctx.resident_draws = last_debug_stats_.resident_draws;
        wctx.upload_queue = last_debug_stats_.upload_queue;
        if (!wctx.has_world_pos && std::isfinite(last_debug_stats_.world_pos[0]) &&
            std::isfinite(last_debug_stats_.world_pos[2]) &&
            (last_debug_stats_.world_pos[0] != 0.0 || last_debug_stats_.world_pos[2] != 0.0)) {
          std::memcpy(wctx.world_pos, last_debug_stats_.world_pos, sizeof(wctx.world_pos));
          wctx.has_world_pos = true;
        }
      }
    }
    pinyon_shift::diagnostics::PublishCpuProfilerWorldContext(wctx);
  }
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
    ScopedReadablePageCache page_cache_scope(g_tl_page_cache, mem, mem->access_epoch(),
                                             mem->access_epochs());
    const auto cap_t0 = std::chrono::steady_clock::now();
    struct CaptureProbeTiming {
      uint64_t cars_us = 0;
      uint64_t smash_us = 0;
      uint64_t anim_us = 0;
      uint64_t skid_us = 0;
      uint64_t part_us = 0;
      uint64_t oids_us = 0;
      uint64_t hud_us = 0;
      uint64_t audio_us = 0;
      bool valid_frame = false;
    } pt{};
    struct CaptureProbeLogger {
      std::chrono::steady_clock::time_point t0;
      const CaptureProbeTiming& pt;
      uint64_t seq;
      pinyon_shift::diagnostics::CaptureGuestSubTimings* sub_out;
      ~CaptureProbeLogger() {
        if (sub_out && pinyon_shift::diagnostics::IsCpuProfilerEnabled()) {
          sub_out->cars_ms = float(pt.cars_us) * 0.001f;
          sub_out->anim_ms = float(pt.anim_us) * 0.001f;
          sub_out->part_ms = float(pt.part_us) * 0.001f;
          sub_out->skid_ms = float(pt.skid_us) * 0.001f;
          sub_out->smash_ms = float(pt.smash_us) * 0.001f;
          sub_out->oids_ms = float(pt.oids_us) * 0.001f;
          sub_out->hud_ms = float(pt.hud_us) * 0.001f;
          sub_out->audio_ms = float(pt.audio_us) * 0.001f;
        }
        const auto total_us = uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                                           std::chrono::steady_clock::now() - t0)
                                           .count());
        const auto cs = g_tl_page_cache.GetStats();
        static uint64_t s_frames = 0;
        static uint64_t s_warn_cd = 0;
        static uint64_t s_tot_us = 0, s_max_us = 0;
        static uint64_t s_cars = 0, s_smash = 0, s_anim = 0, s_skid = 0;
        static uint64_t s_part = 0, s_oids = 0, s_hud = 0, s_audio = 0;
        static uint64_t s_hits = 0, s_misses = 0, s_evicts = 0;
        if (s_warn_cd > 0) --s_warn_cd;
        if (pt.valid_frame) {
          ++s_frames;
          s_tot_us += total_us;
          if (total_us > s_max_us) s_max_us = total_us;
          s_cars += pt.cars_us;
          s_smash += pt.smash_us;
          s_anim += pt.anim_us;
          s_skid += pt.skid_us;
          s_part += pt.part_us;
          s_oids += pt.oids_us;
          s_hud += pt.hud_us;
          s_audio += pt.audio_us;
          s_hits += cs.hits;
          s_misses += cs.misses;
          s_evicts += cs.evictions;
          if (s_frames >= 600u) {
            const double inv = 1.0 / double(s_frames);
            REXLOG_INFO(
                "CaptureGuestScene (600f): mean={:.3f}ms max={:.3f}ms "
                "[cars={:.0f}us anim={:.0f}us part={:.0f}us skid={:.0f}us "
                "smash={:.0f}us oids={:.0f}us hud={:.0f}us audio={:.0f}us] "
                "page_cache=[hit={:.0f} miss={:.0f} evict={:.0f}]",
                double(s_tot_us) * inv * 0.001, double(s_max_us) * 0.001,
                double(s_cars) * inv, double(s_anim) * inv, double(s_part) * inv,
                double(s_skid) * inv, double(s_smash) * inv, double(s_oids) * inv,
                double(s_hud) * inv, double(s_audio) * inv,
                double(s_hits) * inv, double(s_misses) * inv, double(s_evicts) * inv);
            s_frames = 0;
            s_tot_us = s_max_us = 0;
            s_cars = s_smash = s_anim = s_skid = 0;
            s_part = s_oids = s_hud = s_audio = 0;
            s_hits = s_misses = s_evicts = 0;
          }
        }
        if (total_us >= 1500u && s_warn_cd == 0u) {
          s_warn_cd = 60u;
          REXLOG_WARN(
              "CaptureGuestScene slow f={}: total={:.3f}ms "
              "[cars={}us anim={}us part={}us skid={}us smash={}us oids={}us hud={}us audio={}us] "
              "page_cache=[hit={} miss={} evict={}]",
              seq, double(total_us) * 0.001,
              pt.cars_us, pt.anim_us, pt.part_us, pt.skid_us,
              pt.smash_us, pt.oids_us, pt.hud_us, pt.audio_us,
              cs.hits, cs.misses, cs.evictions);
        }
      }
    } probe_logger{cap_t0, pt, out.seq, &last_capture_sub_};
    const auto now = cap_t0;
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
      EnqueueAudioNotDriving();
      return;
    }
    // Observe guest CAudioDynamics snapshots (+21244 Gameplay, +21256 VO, +21264 Radio, +21268 SatNav)
    // and CMulliganComponent (+176/+177) so Rewind (Option 4B) and VO/PreEvent ducking (Option 5B)
    // respond on Frame 0 without any extra PPC mid-function hooks.
    uint32_t gameplay_snap = 0u;
    uint32_t vo_snap = 27u;
    uint32_t radio_snap = 36u;
    uint32_t satnav_snap = 38u;
    int32_t all_dyn_snaps[10]{-1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
    float auth_cat_gains[22]{};
    for (float& g : auth_cat_gains) g = 1.0f;
    bool have_dyn_snaps = false;
    bool have_auth_mix = false;
    constexpr uint32_t kDynSnapsOffset = pinyon_shift::fh1::kTitleUpdateV4 ? 24428u : 21236u;
    constexpr uint32_t kDynGroupCount = pinyon_shift::fh1::kTitleUpdateV4 ? 10u : 9u;
    constexpr uint32_t kDynGroupStride = pinyon_shift::fh1::kTitleUpdateV4 ? 88u : 84u;
    constexpr uint32_t kDynCatCount = pinyon_shift::fh1::kTitleUpdateV4 ? 22u : 21u;
    const uint32_t dyn_audio = ReadGuestPtr(mem, FH1_ADDR(0x83439490u) + 4u, kDynSnapsOffset + 44u);
    if (dyn_audio) {
      for (uint32_t g = 0u; g < kDynGroupCount; ++g) {
        all_dyn_snaps[g] = int32_t(ReadBeU32(mem, dyn_audio + kDynSnapsOffset + g * 4u));
      }
      have_dyn_snaps = true;
      gameplay_snap = uint32_t(all_dyn_snaps[2]);
      vo_snap = uint32_t(all_dyn_snaps[5]);
      radio_snap = uint32_t(all_dyn_snaps[7]);
      satnav_snap = uint32_t(all_dyn_snaps[8]);
      // Exact TU4 CAudioDynamics::Update (sub_82C73E80) 10x22 category gain product:
      // gain[cat] = clamp(product_{g=0..9} *(float*)(dyn_audio + 8 + g*88 + cat*4), 0, 1).
      bool finite_ok = true;
      for (uint32_t cat = 0u; cat < kDynCatCount; ++cat) {
        float prod = 1.0f;
        for (uint32_t g = 0u; g < kDynGroupCount; ++g) {
          const float cell = ReadBeF32(mem, dyn_audio + 8u + g * kDynGroupStride + cat * 4u);
          if (!std::isfinite(cell) || cell < -0.01f || cell > 4.0f) {
            finite_ok = false;
            break;
          }
          prod *= cell;
        }
        if (!finite_ok) break;
        auth_cat_gains[cat] = std::clamp(prod, 0.0f, 1.0f);
      }
      have_auth_mix = finite_ok;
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
    // While TU4 CThumbnailGenerator (0x833CFF60) has pending/active jobs, drop
    // native bypass so EnvMapFrequencyScale restores and UIThumBig/UIThumbnail
    // emit event 0x00010005 and run sub_82729468 cleanly (Phase 1B compare=5).
    {
      auto read_thumb_mem = [](void* user, uint32_t guest_addr, void* dst, size_t size) -> bool {
        auto* m = static_cast<rex::memory::Memory*>(user);
        if (!m || !dst || size == 0u || size > 65536u) return false;
        if (!GuestReadable(m, guest_addr, uint32_t(size))) return false;
        const uint8_t* p = m->TranslateVirtual<const uint8_t*>(guest_addr);
        if (!p) return false;
        std::memcpy(dst, p, size);
        return true;
      };
      uint32_t thumb_tid = 0u;
      if (IsGuestThumbnailGeneratorActive(read_thumb_mem, mem, kGuestThumbnailGeneratorPtrAddr,
                                          &thumb_tid)) {
        if (ui4_bridge::Ui4PassiveBridge::Instance().IsNativeElideEnabled()) {
          // Zero-Xenos path: advance CSceneManager+50 (TU4 sub_826F9BE8 0x00010005 effect)
          // once +48 and +49 are ready so sub_82729468 runs natively without Xenos envmap draws.
          const uint32_t gen = ReadGuestPtr(mem, kGuestThumbnailGeneratorPtrAddr, 128u);
          const uint32_t sc_mgr = gen ? ReadGuestPtr(mem, gen + kThumbGenSceneMgrOfs, 64u) : 0u;
          if (sc_mgr && ReadU8(mem, sc_mgr + 48u) != 0u && ReadU8(mem, sc_mgr + 49u) != 0u &&
              ReadU8(mem, sc_mgr + 50u) == 0u) {
            if (uint8_t* p50 = mem->TranslateVirtual<uint8_t*>(sc_mgr + 50u)) {
              *p50 = 1u;
            }
          }
        } else {
          out.valid_3d = false;
          had_live_driving_frame_ = false;
          EnqueueAudioNotDriving();
          return;
        }
      }
      if (ui4_bridge::Ui4PassiveBridge::Instance().IsNativeElideEnabled()) {
        auto write_guest_mem = [](void* user, uint32_t guest_addr, const void* src,
                                  size_t size) -> bool {
          auto* m = static_cast<rex::memory::Memory*>(user);
          if (!m || !src || size == 0u || size > 64u) return false;
          if (!GuestReadable(m, guest_addr, uint32_t(size))) return false;
          uint8_t* p = m->TranslateVirtual<uint8_t*>(guest_addr);
          if (!p) return false;
          std::memcpy(p, src, size);
          return true;
        };
        const uint32_t advanced = AdvancePresentationShowroomEnvMapReady(
            read_thumb_mem, write_guest_mem, mem, kGuestPresentationManagerPtrAddr);
        if (advanced > 0u) {
          REXLOG_INFO("[UI4_SHOWROOM_READY] advanced={} CSceneManager+50 under Zero-Xenos",
                      advanced);
        }
      }
    }
    // Check for an active TU4 interactive showroom (UIAutoshow/UIPaintshop/UIWorkshop)
    // observed from g_presentation_manager (0x833CAACC) in ObserveWorldDrawContext.
    // This takes priority over the hidden background Free Roam world (tid=317).
    {
      const uint64_t sr_now_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                              now.time_since_epoch())
                                              .count());
      PresentationShowroomSnapshot sr{};
      if (TryGetFreshPresentationShowroom(sr_now_ns, sr)) {
        const bool host_ui_open = rex::kernel::xam::xeXamIsUIActive();
        const bool live_preview = IsHostUiLivePreview();
        out.host_ui_open = host_ui_open;
        out.is_paused = host_ui_open && !live_preview;
        out.is_showroom = true;
        out.is_rewinding = false;
        out.pure_driving_stage4 = false;
        out.load_game_ready = true;
        out.camera_mode = 0u;
        out.track_id = sr.track_id;
        if (world) {
          const uint32_t session = ReadGuestPtr(mem, world + 124, 68);
          if (session) out.game_mode = ReadBeU32(mem, session + 56);
        }
        ProbeGuestAuthLighting(mem, /*is_showroom=*/true, out);
        const float native_aspect = g_native_active_aspect.load(std::memory_order_relaxed);
        const float aspect = (native_aspect > 0.25f)
                                 ? native_aspect
                                 : ((16.0f / 9.0f) * g_aspect_scale.load(std::memory_order_relaxed));
        const bool camera_valid = BuildVulkanShowroomCameraFromDrawContext(
            sr.dctx_view_t, sr.dctx_proj_t, sr.dctx_inv_view, aspect, out.view_proj_d, out.eye_d,
            out.fov_y, out.near_plane, out.proj00, out.proj11);
        out.car_count = 0u;
        if (sr.car_visible && (sr.car_id > 0u || sr.media_name[0] != '\0')) {
          ShiftCarState& cs = out.cars[0];
          cs = {};
          cs.stable_id = sr.car_addr;
          cs.car_id = int32_t(sr.car_id);
          std::memcpy(cs.media_name, sr.media_name, sizeof(cs.media_name));
          cs.is_player = 1u;
          cs.is_cockpit_view = 0u;
          cs.prefer_slod = 0u;
          cs.fade_alpha = sr.fade_alpha;
          const float rx[3] = {sr.car_world_row_major[0], sr.car_world_row_major[1],
                               sr.car_world_row_major[2]};
          const float ry[3] = {sr.car_world_row_major[4], sr.car_world_row_major[5],
                               sr.car_world_row_major[6]};
          const float rz[3] = {sr.car_world_row_major[8], sr.car_world_row_major[9],
                               sr.car_world_row_major[10]};
          BasisRowsToQuat(rx, ry, rz, cs.orientation_quat);
          cs.position[0] = double(sr.car_world_row_major[12]);
          cs.position[1] = double(sr.car_world_row_major[13]);
          cs.position[2] = double(sr.car_world_row_major[14]);
          cs.exact_chassis_transform = 1u;
          if (sr.has_primary_paint) {
            std::memcpy(cs.paint_rgb, sr.paint_rgb, sizeof(cs.paint_rgb));
            cs.has_paint_override = 1u;
          }
          if (sr.has_secondary_paint) {
            std::memcpy(cs.stripe_rgb, sr.stripe_rgb, sizeof(cs.stripe_rgb));
            cs.has_stripe_override = 2u;
          }
          cs.paint_finish = uint8_t(sr.paint_finish);
          cs.has_lamp_vectors = 1u;
          for (uint32_t w = 0u; w < 4u; ++w) {
            cs.wheels[w].right_side = (w == 1u || w == 3u) ? 1u : 0u;
            cs.wheels[w].radius = 0.33f;
            if (sr.has_wheels) {
              cs.wheels[w].local_centre[0] = sr.wheel_pos_local[w][0];
              cs.wheels[w].local_centre[1] = sr.wheel_pos_local[w][1];
              cs.wheels[w].local_centre[2] = sr.wheel_pos_local[w][2];
            }
          }
          cs.has_wheel_suspension = sr.has_wheels ? 1u : 0u;
          out.car_count = 1u;
          out.liveries[0] = {};
          if (sr.baked_livery.has_baked) {
            out.liveries[0].stable_id = sr.car_addr;
            out.liveries[0].generation = GetGuestLiveryBakeGeneration();
            out.liveries[0].has_baked = true;
            out.liveries[0].base_addr = sr.baked_livery.base_addr;
            out.liveries[0].data_format = sr.baked_livery.data_format;
            out.liveries[0].width = sr.baked_livery.width;
            out.liveries[0].height = sr.baked_livery.height;
            out.liveries[0].pitch_px = sr.baked_livery.pitch_px;
            out.liveries[0].endian = sr.baked_livery.endian;
            out.liveries[0].tiled = sr.baked_livery.tiled;
          }
        } else {
          out.liveries[0] = {};
        }
        const uint64_t pass9_now = g_observed_world_pass9_count.load(std::memory_order_acquire);
        const bool world_pass9_ever = (pass9_now > 0u);
        if (pass9_now != last_seen_pass9_count_) {
          last_seen_pass9_count_ = pass9_now;
          last_pass9_seq_ = out.seq;
        }
        const bool world_pass9_recent =
            world_pass9_ever && (out.seq >= last_pass9_seq_) && ((out.seq - last_pass9_seq_) <= 6u);
        out.valid_3d = ShouldAllowNativeValid3d(
            out.car_count > 0u, true, camera_valid, /*is_showroom=*/true, /*pause_open=*/false,
            /*rewind_active=*/false, /*game_view_active=*/false, /*narrow_view=*/false,
            out.host_ui_open, world_pass9_ever, world_pass9_recent, /*map_active=*/false);
        if (out.valid_3d && g_native_fmv_active.load(std::memory_order_acquire)) {
          CloseNativeFmv();
        }
        pt.valid_frame = out.valid_3d;
        had_live_driving_frame_ = false;
        EnqueueAudioNotDriving();
        return;
      }
    }
    if (!world) {
      had_live_driving_frame_ = false;
      EnqueueAudioNotDriving();
      return;
    }
    const uint32_t session = ReadGuestPtr(mem, world + 124, 68);
    if (!session) {
      had_live_driving_frame_ = false;
      EnqueueAudioNotDriving();
      return;
    }
    const uint32_t mode = ReadBeU32(mem, session + 56);
    const uint32_t track_id = ReadBeU32(mem, session + 60);
    bool is_showroom_track = false;
    bool is_thumbnail_track = false;
    (void)ResolveWorldName(track_id, is_showroom_track, is_thumbnail_track);
    if (is_thumbnail_track) {
      had_live_driving_frame_ = false;
      EnqueueAudioNotDriving();
      return;
    }
    const bool mode_ok =
        is_showroom_track || (mode == 3u || mode == 17u || mode == 18u || mode == 20u);
    if (!mode_ok) {
      had_live_driving_frame_ = false;
      EnqueueAudioNotDriving();
      return;
    }
    const bool host_ui_open = rex::kernel::xam::xeXamIsUIActive();
    const bool live_preview = IsHostUiLivePreview();
    out.host_ui_open = host_ui_open;
    // Keep pause blur on Pause menus and Host UI (F6), except during Live Graphics Preview
    // where the real-time 3D world renders unblurred beside/behind the menu.
    out.is_paused = live_preview ? false : (pause_open || host_ui_open);
    out.is_showroom = is_showroom_track;
    out.is_rewinding = rewind_active;
    out.game_mode = mode;
    out.track_id = track_id;
    out.race_started = (mode != 3u && mode != 18u) || !pre_event_active;

    const uint32_t tod = ReadGuestPtr(mem, world + 232, 10516);
    if (tod) {
      const float sec = ReadBeF32(mem, tod + 10488);
      out.time_of_day_sec = WrapTimeOfDaySeconds(sec, last_valid_tod_sec_);
      last_valid_tod_sec_ = out.time_of_day_sec;
      const float rate = ReadBeF32(mem, tod + 10492);
      out.tod_rate_sec_per_s = std::isfinite(rate) ? rate : 0.0f;
      out.tod_transition_active = (ReadU8(mem, tod + 10508) != 0u) ? 1u : 0u;
      out.tod_preset_b_active = (ReadU8(mem, tod + 10512) != 0u) ? 1u : 0u;
    }
    ProbeGuestAuthLighting(mem, is_showroom_track, out);

    const uint32_t begin = ReadBeU32(mem, world + 128);
    const uint32_t end = ReadBeU32(mem, world + 132);
    if (end < begin || end - begin > 4u * 64u || !GuestReadable(mem, begin, end - begin)) return;

    // Prefer the wait-free end-of-sim-step coherent snapshot (sub_82412248) during
    // active driving so camera and vehicle chassis/wheel hubs share one exact sim step.
    CoherentSimPoseSnapshot coherent{};
    bool use_coherent = false;
    if (!is_showroom_track && !out.is_paused && !out.host_ui_open &&
        (mode == 3u || mode == 17u || mode == 18u)) {
      const uint64_t now_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                           std::chrono::steady_clock::now().time_since_epoch())
                                           .count());
      if (g_coherent_pose_ring.ReadLatest(coherent, world, track_id, now_ns, 250'000'000ull) &&
          coherent.camera_valid != 0u && coherent.player_stable_id != 0u &&
          FindCoherentCarPose(coherent, coherent.player_stable_id) != nullptr) {
        // Guard against a car swap between sub_82412248 and VdSwap.
        bool player_matches = false;
        for (uint32_t entry = begin; entry < end; entry += 4u) {
          const uint32_t c = ReadGuestPtr(mem, entry, 12448u);
          if (!c) continue;
          if (ReadBeU32(mem, c + 11728u) == 0u) {
            player_matches = (c == coherent.player_stable_id);
            break;
          }
        }
        use_coherent = player_matches;
      }
    }

    const uint32_t controller = ReadGuestPtr(mem, world + 0xFC, 0x140);
    if (!use_coherent && !controller) return;
    float v_guest[16]{};
    float fov_rad = 1.0472f;
    if (use_coherent) {
      out.camera_mode = coherent.camera_mode;
      std::memcpy(v_guest, coherent.v_guest, sizeof(v_guest));
      fov_rad = coherent.fov_rad;
    } else {
      out.camera_mode = ReadBeU32(mem, controller + 8);
      for (int i = 0; i < 16; ++i) v_guest[i] = ReadBeF32(mem, controller + 0xF0 + uint32_t(i * 4));
      fov_rad = ReadBeF32(mem, controller + 0x130);
    }
    out.fov_y = (std::isfinite(fov_rad) && fov_rad > 0.05f && fov_rad < 3.05f) ? fov_rad : 1.0472f;
    const uint32_t gc_early = ReadGuestPtr(mem, FH1_ADDR(0x832E4A9Cu), 8u);
    const uint32_t game_ctrl_owner_early = gc_early ? ReadBeU32(mem, gc_early) : 1u;
    out.is_cutscene = !is_showroom_track && !pause_open && !out.host_ui_open && !rewind_active &&
                      !map_active && !pre_event_active && (game_ctrl_owner_early != 0u) &&
                      (mode == 3u || mode == 17u || mode == 18u || mode == 20u);
    {
      const double fx = double(v_guest[2]);
      const double fy = double(v_guest[6]);
      const double fz = double(v_guest[10]);
      const double flen = std::sqrt(fx * fx + fy * fy + fz * fz);
      if (std::isfinite(flen) && flen > 1e-6) {
        out.cam_fwd_d[0] = fx / flen;
        out.cam_fwd_d[1] = fy / flen;
        out.cam_fwd_d[2] = fz / flen;
      }
    }
    const float native_aspect = g_native_active_aspect.load(std::memory_order_relaxed);
    const float aspect = (native_aspect > 0.25f)
                             ? native_aspect
                             : ((16.0f / 9.0f) * g_aspect_scale.load(std::memory_order_relaxed));
    // Use <= 0.08m near plane in cockpit view AND scripted NIS cutscenes so close-up
    // fender/wheel shots never clip through car geometry.
    const double near_plane = (out.camera_mode == 2u || out.is_cutscene) ? 0.08 : 0.25;
    out.near_plane = float(near_plane);
    BuildVulkanVpFromGuestView(v_guest, fov_rad, aspect, near_plane, out.view_proj_d, out.eye_d,
                               out.proj00, out.proj11);
    bool camera_valid = IsValidGuestViewMatrix(v_guest, out.eye_d);

    // Retail FH1 dusk/night headlight & dash backlight threshold (sub_8249E340): < 29400s (08:10) or > 67800s (18:50).
    const bool night_lights =
        !is_showroom_track &&
        (out.time_of_day_sec < 29400.0f || out.time_of_day_sec > 67800.0f);
    uint32_t player_idx = UINT32_MAX;
    uint32_t player_car_addr = 0u;
    uint32_t player_dyn_addr = 0u;
    float car_real_rpm[SceneSnapshot::kMaxCars]{};
    uint8_t car_is_traffic[SceneSnapshot::kMaxCars]{};
    const bool force_max_lod =
        ResolveNativeMaxLodForPreset(uint8_t(REXCVAR_GET(pinyon_shift_native_renderer_quality)),
                                     REXCVAR_GET(pinyon_shift_native_max_lod),
                                     IsParityStrictRetailEnabled()) != 0u;
    float player_rx[3]{1.0f, 0.0f, 0.0f};
    float player_ry[3]{0.0f, 1.0f, 0.0f};
    float player_rz[3]{0.0f, 0.0f, 1.0f};
    const auto cars_t0 = std::chrono::steady_clock::now();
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
      const uint32_t driver_type = ReadBeU32(mem, car + 11728u);
      const CoherentCarPose* coherent_car =
          use_coherent ? FindCoherentCarPose(coherent, car) : nullptr;
      // TU4 parks inactive traffic-pool sentinel cars underground at y = -1040..-1160 m;
      // skip them before allocating car slots or async .carbin bake jobs.
      if (driver_type != 0u && !is_showroom_track) {
        const double probe_y = coherent_car ? coherent_car->position[1]
                                            : double(ReadBeF32(mem, body + kBodyCgOfs + 4u));
        if (!std::isfinite(probe_y) || probe_y < -500.0) continue;
      }

      ShiftCarState& cs = out.cars[out.car_count];
      cs = {};
      cs.bone_offset = 0u;
      cs.bone_count = 0u;
      cs.stable_id = car;
      cs.car_id = ReadBeU32(mem, car + 11856u);
      ReadGuestMsvcString(mem, car + 12388u, cs.media_name, sizeof(cs.media_name));
      cs.is_player = (driver_type == 0u) ? 1u : 0u;
      cs.is_cockpit_view = (cs.is_player && out.camera_mode == 2u) ? 1u : 0u;
      // TU4: driver_type == 4 OR CCar + 12565 != 0 marks civilian traffic (sub_82550920/sub_826CF010).
      const bool is_trf =
          (driver_type == 4u) || (GuestReadable(mem, car + 12565u, 1u) && ReadU8(mem, car + 12565u) != 0u);
      car_is_traffic[out.car_count] = is_trf ? 1u : 0u;
      cs.prefer_slod = (is_trf && !force_max_lod) ? 1u : 0u;
      cs.fade_alpha = 1.0f;
      cs.paint_rgb[0] = 0.82f;
      cs.paint_rgb[1] = 0.14f;
      cs.paint_rgb[2] = 0.12f;

      const uint32_t pres = ResolveCarPresentation(mem, car);
      const uint32_t car_model = ResolveCarModel(mem, pres);
      ReadCarPaint(mem, car, car_model, cs);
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

      float rx[3]{1.0f, 0.0f, 0.0f};
      float ry[3]{0.0f, 1.0f, 0.0f};
      float rz[3]{0.0f, 0.0f, 1.0f};
      bool have_exact_origin = false;
      if (coherent_car) {
        std::memcpy(rx, coherent_car->rx, sizeof(rx));
        std::memcpy(ry, coherent_car->ry, sizeof(ry));
        std::memcpy(rz, coherent_car->rz, sizeof(rz));
        BasisRowsToQuat(rx, ry, rz, cs.orientation_quat);
        std::memcpy(cs.position, coherent_car->position, sizeof(cs.position));
        std::memcpy(cs.velocity, coherent_car->velocity, sizeof(cs.velocity));
        have_exact_origin = (coherent_car->exact_chassis_transform != 0u);
        cs.exact_chassis_transform = coherent_car->exact_chassis_transform;
      } else {
        const double cg_x = double(ReadBeF32(mem, body + kBodyCgOfs));
        const double cg_y = double(ReadBeF32(mem, body + kBodyCgOfs + 4u));
        const double cg_z = double(ReadBeF32(mem, body + kBodyCgOfs + 8u));
        if (!std::isfinite(cg_x) || !std::isfinite(cg_y) || !std::isfinite(cg_z)) {
          continue;
        }
        rx[0] = ReadBeF32(mem, body + 0x70u);
        rx[1] = ReadBeF32(mem, body + 0x74u);
        rx[2] = ReadBeF32(mem, body + 0x78u);
        ry[0] = ReadBeF32(mem, body + 0x80u);
        ry[1] = ReadBeF32(mem, body + 0x84u);
        ry[2] = ReadBeF32(mem, body + 0x88u);
        rz[0] = ReadBeF32(mem, body + 0x90u);
        rz[1] = ReadBeF32(mem, body + 0x94u);
        rz[2] = ReadBeF32(mem, body + 0x98u);
        BasisRowsToQuat(rx, ry, rz, cs.orientation_quat);
        const float cg_off_x = ReadBeF32(mem, body + 0x150u);
        const float cg_off_y = ReadBeF32(mem, body + 0x154u);
        const float cg_off_z = ReadBeF32(mem, body + 0x158u);
        have_exact_origin =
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
      }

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
      cs.steer_wheel_rad = ResolveCockpitSteerWheelRad(steer_in, false, 0.0f);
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
        // Retail TU4 CAR_LAMPS.md §2.1: brake lamps light whenever both processed brake
        // (dyn+3084) and driver service-brake input (dyn+3908) are strictly > 0.0 (no speed
        // cutoff); non-player AI/traffic vehicles latch a 15-tick hold on rising edges.
        const float proc_brake =
            GuestReadable(mem, dyn + 3084u, 4u) ? ReadBeF32(mem, dyn + 3084u) : brake_in;
        const bool brake_now = std::isfinite(proc_brake) && std::isfinite(brake_in) &&
                               proc_brake > 0.0f && brake_in > 0.0f;
        bool brake_lit = brake_now;
        if (!cs.is_player) {
          auto& bf = car_backfire_state_[cs.stable_id];
          if (brake_now && !bf.prev_brake_on) bf.ai_brake_hold_ticks = 15;
          if (bf.ai_brake_hold_ticks > 0) {
            brake_lit = true;
            if (!out.is_paused && !out.host_ui_open) --bf.ai_brake_hold_ticks;
          }
          bf.prev_brake_on = brake_now;
        }
        cs.dynamic_lights_amount[0] = brake_lit ? 1.0f : 0.0f;
        cs.dynamic_lights_amount[1] = (gear == 0u) ? 1.0f : 0.0f;
        cs.dynamic_lights_2[0] = head_on ? 1.0f : 0.0f;
        cs.dynamic_lights_2[2] = 1.0f;                    // DRL
        cs.dynamic_lights_3[2] = head_on ? 1.0f : 0.0f;   // SideLightsOn (CAR_LAMPS.md §2.4/§2.6)
        cs.dynamic_lights_3[3] = 0.0f;                    // Unused (numplate reads dynamic_lights_2[0])
      }
      // Smooth thermal decay for brake rotors so discs cool gradually instead of snapping off.
      auto& rotor_heat = car_rotor_heat_[cs.stable_id];
      const bool sim_paused = out.is_paused || out.host_ui_open;
      const float rotor_dt = sim_paused ? 0.0f : std::clamp(out.dt_sec, 0.0f, 0.1f);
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
      const float wheel_dt = sim_paused ? 0.0f : std::clamp(out.dt_sec, 0.0f, 0.1f);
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
        const float omega = coherent_car ? coherent_car->wheels[w].omega_rad_s
                                         : ReadBeF32(mem, wb + 12u);
        cs.wheels[w].omega_rad_s = std::isfinite(omega) ? omega : 0.0f;
        const float guest_spin = coherent_car ? coherent_car->wheels[w].spin_rad
                                              : ReadBeF32(mem, wb + 8u);
        if (std::isfinite(guest_spin) && std::fabs(guest_spin) < 1e6f) {
          spin_angles[w] = std::fmod(guest_spin, 6.2831853f);
        } else {
          spin_angles[w] = std::fmod(spin_angles[w] + cs.wheels[w].omega_rad_s * wheel_dt, 6.2831853f);
        }
        cs.wheels[w].spin_rad = spin_angles[w];
        // Read visual pre-spin forward vector (wb + 320, fallback physical wb + 272) projected onto
        // body rx/rz for smooth live steering without dyn+3912 jitter.
        float steer_rad = 0.0f;
        if (coherent_car) {
          steer_rad = coherent_car->wheels[w].steer_rad;
        } else if (w < 2u) {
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
        const float guest_rad = coherent_car ? coherent_car->wheels[w].radius
                                             : ReadBeF32(mem, wb + kWheelRadiusOfs);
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
        if (coherent_car) {
          const auto& cw = coherent_car->wheels[w];
          cs.wheels[w].contact = cw.contact;
          cs.wheels[w].has_contact_pos = cw.has_contact_pos;
          if (cw.has_contact_pos) {
            std::memcpy(cs.wheels[w].contact_pos, cw.contact_pos, sizeof(cw.contact_pos));
          }
          if (have_exact_origin && cw.valid_vis_hub) {
            std::memcpy(cs.wheels[w].local_centre, cw.local_centre, sizeof(cw.local_centre));
            ++valid_vis_hubs;
          } else if (!have_exact_origin && cw.contact != 0u && cw.has_contact_pos) {
            const double dx = cs.position[0] - double(cw.contact_pos[0]);
            const double dy = cs.position[1] - double(cw.contact_pos[1]);
            const double dz = cs.position[2] - double(cw.contact_pos[2]);
            const double d2 = dx * dx + dy * dy + dz * dz;
            const double h_up = dx * double(ry[0]) + dy * double(ry[1]) + dz * double(ry[2]);
            const double h_fwd = dx * double(rz[0]) + dy * double(rz[1]) + dz * double(rz[2]);
            if (d2 < 12.25 && h_up > -0.25 && h_up < 1.15) {
              cg_ground_sum += h_up;
              cg_fwd_sum += h_fwd;
              ++cg_ground_count;
            }
          }
          continue;
        }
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
      const bool has_fs = (coherent_car && coherent_car->has_front_steer) || (front_steer_n > 0u);
      const float fs_rad = (coherent_car && coherent_car->has_front_steer)
                               ? coherent_car->front_steer_rad
                               : ((front_steer_n > 0u) ? (front_steer_sum / float(front_steer_n))
                                                       : 0.0f);
      cs.steer_wheel_rad = ResolveCockpitSteerWheelRad(steer_in, has_fs, fs_rad);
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
    pt.cars_us = uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                              std::chrono::steady_clock::now() - cars_t0)
                              .count());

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
      ReadDrivingLine(mem, out.cars[0].position, out);
      auto us_since = [](std::chrono::steady_clock::time_point t) -> uint64_t {
        return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
                            std::chrono::steady_clock::now() - t)
                            .count());
      };
      const auto t_smash = std::chrono::steady_clock::now();
      ReadGuestSmashables(mem, guest_smashable_tracker_, out);
      pt.smash_us = us_since(t_smash);
      const auto t_anim = std::chrono::steady_clock::now();
      uint32_t airborne_scene_ptr = 0u;
      const bool has_airborne_component = ProbeAirborneShowcase(mem, &airborne_scene_ptr, out);
      const bool anim_use_eye =
          out.is_cutscene && std::isfinite(out.eye_d[0]) && std::isfinite(out.eye_d[2]) &&
          std::hypot(out.eye_d[0] - out.cars[0].position[0],
                     out.eye_d[2] - out.cars[0].position[2]) > 15.0;
      const double anim_fx = anim_use_eye ? out.eye_d[0] : out.cars[0].position[0];
      const double anim_fz = anim_use_eye ? out.eye_d[2] : out.cars[0].position[2];
      ProbeWorldAnimatedScenes(mem, anim_fx, anim_fz,
                               airborne_scene_ptr, world_anim_probe_cache_, out);
      pt.anim_us = us_since(t_anim);
      const auto t_skid = std::chrono::steady_clock::now();
      ProbeWorldSkidmarks(mem, skidmark_cache_, out);
      pt.skid_us = us_since(t_skid);
      const auto t_part = std::chrono::steady_clock::now();
      ProbeWorldParticles(mem, out);
      pt.part_us = us_since(t_part);
      const auto t_oids = std::chrono::steady_clock::now();
      const bool force_oid_scan =
          out.is_cutscene || last_camera_cut_.load(std::memory_order_acquire);
      ProbeGuestHiddenWorldOids(mem, out.seq, out.game_mode, out.track_id, force_oid_scan,
                                guest_smashable_tracker_, guest_hidden_oid_cache_, out);
      pt.oids_us = us_since(t_oids);

      // Populate native driving HUD telemetry & minimap blips for Stage 4 bypass.
      const auto t_hud = std::chrono::steady_clock::now();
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
        hud.in_race = (mode == 3u || mode == 18u ||
                       (race_started && HasActiveCheckpointTracker(mem, player_car_addr)))
                          ? 1u
                          : 0u;
        uint32_t race_leader_car_addr = 0u;
        uint32_t race_stat_rec_cars[SceneSnapshot::kMaxCars]{};
        uint32_t race_stat_recs[SceneSnapshot::kMaxCars]{};
        uint32_t race_stat_rec_count = 0u;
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
          // with fallback to CLapProgress ([car + 11740]: TU4 +112 P2P / +88 circuit) +
          // race_cfg ([0x833F4A80] + 436 -> +616 end_condition, +620 total_laps) +
          // CRaceStatistics ([0x833EDDA4] -> +872/+876 standings vector).
          const uint32_t lp = ReadGuestPtr(mem, player_car_addr + 11740u, 160u);
          bool is_p2p = false;
          if (lp) {
            const float start_l = ReadBeF32(mem, lp + 64u);
            const float fin_l = ReadBeF32(mem, lp + 68u);
            is_p2p = (std::isfinite(start_l) && std::isfinite(fin_l) &&
                      (std::fabs(start_l) > 1e-4f || std::fabs(fin_l - 1.0f) > 1e-4f));
          }
          // Authoritative TU4 end condition & lap count (sub_82915C40: [0x833F4A80] + 436):
          // +616 u8 end_condition (1 = lap race), +620 u32 total_laps (Races.NumLaps).
          uint8_t end_cond = 0u;
          uint32_t cfg_laps = 0u;
          const uint32_t race_cfg_owner = ReadGuestPtr(mem, FH1_ADDR(0x83305CC4u), 436u + 624u);
          if (race_cfg_owner) {
            const uint32_t race_cfg = race_cfg_owner + 436u;
            end_cond = ReadU8(mem, race_cfg + 616u);
            cfg_laps = ReadBeU32(mem, race_cfg + 620u);
          }
          const bool is_lap_race = (!is_p2p && end_cond == 1u && cfg_laps > 0u && cfg_laps < 100u);
          hud.circuit = is_lap_race ? 1u : 0u;
          hud.total_laps = is_lap_race ? int32_t(cfg_laps) : 0;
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
            const double p_raw = ReadBeF64(mem, lp + (is_p2p ? 112u : 88u));
            const double p_alt = ReadBeF64(mem, lp + (is_p2p ? 88u : 112u));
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
          const uint32_t stats = ReadGuestPtr(mem, FH1_ADDR(0x832FF1D8u), 880u);
          if (stats) {
            const uint32_t sb = ReadBeU32(mem, stats + 872u);
            const uint32_t se = ReadBeU32(mem, stats + 876u);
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
                if (place_val == 1u && rec_car != 0u) race_leader_car_addr = rec_car;
                if (rec_car != 0u && race_stat_rec_count < SceneSnapshot::kMaxCars) {
                  race_stat_rec_cars[race_stat_rec_count] = rec_car;
                  race_stat_recs[race_stat_rec_count] = rec;
                  ++race_stat_rec_count;
                }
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
          // Read checkpoints after hud.circuit / hud.total_laps / hud.lap are populated so
          // final_lap and finish-gate detection use live race state.
          ReadPlayerCheckpoints(mem, player_car_addr, out);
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
                if (ri == 0u && rc.stable_id != 0u) {
                  race_leader_car_addr = uint32_t(rc.stable_id);
                }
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
        int32_t active_feat_tid = -1;
        float max_pending_timer_s = -1.0f;
        // Direct CRaceFeatComponent lookup for chain total, PendingFeat bank timer, and ActiveFeatHUDEntry.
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
            active_feat_tid = tid;
            return true;
          };
          // Always read PendingFeat vector (+0x30..+0x34, stride 16 B: +0 tid, +8 float remaining_bank_timer_s).
          const uint32_t pbeg = ReadBeU32(mem, feat_comp + 0x30u);
          const uint32_t pend = ReadBeU32(mem, feat_comp + 0x34u);
          if (pend > pbeg && ((pend - pbeg) % 16u) == 0u && (pend - pbeg) <= 64u * 16u &&
              GuestReadable(mem, pbeg, pend - pbeg)) {
            const uint32_t pn = (pend - pbeg) / 16u;
            for (int32_t pi = int32_t(pn) - 1; pi >= 0; --pi) {
              const uint32_t ent = pbeg + uint32_t(pi) * 16u;
              const float rem_s = ReadBeF32(mem, ent + 8u);
              if (std::isfinite(rem_s) && rem_s >= 0.0f && rem_s <= 30.0f && rem_s > max_pending_timer_s) {
                max_pending_timer_s = rem_s;
              }
              if (hud.skill_active && hud.skill_label[0] == '\0') {
                const int32_t tid = int32_t(ReadBeU32(mem, ent + 0u));
                (void)resolve_feat_tid(tid, hud.skill_points);
              }
            }
          }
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
                  active_feat_tid = tid;
                  break;
                }
                if (resolve_feat_tid(tid, epts)) break;
              }
            }
          }
        }
        // Live TU4 CFameManager popularity points, rank (250..1), and progress (sub_824B7608 + sub_829797D0).
        bool has_live_fame = false;
        uint32_t cur_fame_pts = 0u;
        if constexpr (pinyon_shift::fh1::kTitleUpdateV4) {
          const uint32_t pmgr = ReadGuestPtr(mem, 0x833CAAE4u, 8u);
          const uint32_t pslot = pmgr ? ReadGuestPtr(mem, pmgr + 4u, 8u) : 0u;
          const uint32_t player = pslot ? ReadGuestPtr(mem, pslot + 4u, 0x100u) : 0u;
          uint32_t fame_off = 224u;  // offline CFameManager
          if (const uint32_t p124 = player ? ReadGuestPtr(mem, player + 124u, 64u) : 0u) {
            const uint32_t gmode = ReadBeU32(mem, p124 + 56u);
            if (gmode == 6u || gmode == 13u || gmode == 18u) fame_off = 228u;  // online CFameManager
          }
          const uint32_t fame_mgr = player ? ReadGuestPtr(mem, player + fame_off, 0x3F8u) : 0u;
          if (fame_mgr && GuestReadable(mem, fame_mgr, 0x3F8u)) {
            const uint32_t pts = ReadBeU32(mem, fame_mgr + 4u);
            const uint32_t t249 = ReadBeU32(mem, fame_mgr + 12u + 249u * 4u);
            const uint32_t t1 = ReadBeU32(mem, fame_mgr + 12u + 1u * 4u);
            if (t249 > 0u && t1 > t249 && pts < 100000000u) {
              int32_t rank = 250;
              if (pts >= t249) {
                for (int32_t r = 249; r >= 1; --r) {
                  const uint32_t tr = ReadBeU32(mem, fame_mgr + 12u + uint32_t(r) * 4u);
                  if (pts >= tr) {
                    rank = r;
                  } else {
                    break;
                  }
                }
              }
              const uint32_t cur_req = (rank >= 250) ? 0u : ReadBeU32(mem, fame_mgr + 12u + uint32_t(rank) * 4u);
              const uint32_t next_req = (rank <= 1) ? t1 : ReadBeU32(mem, fame_mgr + 12u + uint32_t(rank - 1) * 4u);
              const float prog = (rank <= 1)
                                     ? 1.0f
                                     : std::clamp(float(double(pts >= cur_req ? pts - cur_req : 0u) /
                                                        double(next_req > cur_req ? next_req - cur_req : 1u)),
                                                  0.0f, 1.0f);
              has_live_fame = true;
              cur_fame_pts = pts;
              hud.popularity_rank = rank;
              hud.popularity_progress_01 = prog;
              hud.popularity_points = pts;
              hud.popularity_next_pts = next_req;
              if (last_guest_pop_rank_ > 0 && rank < last_guest_pop_rank_ &&
                  has_guest_fame_pts_ && cur_fame_pts > last_guest_fame_pts_ &&
                  (last_guest_pop_rank_ - rank) <= 10) {
                last_pop_prev_rank_ = last_guest_pop_rank_;
                ++pop_rank_up_seq_;
              }
              last_guest_pop_rank_ = rank;
            }
          }
        }
        const bool fame_gained = has_live_fame && has_guest_fame_pts_ && (cur_fame_pts > last_guest_fame_pts_);
        if (hud.skill_active && hud.skill_points > 0) {
          // CHudStatusDrivingFeat + 48 is set when an individual feat commits into the running
          // chain total (sub_829795C0), not when the full chain banks into CFameManager.
          hud.skill_banked = 0u;
          if (max_pending_timer_s >= 0.0f) {
            hud.skill_timer_01 = std::clamp(max_pending_timer_s / 4.5f, 0.0f, 1.0f);
          }
          if (hud.skill_label[0] != '\0') {
            if (skill_last_label_[0] != '\0' && (std::strcmp(skill_last_label_, hud.skill_label) != 0 ||
                                                 std::strcmp(skill_last_pts_, hud.skill_label_2) != 0)) {
              std::snprintf(skill_prev_label_, sizeof(skill_prev_label_), "%s", skill_last_label_);
              skill_prev_pts_ = int32_t(std::atoi(skill_last_pts_));
            }
            std::snprintf(skill_last_label_, sizeof(skill_last_label_), "%s", hud.skill_label);
            std::snprintf(skill_last_pts_, sizeof(skill_last_pts_), "%s", hud.skill_label_2);
            skill_is_combo_ = (active_feat_tid >= 28 && active_feat_tid < 54) ? 1u : 0u;
          } else if (skill_last_label_[0] != '\0') {
            std::snprintf(hud.skill_label, sizeof(hud.skill_label), "%s", skill_last_label_);
            std::snprintf(hud.skill_label_2, sizeof(hud.skill_label_2), "%s", skill_last_pts_);
          }
          hud.skill_is_combo = skill_is_combo_;
          if (skill_prev_label_[0] != '\0') {
            hud.skill_has_prev = 1u;
            std::snprintf(hud.skill_prev_label, sizeof(hud.skill_prev_label), "%s", skill_prev_label_);
            hud.skill_prev_pts = skill_prev_pts_;
          }
          last_guest_chain_pts_ = hud.skill_points;
          last_guest_chain_mult_ = std::max(1.0f, hud.skill_mult);
        } else {
          if (last_guest_chain_pts_ > 0) {
            if (fame_gained || (!has_live_fame && hud.skill_banked != 0u)) {
              const int32_t exact_delta =
                  fame_gained ? int32_t(cur_fame_pts - last_guest_fame_pts_)
                              : int32_t(std::llround(double(last_guest_chain_pts_) * last_guest_chain_mult_));
              last_skill_banked_total_ = exact_delta;
              ++skill_bank_seq_;
            } else {
              ++skill_lost_seq_;
            }
            last_guest_chain_pts_ = 0;
            last_guest_chain_mult_ = 1.0f;
          }
          skill_last_label_[0] = '\0';
          skill_last_pts_[0] = '\0';
          skill_prev_label_[0] = '\0';
          skill_prev_pts_ = 0;
          skill_is_combo_ = 0u;
        }
        if (has_live_fame) {
          last_guest_fame_pts_ = cur_fame_pts;
          has_guest_fame_pts_ = true;
        }
        hud.skill_banked_total = last_skill_banked_total_;
        hud.pop_bank_seq = skill_bank_seq_;
        hud.skill_lost_seq = skill_lost_seq_;
        hud.pop_rank_up_seq = pop_rank_up_seq_;
        hud.pop_prev_rank = last_pop_prev_rank_;
        if (hud.in_race && player_car_addr != 0u && GuestReadable(mem, player_car_addr + 0x3C04u, 8u)) {
          const float ww_s = ReadBeF32(mem, player_car_addr + 0x3C04u);
          const float cw_s = ReadBeF32(mem, player_car_addr + 0x3C08u);
          if (std::isfinite(ww_s) && std::isfinite(cw_s) && ww_s >= 2.0f && cw_s < 2.0f) {
            hud.wrong_way = 1u;
          }
        }
        if (hud_iface.component_valid) {
          out.frame_flags |= SHIFT_FRAME_FLAG_AUTH_HUD;
        }
        {
          pinyon_shift::native_audio::forzatech_audio_bridge::RadioHudSnapshot rh{};
          if (pinyon_shift::native_audio::forzatech_audio_bridge::GetRadioHudSnapshot(rh)) {
            hud.radio_station_id = (rh.station_id >= 0 && rh.station_id <= 7) ? uint8_t(rh.station_id) : 3u;
            hud.radio_off = rh.off ? 1u : 0u;
            // Guest CHudStatusRadio is authoritative for auto-popup visibility (including initial
            // RADIO OFF at spawn); manual station presses from native audio remain visible.
            const bool allow_popup = !hud_iface.component_valid || hud_iface.has_radio_status || rh.is_press;
            const bool show_radio = hud_iface.has_radio_status || (allow_popup && rh.popup_visible);
            hud.radio_popup_visible = show_radio ? 1u : 0u;
            hud.radio_popup_alpha = hud_iface.has_radio_status ? 1.0f : (allow_popup ? rh.popup_alpha : 0.0f);
            std::snprintf(hud.radio_track, sizeof(hud.radio_track), "%s",
                          rh.track[0] ? rh.track : hud_iface.radio_track);
            std::snprintf(hud.radio_artist, sizeof(hud.radio_artist), "%s",
                          rh.artist[0] ? rh.artist : hud_iface.radio_artist);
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
        if (hud_iface.has_combined_notification) {
          if (hud_iface.notify_status_ptr != guest_notify_last_ptr_) {
            guest_notify_last_ptr_ = hud_iface.notify_status_ptr;
            ++guest_notify_seq_;
            guest_notify_age_s_ = 0.0f;
          } else if (!out.is_paused) {
            guest_notify_age_s_ += std::clamp(out.dt_sec, 0.0f, 0.1f);
          }
          hud.notify_active = 1u;
          hud.notify_kind = 0u;
          hud.notify_icon = hud_iface.notify_icon;
          hud.notify_pad0 = hud_iface.notify_raw_type;
          hud.notify_seq = guest_notify_seq_;
          hud.notify_age_s = guest_notify_age_s_;
          hud.notify_life_s = hud_iface.notify_life_s;
          std::snprintf(hud.notify_title, sizeof(hud.notify_title), "%s", hud_iface.notify_title);
          std::snprintf(hud.notify_message, sizeof(hud.notify_message), "%s", hud_iface.notify_message);
          std::snprintf(hud.notify_tag, sizeof(hud.notify_tag), "%s", hud_iface.notify_tag);
        } else {
          guest_notify_last_ptr_ = 0u;
          TickAndPopulateHudToast(out.dt_sec, out.is_paused, hud);
        }
        uint32_t blips = 0u;
        for (uint32_t ci = 1u; ci < out.car_count && blips < SceneSnapshot::kMaxCars; ++ci) {
          const ShiftCarState& oc = out.cars[ci];
          ShiftMinimapBlip& b = out.hud_blips[blips++];
          b = {};
          b.world_x = oc.position[0];
          b.world_z = oc.position[2];
          b.world_y = float(oc.position[1]);
          const bool is_race_leader =
              hud.in_race && race_leader_car_addr != 0u &&
              uint32_t(oc.stable_id) == race_leader_car_addr;
          b.kind = car_is_traffic[ci] ? 0u : (is_race_leader ? 2u : 1u);
          b.color_rgba = ResolveMinimapCarBlipColorRgba(car_is_traffic[ci] != 0u, hud.in_race);
          if (!car_is_traffic[ci] && oc.stable_id != 0u) {
            uint32_t matched_rec = 0u;
            for (uint32_t rki = 0u; rki < race_stat_rec_count; ++rki) {
              if (race_stat_rec_cars[rki] == uint32_t(oc.stable_id)) {
                matched_rec = race_stat_recs[rki];
                break;
              }
            }
            (void)ReadGuestDriverName(mem, matched_rec, uint32_t(oc.stable_id), b.label, sizeof(b.label));
          }
        }
        ReadSatNavRoute(mem, out.cars[0].position, out.seq, satnav_route_cache_, out);
        out.hud_barn_find_zone_count = 0u;
        if (!hud.in_race) {
          const uint32_t poi_begin = blips;
          const uint64_t poi_now_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                                   std::chrono::steady_clock::now().time_since_epoch())
                                                   .count());
          const uint8_t rc_state_now = g_race_central_new_state.load(std::memory_order_acquire);
          bool got_retail_map = false;
          if (ShouldRefreshRetailMapPoi(retail_map_poi_cache_.valid, poi_now_ns,
                                        retail_map_poi_cache_.last_ns, out.cars[0].position[0],
                                        out.cars[0].position[2], retail_map_poi_cache_.last_x,
                                        retail_map_poi_cache_.last_z, out.track_id,
                                        retail_map_poi_cache_.last_track, out.game_mode,
                                        retail_map_poi_cache_.last_mode, rc_state_now,
                                        retail_map_poi_cache_.last_rc_state)) {
            got_retail_map = ProbeRetailMapEntitiesAndBarnFinds(
                mem, out.cars[0].position, out.hud_blips, blips, SceneSnapshot::kMaxBlips,
                out.hud_barn_find_zones, out.hud_barn_find_zone_count,
                SceneSnapshot::kMaxBarnFindZones);
            retail_map_poi_cache_.valid = true;
            retail_map_poi_cache_.got_retail_map = got_retail_map;
            retail_map_poi_cache_.last_ns = poi_now_ns;
            retail_map_poi_cache_.last_x = out.cars[0].position[0];
            retail_map_poi_cache_.last_z = out.cars[0].position[2];
            retail_map_poi_cache_.last_track = out.track_id;
            retail_map_poi_cache_.last_mode = out.game_mode;
            retail_map_poi_cache_.last_rc_state = rc_state_now;
            retail_map_poi_cache_.cached_poib.assign(out.hud_blips + poi_begin,
                                                     out.hud_blips + blips);
            retail_map_poi_cache_.cached_zones.assign(
                out.hud_barn_find_zones, out.hud_barn_find_zones + out.hud_barn_find_zone_count);
          } else {
            got_retail_map = retail_map_poi_cache_.got_retail_map;
            const uint32_t room =
                (blips < SceneSnapshot::kMaxBlips) ? (SceneSnapshot::kMaxBlips - blips) : 0u;
            const uint32_t np =
                uint32_t(std::min<size_t>(retail_map_poi_cache_.cached_poib.size(), room));
            if (np > 0u) {
              std::memcpy(out.hud_blips + blips, retail_map_poi_cache_.cached_poib.data(),
                          np * sizeof(ShiftMinimapBlip));
              blips += np;
            }
            const uint32_t nz = uint32_t(std::min<size_t>(
                retail_map_poi_cache_.cached_zones.size(), SceneSnapshot::kMaxBarnFindZones));
            if (nz > 0u) {
              std::memcpy(out.hud_barn_find_zones, retail_map_poi_cache_.cached_zones.data(),
                          nz * sizeof(ShiftMinimapBarnFindZone));
            }
            out.hud_barn_find_zone_count = nz;
          }
          uint32_t fallback_blips = 0u;
          ProbeNearestActivityPrompt(mem, out.cars[0].position, out.seq, activity_prompt_cache_,
                                     hud, got_retail_map ? nullptr : out.hud_blips,
                                     got_retail_map ? fallback_blips : blips, SceneSnapshot::kMaxBlips,
                                     !hud_iface.has_activation_prompt, hud_iface.activation_prompt_status);
          // Bind authoritative prompt icon ID and wristband ring color from live CMapEntitySourceActivity.
          if (hud.prompt_title[0] != '\0' && blips > poi_begin) {
            const double qx = hud.prompt_has_world_pos ? double(hud.prompt_world_pos[0]) : out.cars[0].position[0];
            const double qz = hud.prompt_has_world_pos ? double(hud.prompt_world_pos[2]) : out.cars[0].position[2];
            double best_d2 = 65.0 * 65.0;
            const ShiftMinimapBlip* best_poi = nullptr;
            for (uint32_t bi = poi_begin; bi < blips; ++bi) {
              const ShiftMinimapBlip& pb = out.hud_blips[bi];
              if (pb.kind != 3u) continue;
              if (pb.poi_icon_id == 10u || pb.poi_icon_id == 11u || pb.poi_icon_id == 12u || pb.poi_icon_id == 13u)
                continue;
              const double dx = pb.world_x - qx;
              const double dz = pb.world_z - qz;
              const double d2 = dx * dx + dz * dz;
              if (d2 < best_d2) {
                best_d2 = d2;
                best_poi = &pb;
              }
            }
            if (best_poi) {
              hud.prompt_icon_id = best_poi->poi_icon_id;
              hud.prompt_has_ring = (best_poi->poi_icon_id == 7u) ? 1u : 0u;
              hud.prompt_ring_rgba =
                  (best_poi->poi_icon_id == 7u && best_poi->color_rgba != 0xFFFFFFFFu) ? best_poi->color_rgba : 0u;
            }
          }
        }
        hud.blip_count = blips;
      }
      pt.hud_us = us_since(t_hud);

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
      out.hud.enabled = (!hud_hidden && !out.is_paused && !out.host_ui_open) ? 1u : 0u;
      const bool in_supported_mode =
          (mode == 3u || mode == 17u || mode == 18u || mode == 20u);
      // Exclude v4 Rally (mode 20) from Stage 4 until HUDCoDriver / RallySplitTime are wired.
      const bool in_stage4_hud_mode = (mode == 3u || mode == 17u || mode == 18u);
      out.pure_driving_stage4 = !map_active && !narrow_view && !is_showroom_track && !pause_open &&
                                !out.host_ui_open && !rewind_active && !pre_event_active &&
                                (game_ctrl_owner == 0u) && load_game_ready &&
                                (out.camera_mode <= 4u) && in_stage4_hud_mode;
      const bool pre_race_not_started = (mode == 3u || mode == 18u) && !out.race_started;
      out.suppress_motion_blur = ((!out.is_cutscene && game_ctrl_owner != 0u) || pre_event_active ||
                                  pre_race_not_started || map_active || narrow_view ||
                                  is_showroom_track ||
                                  (out.camera_mode > 4u && out.camera_mode != 6u));
      // Keep native audio active during free roam AND the entire pre-start race
      // sequence (grid flyby, revving on grid, 3-2-1-GO countdown), handing audio
      // back to Retail FMOD on Frame 0 during Rewind (Option 4B) so TapeStart +
      // RewindDSPConfig play 1:1.
      const bool audio_driving = !map_active && !narrow_view && !is_showroom_track &&
                                 !pause_open && !rewind_active && load_game_ready &&
                                 in_supported_mode &&
                                 ((game_ctrl_owner == 0u) || (mode == 3u) || (mode == 18u));

      // Push live vehicle, homespace, & AI telemetry to Stage 3b native audio engine.
      const auto t_audio = std::chrono::steady_clock::now();
      if ((player_dyn_addr != 0u || is_showroom_track) && (!narrow_view || pause_open || rewind_active || is_showroom_track)) {
        pinyon_shift::native_audio::forzatech_audio_bridge::DrivingAudioInput ai{};
        ai.valid_driving = !is_showroom_track;
        ai.pure_driving = audio_driving;
        ai.pre_event = pre_event_active;
        ai.vo_ducking = vo_duck_active;
        ai.is_paused = out.is_paused || out.host_ui_open;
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
        for (int g = 0; g < 10; ++g) ai.dyn_snapshots[g] = all_dyn_snaps[g];
        ai.has_auth_mix = have_auth_mix;
        for (int c = 0; c < 22; ++c) ai.auth_category_gains[c] = auth_cat_gains[c];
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
            const uint32_t pbody = player_dyn_addr - 0xAD0u;
            const float mass_100kg = GuestReadable(mem, pbody + 0x160u, 4u) ? ReadBeF32(mem, pbody + 0x160u) : 0.0f;
            const float corner_100n = (std::isfinite(mass_100kg) && mass_100kg > 3.0f && mass_100kg < 100.0f)
                                          ? (mass_100kg * 9.80665f * 0.25f)
                                          : 35.0f;
            const float fz = ReadBeF32(mem, wb + 676u);
            if (std::isfinite(fz) && fz >= 0.0f && fz < 1200.0f && out.cars[0].wheels[w].contact) {
              wload = std::clamp(fz / corner_100n, 0.05f, 3.0f);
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
          float max_oc_slip = 0.0f;
          for (int ow = 0; ow < 4; ++ow) {
            const float s = std::hypot(oc.wheels[ow].slip_ratio, oc.wheels[ow].slip_angle);
            if (std::isfinite(s)) max_oc_slip = std::max(max_oc_slip, s);
          }
          o.slip = std::clamp(max_oc_slip, 0.0f, 5.0f);
          o.surface_group = map_fh1_surface_group(oc.wheels[0].surface_index);
          o.media_name = oc.media_name;
          o.idle_rpm = 850.0f;
          o.redline_rpm = 7000.0f;
          ai.other_cars.push_back(o);
        }
        EnqueueAudioUpdate(std::move(ai));
      } else {
        EnqueueAudioNotDriving();
      }
      pt.audio_us = us_since(t_audio);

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
    const uint64_t pass9_now = g_observed_world_pass9_count.load(std::memory_order_acquire);
    const bool world_pass9_ever = (pass9_now > 0u);
    if (pass9_now != last_seen_pass9_count_) {
      last_seen_pass9_count_ = pass9_now;
      last_pass9_seq_ = out.seq;
    }
    const bool world_pass9_recent =
        world_pass9_ever && (out.seq >= last_pass9_seq_) && ((out.seq - last_pass9_seq_) <= 6u);
    out.valid_3d = ShouldAllowNativeValid3d(
        player_idx != UINT32_MAX, out.load_game_ready, camera_valid, is_showroom_track,
        pause_open, rewind_active, game_view_active, narrow_view, out.host_ui_open,
        world_pass9_ever, world_pass9_recent, map_active);
    if (out.valid_3d && g_native_fmv_active.load(std::memory_order_acquire)) {
      CloseNativeFmv();
    }
    pt.valid_frame = out.valid_3d;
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
    bool start_split_zero_xenos = false;
    rex::system::NativeVulkanDeviceInfo dev_copy{};
    MountConfig mount_copy{};
    {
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
      const bool is_native = (REXCVAR_GET(pinyon_shift_native_renderer) == "native");
      const uint32_t cmp = REXCVAR_GET(pinyon_shift_native_renderer_compare);
      if (is_native || cmp != 0u) {
        const bool want_zero_xenos =
            is_native && cmp == 0u && !IsParityBundleConfigured() &&
            REXCVAR_GET(pinyon_shift_ui4_native_elide);
        if (want_zero_xenos && !ctx_ && !shutting_down_.load(std::memory_order_acquire) &&
            !init_started_.exchange(true, std::memory_order_acq_rel)) {
          start_split_zero_xenos = true;
          dev_copy = dev_info_;
          mount_copy = mount_;
        } else {
          StartAsyncInitLocked();
        }
      }
    }
    if (start_split_zero_xenos) {
      // Phase 1 (<50 ms): dlopen + shift_render_create(DEFER_3D) + set_graphics synchronously
      // so FMV and Zero-Xenos UI4 engage before Frame 0 with zero boot stall, then run Phase 2
      // (mount_content + prewarm_ex) asynchronously on init_thread_ during guest boot & intro FMVs.
      StartSplitPhaseInit(dev_copy, mount_copy);
    }
  }

  void OnDeviceShutdown() {
    if (shutting_down_.exchange(true, std::memory_order_acq_rel)) {
      return;
    }
    g_renderer_ready.store(false, std::memory_order_release);
    g_phase1_ready.store(false, std::memory_order_release);
    g_bypass_active.store(false, std::memory_order_release);
    g_full_bypass_active.store(false, std::memory_order_release);
    g_pure_driving_active.store(false, std::memory_order_release);
    g_coherent_pose_ring.Reset();
    g_coherent_sim_step_seq.store(0u, std::memory_order_release);
    g_observed_world_pass9_count.store(0u, std::memory_order_release);
    last_seen_pass9_count_ = 0u;
    last_pass9_seq_ = 0u;
    JoinInitThread();
    JoinPrimeThread();
    StopAudioThread();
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

  void EnsureAudioThreadLocked() {
    if (audio_thread_.joinable() || audio_stop_) return;
    audio_thread_ = std::thread([this]() { AudioWorkerMain(); });
  }

  void EnqueueAudioUpdate(pinyon_shift::native_audio::forzatech_audio_bridge::DrivingAudioInput&& ai) {
    if (shutting_down_.load(std::memory_order_acquire)) return;
    {
      std::lock_guard<std::mutex> lk(audio_mu_);
      if (audio_stop_) return;
      EnsureAudioThreadLocked();
      audio_pending_ = std::move(ai);
      audio_pending_not_driving_ = false;
      audio_has_job_ = true;
    }
    audio_cv_.notify_one();
  }

  void EnqueueAudioNotDriving() {
    if (shutting_down_.load(std::memory_order_acquire)) return;
    {
      std::lock_guard<std::mutex> lk(audio_mu_);
      if (audio_stop_) return;
      if (audio_has_job_ && audio_pending_not_driving_) return;
      if (!audio_thread_.joinable()) {
        pinyon_shift::native_audio::forzatech_audio_bridge::NotifyNotDriving();
        return;
      }
      audio_pending_not_driving_ = true;
      audio_has_job_ = true;
    }
    audio_cv_.notify_one();
  }

  void AudioWorkerMain() {
    for (;;) {
      bool not_driving = false;
      pinyon_shift::native_audio::forzatech_audio_bridge::DrivingAudioInput local{};
      {
        std::unique_lock<std::mutex> lk(audio_mu_);
        audio_cv_.wait(lk, [this]() { return audio_stop_ || audio_has_job_; });
        if (!audio_has_job_) {
          break;
        }
        not_driving = audio_pending_not_driving_;
        if (!not_driving) {
          local = std::move(audio_pending_);
        }
        audio_has_job_ = false;
        audio_pending_not_driving_ = false;
      }
      if (not_driving) {
        pinyon_shift::native_audio::forzatech_audio_bridge::NotifyNotDriving();
      } else {
        pinyon_shift::native_audio::forzatech_audio_bridge::UpdateFromGuestScene(local);
      }
    }
  }

  void StopAudioThread() {
    std::thread to_join;
    {
      std::lock_guard<std::mutex> lk(audio_mu_);
      audio_stop_ = true;
      audio_has_job_ = false;
      to_join = std::move(audio_thread_);
    }
    audio_cv_.notify_all();
    if (to_join.joinable()) to_join.join();
  }

  std::mutex audio_mu_;
  std::condition_variable audio_cv_;
  std::thread audio_thread_;
  pinyon_shift::native_audio::forzatech_audio_bridge::DrivingAudioInput audio_pending_{};
  bool audio_pending_not_driving_ = false;
  bool audio_has_job_ = false;
  bool audio_stop_ = false;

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
    const bool is_race_mode = (mode == 3u || mode == 18u);
    const uint32_t prime_key = (track_id << 8) | (mode & 0xFFu);
    if (prime_rival_key_ != prime_key) {
      prime_rival_key_ = prime_key;
      prime_rival_count_ = 0u;
    }
    bool primed_player = false;
    for (uint32_t entry = begin; entry < end; entry += 4u) {
      const uint32_t car = ReadGuestPtr(mem, entry, 12448u);
      if (!car) continue;
      const uint32_t driver_type = ReadBeU32(mem, car + 11728u);
      const int32_t cid = int32_t(ReadBeU32(mem, car + 11856u));
      char mname[64]{};
      ReadGuestMsvcString(mem, car + 12388u, mname, sizeof(mname));
      if (driver_type != 0u) {
        if (is_race_mode && driver_type != 4u && (cid > 0 || mname[0] != '\0')) {
          PrewarmRivalCar(cid, mname[0] ? mname : nullptr, car);
        }
        continue;
      }
      if (primed_player) continue;
      primed_player = true;
      if (cid > 0 || mname[0] != '\0') {
        PrewarmPlayerCar(cid, mname[0] ? mname : nullptr, car);
      }
      const uint32_t dyn = ReadGuestPtr(mem, car + 0x2D90u, 3936u);
      if (!dyn) continue;
      const uint32_t body = dyn - 0xAD0u;
      constexpr uint32_t kBodyCgOfs = pinyon_shift::fh1::kTitleUpdateV4 ? 0x4EE0u : 0x4EA0u;
      if (!GuestReadable(mem, body + kBodyCgOfs, 12u)) continue;
      const double fx = double(ReadBeF32(mem, body + kBodyCgOfs));
      const double fz = double(ReadBeF32(mem, body + kBodyCgOfs + 8u));
      if (std::isfinite(fx) && std::isfinite(fz) && std::hypot(fx, fz) > 2.0) {
        if (loading_reprime_armed_.load(std::memory_order_acquire)) {
          const double lox = loading_origin_x_.load(std::memory_order_relaxed);
          const double loz = loading_origin_z_.load(std::memory_order_relaxed);
          const bool moved_far = std::hypot(fx - lox, fz - loz) > 250.0;
          const bool mode_changed = (last_primed_mode_.load(std::memory_order_relaxed) != mode) ||
                                    (last_primed_track_.load(std::memory_order_relaxed) != track_id);
          if (!moved_far && !mode_changed) {
            if (!is_race_mode) return;
            continue;
          }
          loading_reprime_armed_.store(false, std::memory_order_release);
        }
        bool p_showroom = false;
        bool p_thumb = false;
        const char* want_world = ResolveWorldName(track_id, p_showroom, p_thumb);
        if (want_world) {
          last_primed_track_.store(track_id, std::memory_order_relaxed);
          last_primed_mode_.store(mode, std::memory_order_relaxed);
          char world_spec[96]{};
          std::snprintf(world_spec, sizeof(world_spec), "%s@%u:%u", want_world, track_id, mode);
          MaybeStartPrimeSpawn(world_spec, fx, fz, cid, mname[0] ? mname : nullptr, car);
        }
      }
      if (!is_race_mode) return;
    }
  }

  void PrewarmRivalCar(int32_t car_id, const char* media_name, uint64_t stable_id) {
    if ((car_id <= 0 && (!media_name || !*media_name)) ||
        !g_renderer_ready.load(std::memory_order_acquire)) {
      return;
    }
    const uint64_t key = (stable_id != 0u) ? stable_id : uint64_t(uint32_t(car_id));
    for (uint32_t i = 0u; i < prime_rival_count_; ++i) {
      if (prime_rival_keys_[i] == key) return;
    }
    std::unique_lock<std::mutex> cl(ctx_mutex_, std::try_to_lock);
    if (!cl.owns_lock() || !ctx_ || !api_.prewarm_car) return;
    (void)api_.prewarm_car(ctx_, car_id, media_name, stable_id);
    if (prime_rival_count_ < 16u) prime_rival_keys_[prime_rival_count_++] = key;
  }

 public:
  void PrewarmPlayerCar(int32_t car_id, const char* media_name, uint64_t stable_id) {
    if (car_id <= 0 && (!media_name || !*media_name)) return;
    if (prewarmed_car_id_.load(std::memory_order_relaxed) == car_id && car_id > 0) return;
    if (!g_renderer_ready.load(std::memory_order_acquire)) {
      pending_prewarm_car_id_.store(car_id, std::memory_order_release);
      return;
    }
    // Never block the swap/main thread waiting for ctx_mutex_ on a car prefetch hint;
    // retry on the next frame if another thread momentarily holds the context lock.
    std::unique_lock<std::mutex> cl(ctx_mutex_, std::try_to_lock);
    if (!cl.owns_lock()) return;
    if (ctx_ && api_.prewarm_car) {
      (void)api_.prewarm_car(ctx_, car_id, media_name, stable_id);
      if (car_id > 0) prewarmed_car_id_.store(car_id, std::memory_order_relaxed);
    }
  }

  void NotifySaveDecrypted() { save_decrypted_.store(true, std::memory_order_release); }

  void NotifySignOut() {
    save_decrypted_.store(false, std::memory_order_release);
    loading_reprime_armed_.store(false, std::memory_order_release);
    held_prime_start_ns_.store(0ull, std::memory_order_release);
    uint32_t renderer = held_loading_renderer_.exchange(0u, std::memory_order_acq_rel);
    if (renderer != 0u) {
      auto* ks = rex::system::kernel_state();
      auto* mem = ks ? ks->memory() : nullptr;
      if (mem && GuestReadable(mem, renderer + 2088u, 8u)) {
        constexpr uint64_t kNoDeadline = 0xBFF0000000000000ull;
        *mem->TranslateVirtual<rex::be_u64*>(renderer + 2088u) = kNoDeadline;
      }
    }
  }

  bool ShouldHoldLoadingScreenForPriming() const {
    const bool is_native = (REXCVAR_GET(pinyon_shift_native_renderer) == "native");
    const uint32_t compare_mode = REXCVAR_GET(pinyon_shift_native_renderer_compare);
    const bool decrypted = save_decrypted_.load(std::memory_order_acquire);
    const bool signout = pinyon_shift::guest_native::IsTitleSignOutActive();
    return pinyon_shift::native_renderer::forzatech_bridge::ShouldHoldLoadingScreenForPriming(
        is_native, compare_mode, decrypted, signout);
  }

  void RegisterLoadingScreenDeadline(uint32_t renderer_guest_addr) {
    if (!renderer_guest_addr) return;
    const uint64_t now_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                         std::chrono::steady_clock::now().time_since_epoch())
                                         .count());
    const bool is_ui_or_map_overlay =
        pinyon_shift::guest_native::IsUiMgrLoadingScreenActive() ||
        g_map_view_active.load(std::memory_order_acquire);
    if (has_primed_focus_.load(std::memory_order_acquire) && !is_ui_or_map_overlay) {
      loading_origin_x_.store(last_primed_x_.load(std::memory_order_relaxed),
                              std::memory_order_relaxed);
      loading_origin_z_.store(last_primed_z_.load(std::memory_order_relaxed),
                              std::memory_order_relaxed);
      loading_reprime_armed_.store(true, std::memory_order_release);
      scene_primed_.store(false, std::memory_order_release);
      held_prime_start_ns_.store(0ull, std::memory_order_release);
    }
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

  bool SubmitUi4CommandStream(const ShiftUi4FixedFuncCommandStream& stream) {
    if ((!g_renderer_ready.load(std::memory_order_acquire) &&
         !g_phase1_ready.load(std::memory_order_acquire)) ||
        !api_.submit_ui4_stream) {
      return false;
    }
    // Never contend on ctx_mutex_ with record_frame (which previously dropped ~50% of UI4
    // streams via try_to_lock). Latch into a frame-indexed ring buffer keyed by
    // stream.frame_index so lockstep compare=4/5 and dual captures always bind the exact
    // frame matching Xenos LEFT (dt == 0) instead of a newer guest frame (N+1).
    ui4_stream_latch_.Publish(stream);
    return true;
  }

  bool RenderNativeCarThumbnailRgba(const ShiftCarThumbnailDesc& desc,
                                    std::vector<uint8_t>& out_rgba, std::string* err_out) {
    out_rgba.clear();
    if (!g_renderer_ready.load(std::memory_order_acquire) || !api_.car_thumbnail_rgba) {
      if (err_out) *err_out = "shift_render_car_thumbnail_rgba not loaded";
      return false;
    }
    if (desc.width == 0u || desc.height == 0u) {
      if (err_out) *err_out = "invalid thumbnail dimensions";
      return false;
    }
    out_rgba.resize(size_t(desc.width) * size_t(desc.height) * 4u);
    char err_buf[256]{};
    std::lock_guard<std::mutex> lock(ctx_mutex_);
    if (!ctx_) {
      out_rgba.clear();
      if (err_out) *err_out = "native render context is null";
      return false;
    }
    const int32_t rc =
        api_.car_thumbnail_rgba(ctx_, &desc, out_rgba.data(), out_rgba.size(), err_buf, sizeof(err_buf));
    if (rc != 0) {
      out_rgba.clear();
      if (err_out) *err_out = err_buf[0] ? std::string(err_buf) : ("rc=" + std::to_string(rc));
      return false;
    }
    return true;
  }

 private:

  bool PlayerCarMovedFarFromPrimed() const {
    if (!has_primed_focus_.load(std::memory_order_acquire)) return false;
    auto* ks = rex::system::kernel_state();
    auto* mem = ks ? ks->memory() : nullptr;
    if (!mem) return false;
    const uint32_t holder = ReadGuestPtr(mem, FH1_ADDR(0x832DF024u), 8u);
    const uint32_t manager = holder ? ReadGuestPtr(mem, holder + 4u, 56u) : 0u;
    const uint32_t world = manager ? ReadGuestPtr(mem, manager + 4u, 0x104u) : 0u;
    if (!world) return false;
    const uint32_t begin = ReadBeU32(mem, world + 128u);
    const uint32_t end = ReadBeU32(mem, world + 132u);
    if (end <= begin || end - begin > 4u * 64u || !GuestReadable(mem, begin, end - begin)) {
      return false;
    }
    constexpr uint32_t kBodyCgOfs = pinyon_shift::fh1::kTitleUpdateV4 ? 0x4EE0u : 0x4EA0u;
    for (uint32_t entry = begin; entry < end; entry += 4u) {
      const uint32_t car = ReadGuestPtr(mem, entry, 12448u);
      if (!car) continue;
      if (ReadBeU32(mem, car + 11728u) != 0u) continue;
      const uint32_t dyn = ReadGuestPtr(mem, car + 0x2D90u, 3936u);
      if (!dyn) return false;
      const uint32_t body = dyn - 0xAD0u;
      if (!GuestReadable(mem, body + kBodyCgOfs, 12u)) return false;
      const double fx = double(ReadBeF32(mem, body + kBodyCgOfs));
      const double fz = double(ReadBeF32(mem, body + kBodyCgOfs + 8u));
      if (!std::isfinite(fx) || !std::isfinite(fz) || std::hypot(fx, fz) <= 2.0) return false;
      const double px = last_primed_x_.load(std::memory_order_relaxed);
      const double pz = last_primed_z_.load(std::memory_order_relaxed);
      return std::hypot(fx - px, fz - pz) > 250.0;
    }
    return false;
  }

  void MaybeReleaseHeldLoadingScreen() {
    uint32_t renderer = held_loading_renderer_.load(std::memory_order_acquire);
    if (!renderer) return;
    const uint64_t start_ns = held_loading_start_ns_.load(std::memory_order_acquire);
    const uint64_t prime_ns = held_prime_start_ns_.load(std::memory_order_acquire);
    const uint64_t now_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                         std::chrono::steady_clock::now().time_since_epoch())
                                         .count());
    bool ready = scene_primed_.load(std::memory_order_acquire);
    // If a post-boot loading screen has not moved the player >250 m or changed mode within
    // 1.2 s (e.g., race retry at the same grid), disarm the teleport wait so ProbeGuestSpawnForPriming
    // immediately confirms readiness (0 ms when already within 250 m) and releases the screen.
    if (!ready && loading_reprime_armed_.load(std::memory_order_acquire) &&
        !prime_running_.load(std::memory_order_acquire) && (now_ns > start_ns) &&
        (now_ns - start_ns >= 1'200'000'000ull)) {
      loading_reprime_armed_.store(false, std::memory_order_release);
    }
    const bool prime_cap = (prime_ns != 0ull) && (now_ns > prime_ns) &&
                           (now_ns - prime_ns >= 10'000'000'000ull);
    const bool outer_cap = (now_ns > start_ns) && (now_ns - start_ns >= 15'000'000'000ull);
    // Catch save-spawn teleport before releasing the loading screen: FH1 can spawn the car at
    // the default Festival origin while loading, then snap it to the saved free-roam position.
    // Re-prime behind the loading screen so the player never sees Xenos 3D before Native.
    if (ready && !prime_cap && !outer_cap && PlayerCarMovedFarFromPrimed()) {
      scene_primed_.store(false, std::memory_order_release);
      ProbeGuestSpawnForPriming();
      return;
    }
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
        bool prime_failed = false;
        for (int attempt = 0; attempt < 1500 && !shutting_down_.load(std::memory_order_acquire);
             ++attempt) {
          {
            // Yield to ExecuteRecord when ctx_mutex_ is busy instead of stalling
            // active 144 Hz frame recording on background prime polls, and finalize
            // reset_auto_exposure in the same critical section when ready != 0.
            std::unique_lock<std::mutex> cl(ctx_mutex_, std::try_to_lock);
            if (!cl.owns_lock()) {
              std::this_thread::sleep_for(std::chrono::milliseconds(2));
              continue;
            }
            if (!ctx_) {
              prime_failed = true;
              break;
            }
            if (!api_.prime_spawn) {
              active_world_name_ = wname;
              ready = 1u;
              scene_primed_.store(true, std::memory_order_release);
              break;
            }
            has_prime_api = true;
            if (api_.prime_spawn(ctx_, wname.c_str(), fx, fz, car_id,
                                 mname.empty() ? nullptr : mname.c_str(), stable_id, &ready, err,
                                 sizeof(err)) != 0) {
              REXLOG_WARN("ForzaTech prime_spawn failed ({}): {}", wname, err);
              prime_failed = true;
              break;
            }
            if (ready != 0u) {
              const size_t at = wname.find('@');
              active_world_name_ = (at != std::string::npos) ? wname.substr(0, at) : wname;
              if (api_.reset_auto_exposure) api_.reset_auto_exposure(ctx_);
              if (std::isfinite(fx) && std::isfinite(fz) && std::hypot(fx, fz) > 2.0) {
                last_primed_x_.store(fx, std::memory_order_relaxed);
                last_primed_z_.store(fz, std::memory_order_relaxed);
                has_primed_focus_.store(true, std::memory_order_release);
              }
              loading_reprime_armed_.store(false, std::memory_order_release);
              scene_primed_.store(true, std::memory_order_release);
            }
          }
          if (ready != 0u) break;
          std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        if (has_prime_api && !shutting_down_.load(std::memory_order_acquire)) {
          const double prime_ms =
              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                  .count();
          REXLOG_INFO("ForzaTech prime_spawn complete ({} @{:.1f},{:.1f}, ready={}) in {:.1f} ms{}",
                      wname, fx, fz, ready != 0u, prime_ms,
                      (ready != 0u && err[0] != '\0') ? fmt::format(" [{}]", err) : std::string());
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

  bool RunPhase1Create(const rex::system::NativeVulkanDeviceInfo& dev_copy, bool defer_3d,
                       RenderApi& out_api, ShiftRenderContext*& out_ctx,
                       ShiftNativeGraphicsDesc& out_gfx, NativeFrameSizing& out_prewarm_sz,
                       double& out_create_ms) {
    if (!out_api.Load()) return false;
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
    desc.enabled_features = dev_copy.enabled_feature_bits | (defer_3d ? kShiftVkFeatDefer3dInit : 0u);
    desc.msaa = EffectiveNativeMsaa();
    desc.shadow_size = REXCVAR_GET(pinyon_shift_native_renderer_shadow_size);
    desc.shadow_cascades = REXCVAR_GET(pinyon_shift_native_renderer_shadow_cascades);
    desc.anisotropy = float(REXCVAR_GET(pinyon_shift_native_anisotropy));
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

    out_ctx = nullptr;
    char err[512]{};
    const auto create_t0 = std::chrono::steady_clock::now();
    if (out_api.create(&desc, &out_ctx, err, sizeof(err)) != 0 || !out_ctx) {
      REXLOG_ERROR("ForzaTech native renderer create failed: {}", err);
      out_api.Unload();
      return false;
    }
    out_create_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - create_t0)
            .count();
    out_prewarm_sz = ComputeInitialPrewarmSizing();
    if (g_native_live_render_w.load(std::memory_order_relaxed) == 0u) {
      g_native_live_render_w.store(out_prewarm_sz.render_w, std::memory_order_relaxed);
      g_native_live_render_h.store(out_prewarm_sz.render_h, std::memory_order_relaxed);
      g_native_live_output_w.store(out_prewarm_sz.display_w, std::memory_order_relaxed);
      g_native_live_output_h.store(out_prewarm_sz.display_h, std::memory_order_relaxed);
    }
    out_gfx = BuildNativeGraphicsDesc();
    if (out_api.set_graphics) {
      if (out_api.set_graphics(out_ctx, &out_gfx, err, sizeof(err)) != 0) {
        REXLOG_WARN("ForzaTech init set_graphics warning: {}", err);
      }
    }
    {
      std::lock_guard<std::mutex> lock(fmv_mutex_);
      fmv_ctx_ = out_ctx;
      fmv_open_file_ = out_api.fmv_open_file;
      fmv_close_ = out_api.fmv_close;
      fmv_update_ = out_api.fmv_update;
      fmv_read_audio_stereo_ = out_api.fmv_read_audio_stereo;
      fmv_record_frame_ = out_api.fmv_record_frame;
      if (!pending_fmv_guest_path_.empty()) {
        const std::string pending = std::move(pending_fmv_guest_path_);
        pending_fmv_guest_path_.clear();
        (void)TryOpenNativeFmvLocked(pending);
      }
    }
    return true;
  }

  void RunPhase2MountAndPrewarm(const RenderApi& local_api, ShiftRenderContext* local_ctx,
                                const MountConfig& mount_copy,
                                const NativeFrameSizing& prewarm_sz, double create_ms,
                                std::chrono::steady_clock::time_point init_t0) {
    char err[512]{};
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
      mdesc.title_id = SHIFT_TITLE_FH1;
      mdesc.game_id = "fh1";
      mdesc.game_root = game_u8.c_str();
      mdesc.tu_path = tu_u8.empty() ? nullptr : tu_u8.c_str();
      mdesc.dlc_dir = dlc_u8.empty() ? nullptr : dlc_u8.c_str();
      mdesc.mod_root_count = uint32_t(mod_ptrs.size());
      for (uint32_t i = 0; i < mdesc.mod_root_count; ++i) mdesc.mod_roots[i] = mod_ptrs[i];
      mdesc.world_name = local_api.prime_spawn ? nullptr : "colorado";
      mdesc.stream_radius_m = 0.0f;
      mdesc.tod_index = 0u;
      const auto mount_t0 = std::chrono::steady_clock::now();
      if (local_api.mount_content(local_ctx, &mdesc, err, sizeof(err)) != 0) {
        REXLOG_WARN("ForzaTech content mount warning ({}): {}", game_u8, err);
      } else {
        const double mount_ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - mount_t0)
                .count();
        REXLOG_INFO(
            "ForzaTech native renderer mounted FH1 content from {} (async, create={:.1f} ms, mount={:.1f} ms)",
            game_u8, create_ms, mount_ms);
      }
      if (!shutting_down_.load(std::memory_order_acquire)) {
        const auto prewarm_t0 = std::chrono::steady_clock::now();
        // Phase-1 UI4 frames often run for several seconds during async content mount
        // and already populate g_native_live_output_{w,h} with the true swapchain size
        // (e.g. 2400x1504 on Astra). Recompute prewarm sizing from that live surface so
        // prewarm allocates the exact driving render target (e.g. 1800x1128) instead of
        // a 960x540 placeholder that forces a 500 ms wait_idle + resize on frame 1 of 3D.
        NativeFrameSizing eff_prewarm = prewarm_sz;
        const uint32_t live_ow = g_native_live_output_w.load(std::memory_order_relaxed);
        const uint32_t live_oh = g_native_live_output_h.load(std::memory_order_relaxed);
        if (live_ow >= 640u && live_oh >= 360u &&
            (live_ow != prewarm_sz.display_w || live_oh != prewarm_sz.display_h)) {
          rex::system::NativePreSwapRequest live_req{};
          live_req.width = live_ow;
          live_req.height = live_oh;
          live_req.display_surface_width = live_ow;
          live_req.display_surface_height = live_oh;
          eff_prewarm =
              ComputeNativeFrameSizing(live_req, REXCVAR_GET(pinyon_shift_native_renderer_compare));
        }
        const uint32_t pw = eff_prewarm.render_w;
        const uint32_t ph = eff_prewarm.render_h;
        const uint8_t want_mv =
            (IsTemporalUpscalerActive() || IsMotionFrameGenActive()) ? 1u : 0u;
        if (local_api.prewarm_ex) {
          (void)local_api.prewarm_ex(local_ctx, pw, ph,
                                     uint32_t(VK_FORMAT_A2B10G10R10_UNORM_PACK32), want_mv, err,
                                     sizeof(err));
        } else if (local_api.prewarm) {
          (void)local_api.prewarm(local_ctx, pw, ph,
                                  uint32_t(VK_FORMAT_A2B10G10R10_UNORM_PACK32), err, sizeof(err));
        }
        const double prewarm_ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - prewarm_t0)
                .count();
        const double total_ms =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - init_t0)
                .count();
        REXLOG_INFO("ForzaTech native renderer ready (prewarm {}x{}={:.1f} ms, total={:.1f} ms)",
                    pw, ph, prewarm_ms, total_ms);
      }
    }
  }

  void StartSplitPhaseInit(const rex::system::NativeVulkanDeviceInfo& dev_copy,
                           const MountConfig& mount_copy) {
    const auto init_t0 = std::chrono::steady_clock::now();
    RenderApi local_api{};
    ShiftRenderContext* local_ctx = nullptr;
    ShiftNativeGraphicsDesc init_gfx{};
    NativeFrameSizing prewarm_sz{};
    double create_ms = 0.0;
    if (!RunPhase1Create(dev_copy, /*defer_3d=*/true, local_api, local_ctx, init_gfx, prewarm_sz,
                         create_ms)) {
      init_started_.store(false, std::memory_order_release);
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
    g_phase1_ready.store(true, std::memory_order_release);
    const bool ui4_ready = IsNativeUi4ExecutorReady();
    ui4_bridge::Ui4PassiveBridge::Instance().SetNativeExecutorReady(ui4_ready);
    if (ui4_ready && ui4_bridge::Ui4PassiveBridge::Instance().IsNativeElideEnabled()) {
      SetBypassState(true, true);
    }
    REXLOG_INFO(
        "ForzaTech Phase 1 ready (UI4+FMV active in {:.1f} ms); mounting 3D content asynchronously",
        create_ms);
    std::lock_guard<std::mutex> lock(mutex_);
    if (shutting_down_.load(std::memory_order_acquire)) return;
    init_thread_ = std::thread([this, local_api, local_ctx, mount_copy, prewarm_sz, create_ms,
                                init_t0]() {
      RunPhase2MountAndPrewarm(local_api, local_ctx, mount_copy, prewarm_sz, create_ms, init_t0);
      if (shutting_down_.load(std::memory_order_acquire)) return;
      g_renderer_ready.store(true, std::memory_order_release);
      ui4_bridge::Ui4PassiveBridge::Instance().SetNativeExecutorReady(IsNativeUi4ExecutorReady());
      const int32_t queued_car = pending_prewarm_car_id_.exchange(0, std::memory_order_acq_rel);
      if (queued_car > 0) {
        PrewarmPlayerCar(queued_car, nullptr, 0u);
      }
    });
  }

  void InitRendererBackground(const rex::system::NativeVulkanDeviceInfo& dev_copy,
                              const MountConfig& mount_copy) {
    const auto init_t0 = std::chrono::steady_clock::now();
    RenderApi local_api{};
    ShiftRenderContext* local_ctx = nullptr;
    ShiftNativeGraphicsDesc init_gfx{};
    NativeFrameSizing prewarm_sz{};
    double create_ms = 0.0;
    if (!RunPhase1Create(dev_copy, /*defer_3d=*/false, local_api, local_ctx, init_gfx, prewarm_sz,
                         create_ms)) {
      return;
    }
    RunPhase2MountAndPrewarm(local_api, local_ctx, mount_copy, prewarm_sz, create_ms, init_t0);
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
    g_phase1_ready.store(true, std::memory_order_release);
    g_renderer_ready.store(true, std::memory_order_release);
    ui4_bridge::Ui4PassiveBridge::Instance().SetNativeExecutorReady(
        IsNativeUi4ExecutorReady());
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
    desc.anisotropy = float(REXCVAR_GET(pinyon_shift_native_anisotropy));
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
      mdesc.title_id = SHIFT_TITLE_FH1;
      mdesc.game_id = "fh1";
      mdesc.game_root = game_u8.c_str();
      mdesc.tu_path = tu_u8.empty() ? nullptr : tu_u8.c_str();
      mdesc.dlc_dir = dlc_u8.empty() ? nullptr : dlc_u8.c_str();
      mdesc.mod_root_count = uint32_t(mod_ptrs.size());
      for (uint32_t i = 0; i < mdesc.mod_root_count; ++i) mdesc.mod_roots[i] = mod_ptrs[i];
      mdesc.world_name = "colorado";
      mdesc.stream_radius_m = 0.0f;
      mdesc.tod_index = 0u;
      if (api_.mount_content(ctx_, &mdesc, err, sizeof(err)) != 0) {
        REXLOG_WARN("ForzaTech content mount warning ({}): {}", game_u8, err);
      } else {
        REXLOG_INFO("ForzaTech native renderer mounted FH1 content from {}", game_u8);
      }
    }
    if (session_recording_.load(std::memory_order_acquire) && api_.set_session_recording) {
      api_.set_session_recording(ctx_, 1u);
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
    for (auto& t : hud_targets_) {
      if (t.view && vkDestroyImageView_) vkDestroyImageView_(dev, t.view, nullptr);
      if (t.image && vkDestroyImage_) vkDestroyImage_(dev, t.image, nullptr);
      if (t.memory && vkFreeMemory_) vkFreeMemory_(dev, t.memory, nullptr);
      t = {};
    }
  }

  bool EnsureTargetLocked(TargetSlot& t, uint32_t w, uint32_t h,
                          VkFormat format = VK_FORMAT_A2B10G10R10_UNORM_PACK32) {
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
    ici.format = format;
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
    ivci.format = format;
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
    const SceneSnapshot* snap_ptr = nullptr;
    SceneSnapshot snap{};
    TargetSlot target{};
    TargetSlot hud_target{};
    bool want_motion = false;
    bool is_fmv = false;
    bool draw_native_hud = false;
    bool separate_hud_overlay = false;
    bool ui4_owns_hud = false;
    bool hud_only_diff = false;
    bool ui4_lockstep_exact = false;
    uint64_t ui4_frame_seq = 0u;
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
    g_native_fmv_guest_poll_seen.store(false, std::memory_order_release);
    g_native_fmv_last_poll_ns.store(0u, std::memory_order_release);
    pending_fmv_guest_path_.clear();
    active_fmv_host_path_.clear();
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
    if (g_native_fmv_active.load(std::memory_order_acquire) &&
        !g_native_fmv_finished.load(std::memory_order_acquire) &&
        active_fmv_host_path_ == host_u8) {
      return true;  // Deduplicate repeated guest open calls for the active FMV.
    }
    char err[256]{};
    if (fmv_open_file_(fmv_ctx_, host_u8.c_str(), "EN", 1280u, 720u, 0u, err, sizeof(err)) != 0) {
      REXLOG_WARN("ForzaTech native FMV open failed ({}): {}", host_u8, err);
      return false;
    }
    active_fmv_host_path_ = host_u8;
    g_native_fmv_finished.store(false, std::memory_order_release);
    g_native_fmv_guest_poll_seen.store(false, std::memory_order_release);
    g_native_fmv_last_poll_ns.store(0u, std::memory_order_release);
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
    const SceneSnapshot& psnap = p.snap_ptr ? *p.snap_ptr : p.snap;
    const bool phase2_active = g_renderer_ready.load(std::memory_order_acquire);
    if (phase2_active && !p.hud_only_diff) {
      SyncHotReloadAndLiveryLocked(psnap);
    }
    const auto t_sync1 = std::chrono::steady_clock::now();
    if (phase2_active && !p.hud_only_diff &&
        (p.exposure_reset || reset_exposure_on_reentry_.exchange(false, std::memory_order_acq_rel)) &&
        api_.reset_auto_exposure) {
      api_.reset_auto_exposure(ctx_);
    }
    ShiftFrameDesc fd{};
    fd.frame_seq = psnap.seq;
    std::memcpy(fd.view_proj_d, psnap.view_proj_d, sizeof(fd.view_proj_d));
    std::memcpy(fd.eye_d, psnap.eye_d, sizeof(fd.eye_d));
    fd.near_plane = psnap.near_plane;
    fd.far_plane = psnap.far_plane;
    fd.proj00 = psnap.proj00;
    fd.proj11 = psnap.proj11;
    if (p.target.width > 0u && p.target.height > 0u) {
      fd.jitter_uv_x = p.jitter_x / float(p.target.width);
      fd.jitter_uv_y = p.jitter_y / float(p.target.height);
    }
    // Advance real_time_sec continuously on every presented host frame (144 Hz smooth)
    // when unpaused so animated props, flags, foliage, and crowds never step at 30 Hz.
    const bool live_preview = IsHostUiLivePreview();
    const bool effective_paused = psnap.is_paused && !live_preview;
    const auto anim_now = std::chrono::steady_clock::now();
    float smooth_dt = psnap.dt_sec;
    if (has_host_anim_clock_ && !effective_paused && !psnap.is_rewinding) {
      const float host_dt = std::clamp(
          std::chrono::duration<float>(anim_now - last_host_anim_tp_).count(), 0.001f, 0.1f);
      host_anim_time_s_ += host_dt;
      smooth_dt = host_dt;
    } else if (!has_host_anim_clock_) {
      host_anim_time_s_ = psnap.real_time_sec;
      has_host_anim_clock_ = true;
    }
    last_host_anim_tp_ = anim_now;
    fd.time_of_day_sec = psnap.time_of_day_sec;
    fd.tod_preset_b_active = psnap.tod_preset_b_active;
    fd.tod_index = 0u;
    fd.real_time_sec = host_anim_time_s_;
    fd.dt_sec = smooth_dt;
    fd.tunnel_blend = psnap.tunnel_blend;
    std::memcpy(fd.screen_fade_rgba, psnap.screen_fade_rgba, sizeof(fd.screen_fade_rgba));
    fd.is_paused = effective_paused ? 1u : 0u;
    fd.is_showroom = psnap.is_showroom ? 1u : 0u;
    fd.want_motion_vectors = p.want_motion ? 1u : 0u;
    fd.track_id = psnap.track_id;
    fd.game_mode = psnap.game_mode;
    fd.camera_mode = psnap.camera_mode;
    fd.is_rewinding = psnap.is_rewinding ? 1u : 0u;
    fd.race_started = psnap.race_started ? 1u : 0u;
    if (psnap.is_showroom) {
      fd.gameplay_phase = SHIFT_GAMEPLAY_PHASE_SHOWROOM;
    } else if (psnap.is_cutscene) {
      fd.gameplay_phase = SHIFT_GAMEPLAY_PHASE_CUTSCENE;
    } else if (psnap.camera_mode == 6u) {
      fd.gameplay_phase = SHIFT_GAMEPLAY_PHASE_PHOTO_MODE;
    } else if (psnap.game_mode == 3u || psnap.game_mode == 18u || psnap.game_mode == 20u) {
      fd.gameplay_phase =
          psnap.race_started ? SHIFT_GAMEPLAY_PHASE_RACING : SHIFT_GAMEPLAY_PHASE_PRERACE_GRID;
    } else {
      fd.gameplay_phase = SHIFT_GAMEPLAY_PHASE_FREEROAM;
    }
    if (api_.trigger_world_vfx && (psnap.game_mode == 3u || psnap.game_mode == 18u)) {
      if (psnap.race_started && !prev_race_started_vfx_ && psnap.car_count > 0u) {
        const float up_dir[3] = {0.0f, 1.0f, 0.0f};
        if (psnap.checkpoint_count > 0u) {
          const auto& cp = psnap.checkpoints[0];
          const double pa[3] = {cp.indicator_a[0], cp.indicator_a[1], cp.indicator_a[2]};
          const double pb[3] = {cp.indicator_b[0], cp.indicator_b[1], cp.indicator_b[2]};
          api_.trigger_world_vfx(ctx_, 1u, pa, up_dir, 1.0f);
          api_.trigger_world_vfx(ctx_, 1u, pb, up_dir, 1.0f);
          api_.trigger_world_vfx(ctx_, 2u, pa, up_dir, 1.0f);
          api_.trigger_world_vfx(ctx_, 2u, pb, up_dir, 1.0f);
        } else {
          api_.trigger_world_vfx(ctx_, 1u, psnap.cars[0].position, up_dir, 1.0f);
        }
      }
      prev_race_started_vfx_ = psnap.race_started;
    } else {
      prev_race_started_vfx_ = false;
    }
    uint8_t pfx = 0u;
    const bool nextgen_active = (applied_quality_ == SHIFT_RENDER_QUALITY_NEXTGEN ||
                                 applied_quality_ == kShiftQualityRetailNextGen);
    if ((!nextgen_active && REXCVAR_GET(disable_motion_blur)) ||
        REXCVAR_GET(pinyon_shift_native_velocity_blur) == 0u ||
        psnap.suppress_motion_blur || psnap.is_paused || psnap.is_rewinding || psnap.is_showroom) {
      pfx |= SHIFT_POST_FX_DISABLE_MOTION_BLUR;
    }
    if (!REXCVAR_GET(pinyon_shift_native_bloom)) pfx |= SHIFT_POST_FX_DISABLE_BLOOM;
    if (!REXCVAR_GET(pinyon_shift_native_dof)) pfx |= SHIFT_POST_FX_DISABLE_DOF;
    if (p.want_motion) pfx |= SHIFT_POST_FX_TEMPORAL_UPSCALER;
    if (p.camera_cut) pfx |= SHIFT_POST_FX_CAMERA_CUT;
    fd.post_fx_flags = pfx;
    fd.hud_only_diff_mode =
        ResolveHudOnlyDiffMode(p.hud_only_diff, p.separate_hud_overlay, p.ui4_owns_hud);
    fd.race_time_s = psnap.race_time_s;
    fd.rearview_mirror_enabled =
        (psnap.camera_mode == 2u || (psnap.rearview_mirror_enabled && p.draw_native_hud)) ? 1u : 0u;
    std::memcpy(fd.mirror_vp, psnap.mirror_vp, sizeof(fd.mirror_vp));
    std::memcpy(fd.mirror_eye, psnap.mirror_eye, sizeof(fd.mirror_eye));
    fd.car_count = psnap.car_count;
    fd.cars = psnap.cars;
    fd.checkpoint_count = psnap.checkpoint_count;
    fd.checkpoints = psnap.checkpoints;
    fd.driving_line_vertex_count = psnap.driving_line_count;
    fd.driving_line_vertices = psnap.driving_line;
    fd.animated_object_count = psnap.animated_object_count;
    fd.animated_objects = psnap.animated_objects;
    fd.anim_bone_count = psnap.anim_bone_count;
    fd.anim_bones = psnap.anim_bones;
    fd.smashable_body_count = psnap.smashable_body_count;
    fd.smashable_bodies = psnap.smashable_bodies;
    fd.guest_smashables_authoritative = psnap.guest_smashables_authoritative ? 1u : 0u;
    fd.wristband_tier = g_wristband_tier.load(std::memory_order_relaxed);
    fd.hidden_world_object_count = psnap.hidden_world_object_count;
    fd.hidden_world_objects = psnap.hidden_world_objects;
    fd.frame_flags = psnap.frame_flags;
    fd.crowd_spectator_count = psnap.crowd_spectator_count;
    fd.crowd_spectators = psnap.crowd_spectators;
    fd.crowd_layout_hash = psnap.crowd_layout_hash;
    fd.skid_quad_count = psnap.skid_quads_ptr ? std::min(psnap.skid_quad_count, uint32_t(psnap.skid_quads_ptr->size())) : 0u;
    fd.skid_quads = (fd.skid_quad_count > 0u) ? psnap.skid_quads_ptr->data() : nullptr;
    fd.skid_layout_hash = psnap.skid_layout_hash;
    fd.particle_emitter_count = psnap.particle_emitter_count;
    fd.particle_emitters = psnap.particle_emitters;
    fd.particle_count = psnap.particle_count;
    fd.particles = psnap.particles;
    fd.particle_layout_hash = psnap.particle_layout_hash;
    fd.hidden_world_oid_count = psnap.hidden_world_oid_count;
    fd.hidden_world_oids = psnap.hidden_world_oids;
    fd.hidden_world_oids_hash = psnap.hidden_world_oids_hash;
    fd.auth_lighting = psnap.auth_lighting.valid ? &psnap.auth_lighting : nullptr;
    ShiftDrivingHudState hud_local{};
    if (p.draw_native_hud) {
      hud_local = psnap.hud;
      hud_local.blips = psnap.hud_blips;
      hud_local.leaderboard = psnap.hud_leaderboard;
      hud_local.gps_route = psnap.hud_gps_route;
      hud_local.gps_route_count = psnap.hud_gps_route_count;
      hud_local.barn_find_zones = psnap.hud_barn_find_zones;
      hud_local.barn_find_zone_count = psnap.hud_barn_find_zone_count;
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
    bool ui4_stream_submitted = false;
    const bool suppress_guest_ui4 =
        g_host_ui_suppress_guest_ui4.load(std::memory_order_acquire) && !p.ui4_lockstep_exact;
    if (api_.submit_ui4_stream && suppress_guest_ui4) {
      ShiftUi4FixedFuncCommandStream empty_stream{};
      empty_stream.abi_version = SHIFT_UI4_STREAM_ABI_VERSION;
      char ui4_err[256]{};
      if (api_.submit_ui4_stream(ctx_, &empty_stream, ui4_err, sizeof(ui4_err)) == 0) {
        ui4_stream_submitted = true;
      }
    } else if (api_.submit_ui4_stream) {
      ShiftUi4FixedFuncCommandStream ui4_copy{};
      std::vector<uint8_t> ui4_bytes_copy;
      const uint64_t max_empty_carry =
          (p.hud_only_diff && !p.ui4_lockstep_exact)
              ? Ui4StreamLatchRing<ShiftUi4FixedFuncCommandStream>::kMaxLoadingEmptyCarryFrames
              : Ui4StreamLatchRing<ShiftUi4FixedFuncCommandStream>::kMaxFreeRunEmptyCarryFrames;
      const bool have_ui4 = ui4_stream_latch_.SelectForFrame(
          p.ui4_frame_seq, p.ui4_lockstep_exact, ui4_copy, ui4_bytes_copy, max_empty_carry);
      if (have_ui4) {
        char ui4_err[256]{};
        const int u_rc = api_.submit_ui4_stream(ctx_, &ui4_copy, ui4_err, sizeof(ui4_err));
        if (u_rc != 0) {
          REXLOG_WARN("ForzaTech shift_render_submit_ui4_stream failed (rc={}): {}", u_rc, ui4_err);
        } else {
          ui4_stream_submitted = true;
        }
      }
      if (p.ui4_lockstep_exact) {
        const auto ls = ui4_stream_latch_.Stats();
        const uint64_t total_sel = ls.exact_hits + ls.older_fallbacks + ls.misses;
        if (total_sel > 0u && (total_sel == 1u || (total_sel % 120u) == 0u ||
                               (!have_ui4 && ls.future_rejected > 0u && (ls.future_rejected % 30u) == 1u))) {
          REXLOG_INFO(
              "Ui4Latch (lockstep req={}): pub={} exact={} older={} future_rej={} miss={}",
              p.ui4_frame_seq, ls.published, ls.exact_hits, ls.older_fallbacks,
              ls.future_rejected, ls.misses);
        }
      }
    }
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
      if (!suppress_guest_ui4 &&
          ShouldRecordSeparateLegacyHudOverlay(p.separate_hud_overlay, ui4_stream_submitted) &&
          api_.record_hud_overlay && p.hud_target.image && p.hud_target.view) {
        ShiftRenderTargetDesc hud_td{};
        hud_td.cmd = vk_cmd;
        hud_td.color_image = reinterpret_cast<ShiftVkObject>(p.hud_target.image);
        hud_td.color_view = reinterpret_cast<ShiftVkObject>(p.hud_target.view);
        hud_td.color_format = uint32_t(VK_FORMAT_R8G8B8A8_UNORM);
        hud_td.color_final_layout = uint32_t(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        hud_td.width = p.hud_target.width;
        hud_td.height = p.hud_target.height;
        char hud_err[256]{};
        if (api_.record_hud_overlay(ctx_, &fd, &hud_td, hud_err, sizeof(hud_err)) != 0) {
          REXLOG_WARN("ForzaTech record_hud_overlay failed: {}", hud_err);
        }
      }
      pinyon_shift::diagnostics::NativeRecordSample ns{};
      ns.frame_seq = psnap.seq;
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
      static const bool log_gpu_stages = []() {
        const char* v = std::getenv("SHIFT_GPU_STAGE_LOG");
        return v && v[0] == '1';
      }();
      if (log_gpu_stages) {
        static uint32_t s_stage_n = 0u;
        if ((++s_stage_n % 120u) == 0u) {
          ShiftRenderDebugStats dbg{};
          if (api_.get_debug_stats && ctx_) api_.get_debug_stats(ctx_, &dbg);
          std::string line;
          char buf[192];
          std::snprintf(buf, sizeof(buf),
                        "GPU_STAGES total=%.2fms cpu=%.2fms res=%ux%u draws=%u/%u hiz=%u sh=%u tris=%u chunks=%u |",
                        info.gpu_frame_ms, info.cpu_ms.total_ms, dbg.render_w, dbg.render_h,
                        dbg.draws_drawn, dbg.resident_draws, dbg.hiz_culled, dbg.shadow_draws,
                        dbg.world_triangles, dbg.world_chunks);
          line = buf;
          for (uint32_t pi = 0; pi < info.gpu_pass_count; ++pi) {
            std::snprintf(buf, sizeof(buf), " %s=%.2f", info.gpu_passes[pi].name, info.gpu_passes[pi].gpu_ms);
            line += buf;
          }
          REXLOG_INFO("{}", line);
        }
      }
      if (info.cpu_ms.total_ms >= 15.0f || ns.mutex_wait_ms >= 5.0f || ns.livery_sync_ms >= 5.0f) {
        REXLOG_WARN(
            "ForzaTech slow record f={}: total={:.2f}ms tod={:.2f} stream={:.2f} car={:.2f} "
            "wl={:.2f} hud={:.2f} vk={:.2f} mtx={:.2f} liv={:.2f} chunks={} {}",
            psnap.seq, info.cpu_ms.total_ms, info.cpu_ms.tod_lut_ms, info.cpu_ms.stream_poll_ms,
            info.cpu_ms.car_drain_ms, info.cpu_ms.world_life_ms, info.cpu_ms.hud_build_ms,
            info.cpu_ms.vk_record_ms, ns.mutex_wait_ms, ns.livery_sync_ms,
            info.loaded_world_chunks, err);
      }
      if (last_live_frame_tp_.time_since_epoch().count() != 0) {
        const float dt = std::chrono::duration<float>(anim_now - last_live_frame_tp_).count();
        if (dt > 0.0005f && dt < 1.0f) {
          const float inst_fps = 1.0f / dt;
          const float alpha = 1.0f - std::exp(-dt / 0.25f);
          const float prev_fps = live_fps_ema_.load(std::memory_order_relaxed);
          live_fps_ema_.store(
              prev_fps > 0.1f ? (prev_fps + (inst_fps - prev_fps) * alpha) : inst_fps,
              std::memory_order_relaxed);
          if (info.gpu_frame_ms > 0.0f) {
            const float prev_gpu = live_gpu_ms_ema_.load(std::memory_order_relaxed);
            live_gpu_ms_ema_.store(
                prev_gpu > 0.01f ? (prev_gpu + (info.gpu_frame_ms - prev_gpu) * alpha)
                                 : info.gpu_frame_ms,
                std::memory_order_relaxed);
          }
        }
      }
      last_live_frame_tp_ = anim_now;
      if (api_.get_debug_stats) {
        const uint64_t now_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                             std::chrono::steady_clock::now().time_since_epoch())
                                             .count());
        const uint64_t active_until = debug_overlay_active_until_ns_.load(std::memory_order_relaxed);
        const bool need_initial = !has_debug_stats_atomic_.load(std::memory_order_relaxed);
        const bool need_once = poll_stats_once_.exchange(false, std::memory_order_acq_rel);
        const bool overlay_vis = debug_overlay_visible_.load(std::memory_order_relaxed) ||
                                 g_host_ui_live_preview.load(std::memory_order_relaxed) ||
                                 pinyon_shift::diagnostics::IsCpuProfilerEnabled();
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
    const bool live_preview = IsHostUiLivePreview();
    if (!has_applied_gfx_desc_ || live_preview || (++gfx_poll_counter_ & 3u) == 0u) {
      const ShiftNativeGraphicsDesc gfx = BuildNativeGraphicsDesc();
      const bool differs =
          !has_applied_gfx_desc_ ||
          GetShiftXb1AssetMask(gfx) != GetShiftXb1AssetMask(applied_gfx_desc_) ||
          std::memcmp(&gfx, &applied_gfx_desc_, sizeof(gfx)) != 0;
      if (!differs) {
        has_pending_gfx_desc_ = false;
      } else {
        const uint64_t now_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                             std::chrono::steady_clock::now().time_since_epoch())
                                             .count());
        const uint64_t kGfxDebounceNs = live_preview ? 100'000'000ull : 300'000'000ull;
        bool ready_to_apply = !has_applied_gfx_desc_;
        if (!ready_to_apply) {
          if (!has_pending_gfx_desc_ ||
              std::memcmp(&gfx, &pending_gfx_desc_, sizeof(gfx)) != 0) {
            pending_gfx_desc_ = gfx;
            has_pending_gfx_desc_ = true;
            pending_gfx_changed_ns_ = now_ns;
          } else if (now_ns - pending_gfx_changed_ns_ >= kGfxDebounceNs) {
            ready_to_apply = true;
          }
        }
        if (ready_to_apply) {
          has_pending_gfx_desc_ = false;
          const bool need_idle =
              !has_applied_gfx_desc_ || gfx.msaa != applied_gfx_desc_.msaa ||
              gfx.shadow_size != applied_gfx_desc_.shadow_size ||
              gfx.shadow_cascades != applied_gfx_desc_.shadow_cascades ||
              gfx.texture_cap != applied_gfx_desc_.texture_cap ||
              gfx.rt_mode != applied_gfx_desc_.rt_mode ||
              gfx.ssr != applied_gfx_desc_.ssr || gfx.ssao != applied_gfx_desc_.ssao ||
              gfx.contact_shadows != applied_gfx_desc_.contact_shadows ||
              gfx.volumetric_fog != applied_gfx_desc_.volumetric_fog ||
              gfx.velocity_blur != applied_gfx_desc_.velocity_blur ||
              gfx.hdr_aa_mode != applied_gfx_desc_.hdr_aa_mode ||
              gfx.quality_preset != applied_gfx_desc_.quality_preset ||
              GetShiftXb1AssetMask(gfx) != GetShiftXb1AssetMask(applied_gfx_desc_) ||
              std::fabs(gfx.anisotropy - applied_gfx_desc_.anisotropy) > 0.05f ||
              std::fabs(gfx.mip_bias - applied_gfx_desc_.mip_bias) > 1e-3f;
          if (api_.set_graphics) {
            if (need_idle) WaitDeviceIdleLocked();
            char err[256]{};
            if (api_.set_graphics(ctx_, &gfx, err, sizeof(err)) == 0) {
              applied_gfx_desc_ = gfx;
              has_applied_gfx_desc_ = true;
              applied_msaa_ = gfx.msaa;
              applied_shadow_size_ = gfx.shadow_size;
              applied_shadow_cascades_ = gfx.shadow_cascades;
              applied_rt_ = gfx.rt_mode;
              applied_quality_ = gfx.quality_preset;
              if (need_idle) {
                last_depth_view_.store(0u, std::memory_order_relaxed);
                last_motion_view_.store(0u, std::memory_order_relaxed);
              }
            } else {
              REXLOG_WARN("ForzaTech set_graphics failed: {}", err);
            }
          } else if (api_.set_quality &&
                     (gfx.msaa != applied_msaa_ || gfx.shadow_size != applied_shadow_size_ ||
                      gfx.shadow_cascades != applied_shadow_cascades_ ||
                      gfx.rt_mode != applied_rt_ || gfx.quality_preset != applied_quality_)) {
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
        const bool changed = (liv.has_baked != prev.has_baked || liv.generation != prev.generation ||
                              liv.base_addr != prev.base_addr ||
                              liv.data_format != prev.data_format || liv.width != prev.width ||
                              liv.height != prev.height || liv.pitch_px != prev.pitch_px ||
                              liv.tiled != prev.tiled);
        if (!changed) continue;
        if (liv.has_baked) {
          // Skip expensive CPU Xenos untiling while this car's async .carbin bake is still in flight.
          if (api_.has_car_asset && api_.has_car_asset(ctx_, liv.stable_id) == 0) continue;
          char err[256]{};
          uint32_t fmt = SHIFT_LIVERY_FMT_RGBA8;
          bool upload_ok = false;
          size_t nz_bytes = 0u;
          auto count_nz = [&](const std::vector<uint8_t>& buf) {
            size_t c = 0u;
            for (uint8_t b : buf) c += (b != 0u) ? 1u : 0u;
            return c;
          };
          if (api_.set_car_livery_blocks &&
              ExtractGuestLiveryBlocks(mem, liv, livery_scratch_, fmt)) {
            nz_bytes = count_nz(livery_scratch_);
            if (api_.set_car_livery_blocks(ctx_, liv.stable_id, livery_scratch_.data(),
                                           livery_scratch_.size(), liv.width, liv.height, fmt, err,
                                           sizeof(err)) == 0) {
              last_liveries_by_id_[liv.stable_id] = liv;
              ++uploads_this_frame;
              upload_ok = true;
            }
          } else if (api_.set_car_livery_rgba &&
                     DecodeGuestLiveryToRgba(mem, liv, livery_scratch_)) {
            nz_bytes = count_nz(livery_scratch_);
            if (api_.set_car_livery_rgba(ctx_, liv.stable_id, livery_scratch_.data(), liv.width,
                                         liv.height, err, sizeof(err)) == 0) {
              last_liveries_by_id_[liv.stable_id] = liv;
              ++uploads_this_frame;
              upload_ok = true;
            }
          }
          if (latest.is_showroom) {
            static uint32_t s_sr_livery_logs = 0u;
            if (s_sr_livery_logs < 16u) {
              ++s_sr_livery_logs;
              REXLOG_INFO(
                  "[UI4_SHOWROOM_LIVERY] stable_id=0x{:X} gen={} {}x{} fmt=0x{:02X} tiled={} "
                  "pitch={} base=0x{:08X} ok={} nz={} total={} err='{}'",
                  liv.stable_id, liv.generation, liv.width, liv.height, liv.data_format,
                  liv.tiled ? 1u : 0u, liv.pitch_px, liv.base_addr, upload_ok ? 1u : 0u, nz_bytes,
                  livery_scratch_.size(), err);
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
        const uint64_t now_ns = uint64_t(
            std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count());
        double dt = 1.0 / 60.0;
        if (has_fmv_clock_) {
          dt = std::clamp(std::chrono::duration<double>(now - last_fmv_time_).count(), 0.001, 0.1);
        }
        last_fmv_time_ = now;
        has_fmv_clock_ = true;
        uint8_t finished = 0u;
        const int32_t still_active = fmv_update_(fmv_ctx_, dt, 1u, &finished);
        const bool fmv_done = (finished != 0u) || (still_active <= 0);
        if (ShouldCloseNativeFmv(
                fmv_done, false,
                g_native_fmv_guest_poll_seen.load(std::memory_order_acquire), now_ns,
                g_native_fmv_last_poll_ns.load(std::memory_order_acquire))) {
          CloseNativeFmvLocked();
          if (fmv_done) {
            g_native_fmv_finished.store(true, std::memory_order_release);
          }
          REXLOG_INFO("ForzaTech native FMV ended (finished={})", fmv_done ? 1 : 0);
        } else {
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
      } else {
        CloseNativeFmvLocked();
      }
    }
    const uint32_t cap_st = dual_cap_state_.load(std::memory_order_acquire);
    const uint32_t cvar_compare = REXCVAR_GET(pinyon_shift_native_renderer_compare);
    const bool renderer_native = (REXCVAR_GET(pinyon_shift_native_renderer) == "native");
    const bool hold_exit = !renderer_native && cvar_compare == 0u && cap_st == 0u &&
                           (req.frame_sequence <= exit_hold_until_seq_.load(std::memory_order_acquire));
    if (!renderer_native && cvar_compare == 0u && cap_st == 0u && !hold_exit) return false;
    const bool phase2_ready = g_renderer_ready.load(std::memory_order_acquire);
    const bool phase1_ready = g_phase1_ready.load(std::memory_order_acquire);
    if (!phase2_ready && !phase1_ready) return false;
    const uint32_t wr = ring_write_.load(std::memory_order_acquire);
    const bool ui4_owns_hud =
        api_.submit_ui4_stream != nullptr &&
        pinyon_shift::native_renderer::ui4_bridge::Ui4PassiveBridge::Instance()
            .IsNativeElideEnabled();
    const bool pre_scene_ui4_lockstep = (cvar_compare != 0u || cap_st != 0u);
    const bool has_ui4_pre_scene =
        (api_.submit_ui4_stream != nullptr) &&
        (cvar_compare == 4u || cvar_compare == 5u || ui4_owns_hud) &&
        ui4_stream_latch_.HasFrame(req.frame_sequence, pre_scene_ui4_lockstep);
    const bool latest_ring_valid_3d =
        (wr > 0u) && ring_[(wr - 1u) & (kRingSize - 1u)].valid_3d;
    const bool pre_scene_2d_only =
        !phase2_ready || (wr == 0u) ||
        (!scene_primed_.load(std::memory_order_acquire) &&
         (!has_primed_focus_.load(std::memory_order_acquire) || !latest_ring_valid_3d));
    const bool ui4_zero_xenos_swap = ui4_owns_hud && cvar_compare == 0u && cap_st == 0u;
    if (pre_scene_2d_only && !has_ui4_pre_scene && !ui4_zero_xenos_swap) return false;
    uint32_t compare_mode = cvar_compare;
    if (!pre_scene_2d_only) {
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
      } else if (ShouldForceLockstepForParity(req.frame_sequence)) {
        compare_mode = 3u;
      }
    }

    const bool host_ui_open = rex::kernel::xam::xeXamIsUIActive();
    const auto prep_t0 = std::chrono::steady_clock::now();
    const SceneSnapshot* latest_ptr = nullptr;
    const SceneSnapshot* use_snap_ptr = nullptr;
    bool allow_2d_ui4_only = pre_scene_2d_only;
    const bool ui4_lockstep = (compare_mode != 0u || cap_st != 0u);
    if (!pre_scene_2d_only) {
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
      latest_ptr = chosen ? chosen : (best_le ? best_le : &ring_[(wr - 1u) & (kRingSize - 1u)]);
      const bool holding_exit =
          ((req.frame_sequence <= exit_hold_until_seq_.load(std::memory_order_acquire)) ||
           host_ui_open) &&
          has_last_valid_snap_;
      use_snap_ptr = (!latest_ptr->valid_3d && holding_exit) ? &last_valid_snap_ : latest_ptr;
      allow_2d_ui4_only = ShouldAllow2dUi4Only(
          use_snap_ptr->valid_3d, ui4_owns_hud, compare_mode, api_.submit_ui4_stream != nullptr,
          ui4_stream_latch_.HasFrame(req.frame_sequence, ui4_lockstep));
      if (!use_snap_ptr->valid_3d && !allow_2d_ui4_only) return false;
      if (latest_ptr->valid_3d && has_last_valid_snap_) {
        has_last_valid_snap_ = false;
      }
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
    // Zero-copy steady path: ring_ has kRingSize=8 slots and at most 2 frames are
    // queued on SubmissionWorker, giving 5 full frames of margin without memcpy.
    if (allow_2d_ui4_only) {
      payload.snap = {};
      payload.snap.seq = req.frame_sequence;
      payload.snap_ptr = &payload.snap;
    } else if (host_ui_open) {
      const bool live_preview = IsHostUiLivePreview();
      payload.snap.CopyFrom(*use_snap_ptr);
      payload.snap.is_paused = !live_preview;
      payload.snap.host_ui_open = true;
      payload.snap_ptr = &payload.snap;
    } else {
      payload.snap_ptr = use_snap_ptr;
    }
    const SceneSnapshot& use_snap = *payload.snap_ptr;
    payload.target = targets_[slot];
    payload.want_motion = allow_2d_ui4_only ? false : req.want_motion_vectors;
    payload.is_fmv = false;
    const bool holding_stage4_exit =
        (req.frame_sequence <= stage4_exit_hold_seq_.load(std::memory_order_acquire));
    payload.hud_only_diff = allow_2d_ui4_only || (compare_mode == 4u || compare_mode == 5u);
    payload.ui4_lockstep_exact = ui4_lockstep;
    // ui4_stream.frame_index is stamped with the exact VdSwap source-frame ordinal
    // (kSourceFrameCount) matching req.frame_sequence (observation_frame_sequence_),
    // whereas SceneSnapshot target_seq offsets HUD telemetry by -1 for compare=4/5.
    payload.ui4_frame_seq = req.frame_sequence;
    payload.draw_native_hud = allow_2d_ui4_only
                                  ? false
                                  : ShouldDrawNativeHud(
                                        compare_mode, cap_st != 0u,
                                        REXCVAR_GET(pinyon_shift_native_renderer_bypass_stage),
                                        g_full_bypass_active.load(std::memory_order_acquire),
                                        holding_stage4_exit, use_snap.pure_driving_stage4,
                                        req.has_hud, use_snap.hud.enabled != 0u);
    payload.separate_hud_overlay = false;
    payload.hud_target = {};
    payload.ui4_owns_hud = ui4_owns_hud;
    if (ShouldUseSeparateLegacyHudOverlay(
            compare_mode == 0u, host_ui_open, payload.draw_native_hud,
            api_.record_hud_overlay != nullptr,
            IsTemporalUpscalerActive() || IsAnyFrameGenActive(), ui4_owns_hud)) {
      if (EnsureTargetLocked(hud_targets_[slot], sizing.render_w, sizing.render_h,
                             VK_FORMAT_R8G8B8A8_UNORM)) {
        payload.separate_hud_overlay = true;
        payload.hud_target = hud_targets_[slot];
      }
    }
    payload.jitter_x = req.jitter_x;
    payload.jitter_y = req.jitter_y;

    const double dx = use_snap.eye_d[0] - prev_eye_d_[0];
    const double dy = use_snap.eye_d[1] - prev_eye_d_[1];
    const double dz = use_snap.eye_d[2] - prev_eye_d_[2];
    const double fwd_dot = use_snap.cam_fwd_d[0] * prev_fwd_d_[0] +
                           use_snap.cam_fwd_d[1] * prev_fwd_d_[1] +
                           use_snap.cam_fwd_d[2] * prev_fwd_d_[2];
    const bool angle_jump = has_prev_eye_ && (fwd_dot < 0.85);
    const bool fov_jump =
        has_prev_eye_ && (std::fabs(use_snap.fov_y - prev_fov_y_) > 0.12f);
    const bool camera_cut = !has_prev_eye_ || (dx * dx + dy * dy + dz * dz > 100.0) ||
                            angle_jump || fov_jump ||
                            use_snap.camera_mode != prev_camera_mode_ ||
                            use_snap.is_rewinding != prev_rewinding_ ||
                            use_snap.is_showroom != prev_showroom_;
    // Only snap auto-exposure on genuine teleports (>100 m) or showroom/world transitions;
    // camera-mode switches, rewind, pause, and brief hitches adapt smoothly via ToneMapeDelay.
    const bool exposure_reset = !has_prev_eye_ || (dx * dx + dy * dy + dz * dz > 10000.0) ||
                                use_snap.is_showroom != prev_showroom_;
    payload.camera_cut = camera_cut;
    payload.exposure_reset = exposure_reset;
    last_camera_cut_.store(camera_cut, std::memory_order_release);
    prev_eye_d_[0] = use_snap.eye_d[0];
    prev_eye_d_[1] = use_snap.eye_d[1];
    prev_eye_d_[2] = use_snap.eye_d[2];
    prev_fwd_d_[0] = use_snap.cam_fwd_d[0];
    prev_fwd_d_[1] = use_snap.cam_fwd_d[1];
    prev_fwd_d_[2] = use_snap.cam_fwd_d[2];
    prev_fov_y_ = use_snap.fov_y;
    prev_camera_mode_ = use_snap.camera_mode;
    prev_rewinding_ = use_snap.is_rewinding;
    prev_showroom_ = use_snap.is_showroom;
    has_prev_eye_ = true;

    out.active = true;
    out.skip_hud_composite = ShouldSkipXenosHudComposite(host_ui_open, ui4_owns_hud, compare_mode);
    out.record_callback = &RecordCallbackThunk;
    out.record_user = &payload;
    out.color_image = reinterpret_cast<uint64_t>(targets_[slot].image);
    out.color_view = reinterpret_cast<uint64_t>(targets_[slot].view);
    out.native_hud_view =
        payload.separate_hud_overlay ? reinterpret_cast<uint64_t>(hud_targets_[slot].view) : 0u;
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
    // Native ForzaTech renders upright (unlike Xenos's 180-deg flipped scene); apply_clip_jitter
    // shifts screen pixels by (+req.jitter_x, +req.jitter_y), matching FFX/TAA/DLSS +jitter sign.
    out.jitter_x = req.jitter_x;
    out.jitter_y = req.jitter_y;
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
          dual_cap_meta_.car_procedural_fallbacks = last_debug_stats_.car_procedural_fallbacks;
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
    if (req.frame_sequence == bfp_active_seq_.load(std::memory_order_acquire)) {
      bfp_last_prep_start_ = prep_t0;
      bfp_last_prep_end_ = std::chrono::steady_clock::now();
      bfp_has_prep_ = true;
    }
    if (IsParityBundleConfigured() || IsParityTraceEnabled()) {
      std::lock_guard<std::mutex> plk(parity_snap_mutex_);
      last_parity_snap_.CopyFrom(use_snap);
      last_parity_compare_mode_ = compare_mode;
      last_parity_render_w_ = sizing.render_w;
      last_parity_render_h_ = sizing.render_h;
      last_parity_seq_ = req.frame_sequence;
      has_last_parity_snap_ = true;
    }
    return true;
  }

  void OnFinishSwap(uint64_t seq) {
    const auto fin_tp = std::chrono::steady_clock::now();
    const int64_t fin_ns =
        std::chrono::duration_cast<std::chrono::nanoseconds>(fin_tp.time_since_epoch()).count();
    if (bfp_has_prep_ && seq == bfp_active_seq_.load(std::memory_order_acquire)) {
      const int64_t vd_start_ns = bfp_last_vd_start_ns_.load(std::memory_order_relaxed);
      const int64_t cap_end_ns = bfp_last_cap_end_ns_.load(std::memory_order_relaxed);
      const int64_t prep_start_ns =
          std::chrono::duration_cast<std::chrono::nanoseconds>(bfp_last_prep_start_.time_since_epoch())
              .count();
      const int64_t prep_end_ns =
          std::chrono::duration_cast<std::chrono::nanoseconds>(bfp_last_prep_end_.time_since_epoch())
              .count();
      const double vd_ms = double(fin_ns - vd_start_ns) * 1e-6;
      const double bet_ms = double(prep_start_ns - cap_end_ns) * 1e-6;
      const double prep_ms = double(prep_end_ns - prep_start_ns) * 1e-6;
      const double aft_ms = double(fin_ns - prep_end_ns) * 1e-6;
      if (vd_ms >= 0.0 && vd_ms < 250.0) {
        bfp_vdswap_ms_ += vd_ms;
        bfp_cap_ms_ += bfp_last_cap_ms_.load(std::memory_order_relaxed);
        bfp_bet_ms_ += std::max(0.0, bet_ms);
        bfp_prep_ms_ += std::max(0.0, prep_ms);
        bfp_aft_ms_ += std::max(0.0, aft_ms);
        ++bfp_frames_;
        if (bfp_frames_ >= 600u) {
          const double inv = 1.0 / double(bfp_frames_);
          const double gap_ms = double(bfp_gap_ns_.exchange(0u, std::memory_order_relaxed)) * 1e-6;
          REXLOG_INFO(
              "BridgeFrameProfile (600f): gap={:.3f}ms vdswap={:.3f}ms "
              "[cap={:.3f} bet={:.3f} prep={:.3f} aft={:.3f}]",
              gap_ms * inv, bfp_vdswap_ms_ * inv, bfp_cap_ms_ * inv, bfp_bet_ms_ * inv,
              bfp_prep_ms_ * inv, bfp_aft_ms_ * inv);
          bfp_vdswap_ms_ = bfp_cap_ms_ = 0.0;
          bfp_bet_ms_ = bfp_prep_ms_ = bfp_aft_ms_ = 0.0;
          bfp_frames_ = 0u;
        }
      }
      bfp_has_prep_ = false;
    }
    bfp_last_finish_ns_.store(fin_ns, std::memory_order_relaxed);
    bfp_has_last_finish_.store(true, std::memory_order_release);
    if (dual_cap_state_.load(std::memory_order_acquire) == 2u &&
        seq >= dual_cap_target_seq_.load(std::memory_order_acquire)) {
      dual_cap_state_.store(3u, std::memory_order_release);
      dual_cap_cv_.notify_all();
    }
    if ((IsParityBundleConfigured() || IsParityTraceEnabled()) &&
        !shutting_down_.load(std::memory_order_acquire) &&
        !prime_running_.load(std::memory_order_acquire)) {
      std::filesystem::path bundle_dir;
      std::string bundle_label;
      const bool want_bundle =
          IsParityBundleConfigured() && ConsumePendingBundleDir(seq, bundle_dir, bundle_label);
      const bool want_trace = IsParityTraceEnabled();
      if (want_bundle || want_trace) {
        SceneSnapshot snap_copy;
        uint32_t cmp_mode = 0u, rw = 0u, rh = 0u;
        bool has_snap = false;
        {
          std::lock_guard<std::mutex> plk(parity_snap_mutex_);
          if (has_last_parity_snap_ && (last_parity_seq_ == seq || want_bundle)) {
            snap_copy.CopyFrom(last_parity_snap_);
            cmp_mode = last_parity_compare_mode_;
            rw = last_parity_render_w_;
            rh = last_parity_render_h_;
            has_snap = true;
          }
        }
        if (has_snap && snap_copy.valid_3d) {
          GuestParityBundleInput gin{};
          gin.frame_seq = seq;
          gin.track_id = snap_copy.track_id;
          gin.game_mode = snap_copy.game_mode;
          gin.camera_mode = snap_copy.camera_mode;
          gin.frame_flags = snap_copy.frame_flags;
          gin.compare_mode = cmp_mode;
          gin.render_w = rw;
          gin.render_h = rh;
          gin.valid_3d = snap_copy.valid_3d;
          gin.is_paused = snap_copy.is_paused;
          gin.is_rewinding = snap_copy.is_rewinding;
          gin.is_showroom = snap_copy.is_showroom;
          gin.race_started = snap_copy.race_started;
          gin.pure_driving_stage4 = snap_copy.pure_driving_stage4;
          gin.time_of_day_sec = snap_copy.time_of_day_sec;
          gin.real_time_sec = snap_copy.real_time_sec;
          gin.tunnel_blend = snap_copy.tunnel_blend;
          gin.near_plane = snap_copy.near_plane;
          gin.far_plane = snap_copy.far_plane;
          gin.fov_y = snap_copy.fov_y;
          gin.proj00 = snap_copy.proj00;
          gin.proj11 = snap_copy.proj11;
          std::memcpy(gin.view_proj_d, snap_copy.view_proj_d, sizeof(gin.view_proj_d));
          std::memcpy(gin.eye_d, snap_copy.eye_d, sizeof(gin.eye_d));
          gin.car_count = snap_copy.car_count;
          gin.cars = snap_copy.cars;
          gin.animated_object_count = snap_copy.animated_object_count;
          gin.animated_objects = snap_copy.animated_objects;
          gin.crowd_spectator_count = snap_copy.crowd_spectator_count;
          gin.crowd_layout_hash = snap_copy.crowd_layout_hash;
          gin.skid_quad_count = snap_copy.skid_quad_count;
          gin.particle_emitter_count = snap_copy.particle_emitter_count;
          gin.particle_count = snap_copy.particle_count;
          gin.smashable_body_count = snap_copy.smashable_body_count;
          gin.hidden_world_object_count = snap_copy.hidden_world_object_count;
          gin.hidden_world_oid_count = snap_copy.hidden_world_oid_count;
          gin.hidden_world_oids_hash = snap_copy.hidden_world_oids_hash;
          gin.hidden_world_oids = snap_copy.hidden_world_oids;
          gin.auth_lighting = snap_copy.auth_lighting;
          gin.hud = snap_copy.hud;
          gin.wristband_tier = g_wristband_tier.load(std::memory_order_relaxed);
          if (want_bundle) {
            bool native_ok = false;
            std::string native_err;
            {
              std::lock_guard<std::mutex> cl(ctx_mutex_);
              if (ctx_ && api_.dump_frame_manifest) {
                char err[256]{};
                const int32_t rc = api_.dump_frame_manifest(
                    ctx_, bundle_dir.string().c_str(),
                    SHIFT_PARITY_DUMP_MANIFEST | SHIFT_PARITY_DUMP_DEPTH, err, sizeof(err));
                native_ok = (rc == 0);
                if (!native_ok) native_err = err;
              } else {
                native_err = "shift_render_dump_frame_manifest unavailable";
              }
            }
            WriteGuestParityBundleFiles(bundle_dir, bundle_label, gin, native_ok, native_err);
          }
          if (want_trace) {
            ShiftParityManifestSummary sum{};
            bool got_sum = false;
            {
              std::lock_guard<std::mutex> cl(ctx_mutex_);
              if (ctx_ && api_.get_parity_summary) {
                got_sum = (api_.get_parity_summary(ctx_, &sum) == 0);
              }
            }
            if (got_sum) {
              AppendTemporalTraceRow(gin, sum);
            }
          }
        }
      }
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
    out.live_fps = live_fps_ema_.load(std::memory_order_relaxed);
    const float ema_gpu_ms = live_gpu_ms_ema_.load(std::memory_order_relaxed);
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
      out.car_procedural_fallbacks = last_debug_stats_.car_procedural_fallbacks;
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
      out.gpu_frame_ms = (ema_gpu_ms > 0.0f && g_host_ui_live_preview.load(std::memory_order_relaxed))
                             ? ema_gpu_ms
                             : last_debug_stats_.gpu_frame_ms;
      std::memcpy(out.world_pos, last_debug_stats_.world_pos, sizeof(out.world_pos));
      std::snprintf(out.device_name, sizeof(out.device_name), "%s", last_debug_stats_.device_name);
      std::snprintf(out.features, sizeof(out.features), "%s", last_debug_stats_.features);
    } else if (ema_gpu_ms > 0.0f) {
      out.gpu_frame_ms = ema_gpu_ms;
    }
  }

  void SetDebugOverlayVisible(bool visible) {
    debug_overlay_visible_.store(visible, std::memory_order_relaxed);
  }

 public:
  void ObserveMovieOpened(std::string_view guest_path, bool skip_requested) {
    std::lock_guard<std::mutex> flock(fmv_mutex_);
    if (!skip_requested && REXCVAR_GET(pinyon_shift_native_fmv) &&
        g_native_fmv_active.load(std::memory_order_acquire) &&
        !g_native_fmv_finished.load(std::memory_order_acquire) && !mount_.game_root.empty() &&
        !active_fmv_host_path_.empty()) {
      std::string rel(guest_path);
      const auto colon = rel.find(':');
      if (colon != std::string::npos) rel = rel.substr(colon + 1);
      while (!rel.empty() && (rel.front() == '\\' || rel.front() == '/')) rel.erase(rel.begin());
      std::replace(rel.begin(), rel.end(), '\\', '/');
      const std::string host_u8 = (mount_.game_root / std::filesystem::path(rel)).string();
      if (host_u8 == active_fmv_host_path_) {
        return;  // Already playing this exact FMV; avoid closing and restarting it.
      }
    }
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
    ImGui::Text("  Tris %.1fK  Chunks %u  Cars %u (Fb %u)  Cap %.2fms",
                double(ds.world_triangles) * 0.001, ds.world_chunks, ds.loaded_cars,
                ds.car_procedural_fallbacks, last_capture_ms_.load(std::memory_order_relaxed));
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
        {4u, "Retail Pure"}, {0u, "Low"},      {1u, "Med"},       {2u, "High"},
        {3u, "Ultra"},       {6u, "Next-Gen"}, {7u, "Retail NG"},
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
 public:
  void SetSessionRecording(bool enabled) {
    session_recording_.store(enabled, std::memory_order_release);
    std::lock_guard<std::mutex> lock(ctx_mutex_);
    if (ctx_ && api_.set_session_recording) {
      api_.set_session_recording(ctx_, enabled ? 1u : 0u);
    }
  }

  uint32_t DrainMissingEvents(std::vector<diagnostics::SessionMissingEvent>& out,
                              uint32_t max_events) {
    if (max_events == 0u) return 0u;
    std::unique_lock<std::mutex> lock(ctx_mutex_, std::try_to_lock);
    if (!lock.owns_lock() || !ctx_ || !api_.drain_missing_events) return 0u;
    std::vector<ShiftMissingEvent> raw(max_events);
    const uint32_t n = api_.drain_missing_events(ctx_, raw.data(), max_events);
    out.reserve(out.size() + n);
    for (uint32_t i = 0u; i < n; ++i) {
      diagnostics::SessionMissingEvent ev{};
      ev.category = raw[i].category;
      ev.count = raw[i].count;
      ev.first_frame = raw[i].first_frame;
      ev.last_frame = raw[i].last_frame;
      ev.car_id = raw[i].car_id;
      std::memcpy(ev.world_pos, raw[i].world_pos, sizeof(ev.world_pos));
      std::memcpy(ev.key, raw[i].key, sizeof(ev.key));
      std::memcpy(ev.detail, raw[i].detail, sizeof(ev.detail));
      out.push_back(ev);
    }
    return n;
  }

  bool DumpFrameManifest(const std::filesystem::path& output_dir, bool include_depth) {
    std::lock_guard<std::mutex> lock(ctx_mutex_);
    if (!ctx_ || !api_.dump_frame_manifest) return false;
    const uint32_t flags =
        uint32_t(SHIFT_PARITY_DUMP_MANIFEST) |
        (include_depth ? uint32_t(SHIFT_PARITY_DUMP_DEPTH) : 0u);
    char err[256]{};
    const std::string dir_u8 = output_dir.string();
    return api_.dump_frame_manifest(ctx_, dir_u8.c_str(), flags, err, sizeof(err)) == 0;
  }

 private:
  Ui4StreamLatchRing<ShiftUi4FixedFuncCommandStream> ui4_stream_latch_;
  std::atomic<bool> session_recording_{false};
  ShiftRenderContext* fmv_ctx_ = nullptr;
  decltype(&shift_fmv_open_file) fmv_open_file_ = nullptr;
  decltype(&shift_fmv_close) fmv_close_ = nullptr;
  decltype(&shift_fmv_update) fmv_update_ = nullptr;
  decltype(&shift_fmv_read_audio_stereo) fmv_read_audio_stereo_ = nullptr;
  decltype(&shift_fmv_record_frame) fmv_record_frame_ = nullptr;
  std::string pending_fmv_guest_path_;
  std::string active_fmv_host_path_;
  std::mutex debug_stats_mutex_;
  ShiftRenderDebugStats last_debug_stats_{};
  pinyon_shift::diagnostics::CaptureGuestSubTimings last_capture_sub_{};
  bool has_debug_stats_ = false;
  std::atomic<bool> has_debug_stats_atomic_{false};
  std::atomic<bool> debug_overlay_visible_{false};
  std::atomic<bool> poll_stats_once_{false};
  std::atomic<bool> reset_exposure_on_reentry_{false};
  float tunnel_blend_smooth_ = 0.0f;
  float last_valid_tod_sec_ = 45000.0f;
  std::atomic<uint32_t> dual_cap_state_{0u};
  uint64_t last_seen_pass9_count_ = 0u;
  uint64_t last_pass9_seq_ = 0u;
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
  uint32_t prime_rival_key_ = 0u;
  uint32_t prime_rival_count_ = 0u;
  std::array<uint64_t, 16> prime_rival_keys_{};
  std::atomic<uint32_t> held_loading_renderer_{0u};
  std::atomic<uint64_t> held_loading_start_ns_{0ull};
  std::atomic<uint64_t> held_prime_start_ns_{0ull};
  std::atomic<bool> has_primed_focus_{false};
  std::atomic<bool> loading_reprime_armed_{false};
  std::atomic<double> last_primed_x_{0.0};
  std::atomic<double> last_primed_z_{0.0};
  std::atomic<double> loading_origin_x_{0.0};
  std::atomic<double> loading_origin_z_{0.0};
  std::atomic<uint32_t> last_primed_track_{0u};
  std::atomic<uint32_t> last_primed_mode_{0u};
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
  TargetSlot hud_targets_[kTargetSlots]{};
  RecordPayload payloads_[kTargetSlots]{};
  uint32_t target_index_ = 0;

  SceneSnapshot ring_[kRingSize]{};
  std::mutex parity_snap_mutex_;
  SceneSnapshot last_parity_snap_{};
  uint32_t last_parity_compare_mode_ = 0u;
  uint32_t last_parity_render_w_ = 0u;
  uint32_t last_parity_render_h_ = 0u;
  uint64_t last_parity_seq_ = 0u;
  bool has_last_parity_snap_ = false;
  std::atomic<uint32_t> ring_write_{0};
  SceneSnapshot last_valid_snap_{};
  uint32_t last_valid_ring_slot_ = UINT32_MAX;
  bool has_last_valid_snap_ = false;
  std::atomic<int64_t> bfp_last_finish_ns_{0};
  std::atomic<int64_t> bfp_last_vd_start_ns_{0};
  std::atomic<int64_t> bfp_last_cap_end_ns_{0};
  std::atomic<double> bfp_last_cap_ms_{0.0};
  std::atomic<uint64_t> bfp_gap_ns_{0};
  std::atomic<uint64_t> bfp_active_seq_{UINT64_MAX};
  std::atomic<bool> bfp_has_last_finish_{false};
  std::chrono::steady_clock::time_point bfp_last_prep_start_{};
  std::chrono::steady_clock::time_point bfp_last_prep_end_{};
  double bfp_vdswap_ms_ = 0.0;
  double bfp_cap_ms_ = 0.0;
  double bfp_bet_ms_ = 0.0;
  double bfp_prep_ms_ = 0.0;
  double bfp_aft_ms_ = 0.0;
  uint32_t bfp_frames_ = 0u;
  bool bfp_has_prep_ = false;
  std::atomic<uint64_t> exit_hold_until_seq_{0u};
  std::atomic<uint64_t> stage4_exit_hold_seq_{0u};
  uint32_t entry_stable_frames_ = 0u;
  std::atomic<float> last_adapted_lum_{0.5f};
  std::atomic<double> last_capture_ms_{0.0};
  std::atomic<uint64_t> last_depth_view_{0u};
  std::atomic<uint64_t> last_motion_view_{0u};
  std::atomic<uint32_t> last_depth_w_{0u};
  std::atomic<uint32_t> last_depth_h_{0u};
  uint32_t applied_msaa_ = kDefaultNativeMsaa;
  uint32_t applied_shadow_size_ = kDefaultNativeShadowSize;
  uint32_t applied_shadow_cascades_ = kDefaultNativeShadowCascades;
  uint8_t applied_rt_ = 0u;
  uint8_t applied_quality_ = 4u;
  ShiftNativeGraphicsDesc applied_gfx_desc_{};
  bool has_applied_gfx_desc_ = false;
  ShiftNativeGraphicsDesc pending_gfx_desc_{};
  bool has_pending_gfx_desc_ = false;
  uint64_t pending_gfx_changed_ns_ = 0u;
  uint32_t gfx_poll_counter_ = 0u;
  std::unordered_map<uint64_t, LiveryMirrorEntry> last_liveries_by_id_;
  std::unordered_map<uint64_t, LiveryMirrorEntry> captured_liveries_by_id_;
  std::vector<uint8_t> livery_scratch_;
  std::unordered_map<uint64_t, DamageMirrorState> last_damage_by_id_;
  std::unordered_map<uint64_t, DamageMirrorState> captured_damages_by_id_;
  SatNavRouteCache satnav_route_cache_{};
  ActivityPromptCache activity_prompt_cache_{};
  uint32_t guest_notify_last_ptr_ = 0u;
  uint32_t guest_notify_seq_ = 0u;
  float guest_notify_age_s_ = 0.0f;
  FlyerSmashWatcher flyer_smash_watcher_{};
  GuestSmashableTracker guest_smashable_tracker_{};
  GuestHiddenWorldOidCache guest_hidden_oid_cache_{};
  WorldAnimProbeCache world_anim_probe_cache_{};
  RetailMapPoiCache retail_map_poi_cache_{};
  SkidmarkRingCache skidmark_cache_{};
  std::unordered_map<uint64_t, double> car_cg_height_;
  std::unordered_map<uint64_t, double> car_cg_fwd_;
  std::unordered_map<uint64_t, std::array<float, 4>> car_wheel_spin_;
  struct CarBackfireState {
    int8_t prev_gear = 0;
    float prev_throttle = 0.0f;
    bool prev_brake_on = false;
    int ai_brake_hold_ticks = 0;
  };
  std::unordered_map<uint64_t, CarBackfireState> car_backfire_state_;
  bool prev_race_started_vfx_ = false;
  std::unordered_map<uint64_t, float> car_rotor_heat_;
  int8_t prev_player_gear_ = 0;
  float prev_player_throttle_ = 0.0f;
  float prev_player_boost_psi_ = 0.0f;
  char skill_last_label_[48]{};
  char skill_last_pts_[16]{};
  char skill_prev_label_[48]{};
  int32_t skill_prev_pts_ = 0;
  uint8_t skill_is_combo_ = 0u;
  int32_t last_guest_chain_pts_ = 0;
  float last_guest_chain_mult_ = 1.0f;
  uint32_t last_guest_fame_pts_ = 0u;
  int32_t last_guest_pop_rank_ = 0;
  bool has_guest_fame_pts_ = false;
  uint32_t skill_bank_seq_ = 0u;
  uint32_t skill_lost_seq_ = 0u;
  uint32_t pop_rank_up_seq_ = 0u;
  int32_t last_skill_banked_total_ = 0;
  int32_t last_pop_prev_rank_ = 0;
  float race_progress_hwm_ = 0.0f;
  uint64_t last_prompt_probe_seq_ = 0u;
  bool cached_prompt_active_ = false;
  ShiftDrivingHudState cached_prompt_hud_{};
  std::chrono::steady_clock::time_point last_host_anim_tp_{};
  std::chrono::steady_clock::time_point last_live_frame_tp_{};
  std::atomic<float> live_fps_ema_{0.0f};
  std::atomic<float> live_gpu_ms_ema_{0.0f};
  float host_anim_time_s_ = 0.0f;
  bool has_host_anim_clock_ = false;
  float prev_wheel_pen_[4]{};
  double prev_eye_d_[3]{};
  double prev_fwd_d_[3]{0.0, 0.0, 1.0};
  float prev_fov_y_ = 1.0472f;
  std::atomic<bool> last_camera_cut_{false};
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

void NoteGuestMoviePoll() {
  if (!g_native_fmv_active.load(std::memory_order_acquire)) return;
  const auto now = std::chrono::steady_clock::now();
  const uint64_t now_ns = uint64_t(
      std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count());
  g_native_fmv_last_poll_ns.store(now_ns, std::memory_order_release);
  g_native_fmv_guest_poll_seen.store(true, std::memory_order_release);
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

bool IsNativePureDrivingActive() { return g_pure_driving_active.load(std::memory_order_acquire); }

bool IsNativeUi4ExecutorReady() {
  if (!g_renderer_ready.load(std::memory_order_acquire) &&
      !g_phase1_ready.load(std::memory_order_acquire)) {
    return false;
  }
  if (REXCVAR_GET(pinyon_shift_native_renderer) != "native") return false;
  if (REXCVAR_GET(pinyon_shift_native_renderer_compare) != 0u) return false;
  if (IsDualCaptureActive()) return false;
  if (IsParityBundleConfigured()) return false;
  return true;
}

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

void NotifySignOut() {
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
  State().NotifySignOut();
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

void PublishGuestRaceCentralNewState(bool valid, bool is_new) {
  const uint8_t bits = valid ? uint8_t(1u | (is_new ? 2u : 0u)) : 0u;
  g_race_central_new_state.store(bits, std::memory_order_release);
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

void ObserveWorldDrawContext(uint32_t draw_ctx_guest_addr) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
  g_observed_world_pass9_count.fetch_add(1u, std::memory_order_relaxed);
  if (draw_ctx_guest_addr < 0x10000u) return;
  auto* ks = rex::system::kernel_state();
  auto* mem = ks ? ks->memory() : nullptr;
  if (!mem || !GuestReadable(mem, draw_ctx_guest_addr, 1360u)) return;
  auto read4 = [&](uint32_t ofs, float dst[4]) -> bool {
    for (uint32_t k = 0; k < 4u; ++k) {
      dst[k] = ReadBeF32(mem, draw_ctx_guest_addr + ofs + k * 4u);
      if (!std::isfinite(dst[k])) return false;
    }
    return true;
  };
  auto rgb_in_range = [](const float v[4]) -> bool {
    for (int k = 0; k < 3; ++k) {
      if (!std::isfinite(v[k]) || v[k] < -0.01f || v[k] > 100.0f) return false;
    }
    return true;
  };
  ShiftAuthLightingState s{};
  if (!read4(768u, s.sun_dir) || !read4(800u, s.amb_color) ||
      !read4(816u, s.sky_color) || !read4(832u, s.ground_color) || !read4(880u, s.fog_consts) ||
      !read4(896u, s.fog_color) || !read4(912u, s.fog_consts2) || !read4(928u, s.fog_color2) ||
      !read4(1344u, s.emissive_switch) || !read4(656u, s.v2_lightmap_col2) ||
      !read4(964u, s.road_spec_params2)) {
    return;
  }
  // TU4 sub_82443D50 final VS/PS c251 (sunColor) upload:
  //   c251.xyz = CDrawContext[+736..+744] * CDrawContext[+724] (SunIntensity), c251.w = CDrawContext[+760].
  const float sun_intensity = ReadBeF32(mem, draw_ctx_guest_addr + 724u);
  const float sun_r = ReadBeF32(mem, draw_ctx_guest_addr + 736u);
  const float sun_g = ReadBeF32(mem, draw_ctx_guest_addr + 740u);
  const float sun_b = ReadBeF32(mem, draw_ctx_guest_addr + 744u);
  const float sun_w = ReadBeF32(mem, draw_ctx_guest_addr + 760u);
  if (!std::isfinite(sun_intensity) || !std::isfinite(sun_r) || !std::isfinite(sun_g) ||
      !std::isfinite(sun_b) || !std::isfinite(sun_w)) {
    return;
  }
  s.sun_color[0] = sun_r * sun_intensity;
  s.sun_color[1] = sun_g * sun_intensity;
  s.sun_color[2] = sun_b * sun_intensity;
  s.sun_color[3] = sun_w;
  // TU4 sub_82443D50 VS/PS c249 (TimeGain): CDrawContext[+672, +680, +752, +756].
  const float tg0 = ReadBeF32(mem, draw_ctx_guest_addr + 672u);
  const float tg1 = ReadBeF32(mem, draw_ctx_guest_addr + 680u);
  const float tg2 = ReadBeF32(mem, draw_ctx_guest_addr + 752u);
  const float tg3 = ReadBeF32(mem, draw_ctx_guest_addr + 756u);
  s.time_gain[0] = (std::isfinite(tg0) && tg0 >= 0.0f) ? tg0 : -1.0f;
  s.time_gain[1] = std::isfinite(tg1) ? tg1 : 0.0f;
  s.time_gain[2] = std::isfinite(tg2) ? tg2 : 0.0f;
  s.time_gain[3] = std::isfinite(tg3) ? tg3 : 8.0f;
  const float slen = std::sqrt(s.sun_dir[0] * s.sun_dir[0] + s.sun_dir[1] * s.sun_dir[1] +
                               s.sun_dir[2] * s.sun_dir[2]);
  if (slen < 0.5f || slen > 1.5f || s.fog_consts[3] < 0.0f || s.fog_consts2[1] <= s.fog_consts2[0] ||
      s.fog_color2[3] < 1.0f || !rgb_in_range(s.sun_color) || !rgb_in_range(s.amb_color) ||
      !rgb_in_range(s.sky_color) || !rgb_in_range(s.ground_color) || !rgb_in_range(s.fog_color) ||
      !rgb_in_range(s.fog_color2)) {
    return;
  }
  s.valid = 1u;
  float live_tod_sec = -1.0f;
  uint32_t live_track_id = 0u;
  const uint32_t holder = ReadGuestPtr(mem, FH1_ADDR(0x832DF024u), 608u);
  const uint32_t manager = holder ? ReadGuestPtr(mem, holder + 4u, 56u) : 0u;
  const uint32_t world = manager ? ReadGuestPtr(mem, manager + 4u, 0x104u) : 0u;
  if (world) {
    const uint32_t tod = ReadGuestPtr(mem, world + 232u, 10516u);
    if (tod) {
      const float sec = ReadBeF32(mem, tod + 10488u);
      if (std::isfinite(sec)) live_tod_sec = WrapTimeOfDaySeconds(sec, -1.0f);
    }
    const uint32_t session = ReadGuestPtr(mem, world + 124u, 68u);
    if (session) live_track_id = ReadBeU32(mem, session + 60u);
  }
  const uint32_t pres_mgr = ReadGuestPtr(mem, kGuestPresentationManagerPtrAddr, 3808u);
  auto read_guest_mem = [](void* user, uint32_t guest_addr, void* dst, size_t size) -> bool {
    auto* m = static_cast<rex::memory::Memory*>(user);
    if (!m || !dst || size == 0u || size > 65536u) return false;
    if (!GuestReadable(m, guest_addr, uint32_t(size))) return false;
    const uint8_t* p = m->TranslateVirtual<const uint8_t*>(guest_addr);
    if (!p) return false;
    std::memcpy(dst, p, size);
    return true;
  };
  const uint64_t obs_now_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                           std::chrono::steady_clock::now().time_since_epoch())
                                           .count());
  PresentationShowroomSnapshot sr_snap{};
  if (pres_mgr && DecodePresentationShowroom(read_guest_mem, mem, pres_mgr, draw_ctx_guest_addr,
                                             obs_now_ns, sr_snap)) {
    live_track_id = sr_snap.track_id;
    live_tod_sec = -1.0f;
    UpdateObservedPresentationShowroom(sr_snap);
    static uint32_t s_logged_sr_tid = 0u;
    if (s_logged_sr_tid != sr_snap.track_id) {
      s_logged_sr_tid = sr_snap.track_id;
      float vg[16]{};
      double eye[3]{};
      float fov_y = 0.0f, zn = 0.0f, asp = 0.0f;
      const bool cam_ok = ExtractShowroomGuestViewFromDrawContext(
          sr_snap.dctx_view_t, sr_snap.dctx_proj_t, sr_snap.dctx_inv_view, vg, eye, fov_y, zn,
          asp);
      REXLOG_INFO(
          "[SHOWROOM_CAM_CHECK] tid={} car={} '{}' vis={} alpha={:.2f} pos=({:.3f},{:.3f},{:.3f}) "
          "cam_ok={} eye=({:.3f},{:.3f},{:.3f}) inv_t=({:.3f},{:.3f},{:.3f}) fov={:.4f} zn={:.3f} asp={:.3f}",
          sr_snap.track_id, sr_snap.car_id, sr_snap.media_name, sr_snap.car_visible ? 1 : 0,
          sr_snap.fade_alpha, sr_snap.car_world_row_major[12], sr_snap.car_world_row_major[13],
          sr_snap.car_world_row_major[14], cam_ok ? 1 : 0, eye[0], eye[1], eye[2],
          sr_snap.dctx_inv_view[12], sr_snap.dctx_inv_view[13], sr_snap.dctx_inv_view[14],
          fov_y, zn, asp);
      REXLOG_INFO(
          "  dctx+0:  ({:.3f},{:.3f},{:.3f},{:.3f}) ({:.3f},{:.3f},{:.3f},{:.3f}) "
          "({:.3f},{:.3f},{:.3f},{:.3f}) ({:.3f},{:.3f},{:.3f},{:.3f})",
          sr_snap.dctx_view_t[0], sr_snap.dctx_view_t[1], sr_snap.dctx_view_t[2], sr_snap.dctx_view_t[3],
          sr_snap.dctx_view_t[4], sr_snap.dctx_view_t[5], sr_snap.dctx_view_t[6], sr_snap.dctx_view_t[7],
          sr_snap.dctx_view_t[8], sr_snap.dctx_view_t[9], sr_snap.dctx_view_t[10], sr_snap.dctx_view_t[11],
          sr_snap.dctx_view_t[12], sr_snap.dctx_view_t[13], sr_snap.dctx_view_t[14], sr_snap.dctx_view_t[15]);
      REXLOG_INFO(
          "  dctx+64: ({:.3f},{:.3f},{:.3f},{:.3f}) ({:.3f},{:.3f},{:.3f},{:.3f}) "
          "({:.3f},{:.3f},{:.3f},{:.3f}) ({:.3f},{:.3f},{:.3f},{:.3f})",
          sr_snap.dctx_proj_t[0], sr_snap.dctx_proj_t[1], sr_snap.dctx_proj_t[2], sr_snap.dctx_proj_t[3],
          sr_snap.dctx_proj_t[4], sr_snap.dctx_proj_t[5], sr_snap.dctx_proj_t[6], sr_snap.dctx_proj_t[7],
          sr_snap.dctx_proj_t[8], sr_snap.dctx_proj_t[9], sr_snap.dctx_proj_t[10], sr_snap.dctx_proj_t[11],
          sr_snap.dctx_proj_t[12], sr_snap.dctx_proj_t[13], sr_snap.dctx_proj_t[14], sr_snap.dctx_proj_t[15]);
      REXLOG_INFO(
          "  dctx+192:({:.3f},{:.3f},{:.3f},{:.3f}) ({:.3f},{:.3f},{:.3f},{:.3f}) "
          "({:.3f},{:.3f},{:.3f},{:.3f}) ({:.3f},{:.3f},{:.3f},{:.3f})",
          sr_snap.dctx_inv_view[0], sr_snap.dctx_inv_view[1], sr_snap.dctx_inv_view[2], sr_snap.dctx_inv_view[3],
          sr_snap.dctx_inv_view[4], sr_snap.dctx_inv_view[5], sr_snap.dctx_inv_view[6], sr_snap.dctx_inv_view[7],
          sr_snap.dctx_inv_view[8], sr_snap.dctx_inv_view[9], sr_snap.dctx_inv_view[10], sr_snap.dctx_inv_view[11],
          sr_snap.dctx_inv_view[12], sr_snap.dctx_inv_view[13], sr_snap.dctx_inv_view[14], sr_snap.dctx_inv_view[15]);
    }
  } else {
    ClearObservedPresentationShowroom();
  }
  std::lock_guard<std::mutex> lock(g_observed_auth_lighting_mutex);
  g_observed_auth_lighting = s;
  g_observed_auth_lighting_dctx = draw_ctx_guest_addr;
  g_observed_auth_lighting_tod_sec = live_tod_sec;
  g_observed_auth_lighting_track_id = live_track_id;
  ++g_observed_auth_lighting_seq;
#else
  (void)draw_ctx_guest_addr;
#endif
}

void PublishCoherentSimPoseSnapshot() {
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
  if (!g_renderer_ready.load(std::memory_order_acquire)) return;
  auto* ks = rex::system::kernel_state();
  auto* mem = ks ? ks->memory() : nullptr;
  if (!mem) return;
  ScopedReadablePageCache page_cache_scope(g_tl_page_cache, mem, mem->access_epoch(),
                                           mem->access_epochs());
  const uint32_t holder = ReadGuestPtr(mem, FH1_ADDR(0x832DF024u), 608u);
  const uint32_t manager = holder ? ReadGuestPtr(mem, holder + 4, 56) : 0u;
  const uint32_t world = manager ? ReadGuestPtr(mem, manager + 4, 0x104) : 0u;
  if (!world) return;
  const uint32_t session = ReadGuestPtr(mem, world + 124, 68);
  if (!session) return;
  const uint32_t mode = ReadBeU32(mem, session + 56);
  const uint32_t track_id = ReadBeU32(mem, session + 60);
  if (mode != 3u && mode != 17u && mode != 18u) return;
  bool is_showroom_track = false;
  bool is_thumbnail_track = false;
  (void)ResolveWorldName(track_id, is_showroom_track, is_thumbnail_track);
  if (is_showroom_track || is_thumbnail_track) return;

  const uint32_t controller = ReadGuestPtr(mem, world + 0xFC, 0x140);
  if (!controller) return;
  const uint32_t begin = ReadBeU32(mem, world + 128);
  const uint32_t end = ReadBeU32(mem, world + 132);
  if (end < begin || end - begin > 4u * 64u || !GuestReadable(mem, begin, end - begin)) return;

  CoherentSimPoseSnapshot snap{};
  snap.sim_step_seq = g_coherent_sim_step_seq.fetch_add(1u, std::memory_order_relaxed) + 1u;
  snap.steady_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                std::chrono::steady_clock::now().time_since_epoch())
                                .count());
  snap.world_addr = world;
  snap.track_id = track_id;
  snap.game_mode = mode;
  snap.camera_mode = ReadBeU32(mem, controller + 8);
  for (int i = 0; i < 16; ++i) {
    snap.v_guest[i] = ReadBeF32(mem, controller + 0xF0 + uint32_t(i * 4));
  }
  snap.fov_rad = ReadBeF32(mem, controller + 0x130);
  const double rx_v = snap.v_guest[0], ry_v = snap.v_guest[4], rz_v = snap.v_guest[8], rt_v = snap.v_guest[12];
  const double ux_v = snap.v_guest[1], uy_v = snap.v_guest[5], uz_v = snap.v_guest[9], ut_v = snap.v_guest[13];
  const double fx_v = snap.v_guest[2], fy_v = snap.v_guest[6], fz_v = snap.v_guest[10], ft_v = snap.v_guest[14];
  const double eye_d[3] = {
      -(rt_v * rx_v + ut_v * ux_v + ft_v * fx_v),
      -(rt_v * ry_v + ut_v * uy_v + ft_v * fy_v),
      -(rt_v * rz_v + ut_v * uz_v + ft_v * fz_v),
  };
  snap.camera_valid = IsValidGuestViewMatrix(snap.v_guest, eye_d) ? 1u : 0u;
  if (!snap.camera_valid) return;

  constexpr uint32_t kWheelStride = pinyon_shift::fh1::kTitleUpdateV4 ? 1040u : 1024u;
  constexpr uint32_t kWheelContactOfs = pinyon_shift::fh1::kTitleUpdateV4 ? 800u : 796u;
  constexpr uint32_t kWheelRadiusOfs = pinyon_shift::fh1::kTitleUpdateV4 ? 832u : 816u;
  constexpr uint32_t kBodyCgOfs = pinyon_shift::fh1::kTitleUpdateV4 ? 0x4EE0u : 0x4EA0u;
  static constexpr uint32_t kGuestWheelForShift[4] = {0u, 1u, 3u, 2u};

  for (uint32_t entry = begin; entry < end && snap.car_count < CoherentSimPoseSnapshot::kMaxCars;
       entry += 4u) {
    const uint32_t car = ReadGuestPtr(mem, entry, 12448u);
    if (!car) continue;
    const uint32_t dyn = ReadGuestPtr(mem, car + 0x2D90u, 3936u + 4u * kWheelStride);
    if (!dyn) continue;
    const uint32_t body = dyn - 0xAD0u;
    if (!GuestReadable(mem, body, kBodyCgOfs + 0x20u)) continue;
    const double cg_x = double(ReadBeF32(mem, body + kBodyCgOfs));
    const double cg_y = double(ReadBeF32(mem, body + kBodyCgOfs + 4u));
    const double cg_z = double(ReadBeF32(mem, body + kBodyCgOfs + 8u));
    if (!std::isfinite(cg_x) || !std::isfinite(cg_y) || !std::isfinite(cg_z)) continue;

    CoherentCarPose& cp = snap.cars[snap.car_count];
    cp = {};
    cp.stable_id = car;
    if (ReadBeU32(mem, car + 11728u) == 0u) {
      snap.player_stable_id = car;
    }
    cp.rx[0] = ReadBeF32(mem, body + 0x70u);
    cp.rx[1] = ReadBeF32(mem, body + 0x74u);
    cp.rx[2] = ReadBeF32(mem, body + 0x78u);
    cp.ry[0] = ReadBeF32(mem, body + 0x80u);
    cp.ry[1] = ReadBeF32(mem, body + 0x84u);
    cp.ry[2] = ReadBeF32(mem, body + 0x88u);
    cp.rz[0] = ReadBeF32(mem, body + 0x90u);
    cp.rz[1] = ReadBeF32(mem, body + 0x94u);
    cp.rz[2] = ReadBeF32(mem, body + 0x98u);
    const float cg_off_x = ReadBeF32(mem, body + 0x150u);
    const float cg_off_y = ReadBeF32(mem, body + 0x154u);
    const float cg_off_z = ReadBeF32(mem, body + 0x158u);
    const bool have_exact_origin =
        std::isfinite(cg_off_x) && std::isfinite(cg_off_y) && std::isfinite(cg_off_z) &&
        std::fabs(cg_off_x) < 3.0f && std::fabs(cg_off_y) < 3.0f && std::fabs(cg_off_z) < 3.0f;
    if (have_exact_origin) {
      cp.position[0] = cg_x + double(cg_off_x) * cp.rx[0] + double(cg_off_y) * cp.ry[0] +
                       double(cg_off_z) * cp.rz[0];
      cp.position[1] = cg_y + double(cg_off_x) * cp.rx[1] + double(cg_off_y) * cp.ry[1] +
                       double(cg_off_z) * cp.rz[1];
      cp.position[2] = cg_z + double(cg_off_x) * cp.rx[2] + double(cg_off_y) * cp.ry[2] +
                       double(cg_off_z) * cp.rz[2];
      cp.exact_chassis_transform = 1u;
    } else {
      cp.position[0] = cg_x;
      cp.position[1] = cg_y;
      cp.position[2] = cg_z;
      cp.exact_chassis_transform = 0u;
    }
    cp.velocity[0] = ReadBeF32(mem, body + 0xC0u);
    cp.velocity[1] = ReadBeF32(mem, body + 0xC4u);
    cp.velocity[2] = ReadBeF32(mem, body + 0xC8u);

    const float steer_in = ReadBeF32(mem, dyn + 3904u + 8u);
    float front_steer_sum = 0.0f;
    uint32_t front_steer_n = 0u;
    for (uint32_t w = 0u; w < 4u; ++w) {
      const uint32_t gw = kGuestWheelForShift[w];
      const uint32_t wb = dyn + 3936u + gw * kWheelStride;
      CoherentWheelPose& wp = cp.wheels[w];
      wp.omega_rad_s = ReadBeF32(mem, wb + 12u);
      wp.spin_rad = ReadBeF32(mem, wb + 8u);
      wp.radius = ReadBeF32(mem, wb + kWheelRadiusOfs);
      wp.contact = ReadU8(mem, wb + kWheelContactOfs);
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
          const float local_x = wfx * cp.rx[0] + wfy * cp.rx[1] + wfz * cp.rx[2];
          const float local_z = wfx * cp.rz[0] + wfy * cp.rz[1] + wfz * cp.rz[2];
          wp.steer_rad =
              std::clamp(std::atan2(local_x, std::max(std::fabs(local_z), 0.1f)), -0.75f, 0.75f);
          front_steer_sum += wp.steer_rad;
          ++front_steer_n;
        } else {
          wp.steer_rad = steer_in * 0.65f;
        }
      }
      if (wp.contact != 0u) {
        const double cpx = double(ReadBeF32(mem, wb + 208u));
        const double cpy = double(ReadBeF32(mem, wb + 212u));
        const double cpz = double(ReadBeF32(mem, wb + 216u));
        if (std::isfinite(cpx) && std::isfinite(cpy) && std::isfinite(cpz)) {
          const double cdx = cpx - cp.position[0];
          const double cdy = cpy - cp.position[1];
          const double cdz = cpz - cp.position[2];
          if (cdx * cdx + cdy * cdy + cdz * cdz < 16.0) {
            wp.contact_pos[0] = float(cpx);
            wp.contact_pos[1] = float(cpy);
            wp.contact_pos[2] = float(cpz);
            wp.has_contact_pos = 1u;
          }
        }
      }
      if (have_exact_origin) {
        const double vhx = double(ReadBeF32(mem, wb + 224u));
        const double vhy = double(ReadBeF32(mem, wb + 228u));
        const double vhz = double(ReadBeF32(mem, wb + 232u));
        if (std::isfinite(vhx) && std::isfinite(vhy) && std::isfinite(vhz)) {
          const double dx = vhx - cp.position[0];
          const double dy = vhy - cp.position[1];
          const double dz = vhz - cp.position[2];
          if (dx * dx + dy * dy + dz * dz < 16.0) {
            wp.local_centre[0] = float(dx * cp.rx[0] + dy * cp.rx[1] + dz * cp.rx[2]);
            wp.local_centre[1] = float(dx * cp.ry[0] + dy * cp.ry[1] + dz * cp.ry[2]);
            wp.local_centre[2] = float(dx * cp.rz[0] + dy * cp.rz[1] + dz * cp.rz[2]);
            wp.valid_vis_hub = 1u;
            ++cp.valid_vis_hubs;
          }
        }
      }
    }
    if (front_steer_n > 0u) {
      cp.front_steer_rad = front_steer_sum / float(front_steer_n);
      cp.has_front_steer = 1u;
    }
    ++snap.car_count;
  }
  if (snap.car_count > 0u && snap.player_stable_id != 0u) {
    snap.valid = 1u;
    g_coherent_pose_ring.Publish(snap);
  }
#endif
}

void RequestParityBundle(std::string_view name) {
  RequestNamedParityBundle(std::string(name));
}

bool SubmitUi4CommandStream(const ::ShiftUi4FixedFuncCommandStream& stream) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
  return State().SubmitUi4CommandStream(stream);
#else
  (void)stream;
  return false;
#endif
}

bool RenderNativeCarThumbnailRgba(const ::ShiftCarThumbnailDesc& desc,
                                  std::vector<uint8_t>& out_rgba, std::string* err_out) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
  return State().RenderNativeCarThumbnailRgba(desc, out_rgba, err_out);
#else
  (void)desc;
  out_rgba.clear();
  if (err_out) *err_out = "native ForzaTech renderer disabled at compile time";
  return false;
#endif
}

uint32_t GetRenderAbiVersion() {
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
  return SHIFT_FORZATECH_RENDER_ABI_VERSION;
#else
  return 0u;
#endif
}

void SetSessionRecordingEnabled(bool enabled) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
  State().SetSessionRecording(enabled);
#else
  (void)enabled;
#endif
}

uint32_t DrainRenderMissingEvents(std::vector<diagnostics::SessionMissingEvent>& out,
                                    uint32_t max_events) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
  return State().DrainMissingEvents(out, max_events);
#else
  (void)out;
  (void)max_events;
  return 0u;
#endif
}

void NotifyGuestLiveryBakeCompleted() noexcept {
  g_livery_bake_generation.fetch_add(1u, std::memory_order_release);
}

uint64_t GetGuestLiveryBakeGeneration() noexcept {
  return g_livery_bake_generation.load(std::memory_order_acquire);
}

void SetHostUiSuppressingGuestUi4(bool suppress) noexcept {
  g_host_ui_suppress_guest_ui4.store(suppress, std::memory_order_release);
}

bool IsHostUiSuppressingGuestUi4() noexcept {
  return g_host_ui_suppress_guest_ui4.load(std::memory_order_acquire);
}

void SetHostUiLivePreview(bool active) noexcept {
  g_host_ui_live_preview.store(active, std::memory_order_release);
}

bool IsHostUiLivePreview() noexcept {
  return g_host_ui_live_preview.load(std::memory_order_acquire);
}

std::string GetLivePreviewStatsSummary() {
  NativeRenderUiSnapshot snap{};
  GetNativeRenderUiSnapshot(snap);
  char buf[96]{};
  if (snap.live_fps > 0.5f && snap.gpu_frame_ms > 0.01f) {
    std::snprintf(buf, sizeof(buf), "%.0f FPS | %.1f MS GPU", snap.live_fps, snap.gpu_frame_ms);
    return std::string(buf);
  }
  if (snap.live_fps > 0.5f) {
    std::snprintf(buf, sizeof(buf), "%.0f FPS", snap.live_fps);
    return std::string(buf);
  }
  if (snap.gpu_frame_ms > 0.01f) {
    std::snprintf(buf, sizeof(buf), "%.1f MS GPU", snap.gpu_frame_ms);
    return std::string(buf);
  }
  return {};
}

bool DumpNativeFrameManifest(const std::filesystem::path& output_dir, bool include_depth) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
  return State().DumpFrameManifest(output_dir, include_depth);
#else
  (void)output_dir;
  (void)include_depth;
  return false;
#endif
}

}  // namespace pinyon_shift::native_renderer::forzatech_bridge
