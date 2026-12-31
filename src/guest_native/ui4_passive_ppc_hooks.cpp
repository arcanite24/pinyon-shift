// Opt-in passive TU4 PPC observation hooks for Anark Gameface 4.0.7 (UI4)
// CFixedFunctionRendererX360 (immediate + 12-slot command-group *Command bank),
// COverlayRenderer, CTextureResource, and bounded custom renderers / RTTs.
//
// Gated behind pinyon_shift_ui4_passive_capture / pinyon_shift_ui4_native_elide
// (default: true in normal native mode; automatically bypassed for compare=1..5,
// F12 dual-capture, parity bundles, and --pinyon_shift_native_renderer=xenos).
// When disabled, every hook executes a single boolean check and immediately
// calls __imp__sub_XXXXXXXX with zero state mutation or overhead.

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <rex/logging/macros.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

#include "diagnostics/cpu_profiler.h"
#include "native_renderer/forzatech_bridge/forzatech_bridge.h"
#include "native_renderer/forzatech_bridge/presentation_showroom.h"
#include "native_renderer/ui4_bridge/ui4_livery_baker.h"
#include "native_renderer/ui4_bridge/ui4_passive_hooks.h"
#include "native_renderer/ui4_bridge/ui4_profile_thumbnail.h"
#include "native_renderer/ui4_bridge/ui4_simple_model.h"
#include "native_renderer/ui4_bridge/ui4_thumbnail_writeback.h"
#include "native_renderer/ui4_bridge/ui4_wmv_color_grade.h"
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
#include <shift/forzatech_render_extras.h>
#endif

#if defined(PINYON_SHIFT_TITLE_UPDATE_V4) && PINYON_SHIFT_TITLE_UPDATE_V4

