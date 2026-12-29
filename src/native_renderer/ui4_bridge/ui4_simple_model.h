#pragma once

// Pure TU4-verified math and vertex expansion helpers for CSimpleModelRenderer::Draw
// (sub_82D0D140, vt 0x82001B54 [12]), which renders UI4 CUSTREND_MODELRENDERER
// vector vinyl/decal .carbin models (e.g. 508_C_LIV_VINYL_SELECT 8x5 grid) via
// the RenderSimpleModel shader matching SHIFT_UI4_CMD_DRAW_OVERLAY.

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace pinyon_shift::native_renderer::ui4_bridge {

struct SimpleModelTransformParams {
  float world[16]{
      1.0f, 0.0f, 0.0f, 0.0f,
      0.0f, 1.0f, 0.0f, 0.0f,
      0.0f, 0.0f, 1.0f, 0.0f,
      0.0f, 0.0f, 0.0f, 1.0f,
  };
  float view[16]{
      1.0f, 0.0f, 0.0f, 0.0f,
      0.0f, 1.0f, 0.0f, 0.0f,
      0.0f, 0.0f, 1.0f, 0.0f,
      0.0f, 0.0f, 0.0f, 1.0f,
  };
  float proj[16]{
      1.0f, 0.0f, 0.0f, 0.0f,
      0.0f, 1.0f, 0.0f, 0.0f,
      0.0f, 0.0f, 1.0f, 0.0f,
      0.0f, 0.0f, 0.0f, 1.0f,
  };
  float fit_scale[3]{1.0f, 1.0f, 1.0f};
  float aabb_min[3]{0.0f, 0.0f, 0.0f};
  float aabb_max[3]{1.0f, 1.0f, 1.0f};
  bool fit_to_bounds = false;
  float vp_w = 1280.0f;
  float vp_h = 720.0f;
};

namespace simple_model_detail {

inline uint32_t ReadBeU32(const uint8_t* p) noexcept {
  uint32_t v = 0u;
  std::memcpy(&v, p, sizeof(v));
  return std::byteswap(v);
}

inline float ReadBeF32(const uint8_t* p) noexcept {
  return std::bit_cast<float>(ReadBeU32(p));
}

inline void MulMat4Col(const float a[16], const float b[16], float out[16]) noexcept {
  for (int c = 0; c < 4; ++c) {
    for (int r = 0; r < 4; ++r) {
      out[c * 4 + r] = a[0 * 4 + r] * b[c * 4 + 0] +
                       a[1 * 4 + r] * b[c * 4 + 1] +
                       a[2 * 4 + r] * b[c * 4 + 2] +
                       a[3 * 4 + r] * b[c * 4 + 3];
    }
  }
}

inline void WriteOverlayVertex32(const uint8_t* vb_be, uint32_t vb_stride, uint32_t vtx_idx,
                                 uint8_t* dst) noexcept {
  const uint8_t* sv = vb_be + static_cast<size_t>(vtx_idx) * vb_stride;
  const float px = ReadBeF32(sv + 0u);
  const float py = ReadBeF32(sv + 4u);
  const float pz = ReadBeF32(sv + 8u);
  const float u = (vb_stride >= 20u) ? ReadBeF32(sv + 12u) : 0.0f;
  const float v = (vb_stride >= 20u) ? ReadBeF32(sv + 16u) : 0.0f;
  const uint32_t argb = (vb_stride >= 36u) ? ReadBeU32(sv + 32u) : 0xFFFFFFFFu;
  std::memcpy(dst + 0u, &px, 4u);
  std::memcpy(dst + 4u, &py, 4u);
  std::memcpy(dst + 8u, &pz, 4u);
  std::memcpy(dst + 12u, &argb, 4u);
  std::memcpy(dst + 16u, &u, 4u);
  std::memcpy(dst + 20u, &v, 4u);
  std::memset(dst + 24u, 0, 8u);
}

inline uint32_t ReadLeIndex(const uint8_t* ib_le, uint32_t pos, bool index32) noexcept {
  if (index32) {
    uint32_t idx = 0u;
    std::memcpy(&idx, ib_le + static_cast<size_t>(pos) * 4u, 4u);
    return idx;
  }
  uint16_t idx = 0u;
  std::memcpy(&idx, ib_le + static_cast<size_t>(pos) * 2u, 2u);
  return idx;
}

}  // namespace simple_model_detail

// Exact TU4 CSimpleModelRenderer::Draw (sub_82D0D140) dominant-axis fit-to-bounds scale.
// Folded PPC threshold constant at 0x8200DA08 is 1.0e-8f.
inline float ComputeSimpleModelFitScale(const float aabb_min[3], const float aabb_max[3],
                                        const float fit_scale[3], bool fit_to_bounds) noexcept {
  if (!fit_to_bounds) return 1.0f;
  const float dx = aabb_max[0] - aabb_min[0];
  const float dy = aabb_max[1] - aabb_min[1];
  const float dz = aabb_max[2] - aabb_min[2];
  int axis = 2;
  float extent = dz;
  if (dx >= dy && dx >= dz) {
    axis = 0;
    extent = dx;
  } else if (dy >= dx && dy >= dz) {
    axis = 1;
    extent = dy;
  }
  if (std::fabs(extent) <= 1.0e-8f) return 1.0f;
  return fit_scale[axis] / extent;
}

// Computes exact column-major WVP for GLSL `u.transform * vec4(in_pos, 1.0)`:
//   eff_world = Scale(s, s, s) * world   (basis rows [0..11] scaled, translation [12..15] untouched)
//   proj_vk   = T(+1/vp_w, -1/vp_h) * proj (cancels Xbox 360 D3D9 half-pixel center offset)
//   out_wvp   = proj_vk * (view * eff_world)
inline void ComputeSimpleModelWvp(const SimpleModelTransformParams& p, float out_wvp[16]) noexcept {
  const float s = ComputeSimpleModelFitScale(p.aabb_min, p.aabb_max, p.fit_scale, p.fit_to_bounds);
  float eff_world[16]{};
  for (int i = 0; i < 12; ++i) eff_world[i] = p.world[i] * s;
  for (int i = 12; i < 16; ++i) eff_world[i] = p.world[i];

  float proj_vk[16]{};
  std::memcpy(proj_vk, p.proj, sizeof(proj_vk));
  if (p.vp_w > 1.0f && p.vp_h > 1.0f) {
    const float sx = 1.0f / p.vp_w;
    const float sy = -1.0f / p.vp_h;
    for (int c = 0; c < 4; ++c) {
      const float w_row = p.proj[c * 4 + 3];
      proj_vk[c * 4 + 0] = p.proj[c * 4 + 0] + sx * w_row;
      proj_vk[c * 4 + 1] = p.proj[c * 4 + 1] + sy * w_row;
    }
  }

  float wv[16]{};
  simple_model_detail::MulMat4Col(p.view, eff_world, wv);
  simple_model_detail::MulMat4Col(proj_vk, wv, out_wvp);
}

// Unpacks host-endian 0xAARRGGBB (from LoadBe32 on guest big-endian D3DCOLOR) to {R, G, B, A}.
inline void UnpackGuestArgbBeToRgba(uint32_t argb_host_order, float out_rgba[4]) noexcept {
  constexpr float kInv255 = 1.0f / 255.0f;
  out_rgba[0] = static_cast<float>((argb_host_order >> 16u) & 0xFFu) * kInv255;
  out_rgba[1] = static_cast<float>((argb_host_order >> 8u) & 0xFFu) * kInv255;
  out_rgba[2] = static_cast<float>(argb_host_order & 0xFFu) * kInv255;
  out_rgba[3] = static_cast<float>((argb_host_order >> 24u) & 0xFFu) * kInv255;
}

// Expands indexed guest SimpleModelDecl BE vertices into 32-byte LE overlay TRIANGLELIST vertices:
//   +0  float3 pos
//   +12 uint32 argb (host-endian D3DCOLOR 0xAARRGGBB)
//   +16 float2 uv
//   +24 uint64 pad (0)
// Supports Xbox 360 Xenos PrimitiveType: 4/8 (TRIANGLELIST/RECTLIST),
// 5 (kTriangleFan), and 6 (kTriangleStrip) — NOTE: X360 swaps 5/6 vs PC D3D9!
// Returns false loudly on invalid stride, unsupported prim_type, or out-of-bounds index.
inline bool ExpandSimpleModelIndexedToOverlay32(const uint8_t* vb_be, size_t vb_bytes,
                                                uint32_t vb_stride, const uint8_t* ib_le,
                                                uint32_t index_count, bool index32,
                                                uint32_t prim_type,
                                                std::vector<uint8_t>& out_overlay_vb,
                                                uint32_t& out_vertex_count) {
  out_overlay_vb.clear();
  out_vertex_count = 0u;
  if (vb_be == nullptr || ib_le == nullptr || vb_stride < 12u || index_count < 3u) {
    return false;
  }
  const size_t max_verts = vb_bytes / static_cast<size_t>(vb_stride);
  if (max_verts == 0u) return false;

  auto emit_tri = [&](uint32_t i0, uint32_t i1, uint32_t i2) -> bool {
    if (i0 >= max_verts || i1 >= max_verts || i2 >= max_verts) return false;
    const size_t base = out_overlay_vb.size();
    out_overlay_vb.resize(base + 96u);
    simple_model_detail::WriteOverlayVertex32(vb_be, vb_stride, i0, out_overlay_vb.data() + base);
    simple_model_detail::WriteOverlayVertex32(vb_be, vb_stride, i1,
                                               out_overlay_vb.data() + base + 32u);
    simple_model_detail::WriteOverlayVertex32(vb_be, vb_stride, i2,
                                               out_overlay_vb.data() + base + 64u);
    out_vertex_count += 3u;
    return true;
  };

  const uint32_t kResetIdx = index32 ? 0xFFFFFFFFu : 0xFFFFu;

  if (prim_type == 4u || prim_type == 8u) {
    const uint32_t tri_count = index_count / 3u;
    out_overlay_vb.reserve(static_cast<size_t>(tri_count) * 96u);
    for (uint32_t t = 0u; t < tri_count; ++t) {
      const uint32_t i0 = simple_model_detail::ReadLeIndex(ib_le, t * 3u + 0u, index32);
      const uint32_t i1 = simple_model_detail::ReadLeIndex(ib_le, t * 3u + 1u, index32);
      const uint32_t i2 = simple_model_detail::ReadLeIndex(ib_le, t * 3u + 2u, index32);
      if (i0 == kResetIdx || i1 == kResetIdx || i2 == kResetIdx) continue;
      if (!emit_tri(i0, i1, i2)) {
        out_overlay_vb.clear();
        out_vertex_count = 0u;
        return false;
      }
    }
    return out_vertex_count > 0u;
  }

  // Xbox 360 Xenos PrimitiveType (xenos.h): kTriangleStrip = 0x06.
  if (prim_type == 6u) {
    out_overlay_vb.reserve(static_cast<size_t>(index_count - 2u) * 96u);
    uint32_t strip_len = 0u;
    uint32_t prev0 = 0u;
    uint32_t prev1 = 0u;
    for (uint32_t p = 0u; p < index_count; ++p) {
      const uint32_t idx = simple_model_detail::ReadLeIndex(ib_le, p, index32);
      if (idx == kResetIdx) {
        strip_len = 0u;
        continue;
      }
      if (strip_len == 0u) {
        prev0 = idx;
        strip_len = 1u;
      } else if (strip_len == 1u) {
        prev1 = idx;
        strip_len = 2u;
      } else {
        if (prev0 != prev1 && prev1 != idx && prev0 != idx) {
          const bool ok = ((strip_len & 1u) == 0u) ? emit_tri(prev0, prev1, idx)
                                                   : emit_tri(prev1, prev0, idx);
          if (!ok) {
            out_overlay_vb.clear();
            out_vertex_count = 0u;
            return false;
          }
        }
        prev0 = prev1;
        prev1 = idx;
        ++strip_len;
      }
    }
    return out_vertex_count > 0u;
  }

  // Xbox 360 Xenos PrimitiveType (xenos.h): kTriangleFan = 0x05.
  if (prim_type == 5u) {
    out_overlay_vb.reserve(static_cast<size_t>(index_count - 2u) * 96u);
    uint32_t fan_len = 0u;
    uint32_t anchor = 0u;
    uint32_t prev = 0u;
    for (uint32_t p = 0u; p < index_count; ++p) {
      const uint32_t idx = simple_model_detail::ReadLeIndex(ib_le, p, index32);
      if (idx == kResetIdx) {
        fan_len = 0u;
        continue;
      }
      if (fan_len == 0u) {
        anchor = idx;
        fan_len = 1u;
      } else if (fan_len == 1u) {
        prev = idx;
        fan_len = 2u;
      } else {
        if (anchor != prev && prev != idx && anchor != idx) {
          if (!emit_tri(anchor, prev, idx)) {
            out_overlay_vb.clear();
            out_vertex_count = 0u;
            return false;
          }
        }
        prev = idx;
        ++fan_len;
      }
    }
    return out_vertex_count > 0u;
  }

  return false;
}

}  // namespace pinyon_shift::native_renderer::ui4_bridge
