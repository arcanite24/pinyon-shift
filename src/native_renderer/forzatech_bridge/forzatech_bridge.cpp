#include "native_renderer/forzatech_bridge/forzatech_bridge.h"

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
    pinyon_shift_native_renderer, "xenos", "Graphics",
    "3D world/car renderer backend: 'xenos' (default Xenos PM4 executor) or 'native' "
    "(Shift Engine native Vulkan 1.3 ForzaTech renderer on the borrowed VkDevice)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_renderer_msaa, 4, "Graphics",
                      "MSAA sample count for native ForzaTech renderer (1, 2, or 4)")
    .range(1, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_renderer_shadow_size, 2048, "Graphics",
                      "Sun shadow cascade resolution for native ForzaTech renderer")
    .range(0, 4096)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_renderer_shadow_cascades, 2, "Graphics",
                      "Sun shadow cascade count for native ForzaTech renderer (2 or 3)")
    .range(2, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_renderer_quality, 2, "Graphics",
                      "Native ForzaTech renderer quality preset (0=Low, 1=Medium, 2=High, 3=Ultra)")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_native_renderer_rt, 0, "Graphics",
                      "Native ForzaTech hardware ray tracing (0=Off, 1=Hybrid, 2=PathTrace)")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(
    pinyon_shift_native_renderer_bypass_stage, 3, "Graphics",
    "Native ForzaTech guest PM4 bypass stage (1=GPU skip only, 2=+RunCommandBuffer skip, "
    "3=+direct D3D draw elision with 1:1 Xenos Transmittance-Alpha HUD [default], "
    "4=+experimental native HUD/minimap zero-Xenos bypass)")
    .range(1, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(
    pinyon_shift_native_renderer_compare, 0, "Graphics",
    "Lockstep Xenos vs Native ForzaTech visual comparison (0=Off, 1=Half-Half Xenos|Native, "
    "2=Xenos|Diff Heatmap, 3=Full-Res Side-by-Side 2xW)")
    .range(0, 3)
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
std::atomic<bool> g_narrow_view{true};
std::atomic<bool> g_map_view_active{false};
std::atomic<bool> g_pause_menu_open{false};
std::atomic<bool> g_bypass_active{false};
std::atomic<bool> g_full_bypass_active{false};
std::atomic<bool> g_renderer_ready{false};
std::atomic<bool> g_native_fmv_active{false};
std::atomic<bool> g_native_fmv_finished{false};
std::atomic<uint64_t> g_bypassed_cmdbufs{0};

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
  decltype(&shift_render_set_car_livery_rgba) set_car_livery_rgba = nullptr;
  decltype(&shift_render_set_car_livery_blocks) set_car_livery_blocks = nullptr;
  decltype(&shift_render_compose_car_livery) compose_car_livery = nullptr;
  decltype(&shift_render_clear_car_livery) clear_car_livery = nullptr;
  decltype(&shift_render_set_car_damage) set_car_damage = nullptr;
  decltype(&shift_render_record_frame) record_frame = nullptr;
  decltype(&shift_render_set_quality) set_quality = nullptr;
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
    record_frame = reinterpret_cast<decltype(record_frame)>(sym("shift_render_record_frame"));
    set_quality = reinterpret_cast<decltype(set_quality)>(sym("shift_render_set_quality"));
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
  bool valid = false;
};

struct SceneSnapshot {
  static constexpr uint32_t kMaxCars = 32;
  static constexpr uint32_t kMaxCheckpoints = 8;
  static constexpr uint32_t kMaxDrivingLine = 128;
  uint64_t seq = 0;
  bool valid_3d = false;
  bool pure_driving_stage4 = false;
  uint32_t game_mode = 0;
  uint32_t track_id = 317;
  uint32_t camera_mode = 0;
  bool is_paused = false;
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
  bool rearview_mirror_enabled = false;
  float mirror_vp[16]{};
  float mirror_eye[3]{};
  uint32_t car_count = 0;
  ShiftCarState cars[kMaxCars]{};
  LiveryMirrorEntry liveries[kMaxCars]{};
  DamageMirrorState player_damage{};
  uint32_t checkpoint_count = 0;
  ShiftCheckpointState checkpoints[kMaxCheckpoints]{};
  uint32_t driving_line_count = 0;
  ShiftDrivingLineVertex driving_line[kMaxDrivingLine]{};
  ShiftDrivingHudState hud{};
  ShiftMinimapBlip hud_blips[kMaxCars]{};
};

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
  if (ReadBeU32(mem, iface) == kDeferredVtable) {
    iface = ReadGuestPtr(mem, iface + 4u, 5700u);
  }
  return (iface && GuestReadable(mem, iface, 5700u)) ? iface : 0u;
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