namespace pinyon_shift::guest_native::ui4_passive {
namespace {

using namespace pinyon_shift::native_renderer::ui4_bridge;
namespace ftb = pinyon_shift::native_renderer::forzatech_bridge;

constexpr uint32_t kBypassSrgbDecodeGlobalVa = 0x8353A1E0u;

// Verified TU4 CFixedFunctionRendererX360 field offsets (config/mod/fh1-symbols.toml).
constexpr uint32_t kFfImmLightOffset = 52u;
constexpr uint32_t kFfImmWorldOffset = 192u;
constexpr uint32_t kFfImmViewOffset = 256u;
constexpr uint32_t kFfImmProjOffset = 320u;
constexpr uint32_t kFfImmViewportOffset = 404u;
constexpr uint32_t kFfCmdBankStride = 544u;  // +596, +736, +800, +864, +948
constexpr uint32_t kFfIsRecordingOffset = 1120u;
constexpr uint32_t kFfRtModeOffset = 1124u;
constexpr uint32_t kFfPlaySlotOffset = 1884u;    // sub_824A1E40 PlayCommandGroup ring index (0..11)
constexpr uint32_t kFfRecordSlotOffset = 1888u;  // sub_8249E800 / sub_824198A8 ring index (0..11)

inline bool IsPlausibleGuestVa(uint32_t va, uint32_t size) noexcept {
  if (va < 0x00010000u || size == 0u) return false;
  return va <= 0xFFFFFFFFu - size;
}

inline const uint8_t* SafeHostPtr(uint8_t* base, uint32_t va, uint32_t size) noexcept {
  if (base == nullptr || !IsPlausibleGuestVa(va, size)) return nullptr;
  return base + va + rex::memory::detail::PhysicalHostOffset(va);
}

inline uint8_t LoadU8(uint8_t* base, uint32_t va) noexcept {
  const auto* p = SafeHostPtr(base, va, 1u);
  return p != nullptr ? *p : 0u;
}

inline uint32_t LoadBe32(uint8_t* base, uint32_t va) noexcept {
  const auto* p = SafeHostPtr(base, va, 4u);
  if (p == nullptr) return 0u;
  uint32_t v = 0;
  std::memcpy(&v, p, sizeof(v));
  return std::byteswap(v);
}

inline float LoadBeF32(uint8_t* base, uint32_t va) noexcept {
  return std::bit_cast<float>(LoadBe32(base, va));
}

inline bool ReadGuestCString(uint8_t* base, uint32_t va, std::string& out,
                             size_t max_len = 256u) {
  out.clear();
  if (!IsPlausibleGuestVa(va, 1u)) return false;
  const auto* p = SafeHostPtr(base, va, 1u);
  if (p == nullptr) return false;
  for (size_t i = 0; i < max_len; ++i) {
    const char c = static_cast<char>(p[i]);
    if (c == '\0') return true;
    out.push_back(c);
  }
  return !out.empty();
}

inline bool ReadGuestMsvcString(uint8_t* base, uint32_t str_va, std::string& out,
                                size_t max_len = 256u) {
  out.clear();
  const auto* p = SafeHostPtr(base, str_va, 24u);
  if (p == nullptr) return false;
  const uint32_t len = LoadBe32(base, str_va + 16u);
  const uint32_t cap = LoadBe32(base, str_va + 20u);
  if (len == 0u || len > max_len) return false;
  if (cap >= 16u) {
    const uint32_t heap_va = LoadBe32(base, str_va);
    const auto* hp = SafeHostPtr(base, heap_va, len);
    if (hp == nullptr) return false;
    out.assign(reinterpret_cast<const char*>(hp), len);
    return true;
  }
  out.assign(reinterpret_cast<const char*>(p), std::min<uint32_t>(len, 15u));
  return true;
}

inline bool ReadGuestMsvcWStringBe(uint8_t* base, uint32_t wstr_va,
                                   std::vector<uint16_t>& out, size_t max_units = 512u) {
  out.clear();
  const auto* p = SafeHostPtr(base, wstr_va, 24u);
  if (p == nullptr) return false;
  const uint32_t len = LoadBe32(base, wstr_va + 16u);
  const uint32_t cap = LoadBe32(base, wstr_va + 20u);
  if (len == 0u || len > max_units) return false;
  const uint32_t src_va = (cap >= 8u) ? LoadBe32(base, wstr_va) : wstr_va;
  const auto* sp = SafeHostPtr(base, src_va, len * 2u);
  if (sp == nullptr) return false;
  out.resize(len);
  std::memcpy(out.data(), sp, len * 2u);
  return true;
}

inline bool IsCmdBankRecording(uint8_t* base, uint32_t self_va) noexcept {
  return LoadU8(base, self_va + kFfIsRecordingOffset) != 0u;
}

// Verified TU4 Xbox 360 D3DVertexBuffer / D3DIndexBuffer physical memory capture
// (sub_82479B40 CMesh::DrawMesh + sub_82AFEAA0 XGOffsetResourceAddress).
struct GuestBoundBuffers {
  uint32_t vb_va = 0u;
  uint32_t vb_stride = 32u;
  uint32_t ib_va = 0u;
};

std::mutex g_bound_bufs_mutex;
GuestBoundBuffers g_bound_bufs[2]{};

constexpr uint32_t kMaxUi4CaptureVerts = 16384u;
constexpr uint32_t kMaxUi4CaptureIndices = 65536u;

inline const uint8_t* SafePhysPtr(uint32_t phys_addr, uint32_t byte_count) noexcept {
  if (byte_count == 0u) return nullptr;
  const uint32_t masked = phys_addr & 0x1FFFFFFFu;
  if (masked == 0u || masked > 0x20000000u - byte_count) return nullptr;
  auto* ks = rex::system::kernel_state();
  auto* mem = ks ? ks->memory() : nullptr;
  if (mem == nullptr) return nullptr;
  return mem->TranslatePhysical<const uint8_t*>(masked);
}

inline uint32_t PrimCountToVertexCount(uint32_t prim_type, uint32_t prim_count) noexcept {
  if (prim_count == 0u) return 0u;
  switch (prim_type) {
    case 1u: return prim_count;             // POINTLIST
    case 2u: return prim_count * 2u;        // LINELIST
    case 3u: return prim_count + 1u;        // LINESTRIP
    case 4u: return prim_count * 3u;        // TRIANGLELIST
    case 5u:                                // TRIANGLESTRIP
    case 6u: return prim_count + 2u;        // TRIANGLEFAN
    default: return prim_count * 3u;
  }
}

inline bool DecodeGuestVbVerticesBeToLe(uint8_t* base, uint32_t d3d_vb_va, uint32_t stride,
                                        uint32_t vertex_count, std::vector<uint8_t>& out_vb) {
  out_vb.clear();
  if (d3d_vb_va == 0u || vertex_count == 0u || vertex_count > kMaxUi4CaptureVerts) return false;
  if (stride < 32u || (stride & 3u) != 0u) stride = 32u;
  const uint32_t d0 = LoadBe32(base, d3d_vb_va + 24u);
  const uint32_t d1 = LoadBe32(base, d3d_vb_va + 28u);
  const uint32_t phys = d0 & 0xFFFFFFFCu;
  const uint32_t buf_bytes = (d1 & 0x00FFFFFFu) * 4u;
  const uint32_t need_bytes = vertex_count * stride;
  if (buf_bytes != 0u && need_bytes > buf_bytes) return false;
  const auto* src = SafePhysPtr(phys, need_bytes);
  if (src == nullptr) return false;
  out_vb.resize(static_cast<size_t>(vertex_count) * 32u);
  for (uint32_t v = 0; v < vertex_count; ++v) {
    const uint8_t* sv = src + static_cast<size_t>(v) * stride;
    uint8_t* dv = out_vb.data() + static_cast<size_t>(v) * 32u;
    for (uint32_t f = 0; f < 8u; ++f) {
      uint32_t be = 0;
      std::memcpy(&be, sv + f * 4u, 4u);
      const uint32_t le = std::byteswap(be);
      std::memcpy(dv + f * 4u, &le, 4u);
    }
  }
  return true;
}

inline bool DecodeGuestIbIndicesBeToLe(uint8_t* base, uint32_t d3d_ib_va, uint32_t index_count,
                                       std::vector<uint8_t>& out_ib, bool& out_index32,
                                       uint32_t& out_max_idx, bool ignore_prim_reset = false,
                                       uint32_t max_indices = kMaxUi4CaptureIndices) {
  out_ib.clear();
  out_index32 = false;
  out_max_idx = 0u;
  if (d3d_ib_va == 0u || index_count == 0u || index_count > max_indices) return false;
  const uint32_t phys = LoadBe32(base, d3d_ib_va + 24u);
  const uint32_t buf_bytes = LoadBe32(base, d3d_ib_va + 28u);
  const bool idx32 = (buf_bytes >= index_count * 4u) && ((LoadBe32(base, d3d_ib_va + 20u) & 0x80000000u) != 0u);
  const uint32_t elem = idx32 ? 4u : 2u;
  const uint32_t need_bytes = index_count * elem;
  if (buf_bytes != 0u && need_bytes > buf_bytes) return false;
  const auto* src = SafePhysPtr(phys, need_bytes);
  if (src == nullptr) return false;
  out_index32 = idx32;
  out_ib.resize(need_bytes);
  if (idx32) {
    for (uint32_t i = 0; i < index_count; ++i) {
      uint32_t be = 0;
      std::memcpy(&be, src + i * 4u, 4u);
      const uint32_t le = std::byteswap(be);
      if (!ignore_prim_reset || le != 0xFFFFFFFFu) {
        out_max_idx = std::max(out_max_idx, le);
      }
      std::memcpy(out_ib.data() + i * 4u, &le, 4u);
    }
  } else {
    for (uint32_t i = 0; i < index_count; ++i) {
      uint16_t be = 0;
      std::memcpy(&be, src + i * 2u, 2u);
      const uint16_t le = std::byteswap(be);
      if (!ignore_prim_reset || le != 0xFFFFu) {
        out_max_idx = std::max<uint32_t>(out_max_idx, le);
      }
      std::memcpy(out_ib.data() + i * 2u, &le, 2u);
    }
  }
  return true;
}

inline void UnpackU64ToTwoF32(uint64_t qword, float& hi_f32, float& lo_f32) noexcept {
  const uint32_t hi = static_cast<uint32_t>(qword >> 32);
  const uint32_t lo = static_cast<uint32_t>(qword & 0xFFFFFFFFu);
  hi_f32 = std::bit_cast<float>(hi);
  lo_f32 = std::bit_cast<float>(lo);
}

inline bool ReadTextRenderInfoFromGuest(uint8_t* base, uint32_t info_va,
                                        RecordedTextDraw& out) {
  const auto* raw = SafeHostPtr(base, info_va, 184u);
  if (raw == nullptr) return false;
  std::string font_name;
  const bool has_font = ReadGuestMsvcString(base, info_va, font_name, 128u);
  std::vector<uint16_t> utf16be;
  const bool has_text = ReadGuestMsvcWStringBe(base, info_va + 28u, utf16be, 512u);
  return DecodeBigEndianTextRenderInfo(
      raw, 184u, has_font ? font_name.c_str() : nullptr,
      has_text ? utf16be.data() : nullptr, has_text ? utf16be.size() : 0u, out);
}

inline void RegisterGuestTextureIfNeeded(uint8_t* base, uint32_t res_va,
                                         DecodedGuestTextureResource& decoded) {
  decoded = {};
  if (res_va == 0u) return;
  const auto* raw = SafeHostPtr(base, res_va, 172u);
  if (raw == nullptr) return;
  std::string heap_path;
  ReadGuestMsvcString(base, res_va + 84u, heap_path, 256u);
  if (!DecodeBigEndianTextureResource(raw, 172u,
                                      heap_path.empty() ? nullptr : heap_path.c_str(),
                                      decoded)) {
    return;
  }
  auto& reg = Ui4PassiveBridge::Instance().textures();
  const uint64_t key = static_cast<uint64_t>(res_va);
  // Preserve guest-decoded movie RGBA frames so subsequent SetTexture lookups
  // do not overwrite SHIFT_UI4_TEX_RAW_RGBA back to SHIFT_UI4_TEX_MOVIE_YUV.
  if (decoded.path.find(".wmv") != std::string::npos ||
      decoded.path.find(".bik") != std::string::npos) {
    RegisteredUi4Texture existing{};
    if (reg.Resolve(key, existing) && existing.kind == SHIFT_UI4_TEX_RAW_RGBA) {
      return;
    }
  }
  std::string xuid;
  std::string xdc_filename;
  if (ParseProfileThumbnailXdcPath(decoded.path, xuid, xdc_filename)) {
    // Cache by (guest_key, path) so steady-state frames never re-read or re-inflate .xdc files.
    RegisteredUi4Texture existing{};
    if (reg.Resolve(key, existing) && existing.kind == SHIFT_UI4_TEX_RAW_RGBA &&
        existing.vfs_path.rfind(decoded.path, 0) == 0) {
      return;
    }
    uint32_t tw = 0u;
    uint32_t th = 0u;
    std::vector<uint8_t> rgba;
    const auto user_root = Ui4PassiveBridge::Instance().UserDataRoot();
    if (LoadProfileThumbnailRgba(user_root, xuid, xdc_filename, tw, th, rgba)) {
      reg.RegisterRawRgba(key, static_cast<uint16_t>(tw), static_cast<uint16_t>(th),
                          std::move(rgba), /*is_srgb=*/false, decoded.path, false);
    } else {
      // Unloaded/missing card matches Xenos's zeroed #000000 D3D9 surface so white
      // overlay icons (e.g. a_col_garage.xds) stay visible instead of white-on-white.
      std::vector<uint8_t> black_px = {0u, 0u, 0u, 255u};
      reg.RegisterRawRgba(key, 1u, 1u, std::move(black_px), /*is_srgb=*/false,
                          decoded.path + "#unloaded", /*unloaded_placeholder=*/true);
    }
    return;
  }
  if (decoded.resource_mode == 3u ||
      decoded.path == "map render texture" ||
      decoded.path.find(".wmv") != std::string::npos ||
      decoded.path.find(".bik") != std::string::npos) {
    ShiftUi4TextureKind kind = SHIFT_UI4_TEX_RTT_PRESENTATION;
    if (decoded.path.find("UIThumBig") != std::string::npos ||
        decoded.path.find("UIThumbnail") != std::string::npos) {
      kind = SHIFT_UI4_TEX_RTT_THUMBNAIL;
    } else if (decoded.path.find("Livery") != std::string::npos) {
      kind = SHIFT_UI4_TEX_RTT_LIVERY;
    } else if (decoded.path.find(".wmv") != std::string::npos ||
               decoded.path.find(".bik") != std::string::npos ||
               decoded.path.find("Movie") != std::string::npos ||
               decoded.path.find("Bink") != std::string::npos) {
      kind = SHIFT_UI4_TEX_MOVIE_YUV;
    } else if (decoded.path == "map render texture" ||
               decoded.path.find("Map") != std::string::npos) {
      kind = SHIFT_UI4_TEX_MAP_RT;
    }
    reg.RegisterRtt(key, kind, decoded.path.empty() ? "rtt_unnamed" : decoded.path,
                    decoded.is_srgb, decoded.width, decoded.height);
  } else if (!decoded.path.empty()) {
    // Decode small block-unaligned tiled DXT textures directly from live guest
    // physical RAM so Xenos matches retail allocations whose trailing partial
    // block row shares a 4 KB page with adjacent textures (e.g. opt_slider_frame.xds).
    if (decoded.ready && decoded.resource_mode != 3u && decoded.ctexture_ptr != 0u) {
      const uint32_t d3d_tex_va = LoadBe32(base, decoded.ctexture_ptr + 4u);
      if (SafeHostPtr(base, d3d_tex_va, 52u) != nullptr) {
        uint32_t fetch[6]{};
        for (uint32_t i = 0; i < 6u; ++i) {
          fetch[i] = LoadBe32(base, d3d_tex_va + 28u + i * 4u);
        }
        UnalignedGuestD3dTexInfo info{};
        if (ParseUnalignedGuestD3dTexFetch(fetch, info)) {
          const uint8_t* phys_ptr = SafePhysPtr(info.phys_addr, info.layout_bytes);
          if (phys_ptr != nullptr) {
            const std::span<const uint8_t> phys_span(phys_ptr, info.layout_bytes);
            const uint64_t block_hash = HashUnalignedGuestD3dTexBlocks(info, phys_span);
            if (block_hash != 0u) {
              struct LiveTexCacheKey {
                uint32_t phys_addr = 0u;
                uint64_t hash = 0u;
              };
              static std::mutex s_live_tex_mu;
              static std::unordered_map<uint32_t, LiveTexCacheKey> s_live_tex_cache;
              bool hit = false;
              {
                std::lock_guard<std::mutex> lock(s_live_tex_mu);
                auto it = s_live_tex_cache.find(res_va);
                if (it != s_live_tex_cache.end() && it->second.phys_addr == info.phys_addr &&
                    it->second.hash == block_hash) {
                  hit = true;
                }
              }
              RegisteredUi4Texture existing{};
              if (hit && reg.Resolve(key, existing) && existing.kind == SHIFT_UI4_TEX_RAW_RGBA) {
                return;
              }
              uint32_t tw = 0u;
              uint32_t th = 0u;
              std::vector<uint8_t> rgba;
              if (DecodeUnalignedGuestD3dTextureToRgba(info, phys_span, tw, th, rgba)) {
                reg.RegisterRawRgba(key, static_cast<uint16_t>(tw), static_cast<uint16_t>(th),
                                    std::move(rgba), info.is_srgb, decoded.path, false);
                {
                  std::lock_guard<std::mutex> lock(s_live_tex_mu);
                  s_live_tex_cache[res_va] = LiveTexCacheKey{info.phys_addr, block_hash};
                }
                if (decoded.path.find("opt_slider_frame") != std::string::npos) {
                  static bool s_logged_slider = false;
                  if (!s_logged_slider) {
                    s_logged_slider = true;
                    std::fprintf(stderr,
                                 "[UI4_UNALIGNED_TEX] %s %ux%u phys=0x%08x layout=%u "
                                 "f=[%08x %08x %08x %08x %08x %08x] srgb=%u hash=%016llx\n",
                                 decoded.path.c_str(), tw, th, info.phys_addr, info.layout_bytes,
                                 fetch[0], fetch[1], fetch[2], fetch[3], fetch[4], fetch[5],
                                 info.is_srgb ? 1u : 0u,
                                 static_cast<unsigned long long>(block_hash));
                    std::fflush(stderr);
                  }
                }
                return;
              }
            }
          }
        }
      }
    }
    reg.RegisterXds(key, decoded.path, decoded.is_srgb, decoded.width, decoded.height);
  }
}

// ============================================================================
// CFixedFunctionRendererX360 observers (immediate & *Command dual bank)
// ============================================================================

struct ResolvedUi4PassTarget {
  uint32_t rt_mode = 0u;
  uint64_t rt_target_id = 0u;
  uint32_t rt_width = 0u;
  uint32_t rt_height = 0u;
  uint8_t pass_mode = 0u;
};

struct ActiveDigitalGaugePass {
  int depth = 0;
  uint64_t rt_target_id = 0u;
  uint32_t rt_width = 0u;
  uint32_t rt_height = 0u;
};

thread_local ActiveDigitalGaugePass g_digital_gauge_pass{};

void BeginOffscreenSceneRenderPass(uint8_t* base, uint32_t d3d_tex_va, uint32_t scene_idx) {
  ++g_digital_gauge_pass.depth;
  if (g_digital_gauge_pass.depth != 1) return;
  uint32_t rw = 0u;
  uint32_t rh = 0u;
  if (d3d_tex_va >= 0x10000u && SafeHostPtr(base, d3d_tex_va, 52u) != nullptr) {
    const uint32_t fetch2 = LoadBe32(base, d3d_tex_va + 36u);
    const uint32_t tw = (fetch2 & 0x1FFFu) + 1u;
    const uint32_t th = ((fetch2 >> 13u) & 0x1FFFu) + 1u;
    if (tw >= 16u && th >= 16u && tw <= 2048u && th <= 2048u) {
      rw = tw;
      rh = th;
    }
  }
  g_digital_gauge_pass.rt_target_id =
      (d3d_tex_va >= 0x10000u)
          ? uint64_t(d3d_tex_va)
          : (0xD1617A1000000000ULL | uint64_t(scene_idx != 0u ? scene_idx : 1u));
  g_digital_gauge_pass.rt_width = rw;
  g_digital_gauge_pass.rt_height = rh;
}

void ResetDigitalGaugeOffscreenPass() {
  g_digital_gauge_pass = {};
}

void BeginDigitalGaugeOffscreenPass(uint8_t* base, uint32_t entry_va) {
  ++g_digital_gauge_pass.depth;
  if (g_digital_gauge_pass.depth != 1) return;
  const uint32_t layer_id = (entry_va >= 0x10000u) ? LoadBe32(base, entry_va) : 0u;
  const uint32_t tex_res = (entry_va >= 0x10000u) ? LoadBe32(base, entry_va + 4u) : 0u;
  uint32_t rw = 0u;
  uint32_t rh = 0u;
  if (tex_res >= 0x10000u) {
    const uint32_t ctex = LoadBe32(base, tex_res + 168u);
    const uint32_t d3dtex = (ctex >= 0x10000u) ? LoadBe32(base, ctex + 4u) : 0u;
    if (d3dtex >= 0x10000u) {
      const uint32_t fetch2 = LoadBe32(base, d3dtex + 36u);
      const uint32_t tw = (fetch2 & 0x1FFFu) + 1u;
      const uint32_t th = ((fetch2 >> 13u) & 0x1FFFu) + 1u;
      if (tw >= 16u && th >= 16u && tw <= 2048u && th <= 2048u) {
        rw = tw;
        rh = th;
      }
    }
  }
  g_digital_gauge_pass.rt_target_id =
      (tex_res >= 0x10000u)
          ? uint64_t(tex_res)
          : (0xD1617A1000000000ULL | uint64_t(layer_id != 0u ? layer_id : 1u));
  g_digital_gauge_pass.rt_width = rw;
  g_digital_gauge_pass.rt_height = rh;
}

void EndDigitalGaugeOffscreenPass() {
  if (g_digital_gauge_pass.depth <= 0) return;
  --g_digital_gauge_pass.depth;
  if (g_digital_gauge_pass.depth == 0) {
    g_digital_gauge_pass = {};
  }
}

ResolvedUi4PassTarget ResolveUi4PassTarget(uint8_t* base, uint32_t ff_this, bool /*is_cmd*/) {
  ResolvedUi4PassTarget out{};
  out.rt_mode = LoadBe32(base, ff_this + kFfRtModeOffset);
  // TU4 sub_824B0310 (0x824B0470..0x824B04B4) brackets every offscreen
  // CDigitalGauge Render-To-Texture pass. Tag only draws executed inside that
  // exact guest scope as pass_mode=1 offscreen RTTs (never guess from tiling
  // scenario this+1124).
  if (g_digital_gauge_pass.depth > 0 && g_digital_gauge_pass.rt_target_id != 0u) {
    out.rt_target_id = g_digital_gauge_pass.rt_target_id;
    out.rt_width = g_digital_gauge_pass.rt_width;
    out.rt_height = g_digital_gauge_pass.rt_height;
    out.pass_mode = 1u;
  }
  return out;
}

template <bool kCmd>
void ObserveBeginRender(PPCContext& ctx, uint8_t* base) {
  if constexpr (kCmd) {
    if (!IsCmdBankRecording(base, ctx.r3.u32)) return;
  }
  const ResolvedUi4PassTarget target = ResolveUi4PassTarget(base, ctx.r3.u32, kCmd);
  Ui4PassiveBridge::Instance().recorder().BeginRender(
      kCmd, target.rt_mode, 0u, target.rt_target_id, target.rt_width, target.rt_height,
      target.pass_mode);
}

template <bool kCmd>
void ObserveEndRender(PPCContext& ctx, uint8_t* base) {
  if constexpr (kCmd) {
    if (!IsCmdBankRecording(base, ctx.r3.u32)) return;
  }
  Ui4PassiveBridge::Instance().recorder().EndRender(kCmd);
}

void ObserveSetRtInfo(PPCContext& ctx, uint8_t* /*base*/) {
  (void)ctx;
  // Stored at this+1124 / +1128; read by BeginRender / BeginCommandGroup.
}

void ObserveBeginCommandGroup(PPCContext& ctx, uint8_t* base) {
  const ResolvedUi4PassTarget target = ResolveUi4PassTarget(base, ctx.r3.u32, true);
  const uint32_t slot_idx = LoadBe32(base, ctx.r3.u32 + kFfRecordSlotOffset);
  Ui4PassiveBridge::Instance().recorder().BeginCommandGroup(
      target.rt_mode, slot_idx, target.rt_target_id, target.rt_width, target.rt_height,
      target.pass_mode);
}

void ObserveEndCommandGroup(PPCContext& ctx, uint8_t* base) {
  if (LoadU8(base, ctx.r3.u32 + 1120u) == 0u) return;
  const uint32_t slot_idx = LoadBe32(base, ctx.r3.u32 + kFfRecordSlotOffset);
  Ui4PassiveBridge::Instance().recorder().EndCommandGroup(slot_idx);
}

uint32_t ReadPlayCommandGroupSlot(PPCContext& ctx, uint8_t* base) {
  return LoadBe32(base, ctx.r3.u32 + kFfPlaySlotOffset);
}

void ReplayCommandGroupSlot(uint32_t slot_idx) {
  if (g_digital_gauge_pass.depth > 0 && g_digital_gauge_pass.rt_target_id != 0u) {
    Ui4PassiveBridge::Instance().recorder().PlayCommandGroup(
        slot_idx, g_digital_gauge_pass.rt_target_id, g_digital_gauge_pass.rt_width,
        g_digital_gauge_pass.rt_height, 1u);
    return;
  }
  Ui4PassiveBridge::Instance().recorder().PlayCommandGroup(slot_idx);
}

template <bool kCmd>
void ObserveSetRenderState(PPCContext& ctx, uint8_t* base) {
  if constexpr (kCmd) {
    if (!IsCmdBankRecording(base, ctx.r3.u32)) return;
  }
  Ui4PassiveBridge::Instance().recorder().SetRenderState(kCmd, ctx.r4.u32, ctx.r5.u32);
}

template <bool kCmd>
void ObserveSetSamplerState(PPCContext& ctx, uint8_t* base) {
  if constexpr (kCmd) {
    if (!IsCmdBankRecording(base, ctx.r3.u32)) return;
  }
  Ui4PassiveBridge::Instance().recorder().SetSamplerState(kCmd, ctx.r4.u32, ctx.r5.u32,
                                                          ctx.r6.u32);
}

template <bool kCmd>
void ObserveSetAlphaBlendData(PPCContext& ctx, uint8_t* base) {
  if constexpr (kCmd) {
    if (!IsCmdBankRecording(base, ctx.r3.u32)) return;
  }
  const uint32_t blend_en = static_cast<uint32_t>(ctx.r4.u64 >> 32);
  const uint32_t src_b = static_cast<uint32_t>(ctx.r4.u64 & 0xFFFFFFFFu);
  const uint32_t dst_b = static_cast<uint32_t>(ctx.r5.u64 >> 32);
  const uint32_t blend_op = static_cast<uint32_t>(ctx.r5.u64 & 0xFFFFFFFFu);
  Ui4PassiveBridge::Instance().recorder().SetTextureAlphaBlendData(kCmd, blend_en, src_b,
                                                                   dst_b, blend_op);
}

template <bool kCmd>
void ObserveSetStreamSource(PPCContext& ctx, uint8_t* base) {
  if constexpr (kCmd) {
    if (!IsCmdBankRecording(base, ctx.r3.u32)) return;
  }
  const uint32_t stride = ctx.r6.u32 != 0u ? ctx.r6.u32 : 32u;
  {
    std::lock_guard<std::mutex> lock(g_bound_bufs_mutex);
    g_bound_bufs[kCmd ? 1 : 0].vb_va = ctx.r5.u32;
    g_bound_bufs[kCmd ? 1 : 0].vb_stride = stride;
  }
  Ui4PassiveBridge::Instance().recorder().SetStreamSource(kCmd, ctx.r5.u32, stride);
}

template <bool kCmd>
void ObserveSetStreamSourceRes(PPCContext& ctx, uint8_t* base) {
  if constexpr (kCmd) {
    if (!IsCmdBankRecording(base, ctx.r3.u32)) return;
  }
  const uint32_t vb_res = LoadBe32(base, ctx.r5.u32);
  {
    std::lock_guard<std::mutex> lock(g_bound_bufs_mutex);
    g_bound_bufs[kCmd ? 1 : 0].vb_va = vb_res;
    g_bound_bufs[kCmd ? 1 : 0].vb_stride = 32u;
  }
  Ui4PassiveBridge::Instance().recorder().SetStreamSource(kCmd, vb_res, 32u);
}

template <bool kCmd>
void ObserveSetIndices(PPCContext& ctx, uint8_t* base) {
  if constexpr (kCmd) {
    if (!IsCmdBankRecording(base, ctx.r3.u32)) return;
  }
  {
    std::lock_guard<std::mutex> lock(g_bound_bufs_mutex);
    g_bound_bufs[kCmd ? 1 : 0].ib_va = ctx.r4.u32;
  }
  Ui4PassiveBridge::Instance().recorder().SetIndices(kCmd, ctx.r4.u32);
}

template <bool kCmd>
void ObserveDrawIndexedPrimitive(PPCContext& ctx, uint8_t* base) {
  if constexpr (kCmd) {
    if (!IsCmdBankRecording(base, ctx.r3.u32)) return;
  }
  const uint32_t prim_type = ctx.r4.u32;
  const uint32_t prim_count = ctx.r5.u32;
  const uint32_t index_count = PrimCountToVertexCount(prim_type, prim_count);
  GuestBoundBuffers bb{};
  {
    std::lock_guard<std::mutex> lock(g_bound_bufs_mutex);
    bb = g_bound_bufs[kCmd ? 1 : 0];
  }
  std::vector<uint8_t> vb_le;
  std::vector<uint8_t> ib_le;
  bool idx32 = false;
  uint32_t max_idx = 0u;
  uint32_t vtx_count = 0u;
  if (DecodeGuestIbIndicesBeToLe(base, bb.ib_va, index_count, ib_le, idx32, max_idx)) {
    vtx_count = max_idx + 1u;
    if (!DecodeGuestVbVerticesBeToLe(base, bb.vb_va, bb.vb_stride, vtx_count, vb_le)) {
      vtx_count = 0u;
      vb_le.clear();
    }
  }
  Ui4PassiveBridge::Instance().recorder().DrawIndexedPrimitive(
      kCmd, prim_type, 0u, 0u, prim_count, vtx_count,
      vb_le.empty() ? nullptr : vb_le.data(), vb_le.size(),
      ib_le.empty() ? 0u : index_count,
      ib_le.empty() ? nullptr : ib_le.data(), ib_le.size(), idx32);
}

template <bool kCmd>
void ObserveDrawPrimitive(PPCContext& ctx, uint8_t* base) {
  if constexpr (kCmd) {
    if (!IsCmdBankRecording(base, ctx.r3.u32)) return;
  }
  const uint32_t prim_type = ctx.r4.u32;
  const uint32_t prim_count = ctx.r5.u32;
  const uint32_t vtx_count = PrimCountToVertexCount(prim_type, prim_count);
  GuestBoundBuffers bb{};
  {
    std::lock_guard<std::mutex> lock(g_bound_bufs_mutex);
    bb = g_bound_bufs[kCmd ? 1 : 0];
  }
  std::vector<uint8_t> vb_le;
  const bool ok = DecodeGuestVbVerticesBeToLe(base, bb.vb_va, bb.vb_stride, vtx_count, vb_le);
  Ui4PassiveBridge::Instance().recorder().DrawPrimitive(
      kCmd, prim_type, 0u, prim_count, ok ? vtx_count : 0u,
      ok ? vb_le.data() : nullptr, ok ? vb_le.size() : 0u);
}

template <bool kCmd>
void ObserveDrawMesh(PPCContext& ctx, uint8_t* base) {
  if constexpr (kCmd) {
    if (!IsCmdBankRecording(base, ctx.r3.u32)) return;
  }
  // Verified TU4 CMesh::DrawMesh (sub_82479B40): +0 vtx_count, +4 subset_count,
  // +48 embedded D3DVertexBuffer (stride 32), +80 subsets[] (stride 36: +0 idx_count, +4 D3DIndexBuffer).
  const uint32_t mesh_va = ctx.r4.u32;
  const uint32_t subset_idx = ctx.r5.u32;
  std::vector<uint8_t> vb_le;
  std::vector<uint8_t> ib_le;
  uint32_t vtx_count = 0u;
  uint32_t idx_count = 0u;
  bool idx32 = false;
  if (SafeHostPtr(base, mesh_va, 84u) != nullptr) {
    const uint32_t mesh_vtx = LoadBe32(base, mesh_va + 0u);
    const uint32_t sub_cnt = LoadBe32(base, mesh_va + 4u);
    if (DecodeGuestVbVerticesBeToLe(base, mesh_va + 48u, 32u, mesh_vtx, vb_le)) {
      vtx_count = mesh_vtx;
      if (sub_cnt > 0u && subset_idx < sub_cnt) {
        const uint32_t subs_va = LoadBe32(base, mesh_va + 80u);
        const uint32_t sub_va = subs_va + subset_idx * 36u;
        if (SafeHostPtr(base, sub_va, 36u) != nullptr) {
          const uint32_t ic = LoadBe32(base, sub_va + 0u);
          uint32_t max_idx = 0u;
          if (DecodeGuestIbIndicesBeToLe(base, sub_va + 4u, ic, ib_le, idx32, max_idx)) {
            idx_count = ic;
          }
        }
      }
    }
  }
  Ui4PassiveBridge::Instance().recorder().DrawMesh(
      kCmd, mesh_va, subset_idx, vtx_count,
      vb_le.empty() ? nullptr : vb_le.data(), vb_le.size(),
      idx_count, ib_le.empty() ? nullptr : ib_le.data(), ib_le.size(), idx32);
}

template <bool kCmd>
void ObserveDrawText(PPCContext& ctx, uint8_t* base) {
  if constexpr (kCmd) {
    if (!IsCmdBankRecording(base, ctx.r3.u32)) return;
  }
  RecordedTextDraw text{};
  if (!ReadTextRenderInfoFromGuest(base, ctx.r4.u32, text)) return;
  text.xy_offset[0] = static_cast<float>(ctx.f1.f64);
  text.xy_offset[1] = static_cast<float>(ctx.f2.f64);
  Ui4PassiveBridge::Instance().recorder().DrawText(kCmd, text);
}

template <bool kCmd>
void ObserveDrawTextComplete(PPCContext& ctx, uint8_t* base) {
  if constexpr (kCmd) {
    if (!IsCmdBankRecording(base, ctx.r3.u32)) return;
  }
  const uint32_t params_va = ctx.r4.u32;
  const auto* p = SafeHostPtr(base, params_va, 264u);
  if (p == nullptr) return;
  const uint32_t predication = LoadBe32(base, params_va);
  float world[16]{};
  if (!DecodeBigEndianMat44(p + 16u, 64u, world)) return;
  RecordedTextDraw text{};
  if (!ReadTextRenderInfoFromGuest(base, params_va + 80u, text)) return;
  // params_va + 140/+144 sit inside the embedded 184-byte TextRenderInfo (+60/+64 = box_w/box_h),
  // NOT an extra xy_offset; DrawTextComplete always invokes DrawTextCore with (0, 0) offset.
  text.xy_offset[0] = 0.0f;
  text.xy_offset[1] = 0.0f;
  Ui4PassiveBridge::Instance().recorder().DrawTextComplete(kCmd, predication, world, text);
}

template <bool kCmd>
void ObserveResetLights(PPCContext& ctx, uint8_t* base) {
  if constexpr (kCmd) {
    if (!IsCmdBankRecording(base, ctx.r3.u32)) return;
  }
  Ui4PassiveBridge::Instance().recorder().ResetLights(kCmd);
}

template <bool kCmd>
void ObserveAddLightPost(uint32_t self_va, uint8_t* base) {
  if constexpr (kCmd) {
    if (!IsCmdBankRecording(base, self_va)) return;
  }
  const uint32_t light_va =
      self_va + kFfImmLightOffset + (kCmd ? kFfCmdBankStride : 0u);
  const auto* raw = SafeHostPtr(base, light_va, 104u);
  DecodedGuestLight9 light{};
  if (raw == nullptr || !DecodeBigEndianLight9(raw, 104u, light)) return;
  const bool bypass_srgb = LoadU8(base, kBypassSrgbDecodeGlobalVa) != 0u;
  Ui4PassiveBridge::Instance().recorder().AddLight(
      kCmd, light.light_type, light.diffuse, light.specular, light.ambient, light.pos,
      light.dir, light.falloff, light.atten, light.theta, light.phi, bypass_srgb);
}

template <bool kCmd>
void ObserveSetMaterial(PPCContext& ctx, uint8_t* base) {
  if constexpr (kCmd) {
    if (!IsCmdBankRecording(base, ctx.r3.u32)) return;
  }
  // Verified TU4 PPC ABI for SetMaterial (sub_82D125F8 / sub_8247C6C8):
  //   r4,r5 = Diffuse (4 f32); r6,r7 = Ambient (4 f32); r8,r9 = Specular (4 f32);
  //   r10 + caller[r1+88] = Emissive (4 f32); caller[r1+96] = spec_power (f32);
  //   f1 = opacity; caller[r1+111] = spec_enabled (u8); v1.f32[0..1] = blur_step.
  float diffuse[4]{}, ambient[4]{}, specular[4]{}, emissive[4]{};
  UnpackU64ToTwoF32(ctx.r4.u64, diffuse[0], diffuse[1]);
  UnpackU64ToTwoF32(ctx.r5.u64, diffuse[2], diffuse[3]);
  UnpackU64ToTwoF32(ctx.r6.u64, ambient[0], ambient[1]);
  UnpackU64ToTwoF32(ctx.r7.u64, ambient[2], ambient[3]);
  UnpackU64ToTwoF32(ctx.r8.u64, specular[0], specular[1]);
  UnpackU64ToTwoF32(ctx.r9.u64, specular[2], specular[3]);
  UnpackU64ToTwoF32(ctx.r10.u64, emissive[0], emissive[1]);
  const uint32_t sp = ctx.r1.u32;
  emissive[2] = LoadBeF32(base, sp + 88u);
  emissive[3] = LoadBeF32(base, sp + 92u);
  const float spec_power = LoadBeF32(base, sp + 96u);
  const float opacity = static_cast<float>(ctx.f1.f64);
  const bool spec_enabled = LoadU8(base, sp + 111u) != 0u;
  // Xbox 360 Altivec big-endian lane 0/1 live in host v1.f32[3]/[2] or [0]/[1];
  // ReXGlue stores big-endian vector lanes reversed (lane 0 = f32[3], lane 1 = f32[2]).
  const float blur_step[2] = {ctx.v1.f32[3], ctx.v1.f32[2]};
  const bool bypass_srgb = LoadU8(base, kBypassSrgbDecodeGlobalVa) != 0u;
  Ui4PassiveBridge::Instance().recorder().SetMaterial(
      kCmd, ambient, diffuse, emissive, specular, spec_power, opacity, blur_step,
      spec_enabled, bypass_srgb);
}

inline const uint8_t* SafeGuestDataPtr(uint8_t* base, uint32_t addr,
                                        uint32_t byte_count) noexcept {
  if (addr == 0u || byte_count == 0u) return nullptr;
  return addr < 0x20000000u ? SafePhysPtr(addr, byte_count)
                            : SafeHostPtr(base, addr, byte_count);
}

inline uint64_t HashWmvGrade(const WmvColorGradeConstants& g) noexcept {
  uint64_t h = 14695981039346656037ull;
  auto mix_bytes = [&h](const void* data, size_t n) {
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < n; ++i) {
      h ^= static_cast<uint64_t>(p[i]);
      h *= 1099511628211ull;
    }
  };
  mix_bytes(g.c0, sizeof(g.c0));
  mix_bytes(g.c1, sizeof(g.c1));
  mix_bytes(g.c2, sizeof(g.c2));
  mix_bytes(g.c3, sizeof(g.c3));
  mix_bytes(g.c4, sizeof(g.c4));
  const uint8_t srgb = g.apply_srgb_eotf ? 1u : 0u;
  mix_bytes(&srgb, 1u);
  return h;
}

struct ObservedWmvState {
  std::mutex mutex;
  uint32_t cwm_va = 0u;
  uint32_t rendered_frames = 0u;
  uint32_t last_converted_frames = 0u;
  uint64_t last_grade_hash = 0u;
  uint32_t version = 0u;
  uint16_t width = 0u;
  uint16_t height = 0u;
  uint32_t last_movie_res_va = 0u;
  std::string last_movie_label;
  std::string path;
  std::vector<uint8_t> rgba;
  std::unordered_map<uint32_t, uint32_t> uploaded_versions;
  bool logged_first_rgba = false;
};

ObservedWmvState& WmvState() {
  static ObservedWmvState s;
  return s;
}

WmvColorGradeConstants ReadGuestWmvColorGrade(uint32_t self_va, uint8_t* base) {
  WmvColorGradeConstants grade = DefaultBt709WmvConstants();
  if (SafeHostPtr(base, self_va, 152u) != nullptr) {
    WmvColorGradeConstants guest_grade{};
    for (uint32_t i = 0; i < 4u; ++i) {
      guest_grade.c0[i] = LoadBeF32(base, self_va + 72u + i * 4u);
      guest_grade.c1[i] = LoadBeF32(base, self_va + 88u + i * 4u);
      guest_grade.c2[i] = LoadBeF32(base, self_va + 104u + i * 4u);
      guest_grade.c3[i] = LoadBeF32(base, self_va + 120u + i * 4u);
      guest_grade.c4[i] = LoadBeF32(base, self_va + 136u + i * 4u);
    }
    // Do not apply a second sRGB EOTF from 0x8338F058 here: TU4 runtime leaves
    // 0x8338F058 != 0 while live PressStart.wmv matches Rec.709 OETF^-1 -> Xenos PWL
    // at 68.49 dB (adding SrgbEotfToLinear double-darkens midtones to 13.47 dB).
    guest_grade.apply_srgb_eotf = false;
    if (ValidateWmvColorGradeConstants(guest_grade)) {
      grade = guest_grade;
    }
  }
  return grade;
}

void CaptureGuestWmvFrame(uint32_t self_va, uint8_t* base, bool skip_if_unchanged) {
  // TU4 sub_82F2B870 (CWMVMovie::RenderFrame): *(this + 60) is rendered_frame_count
  // (also mirrored to global 0x835AA1C0 on entry). *(this + 68) points to the
  // double-buffered linear D3DFMT_LIN_L8 Y/V/U plane descriptors (slot = count & 1).
  if (SafeHostPtr(base, self_va, 72u) == nullptr) return;
  const uint32_t rendered_frames = LoadBe32(base, self_va + 60u);
  if (rendered_frames == 0u) return;

  const WmvColorGradeConstants grade = ReadGuestWmvColorGrade(self_va, base);
  const uint64_t grade_hash = HashWmvGrade(grade);
  if (skip_if_unchanged) {
    auto& st = WmvState();
    std::lock_guard<std::mutex> lock(st.mutex);
    if (st.cwm_va == self_va && st.last_converted_frames == rendered_frames &&
        st.last_grade_hash == grade_hash && !st.rgba.empty()) {
      return;
    }
  }

  std::string wmv_path;
  (void)ReadGuestMsvcString(base, self_va + 16u, wmv_path, 256u);

  std::vector<uint8_t> converted_rgba;
  uint16_t out_w = 0u;
  uint16_t out_h = 0u;
  bool log_first = false;
  uint32_t dbg_slot = 0u;
  uint32_t dbg_y_ptr = 0u, dbg_v_ptr = 0u, dbg_u_ptr = 0u;
  uint32_t dbg_y_pitch = 0u, dbg_v_pitch = 0u, dbg_u_pitch = 0u;

  const uint32_t buf_va = LoadBe32(base, self_va + 68u);
  if (SafeHostPtr(base, buf_va, 136u) != nullptr) {
    const uint32_t y_w = LoadBe32(base, buf_va + 48u);
    const uint32_t y_h = LoadBe32(base, buf_va + 52u);
    const uint32_t uv_w = LoadBe32(base, buf_va + 56u);
    const uint32_t uv_h = LoadBe32(base, buf_va + 60u);
    const bool dims_ok = (y_w >= 64u && y_w <= 1920u && y_h >= 64u && y_h <= 1080u &&
                          uv_w == y_w / 2u && uv_h == y_h / 2u);
    if (dims_ok) {
      // Verified TU4 sub_82F22F18 / sub_82F1F8C0 / sub_82F2B870 layout:
      // per-slot (stride 36): Y ptr=+68 pitch=+72, V(Cr) ptr=+80 pitch=+84, U(Cb) ptr=+92 pitch=+96.
      // (buf + slot*24 + 12/16/20 store the page-aligned allocation byte sizes, not pointers.)
      const uint32_t slot = rendered_frames & 1u;
      const uint32_t plane_off = slot * 36u;
      const uint32_t y_ptr = LoadBe32(base, buf_va + plane_off + 68u);
      const uint32_t y_pitch = LoadBe32(base, buf_va + plane_off + 72u);
      const uint32_t v_ptr = LoadBe32(base, buf_va + plane_off + 80u);
      const uint32_t v_pitch = LoadBe32(base, buf_va + plane_off + 84u);
      const uint32_t u_ptr = LoadBe32(base, buf_va + plane_off + 92u);
      const uint32_t u_pitch = LoadBe32(base, buf_va + plane_off + 96u);
      const bool pitches_ok = (y_pitch >= y_w && y_pitch <= 4096u &&
                               v_pitch >= uv_w && v_pitch <= 4096u &&
                               u_pitch >= uv_w && u_pitch <= 4096u);
      if (pitches_ok) {
        const uint32_t y_bytes = (y_h - 1u) * y_pitch + y_w;
        const uint32_t v_bytes = (uv_h - 1u) * v_pitch + uv_w;
        const uint32_t u_bytes = (uv_h - 1u) * u_pitch + uv_w;
        const uint8_t* y_plane = SafeGuestDataPtr(base, y_ptr, y_bytes);
        const uint8_t* v_plane = SafeGuestDataPtr(base, v_ptr, v_bytes);
        const uint8_t* u_plane = SafeGuestDataPtr(base, u_ptr, u_bytes);
        if (y_plane != nullptr && v_plane != nullptr && u_plane != nullptr) {
          ConvertGuestYuv420ToRgba(y_plane, y_pitch, v_plane, v_pitch, u_plane, u_pitch,
                                   y_w, y_h, grade, converted_rgba);
          out_w = static_cast<uint16_t>(y_w);
          out_h = static_cast<uint16_t>(y_h);
          dbg_slot = slot;
          dbg_y_ptr = y_ptr;
          dbg_v_ptr = v_ptr;
          dbg_u_ptr = u_ptr;
          dbg_y_pitch = y_pitch;
          dbg_v_pitch = v_pitch;
          dbg_u_pitch = u_pitch;
        }
      }
    }
  }

  uint32_t push_res_va = 0u;
  std::string push_label;
  std::vector<uint8_t> push_rgba;
  auto& st = WmvState();
  {
    std::lock_guard<std::mutex> lock(st.mutex);
    st.cwm_va = self_va;
    st.rendered_frames = rendered_frames;
    if (!wmv_path.empty()) st.path = std::move(wmv_path);
    if (!converted_rgba.empty()) {
      st.width = out_w;
      st.height = out_h;
      st.last_converted_frames = rendered_frames;
      st.last_grade_hash = grade_hash;
      st.rgba = std::move(converted_rgba);
      st.version += 1u;
      if (st.last_movie_res_va != 0u) {
        push_res_va = st.last_movie_res_va;
        push_label = st.last_movie_label.empty() ? st.path : st.last_movie_label;
        push_rgba = st.rgba;
        st.uploaded_versions[push_res_va] = st.version;
      }
      if (!st.logged_first_rgba) {
        st.logged_first_rgba = true;
        log_first = true;
      }
    }
  }
  if (push_res_va != 0u && !push_rgba.empty()) {
    Ui4PassiveBridge::Instance().textures().RegisterRawRgba(
        static_cast<uint64_t>(push_res_va), out_w, out_h, std::move(push_rgba),
        /*is_srgb=*/true, push_label, false);
  }
  if (log_first) {
    std::fprintf(stderr,
                 "[UI4_WMV_RGBA] captured %ux%u slot=%u frames=%u y=0x%08x(%u) v=0x%08x(%u) u=0x%08x(%u) srgb=%u c3=(%.3f,%.3f,%.3f,%.3f)\n",
                 static_cast<unsigned>(out_w), static_cast<unsigned>(out_h), dbg_slot,
                 rendered_frames, dbg_y_ptr, dbg_y_pitch, dbg_v_ptr, dbg_v_pitch,
                 dbg_u_ptr, dbg_u_pitch, grade.apply_srgb_eotf ? 1u : 0u,
                 grade.c3[0], grade.c3[1], grade.c3[2], grade.c3[3]);
    std::fflush(stderr);
  }
}

void ObserveWmvMovieRenderFramePost(uint32_t self_va, uint8_t* base) {
  CaptureGuestWmvFrame(self_va, base, /*skip_if_unchanged=*/false);
}

void ObserveWmvRenderToTexturePre(PPCContext& ctx, uint8_t* base) {
  CaptureGuestWmvFrame(ctx.r3.u32, base, /*skip_if_unchanged=*/true);
}

bool HasObservedWmvRgba() {
  auto& st = WmvState();
  std::lock_guard<std::mutex> lock(st.mutex);
  return st.width > 0u && st.height > 0u && !st.rgba.empty();
}

bool TryUploadObservedWmvRgba(uint32_t res_va, const std::string& label, bool& out_has_rgba) {
  out_has_rgba = false;
  uint16_t w = 0u;
  uint16_t h = 0u;
  std::vector<uint8_t> rgba_copy;
  {
    auto& st = WmvState();
    std::lock_guard<std::mutex> lock(st.mutex);
    if (st.width == 0u || st.height == 0u || st.rgba.empty()) return false;
    out_has_rgba = true;
    const auto it = st.uploaded_versions.find(res_va);
    if (it != st.uploaded_versions.end() && it->second == st.version) return true;
    w = st.width;
    h = st.height;
    rgba_copy = st.rgba;
    st.uploaded_versions[res_va] = st.version;
  }
  Ui4PassiveBridge::Instance().textures().RegisterRawRgba(
      static_cast<uint64_t>(res_va), w, h, std::move(rgba_copy), /*is_srgb=*/true, label, false);
  return true;
}

bool TryGetObservedWmvFrames(const std::string& match_path, uint32_t& out_frames,
                             std::string& out_path) {
  auto& st = WmvState();
  std::lock_guard<std::mutex> lock(st.mutex);
  if (st.rendered_frames == 0u) return false;
  if (!match_path.empty() && !st.path.empty()) {
    // Prefer matching path when available; still fall back if guest uses short/alt casing.
    out_frames = st.rendered_frames;
    out_path = st.path;
    return true;
  }
  out_frames = st.rendered_frames;
  out_path = st.path;
  return true;
}

template <bool kCmd>
void ObserveSetTexture(PPCContext& ctx, uint8_t* base) {
  if constexpr (kCmd) {
    if (!IsCmdBankRecording(base, ctx.r3.u32)) return;
  }
  const uint32_t stage = ctx.r4.u32;
  const uint32_t res_va = LoadBe32(base, ctx.r5.u32);
  DecodedGuestTextureResource decoded{};
  RegisterGuestTextureIfNeeded(base, res_va, decoded);
  if (decoded.ready &&
      (decoded.path.find(".wmv") != std::string::npos ||
       decoded.path.find(".bik") != std::string::npos)) {
    {
      auto& st = WmvState();
      std::lock_guard<std::mutex> lock(st.mutex);
      st.last_movie_res_va = res_va;
      st.last_movie_label = decoded.path;
    }
    bool has_rgba = false;
    TryUploadObservedWmvRgba(res_va, decoded.path, has_rgba);
    if (!has_rgba) {
      // Fallback only before first guest-decoded YUV frame arrives.
      uint32_t rendered_frames = 0u;
      std::string wmv_path;
      if (TryGetObservedWmvFrames(decoded.path, rendered_frames, wmv_path) &&
          rendered_frames > 0u) {
        RecordedCustomDraw mc{};
        mc.opcode = SHIFT_UI4_CMD_CUSTOM_MOVIE;
        mc.handle = res_va;
        mc.rtt_stable_id = res_va;
        mc.movie_playing = 1u;
        mc.movie_frame_index = rendered_frames;
        mc.movie_pts_sec = -1.0f;
        mc.label = decoded.path;
        Ui4PassiveBridge::Instance().recorder().RecordCustomDetailed(mc);
      }
    }
  }
  Ui4PassiveBridge::Instance().recorder().SetTexture(
      kCmd, stage, static_cast<uint64_t>(res_va), decoded.ready);
}

template <bool kCmd>
void ObserveClearTexture(PPCContext& ctx, uint8_t* base) {
  if constexpr (kCmd) {
    if (!IsCmdBankRecording(base, ctx.r3.u32)) return;
  }
  Ui4PassiveBridge::Instance().recorder().ClearTexture(kCmd, ctx.r4.u32);
}

template <bool kCmd>
void ObserveClearTextures(PPCContext& ctx, uint8_t* base) {
  if constexpr (kCmd) {
    if (!IsCmdBankRecording(base, ctx.r3.u32)) return;
  }
  Ui4PassiveBridge::Instance().recorder().ClearTextures(kCmd);
}

template <bool kCmd>
void ObserveSetTextureColorOp(PPCContext& ctx, uint8_t* base) {
  if constexpr (kCmd) {
    if (!IsCmdBankRecording(base, ctx.r3.u32)) return;
  }
  Ui4PassiveBridge::Instance().recorder().SetTextureColorOp(kCmd, ctx.r4.u32, ctx.r5.u32,
                                                            ctx.r6.u32, ctx.r7.u32);
}

template <bool kCmd>
void ObserveSetTextureAlphaOp(PPCContext& ctx, uint8_t* base) {
  if constexpr (kCmd) {
    if (!IsCmdBankRecording(base, ctx.r3.u32)) return;
  }
  Ui4PassiveBridge::Instance().recorder().SetTextureAlphaOp(kCmd, ctx.r4.u32, ctx.r5.u32,
                                                            ctx.r6.u32, ctx.r7.u32);
}

template <bool kCmd>
void ObserveSetTextureSaturation(PPCContext& ctx, uint8_t* base) {
  if constexpr (kCmd) {
    if (!IsCmdBankRecording(base, ctx.r3.u32)) return;
  }
  Ui4PassiveBridge::Instance().recorder().SetTextureSaturation(
      kCmd, ctx.r4.u32, static_cast<float>(ctx.f1.f64));
}

template <bool kCmd>
void ObserveSetTextureTransform(PPCContext& ctx, uint8_t* base) {
  if constexpr (kCmd) {
    if (!IsCmdBankRecording(base, ctx.r3.u32)) return;
  }
  float m[16]{};
  UnpackU64ToTwoF32(ctx.r5.u64, m[0], m[1]);
  UnpackU64ToTwoF32(ctx.r6.u64, m[2], m[3]);
  UnpackU64ToTwoF32(ctx.r7.u64, m[4], m[5]);
  UnpackU64ToTwoF32(ctx.r8.u64, m[6], m[7]);
  UnpackU64ToTwoF32(ctx.r9.u64, m[8], m[9]);
  UnpackU64ToTwoF32(ctx.r10.u64, m[10], m[11]);
  const uint32_t sp = ctx.r1.u32;
  m[12] = LoadBeF32(base, sp + 80u);
  m[13] = LoadBeF32(base, sp + 84u);
  m[14] = LoadBeF32(base, sp + 88u);
  m[15] = LoadBeF32(base, sp + 92u);
  Ui4PassiveBridge::Instance().recorder().SetTextureTransform(kCmd, ctx.r4.u32, m);
}

template <bool kCmd>
void ObserveSetWorldPost(uint32_t self_va, uint8_t* base) {
  if constexpr (kCmd) {
    if (!IsCmdBankRecording(base, self_va)) return;
  }
  const uint32_t va = self_va + kFfImmWorldOffset + (kCmd ? kFfCmdBankStride : 0u);
  float m[16]{};
  if (DecodeBigEndianMat44(SafeHostPtr(base, va, 64u), 64u, m)) {
    Ui4PassiveBridge::Instance().recorder().SetWorldTransform(kCmd, m);
  }
}

template <bool kCmd>
void ObserveSetViewPost(uint32_t self_va, uint8_t* base) {
  if constexpr (kCmd) {
    if (!IsCmdBankRecording(base, self_va)) return;
  }
  const uint32_t va = self_va + kFfImmViewOffset + (kCmd ? kFfCmdBankStride : 0u);
  float m[16]{};
  if (DecodeBigEndianMat44(SafeHostPtr(base, va, 64u), 64u, m)) {
    Ui4PassiveBridge::Instance().recorder().SetViewTransform(kCmd, m);
  }
}

template <bool kCmd>
void ObserveSetProjPost(uint32_t self_va, uint8_t* base) {
  if constexpr (kCmd) {
    if (!IsCmdBankRecording(base, self_va)) return;
  }
  const uint32_t va = self_va + kFfImmProjOffset + (kCmd ? kFfCmdBankStride : 0u);
  float m[16]{};
  if (DecodeBigEndianMat44(SafeHostPtr(base, va, 64u), 64u, m)) {
    Ui4PassiveBridge::Instance().recorder().SetProjTransform(kCmd, m);
  }
}

template <bool kCmd>
void ObserveSetViewportPost(uint32_t self_va, uint8_t* base) {
  if constexpr (kCmd) {
    if (!IsCmdBankRecording(base, self_va)) return;
  }
  const uint32_t va = self_va + kFfImmViewportOffset + (kCmd ? kFfCmdBankStride : 0u);
  if (SafeHostPtr(base, va, 24u) == nullptr) return;
  const float x = static_cast<float>(LoadBe32(base, va + 0u));
  const float y = static_cast<float>(LoadBe32(base, va + 4u));
  const float w = static_cast<float>(LoadBe32(base, va + 8u));
  const float h = static_cast<float>(LoadBe32(base, va + 12u));
  const float min_z = LoadBeF32(base, va + 16u);
  const float max_z = LoadBeF32(base, va + 20u);
  Ui4PassiveBridge::Instance().recorder().SetViewport(kCmd, x, y, w, h, min_z, max_z);
}

// ============================================================================
// COverlayRenderer observers
// ============================================================================

void ObserveOverlayRecordBegin(PPCContext& ctx, uint8_t* /*base*/) {
  Ui4PassiveBridge::Instance().recorder().OverlayRecordBegin(ctx.r4.u32);
}

void ObserveOverlayRecordEnd(PPCContext& /*ctx*/, uint8_t* /*base*/) {
  // RecordEnd takes only `this` (r3); pass 0 to close whichever cmdbuf is active.
  Ui4PassiveBridge::Instance().recorder().OverlayRecordEnd(0u);
}

void ObserveOverlayPlayCmdBuf(PPCContext& ctx, uint8_t* /*base*/) {
  Ui4PassiveBridge::Instance().recorder().OverlayPlayCommandBuffer(ctx.r4.u32);
}

void ObserveOverlayPrim(const char* prim_type, uint32_t vertex_count) {
  RecordedOverlayDraw draw{};
  draw.prim_type = prim_type;
  draw.vertex_count = vertex_count;
  draw.transform[0] = draw.transform[5] = draw.transform[10] = draw.transform[15] = 1.0f;
  Ui4PassiveBridge::Instance().recorder().OverlayDraw(draw);
}

void ObserveOverlayLine(PPCContext& /*ctx*/, uint8_t* /*base*/) {
  ObserveOverlayPrim("line", 4u);
}

void ObserveOverlayQuad(PPCContext& /*ctx*/, uint8_t* /*base*/) {
  ObserveOverlayPrim("quad", 4u);
}

void ObserveOverlayCircle(PPCContext& /*ctx*/, uint8_t* /*base*/) {
  ObserveOverlayPrim("circle", 32u);
}

void ObserveOverlayRoundedLine(PPCContext& /*ctx*/, uint8_t* /*base*/) {
  ObserveOverlayPrim("rounded_line", 16u);
}

void ObserveOverlayLineStrip(PPCContext& ctx, uint8_t* base) {
  const uint32_t begin_va = LoadBe32(base, ctx.r4.u32 + 4u);
  const uint32_t end_va = LoadBe32(base, ctx.r4.u32 + 8u);
  const uint32_t pts = (end_va > begin_va) ? ((end_va - begin_va) / 12u) : 0u;
  ObserveOverlayPrim("line_strip", pts);
}

// ============================================================================
// CMapRenderDevice virtual-method observers (Render ABI v29, all called via bctrl)
// ============================================================================

struct MapPassCaptureState {
  std::mutex mutex;
  bool active = false;
  uint64_t rtt_stable_id = 0u;
  uint64_t last_observed_rtt_id = 0u;
  uint8_t current_shader_mode = 0u;
  uint8_t current_blend_mode = 0u;
  uint32_t current_type_id = 0u;
  RegisteredUi4Texture current_tex{};
  std::unordered_set<uint64_t> logged_mats;
  bool logged_begin = false;
};

MapPassCaptureState& MapCapState() {
  static MapPassCaptureState s;
  return s;
}

inline uint32_t ArgbBeToHostRgbaUnorm(uint32_t argb) noexcept {
  const uint32_t a = (argb >> 24) & 0xFFu;
  const uint32_t r = (argb >> 16) & 0xFFu;
  const uint32_t g = (argb >> 8) & 0xFFu;
  const uint32_t b = argb & 0xFFu;
  return (a << 24) | (b << 16) | (g << 8) | r;
}

void ObserveMapDevBeginRenderPost(uint32_t dev_va, uint8_t* base) {
  if (SafeHostPtr(base, dev_va, 272u) == nullptr) return;
  RecordedMapPassBegin mp{};
  mp.use_rtt = LoadU8(base, dev_va + 32u);
  mp.width = mp.use_rtt ? 1280u : 0u;
  mp.height = mp.use_rtt ? 720u : 0u;
  mp.clear_argb = 0u;
  mp.viewport[0] = static_cast<float>(LoadBe32(base, dev_va + 36u));
  mp.viewport[1] = static_cast<float>(LoadBe32(base, dev_va + 40u));
  mp.viewport[2] = static_cast<float>(LoadBe32(base, dev_va + 44u));
  mp.viewport[3] = static_cast<float>(LoadBe32(base, dev_va + 48u));
  mp.viewport[4] = LoadBeF32(base, dev_va + 52u);
  mp.viewport[5] = LoadBeF32(base, dev_va + 56u);
  DecodeBigEndianMat44(SafeHostPtr(base, dev_va + 192u, 64u), 64u, mp.view_proj);
  {
    auto& st = MapCapState();
    std::lock_guard<std::mutex> lock(st.mutex);
    st.active = true;
    st.rtt_stable_id = st.last_observed_rtt_id;
    mp.rtt_stable_id = st.rtt_stable_id;
    st.current_shader_mode = 0u;
    st.current_blend_mode = 0u;
    st.current_tex = {};
    if (!st.logged_begin) {
      st.logged_begin = true;
      std::fprintf(stderr,
                   "[UI4_MAP_BEGIN] rtt_id=0x%llx use_rtt=%u vp=(%.0f,%.0f,%.0f,%.0f)\n",
                   static_cast<unsigned long long>(mp.rtt_stable_id),
                   static_cast<unsigned>(mp.use_rtt), mp.viewport[0], mp.viewport[1],
                   mp.viewport[2], mp.viewport[3]);
      std::fflush(stderr);
    }
  }
  Ui4PassiveBridge::Instance().recorder().RecordMapPassBegin(mp);
}

void ObserveMapDevBeginBatch(PPCContext& ctx, uint8_t* base) {
  const uint32_t mat_ref_va = ctx.r4.u32;
  const uint32_t mat_va = LoadBe32(base, mat_ref_va);
  if (SafeHostPtr(base, mat_va, 24u) == nullptr) return;
  const uint32_t type_id = LoadBe32(base, mat_va + 4u);
  const uint8_t is_alpha = LoadU8(base, mat_va + 16u);
  const uint8_t alpha_one = LoadU8(base, mat_va + 17u);
  const uint8_t f20 = LoadU8(base, mat_va + 20u);
  const uint8_t f21 = LoadU8(base, mat_va + 21u);
  const uint8_t f140 = LoadU8(base, mat_va + 140u);
  const uint8_t blend_mode = static_cast<uint8_t>((is_alpha ? 0u : 2u) | (alpha_one ? 0u : 1u));

  // Verified TU4 CMapMaterial CTypeInfo* checks from sub_82479FD0:
  // ALL material types bind mat+12 texture if non-null (sub_82479FD0 line 4549).
  RegisteredUi4Texture reg_tex{};
  const uint32_t tex_res_va = LoadBe32(base, mat_va + 12u);
  if (tex_res_va != 0u) {
    DecodedGuestTextureResource dec{};
    RegisterGuestTextureIfNeeded(base, tex_res_va, dec);
    Ui4PassiveBridge::Instance().textures().Resolve(tex_res_va, reg_tex);
  }
  uint8_t shader_mode = 0u;
  if (type_id == 0x8359DA80u || type_id == 0x8359DA9Cu || type_id == 0x8359DAD4u) {
    shader_mode = 2u;  // icon_quad / textured (mapiconsheet.xds, PS=1d5275bf47)
  } else if (type_id == 0x8359DA8Cu) {
    shader_mode = 4u;  // terrain tiles (low/high-*.xds, PS=9d70fb7f93, 4-tap +/-0.25/dim mip 0)
  } else if (type_id == 0x8359DAB8u || type_id == 0x8359DAC8u) {
    shader_mode = 3u;  // ellipse (masks\solid.xds, PS=638f0b7126)
  } else if (type_id == 0x8359DAACu) {
    shader_mode = (f20 != 0u || f21 != 0u) ? 0u : 1u;  // road_fade vs road_solid
  }

  {
    auto& st = MapCapState();
    std::lock_guard<std::mutex> lock(st.mutex);
    if (!st.active) return;
    st.current_shader_mode = shader_mode;
    st.current_blend_mode = blend_mode;
    st.current_type_id = type_id;
    st.current_tex = reg_tex;
    const uint64_t sig = (uint64_t(type_id) << 32) | (uint64_t(is_alpha) << 24) |
                         (uint64_t(alpha_one) << 16) | (uint64_t(f20) << 8) | uint64_t(f21);
    if (st.logged_mats.size() < 32u && st.logged_mats.insert(sig).second) {
      std::fprintf(stderr,
                   "[UI4_MAP_MAT] type=0x%08x a=%u a1=%u f20=%u f21=%u f140=%u mode=%u blend=%u tex='%s'\n",
                   type_id, is_alpha, alpha_one, f20, f21, f140, shader_mode, blend_mode,
                   reg_tex.vfs_path.c_str());
      std::fflush(stderr);
    }
  }
}

void ObserveMapDevFlushChunks(PPCContext& ctx, uint8_t* base) {
  const uint32_t chunk_array_va = static_cast<uint32_t>(ctx.r4.u64 >> 32);
  const uint32_t chunk_count = static_cast<uint32_t>(ctx.r4.u64 & 0xFFFFFFFFu);
  if (chunk_count == 0u || chunk_count > 1024u) return;

  uint8_t shader_mode = 0u;
  uint8_t blend_mode = 0u;
  uint32_t type_id = 0u;
  RegisteredUi4Texture reg_tex{};
  {
    auto& st = MapCapState();
    std::lock_guard<std::mutex> lock(st.mutex);
    if (!st.active) return;
    shader_mode = st.current_shader_mode;
    blend_mode = st.current_blend_mode;
    type_id = st.current_type_id;
    reg_tex = st.current_tex;
  }

  std::vector<RecordedMapDraw> batch;
  batch.reserve(chunk_count);
  for (uint32_t ci = 0; ci < chunk_count; ++ci) {
    const uint32_t entry_va = chunk_array_va + ci * 28u;
    if (SafeHostPtr(base, entry_va, 28u) == nullptr) break;
    const uint32_t mesh_va = LoadBe32(base, entry_va + 4u);
    if (SafeHostPtr(base, mesh_va, 60u) == nullptr) continue;
    const int32_t base_vtx = static_cast<int32_t>(LoadBe32(base, entry_va + 12u));
    const uint32_t start_idx = LoadBe32(base, entry_va + 16u);
    const uint32_t index_count = (LoadBe32(base, entry_va + 20u) / 3u) * 3u;
    if (index_count == 0u || index_count > kMaxUi4CaptureIndices) continue;
    const float chunk_alpha = LoadBeF32(base, entry_va + 24u);

    const uint32_t ib_cpu_va = LoadBe32(base, mesh_va + 40u);
    const uint8_t* ib_src = SafeHostPtr(base, ib_cpu_va, (start_idx + index_count) * 2u);
    if (ib_src == nullptr) {
      const uint32_t d3d_ib_va = LoadBe32(base, mesh_va + 20u);
      if (d3d_ib_va != 0u) {
        const uint32_t ib_phys = LoadBe32(base, d3d_ib_va + 24u);
        ib_src = SafePhysPtr(ib_phys, (start_idx + index_count) * 2u);
      }
    }
    if (ib_src == nullptr) continue;

    uint32_t min_idx = 0xFFFFFFFFu;
    uint32_t max_idx = 0u;
    std::vector<uint16_t> raw_idx(index_count);
    for (uint32_t i = 0; i < index_count; ++i) {
      uint16_t be = 0;
      std::memcpy(&be, ib_src + (start_idx + i) * 2u, 2u);
      const uint16_t le = std::byteswap(be);
      raw_idx[i] = le;
      min_idx = std::min<uint32_t>(min_idx, le);
      max_idx = std::max<uint32_t>(max_idx, le);
    }
    if (min_idx > max_idx) continue;
    const int64_t first_vtx = static_cast<int64_t>(base_vtx) + static_cast<int64_t>(min_idx);
    const uint32_t vtx_span = (max_idx - min_idx) + 1u;
    if (first_vtx < 0 || vtx_span == 0u || vtx_span > kMaxUi4CaptureVerts) continue;

    const uint32_t need_vb_bytes = static_cast<uint32_t>(first_vtx + vtx_span) * 24u;
    const uint32_t vb_cpu_va = LoadBe32(base, mesh_va + 16u);
    const uint8_t* vb_src = SafeHostPtr(base, vb_cpu_va, need_vb_bytes);
    if (vb_src == nullptr) {
      const uint32_t d3d_vb_va = LoadBe32(base, mesh_va + 0u);
      if (d3d_vb_va != 0u) {
        const uint32_t vb_phys = LoadBe32(base, d3d_vb_va + 24u) & 0xFFFFFFFCu;
        vb_src = SafePhysPtr(vb_phys, need_vb_bytes);
      }
    }
    if (vb_src == nullptr) continue;

    RecordedMapDraw md{};
    md.shader_mode = shader_mode;
    md.blend_mode = blend_mode;
    md.debug_type_id = type_id;
    md.tex = reg_tex;
    md.chunk_alpha = chunk_alpha;
    md.vertices.resize(vtx_span);
    for (uint32_t v = 0; v < vtx_span; ++v) {
      const uint8_t* sv = vb_src + (static_cast<size_t>(first_vtx) + v) * 24u;
      uint32_t w[6]{};
      std::memcpy(w, sv, 24u);
      for (int j = 0; j < 6; ++j) w[j] = std::byteswap(w[j]);
      auto& dv = md.vertices[v];
      dv.pos[0] = std::bit_cast<float>(w[0]);
      dv.pos[1] = std::bit_cast<float>(w[1]);
      dv.pos[2] = std::bit_cast<float>(w[2]);
      dv.uv[0] = std::bit_cast<float>(w[3]);
      dv.uv[1] = std::bit_cast<float>(w[4]);
      dv.rgba_u32 = ArgbBeToHostRgbaUnorm(w[5]);
    }
    md.indices.resize(index_count);
    for (uint32_t i = 0; i < index_count; ++i) {
      md.indices[i] = static_cast<uint16_t>(raw_idx[i] - min_idx);
    }
    batch.push_back(std::move(md));
  }
  Ui4PassiveBridge::Instance().recorder().RecordMapDraws(std::move(batch));
}

void ObserveMapDevEndBatch(PPCContext& /*ctx*/, uint8_t* /*base*/) {}

void ObserveMapDevEndRender(PPCContext& /*ctx*/, uint8_t* /*base*/) {
  uint64_t rtt_id = 0u;
  {
    auto& st = MapCapState();
    std::lock_guard<std::mutex> lock(st.mutex);
    if (!st.active) return;
    rtt_id = st.rtt_stable_id;
    st.active = false;
  }
  Ui4PassiveBridge::Instance().recorder().RecordMapPassEnd(rtt_id);
}

// ============================================================================
// Bounded Custom Renderers & Offscreen RTT observers (Wave P2-3 TU4 layouts)
// ============================================================================

void ObserveMapRenderer(PPCContext& ctx, uint8_t* base) {
  if (ctx.r4.s32 != 0) return;
  // TU4 CUIMapRenderer (vt 0x8203F258): +116..+120 vector<MapViewEntry*>.
  // MapViewEntry: +0 map_id, +4..+27 24B viewport, +28 u8 USE_MATERIAL_VIEWPORT,
  // +29 u8 dirty, +32 CMapRenderer* (+8 RTT owner -> +20 CTexture), +36 CMapCamera*.
  const uint32_t self_va = ctx.r3.u32;
  const uint32_t begin_va = LoadBe32(base, self_va + 116u);
  const uint32_t end_va = LoadBe32(base, self_va + 120u);
  if (end_va > begin_va && (end_va - begin_va) <= 64u) {
    for (uint32_t it = begin_va; it < end_va; it += 4u) {
      const uint32_t entry_va = LoadBe32(base, it);
      if (SafeHostPtr(base, entry_va, 40u) == nullptr) continue;
      const uint32_t mr_va = LoadBe32(base, entry_va + 32u);
      if (SafeHostPtr(base, mr_va, 12u) == nullptr || LoadBe32(base, mr_va + 4u) == 0u) continue;
      if (LoadU8(base, entry_va + 28u) == 0u || LoadU8(base, entry_va + 29u) == 0u) continue;
      RecordedCustomDraw c{};
      c.opcode = SHIFT_UI4_CMD_CUSTOM_MAP;
      c.handle = LoadBe32(base, entry_va + 0u);
      c.use_material_vp = LoadU8(base, entry_va + 28u);
      c.label = "CUIMapRenderer";
      c.viewport[0] = static_cast<float>(LoadBe32(base, entry_va + 4u));
      c.viewport[1] = static_cast<float>(LoadBe32(base, entry_va + 8u));
      c.viewport[2] = static_cast<float>(LoadBe32(base, entry_va + 12u));
      c.viewport[3] = static_cast<float>(LoadBe32(base, entry_va + 16u));
      c.viewport[4] = LoadBeF32(base, entry_va + 20u);
      c.viewport[5] = LoadBeF32(base, entry_va + 24u);
      std::memcpy(c.rect, c.viewport, sizeof(c.rect));
      const uint32_t owner_va = LoadBe32(base, mr_va + 8u);
      if (SafeHostPtr(base, owner_va, 24u) != nullptr) {
        c.rtt_stable_id = LoadBe32(base, owner_va + 20u);
        auto& st = MapCapState();
        std::lock_guard<std::mutex> lock(st.mutex);
        st.last_observed_rtt_id = c.rtt_stable_id;
      }
      const uint32_t cam_va = LoadBe32(base, entry_va + 36u);
      if (SafeHostPtr(base, cam_va, 336u) != nullptr) {
        c.focus_xyz[0] = LoadBeF32(base, cam_va + 16u);
        c.focus_xyz[1] = LoadBeF32(base, cam_va + 20u);
        c.focus_xyz[2] = LoadBeF32(base, cam_va + 24u);
        c.fov = LoadBeF32(base, cam_va + 52u);
        c.near_z = LoadBeF32(base, cam_va + 64u);
        c.far_z = LoadBeF32(base, cam_va + 68u);
        DecodeBigEndianMat44(SafeHostPtr(base, cam_va + 144u, 64u), 64u, c.view_mat);
        DecodeBigEndianMat44(SafeHostPtr(base, cam_va + 208u, 64u), 64u, c.proj_mat);
        DecodeBigEndianMat44(SafeHostPtr(base, cam_va + 272u, 64u), 64u, c.view_proj_mat);
      }
      Ui4PassiveBridge::Instance().recorder().RecordCustomDetailed(c);
    }
  }
}

void ObserveMapRendererInline(PPCContext& ctx, uint8_t* base) {
  // TU4 CUIMapRenderer::RenderInline (sub_826E30D8, vt[8]): renders the
  // fullscreen SELECT World Map inline (USE_MATERIAL_VIEWPORT == 0) via
  // sub_82DA6A10 -> CMapRenderDevice. Emit SHIFT_UI4_CMD_CUSTOM_MAP with
  // use_material_vp = 0 so the UI4 stream preserves inline map state across
  // 30 Hz map / 60 Hz UI4 frame cadence under Zero-Xenos bypass.
  const uint32_t self_va = ctx.r3.u32;
  const uint32_t begin_va = LoadBe32(base, self_va + 116u);
  const uint32_t end_va = LoadBe32(base, self_va + 120u);
  if (end_va > begin_va && (end_va - begin_va) <= 64u) {
    for (uint32_t it = begin_va; it < end_va; it += 4u) {
      const uint32_t entry_va = LoadBe32(base, it);
      if (SafeHostPtr(base, entry_va, 40u) == nullptr) continue;
      const uint32_t mr_va = LoadBe32(base, entry_va + 32u);
      if (SafeHostPtr(base, mr_va, 12u) == nullptr || LoadBe32(base, mr_va + 4u) == 0u) continue;
      if (LoadU8(base, entry_va + 28u) != 0u) continue;
      RecordedCustomDraw c{};
      c.opcode = SHIFT_UI4_CMD_CUSTOM_MAP;
      c.handle = LoadBe32(base, entry_va + 0u);
      c.use_material_vp = 0u;
      c.label = "CUIMapRendererInline";
      c.viewport[0] = static_cast<float>(LoadBe32(base, entry_va + 4u));
      c.viewport[1] = static_cast<float>(LoadBe32(base, entry_va + 8u));
      c.viewport[2] = static_cast<float>(LoadBe32(base, entry_va + 12u));
      c.viewport[3] = static_cast<float>(LoadBe32(base, entry_va + 16u));
      c.viewport[4] = LoadBeF32(base, entry_va + 20u);
      c.viewport[5] = LoadBeF32(base, entry_va + 24u);
      std::memcpy(c.rect, c.viewport, sizeof(c.rect));
      const uint32_t owner_va = LoadBe32(base, mr_va + 8u);
      if (SafeHostPtr(base, owner_va, 24u) != nullptr) {
        c.rtt_stable_id = LoadBe32(base, owner_va + 20u);
        auto& st = MapCapState();
        std::lock_guard<std::mutex> lock(st.mutex);
        st.last_observed_rtt_id = c.rtt_stable_id;
      }
      const uint32_t cam_va = LoadBe32(base, entry_va + 36u);
      if (SafeHostPtr(base, cam_va, 336u) != nullptr) {
        c.focus_xyz[0] = LoadBeF32(base, cam_va + 16u);
        c.focus_xyz[1] = LoadBeF32(base, cam_va + 20u);
        c.focus_xyz[2] = LoadBeF32(base, cam_va + 24u);
        c.fov = LoadBeF32(base, cam_va + 52u);
        c.near_z = LoadBeF32(base, cam_va + 64u);
        c.far_z = LoadBeF32(base, cam_va + 68u);
        DecodeBigEndianMat44(SafeHostPtr(base, cam_va + 144u, 64u), 64u, c.view_mat);
        DecodeBigEndianMat44(SafeHostPtr(base, cam_va + 208u, 64u), 64u, c.proj_mat);
        DecodeBigEndianMat44(SafeHostPtr(base, cam_va + 272u, 64u), 64u, c.view_proj_mat);
      }
      Ui4PassiveBridge::Instance().recorder().RecordCustomDetailed(c);
    }
  }
}

void ResetMapRendererElidedState(uint32_t self_va, int32_t pass_arg, uint8_t* base) {
  // Match TU4 sub_826E22A8 state transitions so sub_826E2E20 (CUIMapRenderer::Update)
  // continues calling sub_826E2198 when *(u8*)(self + 132) is cleared.
  if (pass_arg != 0) return;
  auto* self_ptr = const_cast<uint8_t*>(SafeHostPtr(base, self_va, 136u));
  if (self_ptr == nullptr) return;
  const uint32_t begin_va = LoadBe32(base, self_va + 116u);
  const uint32_t end_va = LoadBe32(base, self_va + 120u);
  if (end_va > begin_va && (end_va - begin_va) <= 64u) {
    for (uint32_t it = begin_va; it < end_va; it += 4u) {
      const uint32_t entry_va = LoadBe32(base, it);
      auto* entry_ptr = const_cast<uint8_t*>(SafeHostPtr(base, entry_va, 40u));
      if (entry_ptr == nullptr) continue;
      const uint32_t mr_va = LoadBe32(base, entry_va + 32u);
      if (SafeHostPtr(base, mr_va, 8u) == nullptr) continue;
      if (LoadBe32(base, mr_va + 4u) != 0u && LoadU8(base, entry_va + 28u) != 0u &&
          LoadU8(base, entry_va + 29u) != 0u) {
        entry_ptr[29u] = 0u;
      }
    }
  }
  self_ptr[132u] = 0u;
}

void ObserveMovieRenderer(PPCContext& ctx, uint8_t* base) {
  // TU4 CUIMovieRenderer (vt 0x8203F4A4): +16 CMovieRenderer* (+4..+8 movie tex ptrs,
  // CWMVMovie at tex+96 with IXMedia2XmvPlayer* at +4 and VFS path std::string at +16),
  // +20..+24 vector of 32-byte movie path entries.
  // When guest-decoded YUV420 RGBA frames are already captured from sub_82F2B870,
  // skip emitting CUSTOM_MOVIE so FmvPlayer does not compete with guest pixels.
  if (HasObservedWmvRgba()) return;
  const uint32_t self_va = ctx.r3.u32;
  RecordedCustomDraw c{};
  c.opcode = SHIFT_UI4_CMD_CUSTOM_MOVIE;
  c.handle = self_va;
  c.label = "wmv_movie";
  const uint32_t paths_begin = LoadBe32(base, self_va + 20u);
  const uint32_t paths_end = LoadBe32(base, self_va + 24u);
  if (paths_end > paths_begin && (paths_end - paths_begin) <= 32u * 16u) {
    std::string movie_path;
    if (ReadGuestMsvcString(base, paths_begin, movie_path, 256u) && !movie_path.empty()) {
      c.label = movie_path;
    }
  }
  const uint32_t mr_va = LoadBe32(base, self_va + 16u);
  if (SafeHostPtr(base, mr_va, 16u) != nullptr) {
    // TU4 sub_826DF860 passes r3 = mr_va + 4 to IMovieRenderer; sub_82F28190 reads *(r3 + 4..+8)
    // which are *(mr_va + 8) (begin) and *(mr_va + 12) (end).
    const uint32_t vec_begin = LoadBe32(base, mr_va + 8u);
    const uint32_t vec_end = LoadBe32(base, mr_va + 12u);
    if (vec_end > vec_begin && (vec_end - vec_begin) <= 64u) {
      const uint32_t slot_val = LoadBe32(base, vec_begin);
      // sub_82471820 dereferences the smart-handle pointer (*slot_val) to get CMovieTexture*.
      uint32_t tex_va = 0u;
      if (SafeHostPtr(base, slot_val, 4u) != nullptr) {
        const uint32_t deref = LoadBe32(base, slot_val);
        if (SafeHostPtr(base, deref, 160u) != nullptr) tex_va = deref;
      }
      if (tex_va == 0u && SafeHostPtr(base, slot_val, 160u) != nullptr) tex_va = slot_val;
      if (tex_va != 0u) {
        c.rtt_stable_id = tex_va;
        c.movie_playing = (LoadBe32(base, tex_va + 100u) != 0u) ? 1u : 0u;
        c.movie_frame_index = LoadBe32(base, tex_va + 156u);
        std::string wmv_path;
        if (ReadGuestMsvcString(base, tex_va + 112u, wmv_path, 256u) && !wmv_path.empty()) {
          c.label = wmv_path;
        }
      }
    }
  }
  if (c.movie_frame_index == 0u) {
    uint32_t obs_frames = 0u;
    std::string obs_path;
    if (TryGetObservedWmvFrames(c.label, obs_frames, obs_path) && obs_frames > 0u) {
      c.movie_playing = 1u;
      c.movie_frame_index = obs_frames;
      if ((c.label.empty() || c.label == "wmv_movie") && !obs_path.empty()) c.label = obs_path;
    }
  }
  Ui4PassiveBridge::Instance().recorder().RecordCustomDetailed(c);
}

void ObservePresentationRtt(PPCContext& ctx, uint8_t* base) {
  // TU4 CUI4PresentationRenderer::RenderViewToTexture (sub_82729468):
  // r3=this (+12..+16 vector<PresentationView>, 128B stride), r4=view_id,
  // r5=CResourcePtr<CTexture>* target, r6=CResourcePtr<CTexture>* mask.
  const uint32_t self_va = ctx.r3.u32;
  const uint32_t view_id = ctx.r4.u32;
  RecordedCustomDraw c{};
  c.opcode = SHIFT_UI4_CMD_CUSTOM_PRESENT;
  c.handle = view_id;
  c.label = "CUI4PresentationRenderer";
  if (SafeHostPtr(base, ctx.r5.u32, 4u) != nullptr) {
    c.rtt_stable_id = LoadBe32(base, ctx.r5.u32);
  }
  if (SafeHostPtr(base, ctx.r6.u32, 4u) != nullptr) {
    c.mask_tex_id = LoadBe32(base, ctx.r6.u32);
  }
  const uint32_t begin_va = LoadBe32(base, self_va + 12u);
  const uint32_t end_va = LoadBe32(base, self_va + 16u);
  if (end_va > begin_va && (end_va - begin_va) <= 128u * 16u) {
    for (uint32_t v = begin_va; v < end_va; v += 128u) {
      if (SafeHostPtr(base, v, 128u) == nullptr) break;
      if (LoadBe32(base, v + 92u) != view_id) continue;
      c.lighting_preset_id = LoadBe32(base, v + 8u);
      DecodeBigEndianMat44(SafeHostPtr(base, v + 16u, 64u), 64u, c.view_mat);
      c.fov = LoadBeF32(base, v + 80u);
      c.near_z = LoadBeF32(base, v + 84u);
      c.far_z = LoadBeF32(base, v + 88u);
      c.viewport[0] = static_cast<float>(LoadBe32(base, v + 96u));
      c.viewport[1] = static_cast<float>(LoadBe32(base, v + 100u));
      c.viewport[2] = static_cast<float>(LoadBe32(base, v + 104u));
      c.viewport[3] = static_cast<float>(LoadBe32(base, v + 108u));
      c.viewport[4] = LoadBeF32(base, v + 112u);
      c.viewport[5] = LoadBeF32(base, v + 116u);
      std::memcpy(c.rect, c.viewport, sizeof(c.rect));
      break;
    }
  }
  c.rotate_90 = static_cast<uint8_t>((ctx.r9.u32 >> 24) & 0xFFu);
  uint32_t tex_w = 0u, tex_h = 0u;
  uint32_t fetch[6]{};
  if (c.rtt_stable_id >= 0x10000u && SafeHostPtr(base, c.rtt_stable_id, 172u) != nullptr) {
    tex_w = LoadBe32(base, c.rtt_stable_id + 120u);
    tex_h = LoadBe32(base, c.rtt_stable_id + 124u);
    const uint32_t ctex_va = LoadBe32(base, c.rtt_stable_id + 168u);
    if (ctex_va >= 0x10000u && SafeHostPtr(base, ctex_va, 8u) != nullptr) {
      const uint32_t d3d_tex_va = LoadBe32(base, ctex_va + 4u);
      if (d3d_tex_va >= 0x10000u && SafeHostPtr(base, d3d_tex_va, 52u) != nullptr) {
        for (uint32_t i = 0; i < 6u; ++i) {
          fetch[i] = LoadBe32(base, d3d_tex_va + 28u + i * 4u);
        }
      }
    }
  }
  REXLOG_INFO(
      "[UI4_PRESENT_RTT] view={} rtt=0x{:08X} mask=0x{:08X} r7=0x{:016X} r8=0x{:016X} "
      "r9=0x{:016X} r10={} rot90={} vp=({:.0f},{:.0f},{:.0f},{:.0f}) fov={:.4f} z=({:.3f},{:.1f}) "
      "tex={}x{} fetch=[{:08X},{:08X},{:08X},{:08X},{:08X},{:08X}]",
      view_id, c.rtt_stable_id, c.mask_tex_id, ctx.r7.u64, ctx.r8.u64, ctx.r9.u64, ctx.r10.u32,
      static_cast<uint32_t>(c.rotate_90), c.viewport[0], c.viewport[1], c.viewport[2],
      c.viewport[3], c.fov, c.near_z, c.far_z, tex_w, tex_h, fetch[0], fetch[1], fetch[2],
      fetch[3], fetch[4], fetch[5]);
  Ui4PassiveBridge::Instance().recorder().RecordCustomDetailed(c);
}

void ObserveLiveryRender(PPCContext& ctx, uint8_t* base) {
  // TU4 CLiveryRenderManager::RenderLiveries (sub_82D5DEE0): +4..+8 vector of 8B {key, CLiveryRenderJob*}.
  const uint32_t self_va = ctx.r3.u32;
  const uint32_t begin_va = LoadBe32(base, self_va + 4u);
  const uint32_t end_va = LoadBe32(base, self_va + 8u);
  bool recorded_any = false;
  if (end_va > begin_va && (end_va - begin_va) <= 8u * 32u) {
    for (uint32_t p = begin_va; p < end_va; p += 8u) {
      const uint32_t job_va = LoadBe32(base, p + 4u);
      if (SafeHostPtr(base, job_va, 732u) == nullptr) continue;
      RecordedCustomDraw c{};
      c.opcode = SHIFT_UI4_CMD_OFFSCREEN_RTT;
      c.mode_or_track = SHIFT_UI4_TEX_RTT_LIVERY;
      c.handle = LoadBe32(base, job_va + 12u);
      c.rtt_stable_id = LoadBe32(base, job_va + 28u);
      uint8_t mask = 0u;
      for (uint32_t s = 0; s < 6u; ++s) {
        if (LoadU8(base, job_va + 723u + s) != 0u) mask |= static_cast<uint8_t>(1u << s);
      }
      c.dirty_side_mask = mask;
      c.label = "livery_render";
      Ui4PassiveBridge::Instance().recorder().RecordCustomDetailed(c);
      recorded_any = true;
    }
  }
  if (!recorded_any) {
    Ui4PassiveBridge::Instance().recorder().RecordOffscreenRtt(
        SHIFT_UI4_TEX_RTT_LIVERY, "livery_render", self_va);
  }
}

void ObserveThumbnailShotStart(PPCContext& ctx, uint8_t* base) {
  // Verified TU4 virtual CThumbnailShotTask::Start (sub_82536CB8 -> bl sub_82536BF8):
  // r3=task: +8=CThumbnailGenerator*, +92=mode (2->UIThumbnail 302 288x160, else UIThumBig 303
  // 608x288), +96=flag.
  const uint32_t task_va = ctx.r3.u32;
  const uint32_t gen_va = LoadBe32(base, task_va + 8u);
  const uint32_t mode = LoadBe32(base, task_va + 92u);
  const uint8_t flag = LoadU8(base, task_va + 96u);
  const bool is_small = (mode == 2u);
  const uint32_t track = is_small ? 302u : 303u;
  RecordedCustomDraw c{};
  c.opcode = SHIFT_UI4_CMD_OFFSCREEN_RTT;
  c.mode_or_track = track;
  c.handle = gen_va;
  c.label = is_small ? "UIThumbnail" : "UIThumBig";
  c.viewport[2] = is_small ? 288.0f : 608.0f;
  c.viewport[3] = is_small ? 160.0f : 288.0f;
  c.rect[2] = c.viewport[2];
  c.rect[3] = c.viewport[3];
  c.fov = is_small ? 16.383614f : 28.666201f;
  REXLOG_INFO("[UI4_THUMB_SHOT] mode={} track={} gen=0x{:08X} flag={}", mode, track, gen_va,
              static_cast<uint32_t>(flag));
  Ui4PassiveBridge::Instance().recorder().RecordCustomDetailed(c);
}

#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
bool TryExecuteNativeThumbnailRtt(PPCContext& ctx, uint8_t* base) {
  const uint32_t self_va = ctx.r3.u32;
  const uint32_t view_id = ctx.r4.u32;
  const uint32_t r5_va = ctx.r5.u32;
  const uint32_t r6_va = ctx.r6.u32;
  const uint32_t dst_w = static_cast<uint32_t>(ctx.r7.u64 >> 32);
  const uint32_t dst_h = static_cast<uint32_t>(ctx.r7.u64 & 0xFFFFFFFFu);
  const uint32_t dst_y = static_cast<uint32_t>(ctx.r8.u64 >> 32);
  const uint32_t dst_x = static_cast<uint32_t>(ctx.r8.u64 & 0xFFFFFFFFu);
  const bool rot90 = ((ctx.r9.u32 >> 24) & 0xFFu) != 0u;
  const uint8_t ready_flag = static_cast<uint8_t>(ctx.r10.u32 & 0xFFu);
  const uint32_t cb_fn = LoadBe32(base, ctx.r1.u32 + 84u);
  const uint32_t cb_ctx = LoadBe32(base, ctx.r1.u32 + 92u);

  const uint32_t gen_va = LoadBe32(base, ftb::kGuestThumbnailGeneratorPtrAddr);
  if (gen_va < 0x10000u || SafeHostPtr(base, gen_va, 124u) == nullptr) {
    REXLOG_ERROR("[UI4_THUMB_NATIVE] ERROR missing CThumbnailGenerator ptr");
    return false;
  }
  const uint32_t car_va = LoadBe32(base, gen_va + 112u);
  const uint32_t sc_mgr_va = LoadBe32(base, gen_va + ftb::kThumbGenSceneMgrOfs);
  if (car_va < 0x10000u || SafeHostPtr(base, car_va, 2612u) == nullptr) {
    REXLOG_ERROR("[UI4_THUMB_NATIVE] ERROR invalid CPresentationCar* gen+112=0x{:08X}", car_va);
    return false;
  }
  std::string track_name;
  if (sc_mgr_va >= 0x10000u) {
    (void)ReadGuestMsvcString(base, sc_mgr_va + ftb::kPresSceneTrackNameOfs, track_name, 64u);
  }
  uint32_t track_id = ftb::ResolveThumbnailStudioTrackId(track_name);
  if (track_id == 0u) track_id = (dst_w >= 400u) ? 303u : 302u;

  const uint32_t rtt_res_va = (SafeHostPtr(base, r5_va, 4u) != nullptr) ? LoadBe32(base, r5_va) : 0u;
  if (rtt_res_va < 0x10000u || SafeHostPtr(base, rtt_res_va, 172u) == nullptr) {
    REXLOG_ERROR("[UI4_THUMB_NATIVE] ERROR invalid rtt CTextureResource* 0x{:08X}", rtt_res_va);
    return false;
  }
  const uint32_t tex_w = LoadBe32(base, rtt_res_va + 120u);
  const uint32_t tex_h = LoadBe32(base, rtt_res_va + 124u);
  const uint32_t ctex_va = LoadBe32(base, rtt_res_va + 168u);
  const uint32_t d3d_tex_va =
      (ctex_va >= 0x10000u && SafeHostPtr(base, ctex_va, 40u) != nullptr) ? LoadBe32(base, ctex_va + 4u) : 0u;
  if (d3d_tex_va < 0x10000u || SafeHostPtr(base, d3d_tex_va, 52u) == nullptr) {
    REXLOG_ERROR("[UI4_THUMB_NATIVE] ERROR invalid D3DTexture* ctex=0x{:08X}", ctex_va);
    return false;
  }
  uint32_t fetch[6]{};
  for (uint32_t i = 0u; i < 6u; ++i) fetch[i] = LoadBe32(base, d3d_tex_va + 28u + i * 4u);
  GuestTiledRgba8Info tiled{};
  if (!ParseGuestTiledRgba8Fetch(fetch, tex_w, tex_h, tiled)) {
    REXLOG_ERROR("[UI4_THUMB_NATIVE] ERROR unsupported fetch tex={}x{} f=[{:08X},{:08X},{:08X},{:08X}]",
                 tex_w, tex_h, fetch[0], fetch[1], fetch[2], fetch[3]);
    return false;
  }

  ShiftCarThumbnailDesc desc{};
  desc.struct_size = sizeof(desc);
  desc.track_id = track_id;
  desc.width = dst_w;
  desc.height = dst_h;
  desc.car_id = static_cast<int32_t>(LoadBe32(base, car_va + ftb::kPresCarIdOfs));
  desc.stable_id = static_cast<uint64_t>(car_va);
  std::string car_media;
  if (ReadGuestMsvcString(base, car_va + ftb::kPresCarMediaNameOfs, car_media, 63u)) {
    const size_t n = std::min(car_media.size(), sizeof(desc.media_name) - 1u);
    std::memcpy(desc.media_name, car_media.data(), n);
    desc.media_name[n] = '\0';
  }
  const uint32_t liv_va = LoadBe32(base, car_va + ftb::kPresCarLiveryResOfs);
  const uint32_t ld_va = (liv_va >= 0x10000u && SafeHostPtr(base, liv_va, 152u) != nullptr)
                             ? LoadBe32(base, liv_va + 148u)
                             : 0u;
  const uint32_t br_va = (ld_va >= 0x10000u && SafeHostPtr(base, ld_va, 60u) != nullptr)
                             ? LoadBe32(base, ld_va + 56u)
                             : 0u;
  if (br_va >= 0x10000u && SafeHostPtr(base, br_va, 40u) != nullptr) {
    if (LoadU8(base, br_va + 8u) != 0u) {
      const uint32_t argb = LoadBe32(base, br_va + 12u);
      desc.has_paint_override = 1u;
      desc.paint_rgb[0] = float((argb >> 16u) & 0xFFu) / 255.0f;
      desc.paint_rgb[1] = float((argb >> 8u) & 0xFFu) / 255.0f;
      desc.paint_rgb[2] = float(argb & 0xFFu) / 255.0f;
    }
    if (LoadU8(base, br_va + 9u) != 0u) {
      const uint32_t sargb = LoadBe32(base, br_va + 16u);
      desc.has_stripe_override = 2u;
      desc.stripe_rgb[0] = float((sargb >> 16u) & 0xFFu) / 255.0f;
      desc.stripe_rgb[1] = float((sargb >> 8u) & 0xFFu) / 255.0f;
      desc.stripe_rgb[2] = float(sargb & 0xFFu) / 255.0f;
    }
    const uint32_t fin = LoadBe32(base, br_va + 36u);
    desc.paint_finish = (fin == 1u) ? 1u : ((fin == 3u) ? 2u : 0u);
  }
  const uint32_t vbeg = LoadBe32(base, self_va + 12u);
  const uint32_t vend = LoadBe32(base, self_va + 16u);
  if (vend > vbeg && (vend - vbeg) <= 128u * 16u) {
    for (uint32_t v = vbeg; v < vend; v += 128u) {
      if (SafeHostPtr(base, v, 128u) == nullptr) break;
      if (LoadBe32(base, v + 92u) != view_id) continue;
      desc.has_view_mat = DecodeBigEndianMat44(SafeHostPtr(base, v + 16u, 64u), 64u, desc.view_mat_guest) ? 1u : 0u;
      desc.fov_deg = LoadBeF32(base, v + 80u);
      desc.near_z = LoadBeF32(base, v + 84u);
      desc.far_z = LoadBeF32(base, v + 88u);
      break;
    }
  }

  std::vector<uint8_t> rgba;
  std::string err;
  if (!ftb::RenderNativeCarThumbnailRgba(desc, rgba, &err)) {
    REXLOG_ERROR("[UI4_THUMB_NATIVE] ERROR render failed view={} track={} car={}: {}", view_id,
                 track_id, desc.media_name, err);
    return false;
  }
  auto* ks = rex::system::kernel_state();
  auto* mem = ks ? ks->memory() : nullptr;
  uint8_t* phys_dst = mem ? mem->TranslatePhysical<uint8_t*>(tiled.phys_addr) : nullptr;
  if (!phys_dst || !PackRgba8IntoGuestTiledTexture(tiled, phys_dst, tiled.layout_bytes, rgba.data(),
                                                   dst_w, dst_h, dst_x, dst_y, rot90,
                                                   (dst_x == 0u && dst_y == 0u))) {
    REXLOG_ERROR("[UI4_THUMB_NATIVE] ERROR tiled writeback failed view={} phys=0x{:08X} {}x{}",
                 view_id, tiled.phys_addr, tex_w, tex_h);
    return false;
  }
  mem->TriggerPhysicalMemoryCallbacks(rex::thread::global_critical_region::AcquireDirect(),
                                      0xA0000000u + tiled.phys_addr, tiled.layout_bytes, true,
                                      false);
  if (uint8_t* ready_ptr = const_cast<uint8_t*>(SafeHostPtr(base, ctex_va + 38u, 1u))) {
    *ready_ptr = ready_flag;
  }
  REXLOG_INFO(
      "[UI4_THUMB_NATIVE] view={} track={} car={} id={} {}x{} -> ({},{}) rot90={} phys=0x{:08X} "
      "pitch={} bytes={}",
      view_id, track_id, desc.media_name, desc.car_id, dst_w, dst_h, dst_x, dst_y,
      rot90 ? 1u : 0u, tiled.phys_addr, tiled.pitch, tiled.layout_bytes);

  const uint32_t cb_obj = LoadBe32(base, self_va + 4u);
  if (cb_obj >= 0x10000u && SafeHostPtr(base, cb_obj, 4u) != nullptr) {
    const uint32_t vt = LoadBe32(base, cb_obj);
    const uint32_t fn = (vt >= 0x10000u && SafeHostPtr(base, vt, 216u) != nullptr)
                            ? LoadBe32(base, vt + 212u)
                            : 0u;
    if (fn >= 0x82000000u && ks && ks->function_dispatcher()) {
      if (::PPCFunc* guest_fn = ks->function_dispatcher()->GetFunction(fn)) {
        const PPCContext saved = ctx;
        ctx.r3.u64 = cb_obj;
        ctx.r4.u64 = 0u;
        ctx.r5.u64 = cb_fn;
        ctx.r6.u64 = cb_ctx;
        guest_fn(ctx, base);
        ctx = saved;
      }
    }
  }
  return true;
}
#endif

// Verified TU4 CSimpleModelRenderer::Draw (sub_82D0D140, vt 0x82001B54 [12]) virtual helper.
uint32_t CallGuestU32Ret0(PPCContext& ctx, uint8_t* base, uint32_t obj_va, uint32_t vt_byte_ofs) {
  if (SafeHostPtr(base, obj_va, 4u) == nullptr) return 0u;
  const uint32_t vt = LoadBe32(base, obj_va);
  if (SafeHostPtr(base, vt, vt_byte_ofs + 4u) == nullptr) return 0u;
  const uint32_t fn = LoadBe32(base, vt + vt_byte_ofs);
  if (fn < 0x82000000u) return 0u;
  auto* ks = rex::system::kernel_state();
  auto* disp = ks ? ks->function_dispatcher() : nullptr;
  if (disp == nullptr) return 0u;
  ::PPCFunc* guest_fn = disp->GetFunction(fn);
  if (guest_fn == nullptr) return 0u;
  const PPCContext saved = ctx;
  ctx.r3.u64 = obj_va;
  guest_fn(ctx, base);
  const uint32_t ret = ctx.r3.u32;
  ctx = saved;
  return ret;
}

uint32_t CallGuestU32Ret1(PPCContext& ctx, uint8_t* base, uint32_t obj_va, uint32_t vt_byte_ofs,
                          uint32_t arg0) {
  if (SafeHostPtr(base, obj_va, 4u) == nullptr) return 0u;
  const uint32_t vt = LoadBe32(base, obj_va);
  if (SafeHostPtr(base, vt, vt_byte_ofs + 4u) == nullptr) return 0u;
  const uint32_t fn = LoadBe32(base, vt + vt_byte_ofs);
  if (fn < 0x82000000u) return 0u;
  auto* ks = rex::system::kernel_state();
  auto* disp = ks ? ks->function_dispatcher() : nullptr;
  if (disp == nullptr) return 0u;
  ::PPCFunc* guest_fn = disp->GetFunction(fn);
  if (guest_fn == nullptr) return 0u;
  const PPCContext saved = ctx;
  ctx.r3.u64 = obj_va;
  ctx.r4.u64 = arg0;
  guest_fn(ctx, base);
  const uint32_t ret = ctx.r3.u32;
  ctx = saved;
  return ret;
}

void ObserveSimpleModelDraw(PPCContext& ctx, uint8_t* base) {
  const uint32_t self_va = ctx.r3.u32;
  const bool fit_to_bounds = (ctx.r4.u32 & 0xFFu) != 0u;
  if (SafeHostPtr(base, self_va, 368u) == nullptr) return;
  const uint32_t model_va = LoadBe32(base, self_va + 72u);
  if (SafeHostPtr(base, model_va, 288u) == nullptr) return;
  // Exact TU4 ready check in sub_82D0D140.
  if (LoadU8(base, model_va + 40u) != 4u || LoadU8(base, model_va + 41u) != 4u) return;

  SimpleModelTransformParams tp{};
  if (!DecodeBigEndianMat44(SafeHostPtr(base, self_va + 128u, 64u), 64u, tp.world) ||
      !DecodeBigEndianMat44(SafeHostPtr(base, self_va + 192u, 64u), 64u, tp.view) ||
      !DecodeBigEndianMat44(SafeHostPtr(base, self_va + 256u, 64u), 64u, tp.proj)) {
    return;
  }
  for (uint32_t i = 0u; i < 3u; ++i) {
    tp.fit_scale[i] = LoadBeF32(base, self_va + 112u + i * 4u);
    tp.aabb_min[i] = LoadBeF32(base, model_va + 256u + i * 4u);
    tp.aabb_max[i] = LoadBeF32(base, model_va + 272u + i * 4u);
  }
  tp.fit_to_bounds = fit_to_bounds;
  tp.vp_w = 1280.0f;
  tp.vp_h = 720.0f;

  float wvp[16]{};
  ComputeSimpleModelWvp(tp, wvp);

  float diffuse_color[4]{1.0f, 1.0f, 1.0f, 1.0f};
  UnpackGuestArgbBeToRgba(LoadBe32(base, self_va + 76u), diffuse_color);
  const float diffuse_weight = LoadBeF32(base, self_va + 80u);
  const float global_alpha = LoadBeF32(base, self_va + 84u);
  float ambient_color[4]{0.0f, 0.0f, 0.0f, 0.0f};
  if (LoadU8(base, self_va + 352u) != 0u) {
    UnpackGuestArgbBeToRgba(LoadBe32(base, self_va + 356u), ambient_color);
  }

  const uint32_t mesh_list_va = model_va + 112u;
  const uint32_t mesh_count = CallGuestU32Ret0(ctx, base, mesh_list_va, 8u);
  if (mesh_count == 0u || mesh_count > 256u) return;

  uint32_t logged_subsets = 0u;
  uint32_t logged_stride = 0u;
  uint32_t logged_prim = 0u;
  uint32_t logged_verts = 0u;

  static uint32_t s_skip_logs = 0u;
  static bool s_logged_first = false;
  auto log_skip = [&](const char* reason, uint32_t mi, uint32_t si, uint32_t stride,
                      uint32_t prim, uint32_t idx_cnt, uint32_t max_idx, uint32_t vb_buf) {
    if (s_skip_logs < 16u) {
      ++s_skip_logs;
      REXLOG_WARN(
          "[UI4_SIMPLE_MODEL_SKIP] reason={} mi={} si={} stride={} prim={} idx_cnt={} "
          "max_idx={} vb_buf={}",
          reason, mi, si, stride, prim, idx_cnt, max_idx, vb_buf);
    }
  };

  for (uint32_t mi = 0u; mi < mesh_count; ++mi) {
    const uint32_t mesh_va = CallGuestU32Ret1(ctx, base, mesh_list_va, 16u, mi);
    if (SafeHostPtr(base, mesh_va, 120u) == nullptr) continue;
    if (LoadU8(base, mesh_va + 112u) == 0u) continue;
    const uint32_t d3d_vb_va = LoadBe32(base, mesh_va + 32u);
    const uint32_t vb_stride = LoadU8(base, mesh_va + 39u);
    if (SafeHostPtr(base, d3d_vb_va, 32u) == nullptr || vb_stride < 12u) {
      log_skip("bad_vb", mi, 0u, vb_stride, 0u, 0u, 0u, 0u);
      continue;
    }
    const uint32_t vb_phys = LoadBe32(base, d3d_vb_va + 24u) & 0xFFFFFFFCu;
    const uint32_t vb_buf_bytes = (LoadBe32(base, d3d_vb_va + 28u) & 0x00FFFFFFu) * 4u;

    const uint32_t subset_count = CallGuestU32Ret0(ctx, base, mesh_va, 12u);
    if (subset_count == 0u || subset_count > 256u) {
      log_skip("bad_subset_count", mi, subset_count, vb_stride, 0u, 0u, 0u, vb_buf_bytes);
      continue;
    }
    for (uint32_t si = 0u; si < subset_count; ++si) {
      const uint32_t subset_va = CallGuestU32Ret1(ctx, base, mesh_va, 20u, si);
      if (SafeHostPtr(base, subset_va, 136u) == nullptr) continue;
      const uint32_t d3d_ib_va = LoadBe32(base, subset_va + 96u);
      const uint32_t prim_type = LoadBe32(base, subset_va + 36u);
      const uint32_t index_count = LoadBe32(base, subset_va + 100u);
      if (d3d_ib_va == 0u || index_count < 3u) {
        log_skip("empty_ib", mi, si, vb_stride, prim_type, index_count, 0u, vb_buf_bytes);
        continue;
      }

      std::vector<uint8_t> ib_le;
      bool idx32 = false;
      uint32_t max_idx = 0u;
      if (!DecodeGuestIbIndicesBeToLe(base, d3d_ib_va, index_count, ib_le, idx32, max_idx,
                                      /*ignore_prim_reset=*/true, /*max_indices=*/524288u)) {
        log_skip("ib_decode", mi, si, vb_stride, prim_type, index_count, max_idx, vb_buf_bytes);
        continue;
      }
      const size_t need_vb_bytes = static_cast<size_t>(max_idx + 1u) * vb_stride;
      if (vb_buf_bytes != 0u && need_vb_bytes > vb_buf_bytes) {
        log_skip("vb_bounds", mi, si, vb_stride, prim_type, index_count, max_idx, vb_buf_bytes);
        continue;
      }
      if (need_vb_bytes > 0xFFFFFFFFu) {
        log_skip("vb_overflow", mi, si, vb_stride, prim_type, index_count, max_idx, vb_buf_bytes);
        continue;
      }
      const uint8_t* vb_src = SafePhysPtr(vb_phys, static_cast<uint32_t>(need_vb_bytes));
      if (vb_src == nullptr) {
        log_skip("vb_phys_null", mi, si, vb_stride, prim_type, index_count, max_idx, vb_buf_bytes);
        continue;
      }

      std::vector<uint8_t> out_vb;
      uint32_t out_vtx_count = 0u;
      if (!ExpandSimpleModelIndexedToOverlay32(vb_src, need_vb_bytes, vb_stride, ib_le.data(),
                                               index_count, idx32, prim_type, out_vb,
                                               out_vtx_count)) {
        log_skip("expand_fail", mi, si, vb_stride, prim_type, index_count, max_idx, vb_buf_bytes);
        continue;
      }

      RecordedOverlayDraw draw{};
      draw.prim_type = "quad";  // Wire 1u = TRIANGLELIST.
      std::memcpy(draw.transform, wvp, sizeof(wvp));
      draw.uv_scale[0] = 1.0f;
      draw.uv_scale[1] = 1.0f;
      draw.uv_offset[0] = 0.0f;
      draw.uv_offset[1] = 0.0f;
      std::memcpy(draw.diffuse_color, diffuse_color, sizeof(diffuse_color));
      std::memcpy(draw.ambient_color, ambient_color, sizeof(ambient_color));
      draw.diffuse_weight = diffuse_weight;
      draw.override_alpha = 1.0f;
      draw.override_alpha_weight = 0.0f;
      draw.global_alpha = global_alpha;

      const uint32_t tex_res_va = LoadBe32(base, subset_va + 128u);
      if (tex_res_va != 0u) {
        DecodedGuestTextureResource dec{};
        RegisterGuestTextureIfNeeded(base, tex_res_va, dec);
        if (Ui4PassiveBridge::Instance().textures().Resolve(tex_res_va, draw.tex)) {
          draw.texture_weight = 1.0f;
        }
      } else {
        draw.texture_weight = 0.0f;
      }

      draw.rs.alpha_blend_enable = 1u;
      draw.rs.src_blend = 6u;   // X360 D3DBLEND_SRCALPHA
      draw.rs.dst_blend = 7u;   // X360 D3DBLEND_INVSRCALPHA
      draw.rs.blend_op = 1u;    // D3DBLENDOP_ADD
      draw.rs.cull_mode = 1u;   // D3DCULL_NONE
      draw.rs.z_enable = 0u;
      draw.rs.z_write_enable = 0u;
      draw.rs.viewport[0] = 0.0f;
      draw.rs.viewport[1] = 0.0f;
      draw.rs.viewport[2] = 1280.0f;
      draw.rs.viewport[3] = 720.0f;
      draw.rs.viewport[4] = 0.0f;
      draw.rs.viewport[5] = 1.0f;
      draw.vertex_count = out_vtx_count;
      draw.vertex_bytes = std::move(out_vb);

      Ui4PassiveBridge::Instance().recorder().OverlayDraw(draw);
      ++logged_subsets;
      if (logged_stride == 0u) {
        logged_stride = vb_stride;
        logged_prim = prim_type;
      }
      logged_verts += out_vtx_count;
    }
  }

  if (logged_subsets > 0u && !s_logged_first) {
    s_logged_first = true;
    const float fit_s =
        ComputeSimpleModelFitScale(tp.aabb_min, tp.aabb_max, tp.fit_scale, tp.fit_to_bounds);
    REXLOG_INFO(
        "[UI4_SIMPLE_MODEL] meshes={} subsets={} stride={} prim_type={} vtx_count={} "
        "diffuse_w={:.3f} alpha={:.3f} fit_scale={:.5f} fit_to_bounds={} is_elided={}",
        mesh_count, logged_subsets, logged_stride, logged_prim, logged_verts, diffuse_weight,
        global_alpha, fit_s, fit_to_bounds ? 1u : 0u,
        Ui4PassiveBridge::Instance().IsNativeElideEnabled() ? 1u : 0u);
  }
}

std::string FormatLiveryTexSlot(const char* slot_name, uint32_t res_va, uint8_t* base) {
  if (res_va < 0x10000u || SafeHostPtr(base, res_va, 172u) == nullptr) {
    char buf[64]{};
    std::snprintf(buf, sizeof(buf), "%s=0x%08X", slot_name, res_va);
    return buf;
  }
  const uint32_t w = LoadBe32(base, res_va + 120u);
  const uint32_t h = LoadBe32(base, res_va + 124u);
  const uint32_t ctex_va = LoadBe32(base, res_va + 168u);
  uint32_t mip_cnt = 0u;
  uint32_t ready = 0u;
  uint32_t d3d_va = 0u;
  uint32_t fmt = 0u;
  uint32_t tiled = 0u;
  uint32_t pitch = 0u;
  uint32_t phys = 0u;
  uint32_t fw = 0u;
  uint32_t fh = 0u;
  uint32_t f0 = 0u;
  uint32_t f1 = 0u;
  uint32_t f2 = 0u;
  if (ctex_va >= 0x10000u && SafeHostPtr(base, ctex_va, 40u) != nullptr) {
    mip_cnt = LoadBe32(base, ctex_va + 28u);
    ready = LoadU8(base, ctex_va + 38u);
    d3d_va = LoadBe32(base, ctex_va + 4u);
    if (d3d_va >= 0x10000u && SafeHostPtr(base, d3d_va, 52u) != nullptr) {
      f0 = LoadBe32(base, d3d_va + 28u);
      f1 = LoadBe32(base, d3d_va + 32u);
      f2 = LoadBe32(base, d3d_va + 36u);
      phys = f1 & 0x1FFFF000u;
      fmt = f1 & 0x3Fu;
      fw = (f2 & 0x1FFFu) + 1u;
      fh = ((f2 >> 13u) & 0x1FFFu) + 1u;
      tiled = (f0 >> 31u) & 1u;
      pitch = ((f0 >> 22u) & 0x1FFu) << 5u;
    }
  }
  char buf[288]{};
  std::snprintf(buf, sizeof(buf),
                "%s=(res=0x%08X %ux%u fdim=%ux%u ctex=0x%08X mips=%u rdy=%u d3d=0x%08X "
                "fmt=0x%02X tiled=%u pitch=%u phys=0x%08X f0=%08X f1=%08X f2=%08X)",
                slot_name, res_va, w, h, fw, fh, ctex_va, mip_cnt, ready, d3d_va, fmt, tiled,
                pitch, phys, f0, f1, f2);
  return buf;
}

bool LogLiveryJobDetails(const char* entry, uint32_t job_va, uint8_t* base) {
  static uint32_t s_job_logs = 0u;
  static uint64_t s_last_sig = 0u;
  static bool s_logged_masks = false;
  if (job_va < 0x10000u || SafeHostPtr(base, job_va, 732u) == nullptr) return false;

  const uint32_t livery_va = LoadBe32(base, job_va + 12u);
  const uint32_t node_va = LoadBe32(base, job_va + 16u);
  const uint32_t f23 = LoadU8(base, job_va + 23u);
  const uint32_t f604 = LoadU8(base, job_va + 604u);
  const uint32_t f716 = LoadU8(base, job_va + 716u);
  const uint32_t f729 = LoadU8(base, job_va + 729u);
  uint32_t dirty_sides = 0u;
  uint32_t side_ptrs = 0u;
  for (uint32_t s = 0u; s < 6u; ++s) {
    if (LoadU8(base, job_va + 723u + s) != 0u) dirty_sides |= (1u << s);
    if (LoadBe32(base, job_va + 188u + s * 4u) != 0u) side_ptrs |= (1u << s);
  }
  uint32_t livery_f94 = 0u;
  if (livery_va >= 0x10000u && SafeHostPtr(base, livery_va, 96u) != nullptr) {
    livery_f94 = LoadU8(base, livery_va + 94u);
  }
  const bool is_dirty = (dirty_sides != 0u || f716 != 0u || f729 != 0u || livery_f94 != 0u);
  const uint32_t dst0_va = LoadBe32(base, job_va + 88u);
  uint32_t dst0_rdy = 0u;
  if (dst0_va >= 0x10000u && SafeHostPtr(base, dst0_va, 172u) != nullptr) {
    const uint32_t ctex = LoadBe32(base, dst0_va + 168u);
    if (ctex >= 0x10000u && SafeHostPtr(base, ctex, 40u) != nullptr) {
      dst0_rdy = LoadU8(base, ctex + 38u);
    }
  }
  uint64_t sig = uint64_t(job_va) * 0x9E3779B97F4A7C15ull;
  sig ^= (uint64_t(f23) << 0) | (uint64_t(f716) << 8) | (uint64_t(f729) << 16) |
         (uint64_t(dirty_sides) << 24) | (uint64_t(livery_f94) << 32) |
         (uint64_t(dst0_rdy) << 40) ^ uint64_t(dst0_va);
  if (!is_dirty && sig == s_last_sig) return false;
  s_last_sig = sig;
  if (s_job_logs >= 64u) return is_dirty;
  ++s_job_logs;

  const std::string rt28 = FormatLiveryTexSlot("rt28", LoadBe32(base, job_va + 28u), base);
  const std::string base0 = FormatLiveryTexSlot("base0", LoadBe32(base, job_va + 36u), base);
  const std::string base1 = FormatLiveryTexSlot("base1", LoadBe32(base, job_va + 40u), base);
  const std::string base2 = FormatLiveryTexSlot("base2", LoadBe32(base, job_va + 44u), base);
  const std::string base3 = FormatLiveryTexSlot("base3", LoadBe32(base, job_va + 48u), base);
  const std::string dst0 = FormatLiveryTexSlot("dst0", dst0_va, base);
  const std::string dst1 = FormatLiveryTexSlot("dst1", LoadBe32(base, job_va + 92u), base);
  const std::string dst2 = FormatLiveryTexSlot("dst2", LoadBe32(base, job_va + 96u), base);
  const std::string dst3 = FormatLiveryTexSlot("dst3", LoadBe32(base, job_va + 100u), base);
  uint32_t masks[6]{};
  for (uint32_t s = 0u; s < 6u; ++s) masks[s] = LoadBe32(base, job_va + 188u + s * 4u);

  REXLOG_INFO(
      "[UI4_LIVERY_JOB] entry={} dirty={} job=0x{:08X} livery=0x{:08X} node=0x{:08X} "
      "f23={} f716={} f729={} f604={} dirty_sides=0x{:02X} livery_f94={} side_ptrs=0x{:02X} "
      "masks=[{:08X},{:08X},{:08X},{:08X},{:08X},{:08X}] "
      "{} {} {} {} {} {} {} {} {}",
      entry, is_dirty ? 1u : 0u, job_va, livery_va, node_va, f23, f716, f729, f604, dirty_sides,
      livery_f94, side_ptrs, masks[0], masks[1], masks[2], masks[3], masks[4], masks[5], rt28,
      base0, base1, base2, base3, dst0, dst1, dst2, dst3);
  if (is_dirty && !s_logged_masks) {
    s_logged_masks = true;
    for (uint32_t s = 0u; s < 6u; ++s) {
      if (masks[s] != 0u) {
        char mname[16]{};
        std::snprintf(mname, sizeof(mname), "mask%u", s);
        REXLOG_INFO("[UI4_LIVERY_MASK] {}", FormatLiveryTexSlot(mname, masks[s], base));
      }
    }
  }
  return is_dirty;
}

void LogLiveryCall(const char* entry, uint32_t r3, uint32_t r4, uint32_t r5) {
  static uint32_t s_call_logs = 0u;
  if (s_call_logs >= 32u) return;
  ++s_call_logs;
  REXLOG_INFO("[UI4_LIVERY_CALL] entry={} r3=0x{:08X} r4=0x{:08X} r5=0x{:08X}", entry, r3, r4, r5);
}

bool ObserveLiveryJobVector(const char* entry, uint32_t vec_va, uint8_t* base,
                            uint32_t filter_key = 0u) {
  const uint32_t begin_va = LoadBe32(base, vec_va + 0u);
  const uint32_t end_va = LoadBe32(base, vec_va + 4u);
  if (end_va <= begin_va || (end_va - begin_va) > 8u * 64u) return false;
  bool any_dirty = false;
  bool matched = false;
  if (filter_key != 0u) {
    for (uint32_t p = begin_va; p + 8u <= end_va; p += 8u) {
      if (LoadBe32(base, p + 0u) != filter_key) continue;
      const uint32_t job_va = LoadBe32(base, p + 4u);
      if (SafeHostPtr(base, job_va, 732u) == nullptr) continue;
      matched = true;
      if (LogLiveryJobDetails(entry, job_va, base)) any_dirty = true;
    }
  }
  if (!matched) {
    for (uint32_t p = begin_va; p + 8u <= end_va; p += 8u) {
      const uint32_t job_va = LoadBe32(base, p + 4u);
      if (SafeHostPtr(base, job_va, 732u) == nullptr) continue;
      if (LogLiveryJobDetails(entry, job_va, base)) any_dirty = true;
    }
  }
  return any_dirty;
}

// ============================================================================
// Native Zero-Xenos IDeferredLiveryRenderManager execution (Slice U2B-3B P2B)
// ============================================================================

struct NativeLiveryCaptureState {
  uint32_t job_va = 0u;
  float view_proj[16]{};  // Row-vector side_view * side_ortho (job+640)
  std::vector<LiveryLeafDraw> leaves;
  std::deque<std::vector<uint8_t>> src2_storage;
  uint32_t visited_leaves = 0u;
  uint32_t skipped_leaves = 0u;
};

uint32_t XenosTile2DOffset(uint32_t x, uint32_t y, uint32_t pitch_blocks,
                           uint32_t log2_bpb) noexcept {
  const uint32_t macro = ((x >> 5) + (y >> 5) * ((pitch_blocks + 31u) >> 5)) << (log2_bpb + 7u);
  const uint32_t micro = (((x & 7u) + ((y & 6u) << 2)) << log2_bpb);
  const uint32_t offset =
      macro + ((micro & ~15u) << 1) + (micro & 15u) + ((y & 8u) << (3u + log2_bpb));
  return (((offset & ~511u) << 3) + ((offset & 448u) << 2) + (offset & 63u) + ((y & 16u) << 7) +
          (((((y & 8u) >> 2) + (x >> 3)) & 3u) << 6) + ((y & 1u) << 4u)) >>
         log2_bpb;
}

bool TryDecodeGuestTexToRgba8(uint32_t tex_res_va, uint8_t* base, std::vector<uint8_t>& out_rgba,
                              uint32_t& out_w, uint32_t& out_h) {
  out_rgba.clear();
  out_w = out_h = 0u;
  if (tex_res_va < 0x10000u || SafeHostPtr(base, tex_res_va, 172u) == nullptr) return false;
  const uint32_t ctex = LoadBe32(base, tex_res_va + 168u);
  if (ctex < 0x10000u || SafeHostPtr(base, ctex, 40u) == nullptr) return false;
  const uint32_t d3d = LoadBe32(base, ctex + 4u);
  if (d3d < 0x10000u || SafeHostPtr(base, d3d, 52u) == nullptr) return false;
  const uint32_t f0 = LoadBe32(base, d3d + 28u);
  const uint32_t f1 = LoadBe32(base, d3d + 32u);
  const uint32_t f2 = LoadBe32(base, d3d + 36u);
  const uint32_t fmt = f1 & 0x3Fu;
  const uint32_t endian = (f1 >> 6u) & 3u;
  const uint32_t tiled = (f0 >> 31u) & 1u;
  const uint32_t pitch_px = ((f0 >> 22u) & 0x1FFu) * 32u;
  const uint32_t phys = f1 & 0x1FFFF000u;
  const uint32_t w = (f2 & 0x1FFFu) + 1u;
  const uint32_t h = ((f2 >> 13u) & 0x1FFFu) + 1u;
  if (phys == 0u || w == 0u || h == 0u || w > 2048u || h > 2048u) return false;
  auto* ks = rex::system::kernel_state();
  auto* mem = ks ? ks->memory() : nullptr;
  const uint8_t* src = mem ? mem->TranslatePhysical<const uint8_t*>(phys) : nullptr;
  if (!src) return false;

  if (fmt == 0x12u || fmt == 0x33u || fmt == 0x14u || fmt == 0x35u) {
    std::vector<float> lin;
    if (!DecodeGuestTiledDxtToLinearFloat(src, w, h, pitch_px ? pitch_px : w, fmt, endian, lin)) {
      return false;
    }
    ConvertLinearRgbaToBytes(lin.data(), w, h, true, out_rgba);
    out_w = w;
    out_h = h;
    return true;
  }
  if (fmt == 0x06u || fmt == 0x32u) {
    const uint32_t pitch = std::max(pitch_px, (w + 31u) & ~31u);
    out_rgba.resize(size_t(w) * size_t(h) * 4u);
    for (uint32_t y = 0u; y < h; ++y) {
      for (uint32_t x = 0u; x < w; ++x) {
        const uint32_t tidx = tiled ? XenosTile2DOffset(x, y, pitch, 2u) : (y * pitch + x);
        const uint8_t* p = src + size_t(tidx) * 4u;
        uint8_t* dst = out_rgba.data() + (size_t(y) * w + x) * 4u;
        if (endian == 2u) {
          dst[0] = p[1];
          dst[1] = p[2];
          dst[2] = p[3];
          dst[3] = p[0];
        } else {
          dst[0] = p[2];
          dst[1] = p[1];
          dst[2] = p[0];
          dst[3] = p[3];
        }
      }
    }
    out_w = w;
    out_h = h;
    return true;
  }
  return false;
}

struct CachedLiveryBase {
  uint32_t phys = 0u;
  uint32_t width = 0u;
  uint32_t height = 0u;
  std::vector<float> linear_rgba;
};

thread_local NativeLiveryCaptureState* g_native_livery_capture = nullptr;
std::mutex g_native_livery_mutex;
CachedLiveryBase g_cached_livery_base;

void MulMat44RowMajor(const float a[16], const float b[16], float out[16]) noexcept {
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) {
      out[r * 4 + c] = a[r * 4 + 0] * b[0 * 4 + c] + a[r * 4 + 1] * b[1 * 4 + c] +
                       a[r * 4 + 2] * b[2 * 4 + c] + a[r * 4 + 3] * b[3 * 4 + c];
    }
  }
}

void IdentityMat44(float out[16]) noexcept {
  std::memset(out, 0, sizeof(float) * 16u);
  out[0] = out[5] = out[10] = out[15] = 1.0f;
}

extern "C" REX_FUNC(__imp__sub_824CEAB0);
extern "C" REX_FUNC(__imp__sub_824989F8);
extern "C" REX_FUNC(__imp__sub_82526770);
extern "C" REX_FUNC(__imp__sub_82D0CAD0);
extern "C" REX_FUNC(__imp__sub_82D46810);
extern "C" REX_FUNC(__imp__sub_82D46CB8);
extern "C" REX_FUNC(__imp__sub_82D46D20);
extern "C" REX_FUNC(__imp__sub_82D47DA8);
extern "C" REX_FUNC(__imp__sub_82D49030);
extern "C" REX_FUNC(__imp__sub_82D490E0);
extern "C" REX_FUNC(__imp__sub_82D49158);
extern "C" REX_FUNC(__imp__sub_82D49870);
extern "C" REX_FUNC(__imp__sub_82D4B780);
extern "C" REX_FUNC(__imp__sub_82D4D8B0);
extern "C" REX_FUNC(__imp__sub_82D4EE30);
extern "C" REX_FUNC(__imp__sub_82D523E8);
extern "C" REX_FUNC(__imp__sub_82D55AC8);
extern "C" REX_FUNC(__imp__sub_82D5C288);
extern "C" REX_FUNC(__imp__sub_82E55D58);
extern "C" REX_FUNC(__imp__sub_82EB2C98);
extern "C" REX_FUNC(__imp__RtlLeaveCriticalSection);