void ReadPlayerDamageState(rex::memory::Memory* mem, uint32_t car_model, uint64_t stable_id,
                           DamageMirrorState& out) {
  out = {};
  out.stable_id = stable_id;
  if (!car_model) return;
  const uint32_t begin = ReadBeU32(mem, car_model + 32844u);
  const uint32_t end = ReadBeU32(mem, car_model + 32848u);
  if (end <= begin || end - begin > 8u * 64u || !GuestReadable(mem, begin, end - begin)) return;
  float max_dmg = 0.0f;
  uint32_t detached_mask = 0u;
  uint32_t idx = 0u;
  for (uint32_t p = begin; p + 8u <= end && idx < 32u; p += 8u, ++idx) {
    const uint32_t part = ReadGuestPtr(mem, p, 268u);
    if (!part) continue;
    const uint8_t det = ReadU8(mem, part + 30u);
    if (det != 0u && idx < 5u) detached_mask |= (1u << idx);
    const float dmg = ReadBeF32(mem, part + 256u);
    if (std::isfinite(dmg) && dmg >= 0.0f && dmg <= 2.0f) {
      max_dmg = std::max(max_dmg, std::min(dmg, 1.0f));
    }
  }
  out.overall_damage = max_dmg;
  out.detached_mask = detached_mask;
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

void ReadPlayerCheckpoints(rex::memory::Memory* mem, uint32_t player_car, SceneSnapshot& out) {
  out.checkpoint_count = 0;
  const uint32_t tracker = ReadGuestPtr(mem, player_car + 11744u, 48u);
  if (!tracker) return;
  const uint32_t begin = ReadBeU32(mem, tracker + 20u);
  const uint32_t end = ReadBeU32(mem, tracker + 24u);
  if (end <= begin || (end - begin) % 96u != 0u) return;
  const uint32_t total = (end - begin) / 96u;
  if (total == 0u || total > 256u || !GuestReadable(mem, begin, end - begin)) return;
  const int32_t next_gate = int32_t(ReadBeU32(mem, tracker + 36u));
  const uint32_t start_idx = (next_gate >= 0 && uint32_t(next_gate) < total) ? uint32_t(next_gate) : 0u;
  for (uint32_t k = 0; k < 3u && start_idx + k < total && out.checkpoint_count < SceneSnapshot::kMaxCheckpoints; ++k) {
    const uint32_t cp = begin + (start_idx + k) * 96u;
    const float cx = ReadBeF32(mem, cp + 0u);
    const float cy = ReadBeF32(mem, cp + 4u);
    const float cz = ReadBeF32(mem, cp + 8u);
    const float lx = ReadBeF32(mem, cp + 16u);
    const float lz = ReadBeF32(mem, cp + 24u);
    const float rx = ReadBeF32(mem, cp + 32u);
    const float rz = ReadBeF32(mem, cp + 40u);
    if (!std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(cz)) continue;
    const float dx = rx - lx;
    const float dz = rz - lz;
    const float width = std::clamp(std::sqrt(dx * dx + dz * dz), 6.0f, 40.0f);
    ShiftCheckpointState& dst = out.checkpoints[out.checkpoint_count++];
    dst.center[0] = cx;
    dst.center[1] = cy;
    dst.center[2] = cz;
    dst.heading_rad = std::atan2(dx, -dz);
    dst.width_m = width;
    dst.is_finish = (start_idx + k + 1u == total) ? 1u : 0u;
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
  const uint32_t rl = ReadGuestPtr(mem, kRacelineGlobal, 64u);
  if (!rl) return;
  if (ReadU8(mem, rl + 56u) == 0u || ReadBeU32(mem, rl + 52u) == 0u) return;
  const uint32_t begin = ReadBeU32(mem, rl + 36u);
  const uint32_t end = ReadBeU32(mem, rl + 40u);
  if (end <= begin || (end - begin) % 80u != 0u) return;
  const uint32_t total = (end - begin) / 80u;
  if (total < 2u || total > 8192u || !GuestReadable(mem, begin, end - begin)) return;
  // Find nearest node to player and emit up to kMaxDrivingLine nodes ahead.
  uint32_t best = 0u;
  double best_d2 = 1e30;
  const uint32_t stride = total > 512u ? 4u : 1u;
  for (uint32_t i = 0; i < total; i += stride) {
    const uint32_t n = begin + i * 80u;
    const double dx = double(ReadBeF32(mem, n + 0u)) - player_pos[0];
    const double dz = double(ReadBeF32(mem, n + 8u)) - player_pos[2];
    const double d2 = dx * dx + dz * dz;
    if (d2 < best_d2) {
      best_d2 = d2;
      best = i;
    }
  }
  if (best_d2 > 22500.0) return;  // >150m away from driving line
  for (uint32_t k = 0; k < SceneSnapshot::kMaxDrivingLine && best + k < total; ++k) {
    const uint32_t n = begin + (best + k) * 80u;
    const float px = ReadBeF32(mem, n + 0u);
    const float py = ReadBeF32(mem, n + 4u);
    const float pz = ReadBeF32(mem, n + 8u);
    if (!std::isfinite(px) || !std::isfinite(py) || !std::isfinite(pz)) break;
    const uint32_t argb = ReadBeU32(mem, n + 64u);
    const float a = float((argb >> 24) & 0xFFu) / 255.0f;
    if (a < 0.02f) continue;
    ShiftDrivingLineVertex& v = out.driving_line[out.driving_line_count++];
    v.position[0] = px;
    v.position[1] = py;
    v.position[2] = pz;
    v.color_rgba[0] = float((argb >> 16) & 0xFFu) / 255.0f;
    v.color_rgba[1] = float((argb >> 8) & 0xFFu) / 255.0f;
    v.color_rgba[2] = float(argb & 0xFFu) / 255.0f;
    v.color_rgba[3] = a * (1.0f - float(k) / float(SceneSnapshot::kMaxDrivingLine));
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

class BridgeState {
 public:
  static constexpr uint32_t kRingSize = 4;
  static constexpr uint32_t kTargetSlots = 4;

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
    std::lock_guard<std::mutex> lock(mutex_);
    ShutdownRendererLocked();
    graphics_system_ = nullptr;
    const uint64_t skipped_cb = g_bypassed_cmdbufs.load(std::memory_order_relaxed);
    if (skipped_cb > 0u) {
      REXLOG_INFO("ForzaTech native renderer bypassed {} guest RunCommandBuffer calls", skipped_cb);
    }
  }

  void ObserveVdSwap(uint64_t seq) {
    const uint32_t compare_mode = REXCVAR_GET(pinyon_shift_native_renderer_compare);
    const bool want_native =
        (REXCVAR_GET(pinyon_shift_native_renderer) == "native") || compare_mode != 0u;
    const bool want_audio = REXCVAR_GET(pinyon_shift_native_audio);
    if (!want_native && !want_audio) {
      SetBypassState(false, false);
      pinyon_shift::native_audio::forzatech_audio_bridge::NotifyNotDriving();
      return;
    }
    if (want_native && !g_renderer_ready.load(std::memory_order_acquire) &&
        !init_started_.load(std::memory_order_acquire) &&
        !shutting_down_.load(std::memory_order_acquire)) {
      MaybeStartAsyncInit();
    }
    SceneSnapshot snap{};
    snap.seq = seq;
    const auto ct0 = std::chrono::steady_clock::now();
    CaptureGuestScene(snap);
    last_capture_ms_.store(
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - ct0).count(),
        std::memory_order_relaxed);
    if (!want_native) {
      SetBypassState(false, false);
      return;
    }
    const uint32_t slot = ring_write_.load(std::memory_order_relaxed) & (kRingSize - 1u);
    ring_[slot] = snap;
    ring_write_.fetch_add(1u, std::memory_order_release);
    // In compare mode (1 or 2), keep Xenos 3D rendering active so left half shows
    // Xenos and right half shows lockstep Native ForzaTech on the exact same frame.
    const bool can_bypass =
        (compare_mode == 0u) && snap.valid_3d && g_renderer_ready.load(std::memory_order_acquire);
    const bool stage4_eligible =
        can_bypass && REXCVAR_GET(pinyon_shift_native_renderer_bypass_stage) >= 4u &&
        snap.pure_driving_stage4;
    // Wait 15 stable pure-driving frames before activating Stage 4 so the first
    // freeroam frame finishes guest D3D/UI4 initialization; exit Stage 4 in 0 frames.
    if (stage4_eligible) {
      if (stage4_stable_frames_ < 15u) ++stage4_stable_frames_;
    } else {
      stage4_stable_frames_ = 0u;
    }
    const bool want_full_bypass = stage4_eligible && (stage4_stable_frames_ >= 15u);
    SetBypassState(can_bypass, want_full_bypass);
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
    const bool pause_open = g_pause_menu_open.load(std::memory_order_relaxed);
    if (map_active) {
      had_live_driving_frame_ = false;
      pinyon_shift::native_audio::forzatech_audio_bridge::NotifyNotDriving();
      return;
    }
    if (narrow_view && !pause_open && !had_live_driving_frame_) {
      pinyon_shift::native_audio::forzatech_audio_bridge::NotifyNotDriving();
      return;
    }

    const uint32_t holder = ReadGuestPtr(mem, FH1_ADDR(0x832DF024u), 8);
    const uint32_t manager = holder ? ReadGuestPtr(mem, holder + 4, 56) : 0;
    const uint32_t world = manager ? ReadGuestPtr(mem, manager + 4, 0x104) : 0;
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
    if (mode != 3u && mode != 17u && mode != 18u && mode != 20u) {
      had_live_driving_frame_ = false;
      pinyon_shift::native_audio::forzatech_audio_bridge::NotifyNotDriving();
      return;
    }
    out.is_paused = pause_open || narrow_view;
    out.game_mode = mode;
    out.track_id = ReadBeU32(mem, session + 60);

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
    const float aspect = (16.0f / 9.0f) * g_aspect_scale.load(std::memory_order_relaxed);
    const double near_plane = (out.camera_mode == 2u) ? 0.08 : 0.25;
    out.near_plane = float(near_plane);
    BuildVulkanVpFromGuestView(v_guest, fov_rad, aspect, near_plane, out.view_proj_d, out.eye_d,
                               out.proj00, out.proj11);

    const uint32_t begin = ReadBeU32(mem, world + 128);
    const uint32_t end = ReadBeU32(mem, world + 132);
    if (end < begin || end - begin > 4u * 64u || !GuestReadable(mem, begin, end - begin)) return;

    const bool night_lights =
        out.time_of_day_sec < 482.0f * 60.0f || out.time_of_day_sec > 1130.0f * 60.0f;
    uint32_t player_idx = UINT32_MAX;
    uint32_t player_car_addr = 0u;
    uint32_t player_dyn_addr = 0u;
    float player_rx[3]{1.0f, 0.0f, 0.0f};
    float player_ry[3]{0.0f, 1.0f, 0.0f};
    float player_rz[3]{0.0f, 0.0f, 1.0f};
    for (uint32_t entry = begin; entry < end && out.car_count < SceneSnapshot::kMaxCars;
         entry += 4) {
      const uint32_t car = ReadGuestPtr(mem, entry, 12448u);
      if (!car) continue;
      const uint32_t dyn = ReadGuestPtr(mem, car + 0x2D90u, 3936u + 4u * 1024u);
      if (!dyn) continue;
      const uint32_t body = dyn - 0xAD0u;
      if (!GuestReadable(mem, body, 0x4EC0u)) continue;

      ShiftCarState& cs = out.cars[out.car_count];
      cs = {};
      cs.stable_id = car;
      cs.car_id = ReadBeU32(mem, car + 11856u);
      ReadGuestMsvcString(mem, car + 12388u, cs.media_name, sizeof(cs.media_name));
      const uint32_t driver_type = ReadBeU32(mem, car + 11728u);
      cs.is_player = (driver_type == 0u) ? 1u : 0u;
      cs.is_cockpit_view = (cs.is_player && out.camera_mode == 2u) ? 1u : 0u;
      cs.prefer_slod = (driver_type == 4u) ? 1u : 0u;
      cs.fade_alpha = 1.0f;
      cs.paint_rgb[0] = 0.82f;
      cs.paint_rgb[1] = 0.14f;
      cs.paint_rgb[2] = 0.12f;
      ReadCarPaint(mem, car, cs);

      const uint32_t pres = ResolveCarPresentation(mem, car);
      const uint32_t car_model = ResolveCarModel(mem, pres);
      ReadCarLiveryDescriptor(mem, car_model, cs.stable_id, out.liveries[out.car_count]);
      if (cs.is_player && car_model) {
        ReadPlayerDamageState(mem, car_model, cs.stable_id, out.player_damage);
      }

      cs.position[0] = double(ReadBeF32(mem, body + 0x4EA0u));
      cs.position[1] = double(ReadBeF32(mem, body + 0x4EA4u));
      cs.position[2] = double(ReadBeF32(mem, body + 0x4EA8u));
      if (!std::isfinite(cs.position[0]) || !std::isfinite(cs.position[1]) ||
          !std::isfinite(cs.position[2])) {
        continue;
      }
      float rx[3] = {ReadBeF32(mem, body + 0x70u), ReadBeF32(mem, body + 0x74u),
                     ReadBeF32(mem, body + 0x78u)};
      float ry[3] = {ReadBeF32(mem, body + 0x80u), ReadBeF32(mem, body + 0x84u),
                     ReadBeF32(mem, body + 0x88u)};
      float rz[3] = {ReadBeF32(mem, body + 0x90u), ReadBeF32(mem, body + 0x94u),
                     ReadBeF32(mem, body + 0x98u)};
      BasisRowsToQuat(rx, ry, rz, cs.orientation_quat);
      cs.velocity[0] = ReadBeF32(mem, body + 0xC0u);
      cs.velocity[1] = ReadBeF32(mem, body + 0xC4u);
      cs.velocity[2] = ReadBeF32(mem, body + 0xC8u);

      const float speed_mps = ReadBeF32(mem, dyn + 3128u);
      const float brake_in = ReadBeF32(mem, dyn + 3904u + 4u);
      const float steer_in = ReadBeF32(mem, dyn + 3904u + 8u);
      const uint8_t gear = ReadU8(mem, dyn + 2240u);
      cs.steer_wheel_rad = steer_in * 1.57f;
      cs.has_lamp_vectors = 1u;
      cs.dynamic_lights_amount[0] = (speed_mps > 0.25f && brake_in > 0.08f) ? 1.0f : 0.0f;
      cs.dynamic_lights_amount[1] = (gear == 0u) ? 1.0f : 0.0f;
      cs.dynamic_lights_2[0] = night_lights ? 1.0f : 0.0f;
      cs.dynamic_lights_2[2] = 1.0f;  // DRL

      double cg_ground_sum = 0.0;
      uint32_t cg_ground_count = 0u;
      for (uint32_t w = 0; w < 4u; ++w) {
        const uint32_t wb = dyn + 3936u + w * 1024u;
        const float omega = ReadBeF32(mem, wb + 12u);
        cs.wheels[w].omega_rad_s = std::isfinite(omega) ? omega : 0.0f;
        cs.wheels[w].spin_rad =
            std::fmod(out.real_time_sec * cs.wheels[w].omega_rad_s, 6.2831853f);
        cs.wheels[w].steer_rad = (w < 2u) ? (steer_in * 0.65f) : 0.0f;
        cs.wheels[w].radius = 0.33f;
        cs.wheels[w].right_side = (w == 1u || w == 2u) ? 1u : 0u;
        cs.wheels[w].surface_index = ReadU8(mem, wb + 337u);
        cs.wheels[w].slip_ratio = ReadBeF32(mem, wb + 496u);
        cs.wheels[w].slip_angle = ReadBeF32(mem, wb + 520u);
        cs.wheels[w].contact = ReadU8(mem, wb + 796u);
        if (cs.wheels[w].contact != 0u) {
          const double wx = double(ReadBeF32(mem, wb + 208u));
          const double wy = double(ReadBeF32(mem, wb + 212u));
          const double wz = double(ReadBeF32(mem, wb + 216u));
          if (std::isfinite(wx) && std::isfinite(wy) && std::isfinite(wz)) {
            const double dx = cs.position[0] - wx;
            const double dy = cs.position[1] - wy;
            const double dz = cs.position[2] - wz;
            const double d2 = dx * dx + dy * dy + dz * dz;
            const double h_up = dx * double(ry[0]) + dy * double(ry[1]) + dz * double(ry[2]);
            if (d2 < 12.25 && h_up > -0.25 && h_up < 1.15) {
              cg_ground_sum += h_up;
              ++cg_ground_count;
            }
          }
        }
      }
      // body+0x4EA0 is the physics centre of mass (CG); wb+208 is the wheel hub centre.
      // Subtract CG-to-hub height here; shift_forzatech_render drops by each car's exact tyre radius.
      double cg_height = 0.25;
      if (cg_ground_count >= 2u) {
        cg_height = cg_ground_sum / double(cg_ground_count);
        car_cg_height_[cs.stable_id] = cg_height;
      } else if (auto it = car_cg_height_.find(cs.stable_id); it != car_cg_height_.end()) {
        cg_height = it->second;
      }
      cs.position[0] -= double(ry[0]) * cg_height;
      cs.position[1] -= double(ry[1]) * cg_height;
      cs.position[2] -= double(ry[2]) * cg_height;
      // Keep carbin rest wheel hub centres (SceneHost replaces centre[1] when
      // has_wheel_suspension is set, so leaving 0 keeps exact wheel-arch fit).
      cs.has_wheel_suspension = 0u;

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

    // SceneHost expects player car at index 0.
    if (player_idx != UINT32_MAX && player_idx != 0u) {
      std::swap(out.cars[0], out.cars[player_idx]);
      std::swap(out.liveries[0], out.liveries[player_idx]);
    }
    if (player_idx != UINT32_MAX) {
      if (out.camera_mode == 2u) {
        out.rearview_mirror_enabled = true;
        BuildRearviewMirrorVp(player_rx, player_ry, player_rz, out.cars[0].position,
                              out.mirror_vp, out.mirror_eye);
      }
      ReadPlayerCheckpoints(mem, player_car_addr, out);
      ReadDrivingLine(mem, out.cars[0].position, out);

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
        hud.abs_active = (int32_t(ReadBeU32(mem, player_dyn_addr + 3020u)) != 0) ? 1u : 0u;
        hud.abs_enabled = (int32_t(ReadBeU32(mem, player_dyn_addr + 3436u)) != 0) ? 1u : 0u;
        const float tcs_f = ReadBeF32(mem, player_dyn_addr + 3004u);
        hud.tcs_active = (std::isfinite(tcs_f) && tcs_f >= 0.1f) ? 1u : 0u;
        hud.tcs_enabled = 1u;
        hud.stm_active = (int32_t(ReadBeU32(mem, player_dyn_addr + 3016u)) != 0) ? 1u : 0u;
        hud.stm_enabled = 1u;
        hud.metric_units = 1u;
        hud.show_minimap = 1u;
        hud.player_x = out.cars[0].position[0];
        hud.player_z = out.cars[0].position[2];
        const float cam_fx = v_guest[2];
        const float cam_fz = v_guest[10];
        if (cam_fx * cam_fx + cam_fz * cam_fz > 1e-4f) {
          hud.player_heading_rad = std::atan2(cam_fx, cam_fz);
        } else {
          hud.player_heading_rad = std::atan2(player_rz[0], player_rz[2]);
        }
        const bool race_started = ReadU8(mem, manager + 14u) != 0u;
        hud.in_race = (mode == 18u || (race_started && out.checkpoint_count > 0u)) ? 1u : 0u;
        if (hud.in_race) {
          const double rtime = ReadBeF64(mem, manager + 32u);
          if (std::isfinite(rtime) && rtime >= 0.0 && rtime < 86400.0) hud.race_time_s = rtime;
        }
        uint32_t blips = 0u;
        for (uint32_t ci = 1u; ci < out.car_count && blips < SceneSnapshot::kMaxCars; ++ci) {
          const ShiftCarState& oc = out.cars[ci];
          ShiftMinimapBlip& b = out.hud_blips[blips++];
          b = {};
          b.world_x = oc.position[0];
          b.world_z = oc.position[2];
          b.world_y = float(oc.position[1]);
          b.kind = oc.prefer_slod ? 0u : 1u;
          b.color_rgba = oc.prefer_slod ? 0xE8D8D8D8u : 0xFF369CFFu;
        }
        hud.blip_count = blips;
      }

      // Pure-driving Stage 4 gate: require CGameControl owner == 0 (no Pause,
      // World Map, Photo Mode, Garage, Rewind, or modal UI4 dialog) and normal
      // LoadGame state == 22.
      const uint32_t gc = ReadGuestPtr(mem, FH1_ADDR(0x832E4A9Cu), 8u);
      const uint32_t game_ctrl_owner = gc ? ReadBeU32(mem, gc) : 1u;
      const uint32_t loader = ReadGuestPtr(mem, FH1_ADDR(0x832E6364u), 4u);
      const bool load_game_ready = loader && (ReadBeU32(mem, loader) == 22u);
      bool hud_hidden = false;
      if (GuestReadable(mem, FH1_ADDR(0x833023C1u), 1u)) {
        hud_hidden = (ReadU8(mem, FH1_ADDR(0x833023C1u)) != 0u);
      }
      out.hud.enabled = (!hud_hidden && !out.is_paused) ? 1u : 0u;
      out.pure_driving_stage4 = !map_active && !narrow_view && !pause_open &&
                                (game_ctrl_owner == 0u) && load_game_ready &&
                                (out.camera_mode <= 4u) &&
                                (mode == 3u || mode == 17u || mode == 18u || mode == 20u);

      // Push live vehicle & AI telemetry to Stage 3b native audio engine.
      if (player_dyn_addr != 0u) {
        pinyon_shift::native_audio::forzatech_audio_bridge::DrivingAudioInput ai{};
        ai.valid_driving = true;
        ai.pure_driving = out.pure_driving_stage4;
        ai.is_paused = out.is_paused;
        ai.in_race = out.hud.in_race != 0u;
        ai.is_cockpit = (out.camera_mode == 2u);
        ai.track_id = out.track_id;
        ai.time_of_day_sec = out.time_of_day_sec;
        ai.car_media = out.cars[0].media_name;
        for (int k = 0; k < 3; ++k) {
          ai.position[k] = float(out.cars[0].position[k]);
          ai.velocity[k] = out.cars[0].velocity[k];
          ai.right[k] = player_rx[k];
          ai.forward[k] = player_rz[k];
        }
        ai.rpm = double(out.hud.rpm);
        ai.idle_rpm = 850.0;
        ai.redline_rpm = double(out.hud.redline_rpm);
        const float thr = ReadBeF32(mem, player_dyn_addr + 3904u);
        ai.throttle = std::isfinite(thr) ? std::clamp(double(thr), 0.0, 1.0) : 0.0;
        ai.speed_mps = double(out.hud.speed_mps);
        ai.gear = int32_t(out.hud.gear);
        for (int w = 0; w < 4; ++w) {
          ai.wheels[w].slip_ratio = out.cars[0].wheels[w].slip_ratio;
          ai.wheels[w].slip_angle = out.cars[0].wheels[w].slip_angle;
          ai.wheels[w].wheel_rpm = out.cars[0].wheels[w].omega_rad_s * 9.5492966f;
          ai.wheels[w].load = out.cars[0].wheels[w].contact ? 1.0f : 0.0f;
          ai.wheels[w].surface_index = int16_t(out.cars[0].wheels[w].surface_index);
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
          o.rpm = std::clamp(1100.0f + o.speed_mph * 65.0f, 900.0f, 7500.0f);
          o.is_traffic = oc.prefer_slod;
          o.archetype = oc.prefer_slod ? 6u : 0u;
          ai.other_cars.push_back(o);
        }
        pinyon_shift::native_audio::forzatech_audio_bridge::UpdateFromGuestScene(ai);
      } else {
        pinyon_shift::native_audio::forzatech_audio_bridge::NotifyNotDriving();
      }

      // In Bumper camera (camera_mode == 4), FH1 hides the player car body so
      // the front grille/wheels never occlude the forward view; mode 3 is Hood.
      if (out.camera_mode == 4u && out.car_count > 0u) {
        for (uint32_t k = 1u; k < out.car_count; ++k) {
          out.cars[k - 1u] = out.cars[k];
          out.liveries[k - 1u] = out.liveries[k];
        }
        --out.car_count;
      }
    }
    out.valid_3d = (player_idx != UINT32_MAX);
    if (out.valid_3d && !narrow_view && !pause_open) {
      had_live_driving_frame_ = true;
    } else if (!out.valid_3d) {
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
    shutting_down_.store(true, std::memory_order_release);
    g_renderer_ready.store(false, std::memory_order_release);
    g_bypass_active.store(false, std::memory_order_release);
    g_full_bypass_active.store(false, std::memory_order_release);
    JoinInitThread();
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
    desc.msaa = REXCVAR_GET(pinyon_shift_native_renderer_msaa);
    desc.shadow_size = REXCVAR_GET(pinyon_shift_native_renderer_shadow_size);
    desc.shadow_cascades = REXCVAR_GET(pinyon_shift_native_renderer_shadow_cascades);
    desc.anisotropy = 8.0f;
    desc.rt_mode = uint8_t(REXCVAR_GET(pinyon_shift_native_renderer_rt));
    desc.quality_preset = uint8_t(REXCVAR_GET(pinyon_shift_native_renderer_quality));
    desc.reverse_z = 1u;

    ShiftRenderContext* local_ctx = nullptr;
    char err[512]{};
    if (local_api.create(&desc, &local_ctx, err, sizeof(err)) != 0 || !local_ctx) {
      REXLOG_ERROR("ForzaTech native renderer create failed: {}", err);
      local_api.Unload();
      return;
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
      mdesc.world_name = "colorado";
      mdesc.stream_radius_m = 0.0f;
      if (local_api.mount_content(local_ctx, &mdesc, err, sizeof(err)) != 0) {
        REXLOG_WARN("ForzaTech content mount warning ({}): {}", game_u8, err);
      } else {
        REXLOG_INFO("ForzaTech native renderer mounted FH1 content from {} (async)", game_u8);
      }
      if (!shutting_down_.load(std::memory_order_acquire) && local_api.prewarm) {
        (void)local_api.prewarm(local_ctx, 1280u, 720u,
                                uint32_t(VK_FORMAT_A2B10G10R10_UNORM_PACK32), err, sizeof(err));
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
      applied_msaa_ = desc.msaa;
      applied_shadow_size_ = desc.shadow_size;
      applied_shadow_cascades_ = desc.shadow_cascades;
      applied_rt_ = desc.rt_mode;
      applied_quality_ = desc.quality_preset;
    }
    g_renderer_ready.store(true, std::memory_order_release);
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
    desc.msaa = REXCVAR_GET(pinyon_shift_native_renderer_msaa);
    desc.shadow_size = REXCVAR_GET(pinyon_shift_native_renderer_shadow_size);
    desc.shadow_cascades = REXCVAR_GET(pinyon_shift_native_renderer_shadow_cascades);
    desc.anisotropy = 8.0f;
    desc.rt_mode = uint8_t(REXCVAR_GET(pinyon_shift_native_renderer_rt));
    desc.quality_preset = uint8_t(REXCVAR_GET(pinyon_shift_native_renderer_quality));
    desc.reverse_z = 1u;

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
    if (!ctx_ || !api_.record_frame) return;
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
    fd.time_of_day_sec = p.snap.time_of_day_sec;
    fd.real_time_sec = p.snap.real_time_sec;
    fd.dt_sec = p.snap.dt_sec;
    fd.is_paused = p.snap.is_paused ? 1u : 0u;
    fd.want_motion_vectors = p.want_motion ? 1u : 0u;
    fd.rearview_mirror_enabled = p.snap.rearview_mirror_enabled ? 1u : 0u;
    std::memcpy(fd.mirror_vp, p.snap.mirror_vp, sizeof(fd.mirror_vp));
    std::memcpy(fd.mirror_eye, p.snap.mirror_eye, sizeof(fd.mirror_eye));
    fd.car_count = p.snap.car_count;
    fd.cars = p.snap.cars;
    fd.checkpoint_count = p.snap.checkpoint_count;
    fd.checkpoints = p.snap.checkpoints;
    fd.driving_line_vertex_count = p.snap.driving_line_count;
    fd.driving_line_vertices = p.snap.driving_line;
    ShiftDrivingHudState hud_local{};
    if (p.draw_native_hud) {
      hud_local = p.snap.hud;
      hud_local.blips = p.snap.hud_blips;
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
      last_depth_view_.store(info.depth_view, std::memory_order_release);
      last_motion_view_.store(info.motion_view, std::memory_order_release);
      last_depth_w_.store(info.depth_width, std::memory_order_release);
      last_depth_h_.store(info.depth_height, std::memory_order_release);
      if (api_.get_debug_stats) {
        const uint64_t now_ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                             std::chrono::steady_clock::now().time_since_epoch())
                                             .count());
        const uint64_t active_until = debug_overlay_active_until_ns_.load(std::memory_order_relaxed);
        const bool need_initial = !has_debug_stats_atomic_.load(std::memory_order_relaxed);
        if (need_initial ||
            (now_ns <= active_until && now_ns - last_debug_stats_poll_ns_ >= 100'000'000ull)) {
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
    const uint32_t msaa = REXCVAR_GET(pinyon_shift_native_renderer_msaa);
    const uint32_t shadow_size = REXCVAR_GET(pinyon_shift_native_renderer_shadow_size);
    const uint32_t shadow_cascades = REXCVAR_GET(pinyon_shift_native_renderer_shadow_cascades);
    const uint8_t rt = uint8_t(REXCVAR_GET(pinyon_shift_native_renderer_rt));
    const uint8_t quality = uint8_t(REXCVAR_GET(pinyon_shift_native_renderer_quality));
    if (api_.set_quality &&
        (msaa != applied_msaa_ || shadow_size != applied_shadow_size_ ||
         shadow_cascades != applied_shadow_cascades_ || rt != applied_rt_ ||
         quality != applied_quality_)) {
      WaitDeviceIdleLocked();
      char err[256]{};
      if (api_.set_quality(ctx_, msaa, shadow_size, shadow_cascades, rt, quality, err,
                           sizeof(err)) == 0) {
        applied_msaa_ = msaa;
        applied_shadow_size_ = shadow_size;
        applied_shadow_cascades_ = shadow_cascades;
        applied_rt_ = rt;
        applied_quality_ = quality;
        last_depth_view_.store(0u, std::memory_order_relaxed);
        last_motion_view_.store(0u, std::memory_order_relaxed);
      } else {
        REXLOG_WARN("ForzaTech set_quality failed: {}", err);
      }
    }

    if (api_.set_car_damage && latest.player_damage.valid &&
        (latest.player_damage.overall_damage != last_damage_.overall_damage ||
         latest.player_damage.detached_mask != last_damage_.detached_mask ||
         latest.player_damage.stable_id != last_damage_.stable_id)) {
      api_.set_car_damage(ctx_, latest.player_damage.stable_id, latest.player_damage.body_dirt,
                          latest.player_damage.tyre_dirt, latest.player_damage.overall_damage,
                          latest.player_damage.detached_mask);
      last_damage_ = latest.player_damage;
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
    const uint32_t compare_mode = REXCVAR_GET(pinyon_shift_native_renderer_compare);
    if (REXCVAR_GET(pinyon_shift_native_renderer) != "native" && compare_mode == 0u) return false;
    if (!g_renderer_ready.load(std::memory_order_acquire)) return false;
    const uint32_t wr = ring_write_.load(std::memory_order_acquire);
    if (wr == 0u) return false;
    const SceneSnapshot& latest = ring_[(wr - 1u) & (kRingSize - 1u)];
    if (!latest.valid_3d) return false;

    std::lock_guard<std::mutex> lock(mutex_);
    if (!ctx_) return false;
    SyncHotReloadAndLiveryLocked(latest);
    if (latest.track_id != active_track_id_) {
      const char* wname = (latest.track_id == 1148u) ? "ColoradoDirt" : "colorado";
      char err[256]{};
      const double fx = latest.car_count > 0 ? latest.cars[0].position[0] : latest.eye_d[0];
      const double fz = latest.car_count > 0 ? latest.cars[0].position[2] : latest.eye_d[2];
      if (api_.set_world(ctx_, wname, fx, fz, err, sizeof(err)) == 0) {
        active_track_id_ = latest.track_id;
      }
    }

    const uint32_t slot = target_index_++ % kTargetSlots;
    if (!EnsureTargetLocked(targets_[slot], req.width, req.height)) return false;

    RecordPayload& payload = payloads_[slot];
    payload.self = this;
    payload.snap = latest;
    payload.target = targets_[slot];
    payload.want_motion = req.want_motion_vectors;
    payload.is_fmv = false;
    payload.draw_native_hud = (compare_mode == 0u) &&
                              g_full_bypass_active.load(std::memory_order_acquire) &&
                              latest.pure_driving_stage4 && !req.has_hud &&
                              latest.hud.enabled != 0u;
    payload.jitter_x = req.jitter_x;
    payload.jitter_y = req.jitter_y;

    const double dx = latest.eye_d[0] - prev_eye_d_[0];
    const double dy = latest.eye_d[1] - prev_eye_d_[1];
    const double dz = latest.eye_d[2] - prev_eye_d_[2];
    const bool camera_cut = !has_prev_eye_ || (dx * dx + dy * dy + dz * dz > 100.0) ||
                            latest.camera_mode != prev_camera_mode_;
    prev_eye_d_[0] = latest.eye_d[0];
    prev_eye_d_[1] = latest.eye_d[1];
    prev_eye_d_[2] = latest.eye_d[2];
    prev_camera_mode_ = latest.camera_mode;
    has_prev_eye_ = true;

    out.active = true;
    out.record_callback = &RecordCallbackThunk;
    out.record_user = &payload;
    out.color_image = reinterpret_cast<uint64_t>(targets_[slot].image);
    out.color_view = reinterpret_cast<uint64_t>(targets_[slot].view);
    out.adapted_luminance = last_adapted_lum_.load(std::memory_order_relaxed);
    out.near_plane = latest.near_plane;
    out.far_plane = latest.far_plane;
    out.fov_y = latest.fov_y;
    out.jitter_x = -req.jitter_x;
    out.jitter_y = -req.jitter_y;
    out.cut = camera_cut;
    out.compare_mode = compare_mode;
    out.compare_split =
        float(std::clamp(REXCVAR_GET(pinyon_shift_native_renderer_compare_split), 0.05, 0.95));
    if (compare_mode == 0u && req.want_motion_vectors &&
        last_depth_w_.load(std::memory_order_acquire) == req.width &&
        last_depth_h_.load(std::memory_order_acquire) == req.height) {
      out.depth_view = last_depth_view_.load(std::memory_order_acquire);
      out.motion_view = last_motion_view_.load(std::memory_order_acquire);
    }
    return true;
  }

  void OnFinishSwap(uint64_t) {}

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
  }

 private:
  std::mutex mutex_;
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
  std::atomic<uint64_t> debug_overlay_active_until_ns_{0};
  uint64_t last_debug_stats_poll_ns_ = 0;
  std::thread init_thread_;
  std::atomic<bool> init_started_{false};
  std::atomic<bool> shutting_down_{false};
  rex::system::IGraphicsSystem* graphics_system_ = nullptr;
  MountConfig mount_{};
  rex::system::NativeVulkanDeviceInfo dev_info_{};
  bool have_device_ = false;
  RenderApi api_{};
  ShiftRenderContext* ctx_ = nullptr;
  uint32_t active_track_id_ = 317u;
  TargetSlot targets_[kTargetSlots]{};
  RecordPayload payloads_[kTargetSlots]{};
  uint32_t target_index_ = 0;

  SceneSnapshot ring_[kRingSize]{};
  std::atomic<uint32_t> ring_write_{0};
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
  uint8_t applied_quality_ = 2u;
  std::unordered_map<uint64_t, LiveryMirrorEntry> last_liveries_by_id_;
  std::vector<uint8_t> livery_scratch_;
  DamageMirrorState last_damage_{};
  std::unordered_map<uint64_t, double> car_cg_height_;
  double prev_eye_d_[3]{};
  uint32_t prev_camera_mode_ = 0u;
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

bool ShouldSkipRunCommandBuffer(uint32_t device, uint32_t cmdbuf, const uint8_t* base) {
  if (!ShouldBypassGuest3dDisplayLists() || !device || !cmdbuf || !base) return false;
  // Never skip asynchronous command-buffer calls (resource type 10).
  uint32_t cb_flags_be = 0;
  std::memcpy(&cb_flags_be, base + cmdbuf, sizeof(cb_flags_be));
  if ((rex::byte_swap(cb_flags_be) & 0xFu) == 10u) return false;
  if (!ShouldSkipDeviceDrawState(device, base)) return false;
  g_bypassed_cmdbufs.fetch_add(1u, std::memory_order_relaxed);
  return true;
}

}  // namespace

bool ShouldSkipDirect3dDraw(uint32_t device, const uint8_t* base) {
  if (!ShouldBypassGuestDirect3dDraws()) return false;
  return ShouldSkipDeviceDrawState(device, base);
}

}  // namespace pinyon_shift::native_renderer::forzatech_bridge

// Stage 2 PM4 bypass: strong override of D3DDevice_RunCommandBuffer
// (base 0x82416A00 / v4 0x824469B0) that elides non-HUD 3D display-list
// execution on the CPU when the native ForzaTech renderer owns the 3D scene.
#if defined(PINYON_SHIFT_TITLE_UPDATE_V4) && PINYON_SHIFT_TITLE_UPDATE_V4
extern "C" REX_FUNC(__imp__sub_824469B0);
extern "C" REX_FUNC(sub_824469B0) {
  if (pinyon_shift::native_renderer::forzatech_bridge::ShouldSkipRunCommandBuffer(
          ctx.r3.u32, ctx.r4.u32, base)) {
    return;
  }
  __imp__sub_824469B0(ctx, base);
}
#else
extern "C" REX_FUNC(__imp__sub_82416A00);
extern "C" REX_FUNC(sub_82416A00) {
  if (pinyon_shift::native_renderer::forzatech_bridge::ShouldSkipRunCommandBuffer(
          ctx.r3.u32, ctx.r4.u32, base)) {
    return;
  }
  __imp__sub_82416A00(ctx, base);
}

// Stage 3 direct D3D draw elision for secondary draw emitters (entries 2, 3, 4;
// entries 0 and 1 are handled at their return_on_true hooks in d3d_draw.cpp).
#define PINYON_BYPASS_DIRECT_DRAW(ADDR)                                                     \
  extern "C" REX_FUNC(__imp__sub_##ADDR);                                                   \
  extern "C" REX_FUNC(sub_##ADDR) {                                                         \
    if (pinyon_shift::native_renderer::forzatech_bridge::ShouldSkipDirect3dDraw(ctx.r3.u32, \
                                                                                base)) {    \
      return;                                                                               \
    }                                                                                       \
    __imp__sub_##ADDR(ctx, base);                                                           \
  }
PINYON_BYPASS_DIRECT_DRAW(8240DC70)
PINYON_BYPASS_DIRECT_DRAW(82408B70)
PINYON_BYPASS_DIRECT_DRAW(82460998)
#undef PINYON_BYPASS_DIRECT_DRAW
#endif