constexpr uint32_t kLiveryMgrLockGlobalVa = 0x8357C0B4u;

bool CallGuestFn1(PPCContext& ctx, uint8_t* base, uint32_t fn_va, uint32_t r3) {
  auto* ks = rex::system::kernel_state();
  auto* disp = ks ? ks->function_dispatcher() : nullptr;
  if (!disp) return false;
  if (::PPCFunc* fn = disp->GetFunction(fn_va)) {
    const PPCContext saved = ctx;
    ctx.r3.u64 = r3;
    fn(ctx, base);
    ctx = saved;
    return true;
  }
  return false;
}

uint32_t CallGuestVtU32Arg0(PPCContext& ctx, uint8_t* base, uint32_t obj_va, uint32_t vt_ofs) {
  if (SafeHostPtr(base, obj_va, 4u) == nullptr) return 0u;
  const uint32_t vt = LoadBe32(base, obj_va);
  if (SafeHostPtr(base, vt, vt_ofs + 4u) == nullptr) return 0u;
  const uint32_t fn = LoadBe32(base, vt + vt_ofs);
  if (fn < 0x82000000u) return 0u;
  auto* ks = rex::system::kernel_state();
  auto* disp = ks ? ks->function_dispatcher() : nullptr;
  if (!disp) return 0u;
  ::PPCFunc* guest_fn = disp->GetFunction(fn);
  if (!guest_fn) return 0u;
  const PPCContext saved = ctx;
  ctx.r3.u64 = obj_va;
  guest_fn(ctx, base);
  const uint32_t ret = ctx.r3.u32;
  ctx = saved;
  return ret;
}

bool HandleNativeLiveryVisitLeaf(PPCContext& ctx, uint8_t* base) {
  NativeLiveryCaptureState* cap = g_native_livery_capture;
  if (!cap) return false;
  const uint32_t job_va = ctx.r3.u32 - 4u;
  const uint32_t node_res_ptr = ctx.r4.u32;
  if (SafeHostPtr(base, node_res_ptr, 4u) == nullptr) return true;
  const uint32_t node_va = LoadBe32(base, node_res_ptr);
  if (node_va < 0x10000u || SafeHostPtr(base, node_va, 120u) == nullptr) return true;
  if (LoadU8(base, node_va + 116u) == 0u) return true;
  if (LoadU8(base, job_va + 704u) != 0u && (CallGuestVtU32Arg0(ctx, base, node_va, 108u) & 0xFFu) == 0u) {
    return true;
  }

  ++cap->visited_leaves;
  const PPCContext saved = ctx;
  const uint32_t scratch_ea = (ctx.r1.u32 - 256u) & ~0xFu;
  ctx.r1.u32 = scratch_ea - 64u;
  auto* scratch_ptr = const_cast<uint8_t*>(SafeHostPtr(base, scratch_ea, 192u));
  if (!scratch_ptr) {
    ctx = saved;
    ++cap->skipped_leaves;
    return true;
  }
  std::memset(scratch_ptr, 0, 192u);

  // Get node local transform via node->vt[132](out_mat44).
  float local_mat[16]{};
  IdentityMat44(local_mat);
  if (const uint32_t vt = LoadBe32(base, node_va); SafeHostPtr(base, vt, 136u) != nullptr) {
    const uint32_t mat_fn = LoadBe32(base, vt + 132u);
    auto* ks = rex::system::kernel_state();
    auto* disp = ks ? ks->function_dispatcher() : nullptr;
    if (disp && mat_fn >= 0x82000000u) {
      if (::PPCFunc* fn = disp->GetFunction(mat_fn)) {
        ctx.r3.u64 = scratch_ea;
        ctx.r4.u64 = node_va;
        fn(ctx, base);
        DecodeBigEndianMat44(scratch_ptr, 64u, local_mat);
      }
    }
  }

  // Multiply local * stack_top(job+612) * side_view_proj(job+640).
  float stack_mat[16]{};
  IdentityMat44(stack_mat);
  if (LoadBe32(base, job_va + 628u) != 0u) {
    ctx.r3.u64 = job_va + 612u;
    __imp__sub_82526770(ctx, base);
    if (const uint8_t* sp = SafeHostPtr(base, ctx.r3.u32, 64u)) {
      DecodeBigEndianMat44(sp, 64u, stack_mat);
    }
  }
  float mv[16]{};
  float mvp[16]{};
  MulMat44RowMajor(local_mat, stack_mat, mv);
  MulMat44RowMajor(mv, cap->view_proj, mvp);

  // Get node ARGB color via node->vt[76]().
  const uint32_t argb = CallGuestVtU32Arg0(ctx, base, node_va, 76u);
  const float color_lin[4] = {
      LiverySrgbToLinear(float((argb >> 16) & 0xFFu) / 255.0f),
      LiverySrgbToLinear(float((argb >> 8) & 0xFFu) / 255.0f),
      LiverySrgbToLinear(float(argb & 0xFFu) / 255.0f),
      float((argb >> 24) & 0xFFu) / 255.0f,
  };

  // Acquire CVinylShape via sub_82D5C288(&shape_res, node_va), then dereference its
  // CResourcePtr<CModel> at shape_va + 4u via sub_82D0CAD0 (exact match to sub_82D4F650).
  const uint32_t shape_ptr_ea = scratch_ea + 64u;
  const uint32_t model_ptr_ea = scratch_ea + 72u;
  ctx.r3.u64 = shape_ptr_ea;
  ctx.r4.u64 = node_va;
  __imp__sub_82D5C288(ctx, base);
  const uint32_t shape_va = LoadBe32(base, shape_ptr_ea);
  uint32_t dbg_model_va = 0u;
  uint32_t dbg_mesh_count = 0u;
  uint32_t dbg_subset_count = 0u;
  uint32_t dbg_vb_stride = 0u;
  uint32_t dbg_index_count = 0u;
  std::string dbg_mesh_name;
  std::string skip_mesh_name;
  const size_t leaves_before = cap->leaves.size();
  if (shape_va >= 0x10000u && SafeHostPtr(base, shape_va, 8u) != nullptr &&
      LoadBe32(base, shape_va + 4u) != 0u) {
    if (auto* mp = const_cast<uint8_t*>(SafeHostPtr(base, model_ptr_ea, 4u))) {
      std::memset(mp, 0, 4u);
    }
    ctx.r3.u64 = model_ptr_ea;
    ctx.r4.u64 = shape_va + 4u;
    __imp__sub_82D0CAD0(ctx, base);
    const uint32_t model_va = LoadBe32(base, model_ptr_ea);
    dbg_model_va = model_va;
    if (model_va >= 0x10000u && SafeHostPtr(base, model_va, 128u) != nullptr) {
      const uint32_t mesh_list_va = model_va + 112u;
      const uint32_t mesh_count = CallGuestU32Ret0(ctx, base, mesh_list_va, 8u);
      dbg_mesh_count = mesh_count;
      ReadGuestCString(base, 0x822426B8u, skip_mesh_name, 64u);
      for (uint32_t mi = 0u; mi < std::min(mesh_count, 64u); ++mi) {
        const uint32_t mesh_va = CallGuestU32Ret1(ctx, base, mesh_list_va, 16u, mi);
        if (SafeHostPtr(base, mesh_va, 120u) == nullptr) continue;
        std::string mesh_name;
        const bool has_name =
            ReadGuestMsvcString(base, mesh_va + 4u, mesh_name, 64u) && !mesh_name.empty();
        if (mi == 0u) dbg_mesh_name = mesh_name;
        // Exact match to loc_82D4F720: skip ONLY when mesh_name == skip_mesh_name.
        if (!skip_mesh_name.empty() && has_name && mesh_name == skip_mesh_name) {
          continue;
        }
        const uint32_t d3d_vb_va = LoadBe32(base, mesh_va + 32u);
        const uint32_t vb_stride = LoadU8(base, mesh_va + 39u);
        if (mi == 0u) dbg_vb_stride = vb_stride;
        if (SafeHostPtr(base, d3d_vb_va, 32u) == nullptr || vb_stride < 12u) continue;
        const uint32_t vb_phys = LoadBe32(base, d3d_vb_va + 24u) & 0xFFFFFFFCu;
        const uint32_t vb_buf_bytes = (LoadBe32(base, d3d_vb_va + 28u) & 0x00FFFFFFu) * 4u;
        const uint32_t subset_count = CallGuestU32Ret0(ctx, base, mesh_va, 12u);
        if (mi == 0u) dbg_subset_count = subset_count;
        for (uint32_t si = 0u; si < std::min(subset_count, 64u); ++si) {
          const uint32_t subset_va = CallGuestU32Ret1(ctx, base, mesh_va, 20u, si);
          if (SafeHostPtr(base, subset_va, 136u) == nullptr) continue;
          const uint32_t d3d_ib_va = LoadBe32(base, subset_va + 96u);
          const uint32_t prim_type = LoadBe32(base, subset_va + 36u);
          const uint32_t index_count = LoadBe32(base, subset_va + 100u);
          if (mi == 0u && si == 0u) dbg_index_count = index_count;
          if (d3d_ib_va == 0u || index_count < 3u) continue;
          std::vector<uint8_t> ib_le;
          bool idx32 = false;
          uint32_t max_idx = 0u;
          if (!DecodeGuestIbIndicesBeToLe(base, d3d_ib_va, index_count, ib_le, idx32, max_idx,
                                          /*ignore_prim_reset=*/true, /*max_indices=*/262144u)) {
            ++cap->skipped_leaves;
            continue;
          }
          const size_t need_vb = size_t(max_idx + 1u) * vb_stride;
          if ((vb_buf_bytes != 0u && need_vb > vb_buf_bytes) || need_vb > 0xFFFFFFFFu) {
            ++cap->skipped_leaves;
            continue;
          }
          const uint8_t* vb_src = SafePhysPtr(vb_phys, static_cast<uint32_t>(need_vb));
          if (!vb_src) {
            ++cap->skipped_leaves;
            continue;
          }
          LiveryLeafDraw leaf{};
          std::memcpy(leaf.vinyl_color, color_lin, sizeof(color_lin));
          // TU4 sub_82D4F650 / sub_82D4D230: subset+128 holds CResourcePtr<CTextureResource>
          // for g_TextureSrc2 (textured manufacturer/decal/logo stamps).
          const uint32_t src2_res_va = LoadBe32(base, subset_va + 128u);
          if (src2_res_va >= 0x10000u) {
            std::vector<uint8_t> decoded_src2;
            uint32_t sw = 0u, sh = 0u;
            if (TryDecodeGuestTexToRgba8(src2_res_va, base, decoded_src2, sw, sh)) {
              cap->src2_storage.push_back(std::move(decoded_src2));
              const auto& stored = cap->src2_storage.back();
              leaf.use_src2_texture = true;
              leaf.src2.width = sw;
              leaf.src2.height = sh;
              leaf.src2.pixels = stored.data();
            }
          }
          if (BuildLiveryLeafTriangles(vb_src, need_vb, vb_stride, ib_le.data(), index_count,
                                       idx32, prim_type, mvp, leaf.vertices)) {
            cap->leaves.push_back(std::move(leaf));
          } else {
            ++cap->skipped_leaves;
          }
        }
      }
      ctx.r3.u64 = model_ptr_ea;
      __imp__sub_82EB2C98(ctx, base);
      ctx.r3.u64 = model_ptr_ea;
      __imp__sub_824CEAB0(ctx, base);
    }
  }
  if (shape_va != 0u) {
    ctx.r3.u64 = shape_ptr_ea;
    __imp__sub_824CEAB0(ctx, base);
  }
  if (cap->leaves.size() == leaves_before) {
    static uint32_t s_empty_leaf_logs = 0u;
    if (s_empty_leaf_logs < 4u) {
      ++s_empty_leaf_logs;
      REXLOG_WARN(
          "[UI4_LIVERY_LEAF_DBG] node=0x{:08X} shape=0x{:08X} model=0x{:08X} meshes={} "
          "mesh0='{}' skip='{}' stride={} subsets={} idx0={}",
          node_va, shape_va, dbg_model_va, dbg_mesh_count, dbg_mesh_name, skip_mesh_name,
          dbg_vb_stride, dbg_subset_count, dbg_index_count);
    }
  }
  ctx = saved;
  return true;
}

bool TryReadK8Mask(uint32_t mask_res_va, uint8_t* base, std::vector<uint8_t>& untiled_buf,
                   const uint8_t*& out_ptr, uint32_t& out_w, uint32_t& out_h) {
  out_ptr = nullptr;
  out_w = out_h = 0u;
  untiled_buf.clear();
  if (mask_res_va < 0x10000u || SafeHostPtr(base, mask_res_va, 172u) == nullptr) return false;
  const uint32_t ctex = LoadBe32(base, mask_res_va + 168u);
  if (ctex < 0x10000u || SafeHostPtr(base, ctex, 40u) == nullptr) return false;
  const uint32_t d3d = LoadBe32(base, ctex + 4u);
  if (d3d < 0x10000u || SafeHostPtr(base, d3d, 52u) == nullptr) return false;
  const uint32_t f0 = LoadBe32(base, d3d + 28u);
  const uint32_t f1 = LoadBe32(base, d3d + 32u);
  const uint32_t f2 = LoadBe32(base, d3d + 36u);
  const uint32_t fmt = f1 & 0x3Fu;
  const uint32_t tiled = (f0 >> 31u) & 1u;
  const uint32_t pitch_px = ((f0 >> 22u) & 0x1FFu) * 32u;
  const uint32_t phys = f1 & 0x1FFFF000u;
  const uint32_t w = (f2 & 0x1FFFu) + 1u;
  const uint32_t h = ((f2 >> 13u) & 0x1FFFu) + 1u;
  if (fmt != 0x02u || phys == 0u || w == 0u || h == 0u || w > 4096u || h > 4096u) return false;
  if (tiled == 0u) {
    const uint8_t* p = SafePhysPtr(phys, w * h);
    if (!p) return false;
    out_ptr = p;
    out_w = w;
    out_h = h;
    return true;
  }
  const uint32_t pitch = std::max(pitch_px, (w + 31u) & ~31u);
  const uint32_t aligned_h = (h + 31u) & ~31u;
  const uint8_t* p = SafePhysPtr(phys, pitch * aligned_h);
  if (!p) return false;
  untiled_buf.resize(size_t(w) * size_t(h));
  for (uint32_t y = 0u; y < h; ++y) {
    for (uint32_t x = 0u; x < w; ++x) {
      const uint32_t tidx = XenosTile2DOffset(x, y, pitch, 0u);
      untiled_buf[size_t(y) * w + x] = p[tidx];
    }
  }
  out_ptr = untiled_buf.data();
  out_w = w;
  out_h = h;
  return true;
}

bool TryExecuteNativeLiveryJob(PPCContext& ctx, uint8_t* base, uint32_t job_va) {
  if (job_va < 0x10000u || SafeHostPtr(base, job_va, 732u) == nullptr) return false;
  const uint32_t livery_va = LoadBe32(base, job_va + 12u);
  if (livery_va == 0u) {
    // Node-only preview job (no car livery atlas); notify callbacks if present.
    if (const uint32_t node_va = LoadBe32(base, job_va + 16u); node_va >= 0x10000u) {
      if (auto* f604 = const_cast<uint8_t*>(SafeHostPtr(base, job_va + 604u, 1u))) *f604 = 1u;
      (void)CallGuestVtU32Arg0(ctx, base, node_va, 96u);
      (void)CallGuestVtU32Arg0(ctx, base, node_va, 100u);
    }
    return true;
  }
  if (SafeHostPtr(base, livery_va, 180u) == nullptr) return false;

  const uint8_t f23 = LoadU8(base, job_va + 23u);
  const uint8_t f716 = LoadU8(base, job_va + 716u);
  const uint8_t f729 = LoadU8(base, job_va + 729u);
  const uint8_t livery_f94 = LoadU8(base, livery_va + 94u);
  bool any_side_dirty = false;
  for (uint32_t s = 0u; s < 6u; ++s) {
    if (LoadU8(base, job_va + 723u + s) != 0u) any_side_dirty = true;
  }
  if (f23 == 0u && f716 == 0u && f729 == 0u && livery_f94 == 0u && !any_side_dirty) {
    return true;  // Nothing dirty to bake.
  }

  const PPCContext outer_saved = ctx;
  bool locked = false;
  if (f23 != 0u) {
    ctx.r3.u64 = livery_va;
    ctx.r4.u64 = 0u;
    ctx.r5.u64 = 1u;
    __imp__sub_82D46810(ctx, base);
    locked = ((ctx.r3.u32 & 0xFFu) != 0u);
    ctx = outer_saved;
    if (!locked) return true;
  }

  auto unlock_and_return = [&](bool ok) -> bool {
    if (locked) {
      const PPCContext s2 = ctx;
      ctx.r3.u64 = livery_va + 136u;
      __imp__RtlLeaveCriticalSection(ctx, base);
      ctx = s2;
    }
    return ok;
  };

  const uint32_t dst0_va = LoadBe32(base, job_va + 88u);
  const uint32_t base0_va = LoadBe32(base, job_va + 36u);
  if (SafeHostPtr(base, dst0_va, 172u) == nullptr) {
    REXLOG_ERROR("[UI4_LIVERY_NATIVE] ERROR missing dst0 job=0x{:08X}", job_va);
    return unlock_and_return(false);
  }
  const uint32_t dst0_ctex = LoadBe32(base, dst0_va + 168u);
  const uint32_t dst0_d3d =
      (SafeHostPtr(base, dst0_ctex, 40u) != nullptr) ? LoadBe32(base, dst0_ctex + 4u) : 0u;
  if (SafeHostPtr(base, dst0_d3d, 52u) == nullptr) {
    REXLOG_ERROR("[UI4_LIVERY_NATIVE] ERROR missing dst0 d3d job=0x{:08X}", job_va);
    return unlock_and_return(false);
  }
  // TU4 sub_82E5B800 reads lbz r29, 37(ctex) on car_model+936/+932 to set car_model+985 = 1.
  const uint8_t dst0_rdy = LoadU8(base, dst0_ctex + 37u);
  // Exact match to sub_82D5D910: sub_82D5E020 sets job[23]=1 every frame; skip redundant
  // re-bakes when neither livery dirtiness nor destination unreadiness demands a bake.
  {
    const PPCContext s_chk = ctx;
    ctx.r3.u64 = livery_va;
    __imp__sub_82D49030(ctx, base);
    const bool dirty_9030 = ((ctx.r3.u32 & 0xFFu) != 0u);
    ctx.r3.u64 = livery_va;
    __imp__sub_82D490E0(ctx, base);
    const bool dirty_90e0 = ((ctx.r3.u32 & 0xFFu) != 0u);
    ctx = s_chk;
    if (!dirty_9030 && !dirty_90e0 && f716 == 0u && f729 == 0u && livery_f94 == 0u &&
        !any_side_dirty && dst0_rdy != 0u) {
      return unlock_and_return(true);
    }
  }
  const uint32_t dst_fetch[3] = {LoadBe32(base, dst0_d3d + 28u), LoadBe32(base, dst0_d3d + 32u),
                                 LoadBe32(base, dst0_d3d + 36u)};
  uint32_t dst_phys = 0u, dst_w = 0u, dst_h = 0u, dst_pitch = 0u, dst_fmt = 0u, dst_bytes = 0u;
  if (!ParseGuestTiledLiveryFetch(dst_fetch, dst_phys, dst_w, dst_h, dst_pitch, dst_fmt,
                                  dst_bytes)) {
    REXLOG_ERROR(
        "[UI4_LIVERY_NATIVE] ERROR unsupported dst0 fetch f0={:08X} f1={:08X} f2={:08X} "
        "job=0x{:08X}",
        dst_fetch[0], dst_fetch[1], dst_fetch[2], job_va);
    return unlock_and_return(false);
  }

  auto* ks = rex::system::kernel_state();
  auto* mem = ks ? ks->memory() : nullptr;
  uint8_t* dst_host = mem ? mem->TranslatePhysical<uint8_t*>(dst_phys) : nullptr;
  if (!dst_host) {
    REXLOG_ERROR("[UI4_LIVERY_NATIVE] ERROR null dst0 phys=0x{:08X}", dst_phys);
    return unlock_and_return(false);
  }

  std::lock_guard<std::mutex> lock(g_native_livery_mutex);
  // Decode & cache 2048x2048 DXT5 base0 coat.
  std::vector<float> base_fallback;
  const float* base_rgba = nullptr;
  if (SafeHostPtr(base, base0_va, 172u) != nullptr) {
    const uint32_t b_ctex = LoadBe32(base, base0_va + 168u);
    const uint32_t b_d3d =
        (SafeHostPtr(base, b_ctex, 40u) != nullptr) ? LoadBe32(base, b_ctex + 4u) : 0u;
    if (SafeHostPtr(base, b_d3d, 52u) != nullptr) {
      const uint32_t bf0 = LoadBe32(base, b_d3d + 28u);
      const uint32_t bf1 = LoadBe32(base, b_d3d + 32u);
      const uint32_t bf2 = LoadBe32(base, b_d3d + 36u);
      const uint32_t b_phys = bf1 & 0x1FFFF000u;
      const uint32_t b_fmt = bf1 & 0x3Fu;
      const uint32_t b_endian = (bf1 >> 6u) & 3u;
      const uint32_t b_pitch = ((bf0 >> 22u) & 0x1FFu) * 32u;
      const uint32_t b_w = (bf2 & 0x1FFFu) + 1u;
      const uint32_t b_h = ((bf2 >> 13u) & 0x1FFFu) + 1u;
      if (b_phys != 0u && b_w == dst_w && b_h == dst_h) {
        if (g_cached_livery_base.phys != b_phys || g_cached_livery_base.width != b_w ||
            g_cached_livery_base.height != b_h || g_cached_livery_base.linear_rgba.empty()) {
          if (const uint8_t* b_src = mem->TranslatePhysical<const uint8_t*>(b_phys)) {
            if (DecodeGuestTiledDxtToLinearFloat(b_src, b_w, b_h, b_pitch, b_fmt, b_endian,
                                                 g_cached_livery_base.linear_rgba)) {
              g_cached_livery_base.phys = b_phys;
              g_cached_livery_base.width = b_w;
              g_cached_livery_base.height = b_h;
            }
          }
        }
        if (!g_cached_livery_base.linear_rgba.empty()) {
          base_rgba = g_cached_livery_base.linear_rgba.data();
        }
      }
    }
  }
  if (!base_rgba) {
    base_fallback.assign(size_t(dst_w) * size_t(dst_h) * 4u, 0.0f);
    base_rgba = base_fallback.data();
  }

  // Persistent transparent premul livery atlas buffer.
  std::vector<float> atlas_buf(size_t(dst_w) * size_t(dst_h) * 4u, 0.0f);
  const bool scale_2x = (LoadU8(base, job_va + 24u) == 0u && LoadU8(base, job_va + 20u) == 0u);
  uint32_t sides_baked = 0u;
  uint32_t total_visited = 0u;
  uint32_t total_leaves = 0u;
  uint32_t total_tris = 0u;
  uint32_t total_skipped = 0u;
  uint32_t total_raster_px = 0u;
  uint32_t total_blit_px = 0u;
  bool has_leaf_diag = false;
  float diag_vc[4]{};
  float diag_min_x = 0.0f, diag_max_x = 0.0f, diag_min_y = 0.0f, diag_max_y = 0.0f;
  bool has_first_rect = false;
  float first_rx0 = 0.0f, first_rx1 = 0.0f, first_ry0 = 0.0f, first_ry1 = 0.0f;

  auto load_guest_vec128 = [](uint8_t* mem_base, uint32_t va, uint8_t out[16]) {
    if (const uint8_t* p = SafeHostPtr(mem_base, va, 16u)) {
      for (int i = 0; i < 16; ++i) out[15 - i] = p[i];
    }
  };

  // Read optional TU4 stripe mask (job+40, k_8), stripe color (livery+208),
  // and edit tint (job+708..711 ARGB + job+712 weight), verified in sub_82D511B8.
  std::vector<uint8_t> stripe_mask_buf;
  const uint8_t* stripe_mask_ptr = nullptr;
  uint32_t stripe_mask_w = 0u, stripe_mask_h = 0u;
  const uint32_t stripe_mask_va = LoadBe32(base, job_va + 40u);
  if (stripe_mask_va >= 0x10000u) {
    (void)TryReadK8Mask(stripe_mask_va, base, stripe_mask_buf, stripe_mask_ptr, stripe_mask_w,
                        stripe_mask_h);
  }
  float stripe_color[4]{0.0f, 0.0f, 0.0f, 0.0f};
  if (SafeHostPtr(base, livery_va + 208u, 16u) != nullptr) {
    stripe_color[0] = LiverySrgbToLinear(LoadBeF32(base, livery_va + 208u));
    stripe_color[1] = LiverySrgbToLinear(LoadBeF32(base, livery_va + 212u));
    stripe_color[2] = LiverySrgbToLinear(LoadBeF32(base, livery_va + 216u));
    stripe_color[3] = std::clamp(LoadBeF32(base, livery_va + 220u), 0.0f, 1.0f);
  }
  const float edit_color_a = float(LoadU8(base, job_va + 708u)) * (1.0f / 255.0f);
  const float edit_color_r = float(LoadU8(base, job_va + 709u)) * (1.0f / 255.0f);
  const float edit_color_g = float(LoadU8(base, job_va + 710u)) * (1.0f / 255.0f);
  const float edit_color_b = float(LoadU8(base, job_va + 711u)) * (1.0f / 255.0f);
  const float edit_weight = LoadBeF32(base, job_va + 712u);

  const uint32_t scratch_ea = (ctx.r1.u32 - 384u) & ~0xFu;
  for (uint32_t s = 0u; s < 6u; ++s) {
    const uint32_t mask_res_va = LoadBe32(base, job_va + 188u + s * 4u);
    if (mask_res_va == 0u) continue;
    std::vector<uint8_t> mask_buf;
    const uint8_t* mask_ptr = nullptr;
    uint32_t mask_w = 0u, mask_h = 0u;
    if (!TryReadK8Mask(mask_res_va, base, mask_buf, mask_ptr, mask_w, mask_h)) continue;

    const float rx0 = LoadBeF32(base, job_va + 284u + s * 16u + 0u);
    const float rx1 = LoadBeF32(base, job_va + 284u + s * 16u + 4u);
    const float ry0 = LoadBeF32(base, job_va + 284u + s * 16u + 8u);
    const float ry1 = LoadBeF32(base, job_va + 284u + s * 16u + 12u);
    if (!has_first_rect) {
      has_first_rect = true;
      first_rx0 = rx0;
      first_rx1 = rx1;
      first_ry0 = ry0;
      first_ry1 = ry1;
    }
    const float s_mul = scale_2x ? 2.0f : 1.0f;
    const int dx0 = std::clamp(int(std::lround(rx0 * s_mul)), 0, int(dst_w));
    const int dx1 = std::clamp(int(std::lround(rx1 * s_mul)), 0, int(dst_w));
    const int dy0 = std::clamp(int(std::lround(ry0 * s_mul)), 0, int(dst_h));
    const int dy1 = std::clamp(int(std::lround(ry1 * s_mul)), 0, int(dst_h));
    if (dx1 <= dx0 || dy1 <= dy0) continue;
    const uint32_t side_w = uint32_t(dx1 - dx0);
    const uint32_t side_h = uint32_t(dy1 - dy0);

    // Build exact TU4 side_view * side_ortho matrix using guest pure-CPU helpers.
    // sub_82D4D8B0 (loc_82D4DAE0) takes {left, right, bottom, top} in rect[0..3].
    float side_rect[4] = {
        -float(rx1 - rx0) * 0.5f,
        float(rx1 - rx0) * 0.5f,
        float(ry1 - ry0) * 0.5f,
        -float(ry1 - ry0) * 0.5f,
    };
    const uint32_t rect_ea = scratch_ea + 0u;
    const uint32_t ortho_ea = scratch_ea + 16u;
    const uint32_t view_ea = scratch_ea + 80u;
    const uint32_t flag_ea = scratch_ea + 144u;
    const uint32_t node_copy_ea = scratch_ea + 148u;
    if (auto* sp = const_cast<uint8_t*>(SafeHostPtr(base, scratch_ea, 160u))) {
      std::memset(sp, 0, 160u);
      for (int i = 0; i < 4; ++i) {
        const uint32_t be = std::byteswap(std::bit_cast<uint32_t>(side_rect[i]));
        std::memcpy(sp + i * 4u, &be, 4u);
      }
    }

    float view_mat[16]{}, ortho_mat[16]{}, vp_mat[16]{};
    IdentityMat44(view_mat);
    IdentityMat44(ortho_mat);
    const PPCContext s_call = ctx;
    ctx.r1.u32 = scratch_ea - 64u;
    // lvx128 loads 16 big-endian bytes through VectorMaskL (full 16-byte reverse).
    load_guest_vec128(base, 0x82001130u, ctx.v1.u8);
    load_guest_vec128(base, 0x8203F2C0u, ctx.v2.u8);
    load_guest_vec128(base, 0x82041090u, ctx.v3.u8);
    ctx.r3.u64 = view_ea;
    __imp__sub_824989F8(ctx, base);
    if (const uint8_t* vp = SafeHostPtr(base, view_ea, 64u)) {
      DecodeBigEndianMat44(vp, 64u, view_mat);
    }
    ctx.r3.u64 = ortho_ea;
    ctx.r4.u64 = job_va;
    ctx.r5.u64 = rect_ea;
    __imp__sub_82D4D8B0(ctx, base);
    if (const uint8_t* op = SafeHostPtr(base, ortho_ea, 64u)) {
      DecodeBigEndianMat44(op, 64u, ortho_mat);
    }
    MulMat44RowMajor(view_mat, ortho_mat, vp_mat);

    // Match TU4 sub_82D56C38: push an identity matrix onto job+612 before sub_82D55AC8
    // so ILiveryVisitor::PushGroup (sub_82D544C0) never calls sub_82526770 on an empty deque.
    if (LoadBe32(base, job_va + 628u) == 0u) {
      float id_mat[16]{};
      IdentityMat44(id_mat);
      if (auto* idp = const_cast<uint8_t*>(SafeHostPtr(base, view_ea, 64u))) {
        for (int i = 0; i < 16; ++i) {
          const uint32_t be = std::byteswap(std::bit_cast<uint32_t>(id_mat[i]));
          std::memcpy(idp + i * 4u, &be, 4u);
        }
        ctx.r3.u64 = job_va + 612u;
        ctx.r4.u64 = view_ea;
        __imp__sub_82D4EE30(ctx, base);
      }
    }

    // sub_82D55AC8 releases its r3 CResourcePtr by value via sub_824CEAB0 before returning;
    // always pass an add-ref'd copy so *(livery_va + (s + 2) * 4) is never zeroed in place.
    ctx.r3.u64 = node_copy_ea;
    ctx.r4.u64 = livery_va + (s + 2u) * 4u;
    __imp__sub_82E55D58(ctx, base);

    NativeLiveryCaptureState cap{};
    cap.job_va = job_va;
    std::memcpy(cap.view_proj, vp_mat, sizeof(vp_mat));
    g_native_livery_capture = &cap;
    ctx.r3.u64 = node_copy_ea;
    ctx.r4.u64 = job_va + 4u;
    ctx.r5.u64 = flag_ea;
    __imp__sub_82D55AC8(ctx, base);
    g_native_livery_capture = nullptr;
    ctx = s_call;

    total_visited += cap.visited_leaves;
    if (!cap.leaves.empty()) {
      if (!has_leaf_diag) {
        has_leaf_diag = true;
        std::memcpy(diag_vc, cap.leaves[0].vinyl_color, sizeof(diag_vc));
        diag_min_x = diag_min_y = 1e9f;
        diag_max_x = diag_max_y = -1e9f;
        for (const auto& v : cap.leaves[0].vertices) {
          if (std::fabs(v.clip_w) > 1e-6f) {
            const float nx = v.clip_x / v.clip_w;
            const float ny = v.clip_y / v.clip_w;
            diag_min_x = std::min(diag_min_x, nx);
            diag_max_x = std::max(diag_max_x, nx);
            diag_min_y = std::min(diag_min_y, ny);
            diag_max_y = std::max(diag_max_y, ny);
          }
        }
      }
      std::vector<float> side_buf;
      uint32_t raster_px = 0u;
      if (RasterizeLiveryLeavesPremul(cap.leaves, side_w, side_h, side_buf, &raster_px)) {
        total_raster_px += raster_px;
        LiveryBlitSectionParams bp{};
        bp.dst_x = uint32_t(dx0);
        bp.dst_y = uint32_t(dy0);
        bp.width = side_w;
        bp.height = side_h;
        bp.mask_width = mask_w;
        bp.mask_height = mask_h;
        bp.mask_k8 = mask_ptr;
        if (stripe_mask_ptr && stripe_mask_w == mask_w && stripe_mask_h == mask_h) {
          bp.stripe_mask_k8 = stripe_mask_ptr;
          std::memcpy(bp.stripe_color, stripe_color, sizeof(stripe_color));
        }
        if (std::isfinite(edit_weight) && edit_weight > 0.0f) {
          bp.edit_color_weight = edit_weight;
          bp.edit_color[0] = edit_color_r;
          bp.edit_color[1] = edit_color_g;
          bp.edit_color[2] = edit_color_b;
          bp.edit_color[3] = edit_color_a;
        }
        uint32_t blit_px = 0u;
        BlitSectionToLiveryAtlas(side_buf.data(), side_w, side_h, atlas_buf, dst_w, dst_h, bp,
                                 &blit_px);
        total_blit_px += blit_px;
      }
      for (const auto& lv : cap.leaves) total_tris += uint32_t(lv.vertices.size() / 3u);
      total_leaves += uint32_t(cap.leaves.size());
    }
    total_skipped += cap.skipped_leaves;
    ++sides_baked;
  }
  // Clear dirty_sides unconditionally (including slots with masks[s]==0 such as s==5)
  // so unmasked dirty bits never trigger endless per-frame re-bakes.
  for (uint32_t s = 0u; s < 6u; ++s) {
    if (auto* d = const_cast<uint8_t*>(SafeHostPtr(base, job_va + 723u + s, 1u))) *d = 0u;
  }

  // Pack dst0..dst3 (job+88..+100) and mark ctex+37 = 1 on every valid target so
  // TU4 sub_82E5B800 sets car_model+985 = 1. Encode sRGB matching showroom_livery_upload.cpp.
  std::vector<float> composed;
  std::vector<uint8_t> rgba8_out;
  if (!CompositeLiveryOverBase(atlas_buf.data(), base_rgba, dst_w, dst_h, 1.0f, true, composed)) {
    REXLOG_ERROR("[UI4_LIVERY_NATIVE] ERROR composite failed job=0x{:08X}", job_va);
    return unlock_and_return(false);
  }
  ConvertLinearRgbaToBytes(composed.data(), dst_w, dst_h, true, rgba8_out);
  if (!PackRgba8IntoGuestTiledLivery(dst_w, dst_h, dst_pitch, dst_fmt, dst_host, dst_bytes,
                                     rgba8_out.data())) {
    REXLOG_ERROR("[UI4_LIVERY_NATIVE] ERROR tiled pack failed phys=0x{:08X}", dst_phys);
    return unlock_and_return(false);
  }
  mem->TriggerPhysicalMemoryCallbacks(rex::thread::global_critical_region::AcquireDirect(),
                                      0xA0000000u + dst_phys, dst_bytes, true, false);
  if (auto* rdy = const_cast<uint8_t*>(SafeHostPtr(base, dst0_ctex + 37u, 1u))) *rdy = 1u;

  for (uint32_t di = 1u; di < 4u; ++di) {
    const uint32_t d_va = LoadBe32(base, job_va + 88u + di * 4u);
    if (d_va < 0x10000u || d_va == dst0_va || SafeHostPtr(base, d_va, 172u) == nullptr) continue;
    const uint32_t d_ctex = LoadBe32(base, d_va + 168u);
    const uint32_t d_d3d =
        (SafeHostPtr(base, d_ctex, 40u) != nullptr) ? LoadBe32(base, d_ctex + 4u) : 0u;
    if (SafeHostPtr(base, d_d3d, 52u) == nullptr) continue;
    const uint32_t df[3] = {LoadBe32(base, d_d3d + 28u), LoadBe32(base, d_d3d + 32u),
                            LoadBe32(base, d_d3d + 36u)};
    uint32_t dp = 0u, dw = 0u, dh = 0u, dpitch = 0u, dfmt = 0u, dbytes = 0u;
    if (!ParseGuestTiledLiveryFetch(df, dp, dw, dh, dpitch, dfmt, dbytes)) continue;
    uint8_t* d_host = mem->TranslatePhysical<uint8_t*>(dp);
    if (!d_host) continue;
    const uint8_t* pack_src = nullptr;
    std::vector<uint8_t> scaled_rgba;
    if (dw == dst_w && dh == dst_h) {
      pack_src = rgba8_out.data();
    } else if (dw > 0u && dh > 0u) {
      scaled_rgba.resize(size_t(dw) * size_t(dh) * 4u);
      for (uint32_t y = 0u; y < dh; ++y) {
        const uint32_t sy = std::min(dst_h - 1u, uint32_t((uint64_t(y) * dst_h) / dh));
        for (uint32_t x = 0u; x < dw; ++x) {
          const uint32_t sx = std::min(dst_w - 1u, uint32_t((uint64_t(x) * dst_w) / dw));
          std::memcpy(scaled_rgba.data() + (size_t(y) * dw + x) * 4u,
                      rgba8_out.data() + (size_t(sy) * dst_w + sx) * 4u, 4u);
        }
      }
      pack_src = scaled_rgba.data();
    }
    if (pack_src && PackRgba8IntoGuestTiledLivery(dw, dh, dpitch, dfmt, d_host, dbytes, pack_src)) {
      mem->TriggerPhysicalMemoryCallbacks(rex::thread::global_critical_region::AcquireDirect(),
                                          0xA0000000u + dp, dbytes, true, false);
      if (auto* rdy = const_cast<uint8_t*>(SafeHostPtr(base, d_ctex + 37u, 1u))) *rdy = 1u;
    }
  }
  if (auto* p = const_cast<uint8_t*>(SafeHostPtr(base, job_va + 716u, 1u))) *p = 0u;
  if (auto* p = const_cast<uint8_t*>(SafeHostPtr(base, job_va + 729u, 1u))) *p = 0u;
  if (auto* p = const_cast<uint8_t*>(SafeHostPtr(base, livery_va + 94u, 1u))) *p = 0u;

  // Match sub_82D5D910 completion callbacks.
  {
    const PPCContext s_cb = ctx;
    ctx.r3.u64 = livery_va;
    __imp__sub_82D49030(ctx, base);
    if ((ctx.r3.u32 & 0xFFu) != 0u) {
      ctx.r3.u64 = livery_va;
      __imp__sub_82D47DA8(ctx, base);
    }
    ctx.r3.u64 = livery_va;
    __imp__sub_82D490E0(ctx, base);
    if ((ctx.r3.u32 & 0xFFu) != 0u) {
      ctx.r3.u64 = livery_va;
      __imp__sub_82D49158(ctx, base);
    }
    ctx = s_cb;
  }

  ftb::NotifyGuestLiveryBakeCompleted();
  REXLOG_INFO(
      "[UI4_LIVERY_NATIVE] job=0x{:08X} livery=0x{:08X} sides={} visited={} leaves={} tris={} "
      "skipped={} raster_px={} blit_px={} vc=({:.2f},{:.2f},{:.2f},{:.2f}) "
      "ndc=[{:.2f}..{:.2f},{:.2f}..{:.2f}] r0=[{:.1f},{:.1f},{:.1f},{:.1f}] "
      "dst={}x{} fmt=0x{:02X} phys=0x{:08X} scale_2x={} rdy=1",
      job_va, livery_va, sides_baked, total_visited, total_leaves, total_tris, total_skipped,
      total_raster_px, total_blit_px, diag_vc[0], diag_vc[1], diag_vc[2], diag_vc[3], diag_min_x,
      diag_max_x, diag_min_y, diag_max_y, first_rx0, first_rx1, first_ry0, first_ry1, dst_w, dst_h,
      dst_fmt, dst_phys, scale_2x ? 1u : 0u);
  return unlock_and_return(true);
}

void ExecuteElidedLiveryVector(PPCContext& ctx, uint8_t* base, uint32_t vec_va) {
  const PPCContext saved = ctx;
  ctx.r3.u64 = LoadBe32(base, kLiveryMgrLockGlobalVa);
  ctx.r4.u64 = 2u;
  __imp__sub_82D46CB8(ctx, base);
  const uint32_t beg = LoadBe32(base, vec_va);
  const uint32_t end = LoadBe32(base, vec_va + 4u);
  if (end > beg && (end - beg) <= 8u * 64u) {
    for (uint32_t p = beg; p + 8u <= end; p += 8u) {
      const uint32_t job_va = LoadBe32(base, p + 4u);
      TryExecuteNativeLiveryJob(ctx, base, job_va);
    }
  }
  ctx.r3.u64 = LoadBe32(base, kLiveryMgrLockGlobalVa);
  ctx.r4.u64 = 2u;
  __imp__sub_82D46D20(ctx, base);
  ctx = saved;
}

void ExecuteElidedLiverySingle(PPCContext& ctx, uint8_t* base, uint32_t mgr_va, uint32_t r4_va,
                               uint32_t flag_r5, bool use_node_lookup = false,
                               bool call_mgr_cb = false) {
  const PPCContext saved = ctx;
  const uint32_t scratch_ea = (ctx.r1.u32 - 128u) & ~0xFu;
  ctx.r1.u32 = scratch_ea - 64u;
  if (auto* sp = const_cast<uint8_t*>(SafeHostPtr(base, scratch_ea, 16u))) {
    std::memset(sp, 0, 16u);
  }
  ctx.r3.u64 = LoadBe32(base, kLiveryMgrLockGlobalVa);
  ctx.r4.u64 = 2u;
  __imp__sub_82D46CB8(ctx, base);

  ctx.r3.u64 = scratch_ea;
  ctx.r4.u64 = mgr_va;
  ctx.r5.u64 = r4_va;
  if (use_node_lookup) {
    __imp__sub_82D523E8(ctx, base);
  } else {
    __imp__sub_82D4B780(ctx, base);
  }
  const uint32_t job_va = LoadBe32(base, scratch_ea);
  if (job_va >= 0x10000u) {
    if (!use_node_lookup && (flag_r5 & 0xFFu) != 0u) {
      if (auto* f23 = const_cast<uint8_t*>(SafeHostPtr(base, job_va + 23u, 1u))) *f23 = 1u;
    }
    TryExecuteNativeLiveryJob(ctx, base, job_va);
  }
  if (call_mgr_cb && (flag_r5 & 0xFFu) != 0u) {
    const uint32_t mgr_vt = (SafeHostPtr(base, mgr_va, 4u) != nullptr) ? LoadBe32(base, mgr_va) : 0u;
    const uint32_t cb_fn =
        (mgr_vt >= 0x10000u && SafeHostPtr(base, mgr_vt, 36u) != nullptr)
            ? LoadBe32(base, mgr_vt + 32u)
            : 0u;
    auto* ks = rex::system::kernel_state();
    auto* disp = ks ? ks->function_dispatcher() : nullptr;
    if (disp && cb_fn >= 0x82000000u) {
      if (::PPCFunc* guest_fn = disp->GetFunction(cb_fn)) {
        const uint32_t cb_copy_ea = scratch_ea + 8u;
        ctx.r3.u64 = cb_copy_ea;
        ctx.r4.u64 = r4_va;
        __imp__sub_82E55D58(ctx, base);
        ctx.r3.u64 = mgr_va;
        ctx.r4.u64 = cb_copy_ea;
        guest_fn(ctx, base);
      }
    }
  }
  ctx.r3.u64 = LoadBe32(base, kLiveryMgrLockGlobalVa);
  ctx.r4.u64 = 2u;
  __imp__sub_82D46D20(ctx, base);

  ctx.r3.u64 = scratch_ea;
  __imp__sub_824CEAB0(ctx, base);
  ctx.r3.u64 = r4_va;
  __imp__sub_824CEAB0(ctx, base);
  ctx = saved;
}

}  // namespace

}  // namespace pinyon_shift::guest_native::ui4_passive

#define PINYON_UI4_PASSIVE_PRE(v4_hex, observer_fn)                                         \
  extern "C" REX_FUNC(__imp__sub_##v4_hex);                                                 \
  extern "C" REX_FUNC(sub_##v4_hex) {                                                       \
    if (::pinyon_shift::native_renderer::ui4_bridge::Ui4PassiveBridge::Instance()           \
            .IsCaptureEnabled()) {                                                          \
      ::pinyon_shift::diagnostics::ScopedCpuStageTimer cpu_prof_ui4(                        \
          ::pinyon_shift::diagnostics::CpuStage::kUi4Record);                               \
      ::pinyon_shift::guest_native::ui4_passive::observer_fn(ctx, base);                    \
    }                                                                                       \
    __imp__sub_##v4_hex(ctx, base);                                                         \
  }

#define PINYON_UI4_PASSIVE_POST(v4_hex, observer_fn)                                        \
  extern "C" REX_FUNC(__imp__sub_##v4_hex);                                                 \
  extern "C" REX_FUNC(sub_##v4_hex) {                                                       \
    const bool capture = ::pinyon_shift::native_renderer::ui4_bridge::Ui4PassiveBridge::    \
                             Instance()                                                     \
                                 .IsCaptureEnabled();                                       \
    const uint32_t self_va = ctx.r3.u32;                                                    \
    __imp__sub_##v4_hex(ctx, base);                                                         \
    if (capture) {                                                                          \
      ::pinyon_shift::diagnostics::ScopedCpuStageTimer cpu_prof_ui4(                        \
          ::pinyon_shift::diagnostics::CpuStage::kUi4Record);                               \
      ::pinyon_shift::guest_native::ui4_passive::observer_fn(self_va, base);                \
    }                                                                                       \
  }

#define PINYON_UI4_DRAW_ELIDABLE(v4_hex, observer_fn)                                       \
  extern "C" REX_FUNC(__imp__sub_##v4_hex);                                                 \
  extern "C" REX_FUNC(sub_##v4_hex) {                                                       \
    auto& ui4 = ::pinyon_shift::native_renderer::ui4_bridge::Ui4PassiveBridge::Instance();  \
    if (ui4.IsCaptureEnabled()) {                                                           \
      {                                                                                     \
        ::pinyon_shift::diagnostics::ScopedCpuStageTimer cpu_prof_ui4(                      \
            ::pinyon_shift::diagnostics::CpuStage::kUi4Record);                             \
        ::pinyon_shift::guest_native::ui4_passive::observer_fn(ctx, base);                  \
      }                                                                                     \
      if (ui4.ShouldElideXenosUi4Draw()) {                                                  \
        return;                                                                             \
      }                                                                                     \
    }                                                                                       \
    __imp__sub_##v4_hex(ctx, base);                                                         \
  }

// Elides Xenos glyph submission inside CR1Font::DrawText (0x8243A4C8) while allowing
// DrawTextComplete (0x82D132D8) to run its guest string destructors without leaking.
extern "C" REX_FUNC(__imp__sub_8243A4C8);
extern "C" REX_FUNC(sub_8243A4C8) {
  auto& ui4 = ::pinyon_shift::native_renderer::ui4_bridge::Ui4PassiveBridge::Instance();
  if (ui4.IsCaptureEnabled() && ui4.ShouldElideXenosUi4Draw()) {
    return;
  }
  __imp__sub_8243A4C8(ctx, base);
}

// ---- CFixedFunctionRendererX360 Immediate Bank (TU4 VT 0x82003404 [5..54]) ----
PINYON_UI4_PASSIVE_PRE(82419700, ObserveBeginRender<false>)
PINYON_UI4_PASSIVE_PRE(824257A8, ObserveEndRender<false>)
PINYON_UI4_PASSIVE_PRE(82D11B08, ObserveSetRtInfo)
PINYON_UI4_PASSIVE_PRE(82D11C28, ObserveSetRenderState<false>)
PINYON_UI4_PASSIVE_PRE(82410180, ObserveSetRenderState<false>)
PINYON_UI4_PASSIVE_PRE(82D11C40, ObserveSetSamplerState<false>)
PINYON_UI4_PASSIVE_PRE(82D11C58, ObserveSetSamplerState<false>)
PINYON_UI4_PASSIVE_PRE(82410198, ObserveSetAlphaBlendData<false>)
PINYON_UI4_PASSIVE_PRE(82D12478, ObserveSetStreamSourceRes<false>)
PINYON_UI4_PASSIVE_PRE(82D11C70, ObserveSetStreamSource<false>)
PINYON_UI4_PASSIVE_PRE(82D11CA0, ObserveSetIndices<false>)
PINYON_UI4_DRAW_ELIDABLE(82D12538, ObserveDrawIndexedPrimitive<false>)
PINYON_UI4_DRAW_ELIDABLE(82D12580, ObserveDrawPrimitive<false>)
PINYON_UI4_DRAW_ELIDABLE(82D125C0, ObserveDrawMesh<false>)
PINYON_UI4_DRAW_ELIDABLE(82D13470, ObserveDrawText<false>)
PINYON_UI4_PASSIVE_PRE(82D132D8, ObserveDrawTextComplete<false>)
PINYON_UI4_PASSIVE_PRE(8249B698, ObserveResetLights<false>)
PINYON_UI4_PASSIVE_POST(824960B0, ObserveAddLightPost<false>)
PINYON_UI4_PASSIVE_PRE(82D125F8, ObserveSetMaterial<false>)
PINYON_UI4_PASSIVE_PRE(82D12810, ObserveSetTexture<false>)
PINYON_UI4_PASSIVE_PRE(824254D0, ObserveClearTexture<false>)
PINYON_UI4_PASSIVE_PRE(8241CE48, ObserveClearTextures<false>)
PINYON_UI4_PASSIVE_PRE(82425598, ObserveSetTextureColorOp<false>)
PINYON_UI4_PASSIVE_PRE(82492840, ObserveSetTextureAlphaOp<false>)
PINYON_UI4_PASSIVE_PRE(82D12A18, ObserveSetTextureSaturation<false>)
PINYON_UI4_PASSIVE_PRE(82D12A90, ObserveSetTextureTransform<false>)
PINYON_UI4_PASSIVE_POST(824AAC78, ObserveSetWorldPost<false>)
PINYON_UI4_PASSIVE_POST(8249FEE0, ObserveSetViewPost<false>)
PINYON_UI4_PASSIVE_POST(824A0080, ObserveSetProjPost<false>)
PINYON_UI4_PASSIVE_POST(8249EF40, ObserveSetViewportPost<false>)

// ---- Command-Group 12-Slot Ring Lifecycle ([55..57]) ----
PINYON_UI4_PASSIVE_PRE(8249E800, ObserveBeginCommandGroup)
PINYON_UI4_PASSIVE_PRE(824198A8, ObserveEndCommandGroup)

// Replay command group AFTER __imp__sub_824A1E40 waits on slot semaphore (sub_82419270),
// reading slot_idx beforehand because __imp__sub_824A1E40 advances *(this+1884).
extern "C" REX_FUNC(__imp__sub_824A1E40);
extern "C" REX_FUNC(sub_824A1E40) {
  auto& ui4 = ::pinyon_shift::native_renderer::ui4_bridge::Ui4PassiveBridge::Instance();
  const bool capture = ui4.IsCaptureEnabled();
  uint32_t slot_idx = 0u;
  if (capture) {
    slot_idx = ::pinyon_shift::guest_native::ui4_passive::ReadPlayCommandGroupSlot(ctx, base);
  }
  __imp__sub_824A1E40(ctx, base);
  if (capture) {
    ::pinyon_shift::guest_native::ui4_passive::ReplayCommandGroupSlot(slot_idx);
  }
}

// ---- CFixedFunctionRendererX360 *Command Deferred Bank ([62..99]) ----
PINYON_UI4_PASSIVE_PRE(824A2148, ObserveBeginRender<true>)
PINYON_UI4_PASSIVE_PRE(82D11DB8, ObserveEndRender<true>)
PINYON_UI4_PASSIVE_PRE(82D11DE8, ObserveSetRenderState<true>)
PINYON_UI4_PASSIVE_PRE(824801E8, ObserveSetRenderState<true>)
PINYON_UI4_PASSIVE_PRE(82D11E10, ObserveSetSamplerState<true>)
PINYON_UI4_PASSIVE_PRE(82438390, ObserveSetSamplerState<true>)
PINYON_UI4_PASSIVE_PRE(82480210, ObserveSetAlphaBlendData<true>)
PINYON_UI4_PASSIVE_PRE(82D11F50, ObserveSetStreamSourceRes<true>)
PINYON_UI4_PASSIVE_PRE(82D11E28, ObserveSetStreamSource<true>)
PINYON_UI4_PASSIVE_PRE(82D11E78, ObserveSetIndices<true>)
PINYON_UI4_DRAW_ELIDABLE(82D12B10, ObserveDrawIndexedPrimitive<true>)
PINYON_UI4_DRAW_ELIDABLE(82D12B60, ObserveDrawPrimitive<true>)
PINYON_UI4_DRAW_ELIDABLE(8243BA38, ObserveDrawMesh<true>)
PINYON_UI4_DRAW_ELIDABLE(82D13500, ObserveDrawText<true>)
PINYON_UI4_PASSIVE_PRE(82480070, ObserveDrawTextComplete<true>)
PINYON_UI4_PASSIVE_PRE(8241D260, ObserveResetLights<true>)
PINYON_UI4_PASSIVE_POST(82420F10, ObserveAddLightPost<true>)
PINYON_UI4_PASSIVE_PRE(8247C6C8, ObserveSetMaterial<true>)
PINYON_UI4_PASSIVE_PRE(824742B8, ObserveSetTexture<true>)
PINYON_UI4_PASSIVE_PRE(82497A28, ObserveClearTexture<true>)
PINYON_UI4_PASSIVE_PRE(82D11B38, ObserveClearTextures<true>)
PINYON_UI4_PASSIVE_PRE(824387D8, ObserveSetTextureColorOp<true>)
PINYON_UI4_PASSIVE_PRE(82438628, ObserveSetTextureAlphaOp<true>)
PINYON_UI4_PASSIVE_PRE(82438298, ObserveSetTextureSaturation<true>)
PINYON_UI4_PASSIVE_PRE(82438310, ObserveSetTextureTransform<true>)
PINYON_UI4_PASSIVE_POST(8247FFE0, ObserveSetWorldPost<true>)
PINYON_UI4_PASSIVE_POST(8249FE10, ObserveSetViewPost<true>)
PINYON_UI4_PASSIVE_POST(8249FFB0, ObserveSetProjPost<true>)
PINYON_UI4_PASSIVE_POST(82419208, ObserveSetViewportPost<true>)

// ---- COverlayRenderer (TU4 VT 0x8223C5BC) ----
PINYON_UI4_PASSIVE_PRE(82D107D0, ObserveOverlayRecordBegin)
PINYON_UI4_PASSIVE_PRE(82D10108, ObserveOverlayRecordEnd)
PINYON_UI4_PASSIVE_PRE(82D10908, ObserveOverlayPlayCmdBuf)
PINYON_UI4_DRAW_ELIDABLE(82D0FDB0, ObserveOverlayLine)
PINYON_UI4_DRAW_ELIDABLE(82D10490, ObserveOverlayQuad)
PINYON_UI4_DRAW_ELIDABLE(82D0FF90, ObserveOverlayCircle)
PINYON_UI4_DRAW_ELIDABLE(82D0F1F0, ObserveOverlayRoundedLine)
PINYON_UI4_DRAW_ELIDABLE(82D10DC0, ObserveOverlayLineStrip)

// ---- CMapRenderDevice Virtual-Method Passive Hooks (Render ABI v29, bctrl) ----
PINYON_UI4_PASSIVE_POST(82496FD8, ObserveMapDevBeginRenderPost)
PINYON_UI4_PASSIVE_PRE(82479FD0, ObserveMapDevBeginBatch)
PINYON_UI4_DRAW_ELIDABLE(8243EE48, ObserveMapDevFlushChunks)
PINYON_UI4_PASSIVE_PRE(82429538, ObserveMapDevEndBatch)
PINYON_UI4_PASSIVE_PRE(8241AED0, ObserveMapDevEndRender)

// ---- Bounded Custom Renderers & Offscreen RTTs ----
PINYON_UI4_PASSIVE_POST(82F2B870, ObserveWmvMovieRenderFramePost)
PINYON_UI4_DRAW_ELIDABLE(82F29908, ObserveWmvRenderToTexturePre)
extern "C" REX_FUNC(__imp__sub_826E22A8);
extern "C" REX_FUNC(sub_826E22A8) {
  auto& ui4 = ::pinyon_shift::native_renderer::ui4_bridge::Ui4PassiveBridge::Instance();
  if (ui4.IsCaptureEnabled()) {
    if (ctx.r4.s32 == 0) {
      ::pinyon_shift::guest_native::ui4_passive::ObserveMapRenderer(ctx, base);
    }
    if (ui4.ShouldElideXenosUi4Draw()) {
      ::pinyon_shift::guest_native::ui4_passive::ResetMapRendererElidedState(
          ctx.r3.u32, ctx.r4.s32, base);
      return;
    }
  }
  __imp__sub_826E22A8(ctx, base);
}
PINYON_UI4_PASSIVE_PRE(826E30D8, ObserveMapRendererInline)
// TU4 CLoadingScreen::Render (sub_82614678): under Zero-Xenos UI4 elision,
// skip direct D3D9/Xenos draw calls and execute ONLY sub_82610458(renderer)
// so the loading deadline/timer advances cleanly with zero Xenos draws.
extern "C" REX_FUNC(__imp__sub_82610458);
extern "C" REX_FUNC(__imp__sub_82614678);
extern "C" REX_FUNC(sub_82614678) {
  auto& ui4 = ::pinyon_shift::native_renderer::ui4_bridge::Ui4PassiveBridge::Instance();
  if (ui4.IsCaptureEnabled() && ui4.ShouldElideXenosUi4Draw()) {
    const uint64_t saved_lr = ctx.lr;
    __imp__sub_82610458(ctx, base);
    ctx.lr = saved_lr;
    return;
  }
  __imp__sub_82614678(ctx, base);
}
PINYON_UI4_PASSIVE_PRE(826DF860, ObserveMovieRenderer)
extern "C" REX_FUNC(__imp__sub_824CEAB0);
extern "C" REX_FUNC(__imp__sub_82729468);
extern "C" REX_FUNC(sub_82729468) {
  auto& ui4 = ::pinyon_shift::native_renderer::ui4_bridge::Ui4PassiveBridge::Instance();
  if (ui4.IsCaptureEnabled()) {
    ::pinyon_shift::guest_native::ui4_passive::ObservePresentationRtt(ctx, base);
    if (ui4.ShouldElideXenosUi4Draw()) {
#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
      const uint32_t r5_va = ctx.r5.u32;
      const uint32_t r6_va = ctx.r6.u32;
      if (::pinyon_shift::guest_native::ui4_passive::TryExecuteNativeThumbnailRtt(ctx, base)) {
        const uint64_t saved_r3 = ctx.r3.u64;
        ctx.r3.u64 = r5_va;
        __imp__sub_824CEAB0(ctx, base);
        ctx.r3.u64 = r6_va;
        __imp__sub_824CEAB0(ctx, base);
        ctx.r3.u64 = saved_r3;
        return;
      }
      // Fail loudly: do not silently fall through to Xenos when native thumbnail elision fails.
      REXLOG_ERROR("[UI4_THUMB_NATIVE] ERROR aborted Xenos fallback under ui4_native_elide=true");
#endif
      return;
    }
  }
  __imp__sub_82729468(ctx, base);
}
// ILiveryVisitor::VisitLeaf thunk (TU4 sub_82D5DE90 -> sub_82D5DA68).
extern "C" REX_FUNC(__imp__sub_82D5DE90);
extern "C" REX_FUNC(sub_82D5DE90) {
  if (::pinyon_shift::guest_native::ui4_passive::HandleNativeLiveryVisitLeaf(ctx, base)) {
    ctx.r3.u64 = ctx.r4.u64;
    __imp__sub_824CEAB0(ctx, base);
    return;
  }
  __imp__sub_82D5DE90(ctx, base);
}

// Virtual-method hooks on all 5 CLiveryRenderManager entries.
extern "C" REX_FUNC(__imp__sub_82D5DEE0);
extern "C" REX_FUNC(sub_82D5DEE0) {
  auto& ui4 = ::pinyon_shift::native_renderer::ui4_bridge::Ui4PassiveBridge::Instance();
  if (ui4.IsCaptureEnabled() && ui4.ShouldElideXenosUi4Draw()) {
    ::pinyon_shift::guest_native::ui4_passive::ExecuteElidedLiveryVector(ctx, base, ctx.r3.u32 + 4u);
    return;
  }
  bool any_dirty = false;
  if (ui4.IsCaptureEnabled()) {
    ::pinyon_shift::guest_native::ui4_passive::ObserveLiveryRender(ctx, base);
    any_dirty = ::pinyon_shift::guest_native::ui4_passive::ObserveLiveryJobVector(
        "82D5DEE0", ctx.r3.u32 + 4u, base);
  }
  __imp__sub_82D5DEE0(ctx, base);
  if (any_dirty) {
    ::pinyon_shift::native_renderer::forzatech_bridge::NotifyGuestLiveryBakeCompleted();
  }
}

extern "C" REX_FUNC(__imp__sub_82D5DF78);
extern "C" REX_FUNC(sub_82D5DF78) {
  auto& ui4 = ::pinyon_shift::native_renderer::ui4_bridge::Ui4PassiveBridge::Instance();
  if (ui4.IsCaptureEnabled() && ui4.ShouldElideXenosUi4Draw()) {
    ::pinyon_shift::guest_native::ui4_passive::ExecuteElidedLiveryVector(ctx, base,
                                                                         ctx.r3.u32 + 40u);
    return;
  }
  bool any_dirty = false;
  if (ui4.IsCaptureEnabled()) {
    any_dirty = ::pinyon_shift::guest_native::ui4_passive::ObserveLiveryJobVector(
        "82D5DF78", ctx.r3.u32 + 40u, base);
  }
  __imp__sub_82D5DF78(ctx, base);
  if (any_dirty) {
    ::pinyon_shift::native_renderer::forzatech_bridge::NotifyGuestLiveryBakeCompleted();
  }
}

extern "C" REX_FUNC(__imp__sub_82D5E020);
extern "C" REX_FUNC(sub_82D5E020) {
  auto& ui4 = ::pinyon_shift::native_renderer::ui4_bridge::Ui4PassiveBridge::Instance();
  if (ui4.IsCaptureEnabled() && ui4.ShouldElideXenosUi4Draw()) {
    ::pinyon_shift::guest_native::ui4_passive::ExecuteElidedLiverySingle(
        ctx, base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
    return;
  }
  bool any_dirty = false;
  if (ui4.IsCaptureEnabled()) {
    uint32_t key = 0u;
    if (::pinyon_shift::guest_native::ui4_passive::SafeHostPtr(base, ctx.r4.u32, 4u) != nullptr) {
      key = ::pinyon_shift::guest_native::ui4_passive::LoadBe32(base, ctx.r4.u32);
    }
    any_dirty = ::pinyon_shift::guest_native::ui4_passive::ObserveLiveryJobVector(
        "82D5E020", ctx.r3.u32 + 4u, base, key);
  }
  __imp__sub_82D5E020(ctx, base);
  if (any_dirty) {
    ::pinyon_shift::native_renderer::forzatech_bridge::NotifyGuestLiveryBakeCompleted();
  }
}

extern "C" REX_FUNC(__imp__sub_82D5E0B0);
extern "C" REX_FUNC(sub_82D5E0B0) {
  auto& ui4 = ::pinyon_shift::native_renderer::ui4_bridge::Ui4PassiveBridge::Instance();
  const bool capture = ui4.IsCaptureEnabled();
  if (capture && ui4.ShouldElideXenosUi4Draw()) {
    ::pinyon_shift::guest_native::ui4_passive::ExecuteElidedLiverySingle(
        ctx, base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, /*use_node_lookup=*/true,
        /*call_mgr_cb=*/true);
    return;
  }
  if (capture) {
    ::pinyon_shift::guest_native::ui4_passive::LogLiveryCall("82D5E0B0", ctx.r3.u32, ctx.r4.u32,
                                                             ctx.r5.u32);
  }
  __imp__sub_82D5E0B0(ctx, base);
  if (capture) {
    ::pinyon_shift::native_renderer::forzatech_bridge::NotifyGuestLiveryBakeCompleted();
  }
}

extern "C" REX_FUNC(__imp__sub_82D5B308);
extern "C" REX_FUNC(sub_82D5B308) {
  auto& ui4 = ::pinyon_shift::native_renderer::ui4_bridge::Ui4PassiveBridge::Instance();
  const bool capture = ui4.IsCaptureEnabled();
  if (capture && ui4.ShouldElideXenosUi4Draw()) {
    ::pinyon_shift::guest_native::ui4_passive::ExecuteElidedLiverySingle(
        ctx, base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, /*use_node_lookup=*/true,
        /*call_mgr_cb=*/false);
    return;
  }
  if (capture) {
    ::pinyon_shift::guest_native::ui4_passive::LogLiveryCall("82D5B308", ctx.r3.u32, ctx.r4.u32,
                                                             ctx.r5.u32);
  }
  __imp__sub_82D5B308(ctx, base);
  if (capture) {
    ::pinyon_shift::native_renderer::forzatech_bridge::NotifyGuestLiveryBakeCompleted();
  }
}

PINYON_UI4_PASSIVE_PRE(82536CB8, ObserveThumbnailShotStart)
PINYON_UI4_DRAW_ELIDABLE(82D0D140, ObserveSimpleModelDraw)

void PinyonShiftUi4DigitalGaugePassBegin(PPCContext& /*ctx*/, uint8_t* base, PPCRegister& r31) {
  ::pinyon_shift::guest_native::ui4_passive::BeginDigitalGaugeOffscreenPass(base, r31.u32);
}

void PinyonShiftUi4DigitalGaugePassEnd() {
  ::pinyon_shift::guest_native::ui4_passive::EndDigitalGaugeOffscreenPass();
}

// Render-thread deferred executor thunk for TU4 sub_824A9AF8 (vt[20/4](scene_idx, flag)):
// Exhaustive TU4 caller audit confirms scene_idx == 3 is invoked exclusively by
// sub_824B0310 (0x824B049C) to open the offscreen CDigitalGauge RTT render window on the
// render thread. All immediate CFixedFunctionRendererX360 draws for the gauge execute on
// this same thread between sub_825F2838(scene=3) and sub_825F2850(scene=3, d3d_tex).
// Main HUD/menu scenes use scene_idx in {1, 2, 4, 5}.
extern "C" REX_FUNC(__imp__sub_825F2838);
extern "C" REX_FUNC(sub_825F2838) {
  auto& ui4 = ::pinyon_shift::native_renderer::ui4_bridge::Ui4PassiveBridge::Instance();
  if (ui4.IsCaptureEnabled() &&
      ::pinyon_shift::guest_native::ui4_passive::SafeHostPtr(base, ctx.r4.u32, 12u) != nullptr) {
    const uint32_t scene_idx =
        ::pinyon_shift::guest_native::ui4_passive::LoadBe32(base, ctx.r4.u32 + 4u);
    if (scene_idx == 3u) {
      ::pinyon_shift::guest_native::ui4_passive::ResetDigitalGaugeOffscreenPass();
      ::pinyon_shift::guest_native::ui4_passive::BeginOffscreenSceneRenderPass(base, 0u,
                                                                               scene_idx);
    } else {
      ::pinyon_shift::guest_native::ui4_passive::ResetDigitalGaugeOffscreenPass();
    }
  }
  __imp__sub_825F2838(ctx, base);
}

// Render-thread deferred executor thunk for TU4 sub_82415578 (vt[32/4](scene_idx, d3d_tex)):
// sub_825F2950 queues CParams { +4: u32 scene_idx, +8: u32 d3d_tex } from the UI update thread,
// and the render thread invokes sub_825F2850 indirectly via bctrl to close & resolve the
// offscreen CDigitalGauge RTT pass (scene_idx == 3, non-null d3d_tex).
extern "C" REX_FUNC(__imp__sub_825F2850);
extern "C" REX_FUNC(sub_825F2850) {
  auto& ui4 = ::pinyon_shift::native_renderer::ui4_bridge::Ui4PassiveBridge::Instance();
  bool close_offscreen = false;
  if (ui4.IsCaptureEnabled() &&
      ::pinyon_shift::guest_native::ui4_passive::SafeHostPtr(base, ctx.r4.u32, 12u) != nullptr) {
    const uint32_t scene_idx =
        ::pinyon_shift::guest_native::ui4_passive::LoadBe32(base, ctx.r4.u32 + 4u);
    const uint32_t d3d_tex =
        ::pinyon_shift::guest_native::ui4_passive::LoadBe32(base, ctx.r4.u32 + 8u);
    if (scene_idx == 3u || d3d_tex >= 0x10000u) {
      close_offscreen = true;
    }
  }
  __imp__sub_825F2850(ctx, base);
  if (close_offscreen) {
    ::pinyon_shift::guest_native::ui4_passive::ResetDigitalGaugeOffscreenPass();
  }
}

#endif  // PINYON_SHIFT_TITLE_UPDATE_V4
