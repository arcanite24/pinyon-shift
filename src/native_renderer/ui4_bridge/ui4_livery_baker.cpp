#include "native_renderer/ui4_bridge/ui4_livery_baker.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

#include "ui/hostui/xds_texture.h"

namespace pinyon_shift::native_renderer::ui4_bridge {
namespace {

constexpr uint32_t kXenosFmt8888 = 0x06u;
constexpr uint32_t kXenosFmt8888As16 = 0x32u;
constexpr uint32_t kXenosFmtDxt1 = 0x12u;
constexpr uint32_t kXenosFmtDxt1As16 = 0x33u;
constexpr uint32_t kXenosFmtDxt5 = 0x14u;
constexpr uint32_t kXenosFmtDxt5As16 = 0x35u;
constexpr uint32_t kXenosEndian8in32 = 2u;
constexpr uint32_t kXenosTileDim = 32u;

uint32_t AlignUp(uint32_t v, uint32_t a) noexcept { return (v + (a - 1u)) & ~(a - 1u); }

float LoadBeF32(const uint8_t* p) noexcept {
  uint32_t raw = 0u;
  std::memcpy(&raw, p, sizeof(raw));
  return std::bit_cast<float>(std::byteswap(raw));
}

uint32_t ReadIndex(const uint8_t* ib_le, uint32_t i, bool idx32) noexcept {
  if (idx32) {
    uint32_t v = 0u;
    std::memcpy(&v, ib_le + size_t(i) * 4u, 4u);
    return v;
  }
  uint16_t v = 0u;
  std::memcpy(&v, ib_le + size_t(i) * 2u, 2u);
  return v;
}

bool IsRestartIndex(uint32_t idx, bool idx32) noexcept {
  return idx32 ? (idx == 0xFFFFFFFFu) : (idx == 0xFFFFu);
}

uint32_t XenosTile2D(uint32_t x, uint32_t y, uint32_t pitch_blocks, uint32_t log2_bpb) noexcept {
  const uint32_t macro = ((x >> 5) + (y >> 5) * ((pitch_blocks + 31u) >> 5)) << (log2_bpb + 7u);
  const uint32_t micro = (((x & 7u) + ((y & 6u) << 2)) << log2_bpb);
  const uint32_t offset =
      macro + ((micro & ~15u) << 1) + (micro & 15u) + ((y & 8u) << (3u + log2_bpb));
  return (((offset & ~511u) << 3) + ((offset & 448u) << 2) + (offset & 63u) + ((y & 16u) << 7) +
          (((((y & 8u) >> 2) + (x >> 3)) & 3u) << 6) + ((y & 1u) << 4u)) >>
         log2_bpb;
}

void DecodeRgb565(uint16_t c, uint8_t out[3]) noexcept {
  out[0] = uint8_t((((c >> 11) & 31u) * 255u + 15u) / 31u);
  out[1] = uint8_t((((c >> 5) & 63u) * 255u + 31u) / 63u);
  out[2] = uint8_t(((c & 31u) * 255u + 15u) / 31u);
}

float SampleBilinearChannel(const LiveryTextureRgba8& tex, float u, float v, int ch) noexcept {
  const float fu = std::clamp(u, 0.0f, 1.0f) * float(tex.width - 1u);
  const float fv = std::clamp(v, 0.0f, 1.0f) * float(tex.height - 1u);
  const uint32_t x0 = uint32_t(fu);
  const uint32_t y0 = uint32_t(fv);
  const uint32_t x1 = std::min(x0 + 1u, tex.width - 1u);
  const uint32_t y1 = std::min(y0 + 1u, tex.height - 1u);
  const float tx = fu - float(x0);
  const float ty = fv - float(y0);
  auto px = [&](uint32_t x, uint32_t y) {
    return float(tex.pixels[(size_t(y) * tex.width + x) * 4u + size_t(ch)]) * (1.0f / 255.0f);
  };
  const float c0 = px(x0, y0) + (px(x1, y0) - px(x0, y0)) * tx;
  const float c1 = px(x0, y1) + (px(x1, y1) - px(x0, y1)) * tx;
  return c0 + (c1 - c0) * ty;
}

float Edge(float ax, float ay, float bx, float by, float px, float py) noexcept {
  return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

}  // namespace

float LiverySrgbToLinear(float c) noexcept {
  c = std::clamp(c, 0.0f, 1.0f);
  if (c <= 0.04045f) return c * 0.07739938f;
  return std::pow((c + 0.055f) * 0.9478673f, 2.4f);
}

uint8_t LiveryLinearToSrgbByte(float c) noexcept {
  c = std::clamp(c, 0.0f, 1.0f);
  const float s = (c <= 0.0031308f) ? (c * 12.92f) : (1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f);
  return uint8_t(std::lround(std::clamp(s, 0.0f, 1.0f) * 255.0f));
}

bool BuildLiveryLeafTriangles(const uint8_t* vb_be, size_t vb_bytes, uint32_t vb_stride,
                            const uint8_t* ib_le, uint32_t index_count, bool idx32,
                            uint32_t prim_type, const float mvp[16],
                            std::vector<LiveryVertex>& out_tris) noexcept {
  out_tris.clear();
  if (!vb_be || !ib_le || !mvp || vb_stride < 12u || index_count < 3u) return false;
  const size_t max_verts = vb_bytes / vb_stride;
  auto emit_vtx = [&](uint32_t idx) -> bool {
    if (size_t(idx) >= max_verts) return false;
    const uint8_t* vp = vb_be + size_t(idx) * vb_stride;
    const float px = LoadBeF32(vp + 0u);
    const float py = LoadBeF32(vp + 4u);
    const float pz = LoadBeF32(vp + 8u);
    LiveryVertex lv{};
    lv.clip_x = px * mvp[0] + py * mvp[4] + pz * mvp[8] + mvp[12];
    lv.clip_y = px * mvp[1] + py * mvp[5] + pz * mvp[9] + mvp[13];
    lv.clip_z = px * mvp[2] + py * mvp[6] + pz * mvp[10] + mvp[14];
    lv.clip_w = px * mvp[3] + py * mvp[7] + pz * mvp[11] + mvp[15];
    if (vb_stride >= 20u) {
      lv.u = LoadBeF32(vp + 12u);
      lv.v = LoadBeF32(vp + 16u);
    }
    if (vb_stride >= 36u) {
      lv.alpha = float(vp[32u]) * (1.0f / 255.0f);  // BE ARGB byte 0 = alpha
    } else {
      lv.alpha = 1.0f;
    }
    out_tris.push_back(lv);
    return true;
  };
  auto emit_tri = [&](uint32_t i0, uint32_t i1, uint32_t i2) -> bool {
    return emit_vtx(i0) && emit_vtx(i1) && emit_vtx(i2);
  };

  if (prim_type == 4u) {  // D3DPT_TRIANGLELIST
    for (uint32_t i = 0u; i + 2u < index_count; i += 3u) {
      const uint32_t a = ReadIndex(ib_le, i, idx32);
      const uint32_t b = ReadIndex(ib_le, i + 1u, idx32);
      const uint32_t c = ReadIndex(ib_le, i + 2u, idx32);
      if (IsRestartIndex(a, idx32) || IsRestartIndex(b, idx32) || IsRestartIndex(c, idx32)) continue;
      if (!emit_tri(a, b, c)) {
        out_tris.clear();
        return false;
      }
    }
    return !out_tris.empty();
  }
  if (prim_type == 6u) {  // D3DPT_TRIANGLESTRIP
    uint32_t run = 0u;
    uint32_t prev0 = 0u, prev1 = 0u;
    for (uint32_t i = 0u; i < index_count; ++i) {
      const uint32_t idx = ReadIndex(ib_le, i, idx32);
      if (IsRestartIndex(idx, idx32)) {
        run = 0u;
        continue;
      }
      if (run >= 2u) {
        const bool odd = ((run - 2u) & 1u) != 0u;
        const bool ok = odd ? emit_tri(prev1, prev0, idx) : emit_tri(prev0, prev1, idx);
        if (!ok) {
          out_tris.clear();
          return false;
        }
      }
      prev0 = prev1;
      prev1 = idx;
      ++run;
    }
    return !out_tris.empty();
  }
  if (prim_type == 5u) {  // D3DPT_TRIANGLEFAN
    uint32_t run = 0u;
    uint32_t pivot = 0u, prev = 0u;
    for (uint32_t i = 0u; i < index_count; ++i) {
      const uint32_t idx = ReadIndex(ib_le, i, idx32);
      if (IsRestartIndex(idx, idx32)) {
        run = 0u;
        continue;
      }
      if (run == 0u) {
        pivot = idx;
      } else if (run >= 2u) {
        if (!emit_tri(pivot, prev, idx)) {
          out_tris.clear();
          return false;
        }
      }
      prev = idx;
      ++run;
    }
    return !out_tris.empty();
  }
  return false;
}

bool RasterizeLiveryLeavesPremul(const std::vector<LiveryLeafDraw>& leaves, uint32_t dst_w,
                                 uint32_t dst_h, std::vector<float>& dst_premul_rgba,
                                 uint32_t* out_written_pixels) noexcept {
  if (out_written_pixels) *out_written_pixels = 0u;
  if (dst_w == 0u || dst_h == 0u) return false;
  uint32_t written_px = 0u;
  const size_t need = size_t(dst_w) * size_t(dst_h) * 4u;
  if (dst_premul_rgba.size() != need) {
    dst_premul_rgba.assign(need, 0.0f);
  }
  for (const auto& leaf : leaves) {
    const bool use_tex =
        leaf.use_src2_texture && leaf.src2.pixels && leaf.src2.width > 0u && leaf.src2.height > 0u;
    for (size_t i = 0u; i + 2u < leaf.vertices.size(); i += 3u) {
      const auto& v0 = leaf.vertices[i + 0u];
      const auto& v1 = leaf.vertices[i + 1u];
      const auto& v2 = leaf.vertices[i + 2u];
      if (v0.clip_w <= 1e-6f || v1.clip_w <= 1e-6f || v2.clip_w <= 1e-6f) continue;
      const float sx0 = (v0.clip_x / v0.clip_w * 0.5f + 0.5f) * float(dst_w);
      const float sy0 = (0.5f - v0.clip_y / v0.clip_w * 0.5f) * float(dst_h);
      const float sx1 = (v1.clip_x / v1.clip_w * 0.5f + 0.5f) * float(dst_w);
      const float sy1 = (0.5f - v1.clip_y / v1.clip_w * 0.5f) * float(dst_h);
      const float sx2 = (v2.clip_x / v2.clip_w * 0.5f + 0.5f) * float(dst_w);
      const float sy2 = (0.5f - v2.clip_y / v2.clip_w * 0.5f) * float(dst_h);
      const float area = Edge(sx0, sy0, sx1, sy1, sx2, sy2);
      if (std::fabs(area) < 1e-6f) continue;
      const float inv_area = 1.0f / area;
      const float min_xf = std::min({sx0, sx1, sx2});
      const float max_xf = std::max({sx0, sx1, sx2});
      const float min_yf = std::min({sy0, sy1, sy2});
      const float max_yf = std::max({sy0, sy1, sy2});
      if (max_xf < 0.0f || max_yf < 0.0f || min_xf >= float(dst_w) || min_yf >= float(dst_h)) {
        continue;
      }
      const int x0 = std::max(0, int(std::floor(min_xf)));
      const int y0 = std::max(0, int(std::floor(min_yf)));
      const int x1 = std::min(int(dst_w) - 1, int(std::ceil(max_xf)));
      const int y1 = std::min(int(dst_h) - 1, int(std::ceil(max_yf)));
      for (int py = y0; py <= y1; ++py) {
        const float fy = float(py) + 0.5f;
        for (int px = x0; px <= x1; ++px) {
          const float fx = float(px) + 0.5f;
          const float w0 = Edge(sx1, sy1, sx2, sy2, fx, fy) * inv_area;
          const float w1 = Edge(sx2, sy2, sx0, sy0, fx, fy) * inv_area;
          const float w2 = 1.0f - w0 - w1;
          if (w0 < -1e-5f || w1 < -1e-5f || w2 < -1e-5f) continue;
          // Exact retail PS 0x821B1AC0.
          float a = leaf.vinyl_color[3] * (v0.alpha * w0 + v1.alpha * w1 + v2.alpha * w2);
          float r = leaf.vinyl_color[0];
          float g = leaf.vinyl_color[1];
          float b = leaf.vinyl_color[2];
          if (use_tex) {
            const float u = v0.u * w0 + v1.u * w1 + v2.u * w2;
            const float v = v0.v * w0 + v1.v * w1 + v2.v * w2;
            r = SampleBilinearChannel(leaf.src2, u, v, 0);
            g = SampleBilinearChannel(leaf.src2, u, v, 1);
            b = SampleBilinearChannel(leaf.src2, u, v, 2);
            a *= SampleBilinearChannel(leaf.src2, u, v, 3);
          }
          a = std::clamp(a, 0.0f, 1.0f);
          if (a <= 0.0f) continue;
          float* dst = dst_premul_rgba.data() + (size_t(py) * dst_w + size_t(px)) * 4u;
          const float inv_sa = 1.0f - a;
          dst[0] = r * a + dst[0] * inv_sa;
          dst[1] = g * a + dst[1] * inv_sa;
          dst[2] = b * a + dst[2] * inv_sa;
          dst[3] = a + dst[3] * inv_sa;
          ++written_px;
        }
      }
    }
  }
  if (out_written_pixels) *out_written_pixels = written_px;
  return true;
}

bool BlitSectionToLiveryAtlas(const float* src1_premul, uint32_t src_w, uint32_t src_h,
                              std::vector<float>& dst_atlas_rgba, uint32_t atlas_w,
                              uint32_t atlas_h, const LiveryBlitSectionParams& params,
                              uint32_t* out_written_pixels) noexcept {
  if (out_written_pixels) *out_written_pixels = 0u;
  if (!src1_premul || !params.mask_k8 || src_w == 0u || src_h == 0u || params.width == 0u ||
      params.height == 0u || params.mask_width == 0u || params.mask_height == 0u) {
    return false;
  }
  uint32_t written_px = 0u;
  if (params.dst_x > atlas_w || params.dst_y > atlas_h ||
      params.width > atlas_w - params.dst_x || params.height > atlas_h - params.dst_y) {
    return false;
  }
  const size_t atlas_need = size_t(atlas_w) * size_t(atlas_h) * 4u;
  if (dst_atlas_rgba.size() != atlas_need) return false;

  const bool use_edit = (params.edit_color_weight > 0.0f && params.edit_mask_k8 != nullptr);
  const bool use_stripe = (params.stripe_mask_k8 != nullptr && params.stripe_color[3] > 0.0f);
  for (uint32_t dy = 0u; dy < params.height; ++dy) {
    const uint32_t ay = params.dst_y + dy;
    const uint32_t sy = (dy * src_h) / params.height;
    const uint32_t my = (ay * params.mask_height) / atlas_h;
    for (uint32_t dx = 0u; dx < params.width; ++dx) {
      const uint32_t ax = params.dst_x + dx;
      const uint32_t sx = (dx * src_w) / params.width;
      const uint32_t mx = (ax * params.mask_width) / atlas_w;
      const float mask_w = float(params.mask_k8[size_t(my) * params.mask_width + mx]) * (1.0f / 255.0f);
      if (mask_w <= 0.0f) continue;

      const float* s1 = src1_premul + (size_t(sy) * src_w + sx) * 4u;
      float* s2 = dst_atlas_rgba.data() + (size_t(ay) * atlas_w + ax) * 4u;

      // Exact retail PS 0x821B21B8.
      float r = s1[0];
      float g = s1[1];
      float b = s1[2];
      float a = s1[3];
      if (use_stripe) {
        const float s5 = float(params.stripe_mask_k8[size_t(my) * params.mask_width + mx]) * (1.0f / 255.0f);
        const float inv_a = 1.0f - a;
        const float sw = params.stripe_color[3] * s5;
        r += (params.stripe_color[0] * s5 * sw) * inv_a;
        g += (params.stripe_color[1] * s5 * sw) * inv_a;
        b += (params.stripe_color[2] * s5 * sw) * inv_a;
        a += sw * inv_a;
      }
      if (use_edit) {
        const float s4 = float(params.edit_mask_k8[size_t(my) * params.mask_width + mx]) * (1.0f / 255.0f);
        const float ew = params.edit_color_weight * s4;
        r += (params.edit_color[0] - r) * ew;
        g += (params.edit_color[1] - g) * ew;
        b += (params.edit_color[2] - b) * ew;
        a += (ew * mask_w - a) * ew;
      }
      s2[0] = s2[0] + (r - s2[0]) * mask_w;
      s2[1] = s2[1] + (g - s2[1]) * mask_w;
      s2[2] = s2[2] + (b - s2[2]) * mask_w;
      s2[3] = s2[3] + (a - s2[3]) * mask_w;
      if (a > 0.0f) ++written_px;
    }
  }
  if (out_written_pixels) *out_written_pixels = written_px;
  return true;
}

bool CompositeLiveryOverBase(const float* livery_atlas_rgba, const float* base_rgba,
                             uint32_t width, uint32_t height, float livery_scale, bool pristine,
                             std::vector<float>& out_rgba) noexcept {
  if (!livery_atlas_rgba || !base_rgba || width == 0u || height == 0u) return false;
  const size_t n = size_t(width) * size_t(height);
  out_rgba.resize(n * 4u);
  for (size_t i = 0u; i < n; ++i) {
    const float* s1 = livery_atlas_rgba + i * 4u;
    const float* s2 = base_rgba + i * 4u;
    float* o = out_rgba.data() + i * 4u;
    if (pristine) {
      // Exact retail PS 0x821B24DC.
      const float inv_a = 1.0f - s1[3];
      o[0] = (s2[0] * s2[3]) * inv_a + s1[0] * livery_scale;
      o[1] = (s2[1] * s2[3]) * inv_a + s1[1] * livery_scale;
      o[2] = (s2[2] * s2[3]) * inv_a + s1[2] * livery_scale;
      o[3] = inv_a * s2[3] + s1[3];
    } else {
      // Exact retail PS 0x821B28BC.
      const float inv_a = 1.0f - s2[3];
      o[0] = s1[0] * livery_scale * inv_a + s2[0] * s2[3];
      o[1] = s1[1] * livery_scale * inv_a + s2[1] * s2[3];
      o[2] = s1[2] * livery_scale * inv_a + s2[2] * s2[3];
      o[3] = s2[3];
    }
  }
  return true;
}

bool UnpremultiplyAndDownsample2x(const float* src_premul, uint32_t src_w, uint32_t src_h,
                                  std::vector<uint8_t>& out_rgba8, uint32_t& out_w,
                                  uint32_t& out_h) noexcept {
  out_w = 0u;
  out_h = 0u;
  out_rgba8.clear();
  if (!src_premul || src_w < 2u || src_h < 2u) return false;
  out_w = src_w / 2u;
  out_h = src_h / 2u;
  out_rgba8.resize(size_t(out_w) * size_t(out_h) * 4u);
  for (uint32_t y = 0u; y < out_h; ++y) {
    for (uint32_t x = 0u; x < out_w; ++x) {
      float acc[4]{0.0f, 0.0f, 0.0f, 0.0f};
      for (uint32_t oy = 0u; oy < 2u; ++oy) {
        for (uint32_t ox = 0u; ox < 2u; ++ox) {
          const float* p = src_premul + (size_t(y * 2u + oy) * src_w + (x * 2u + ox)) * 4u;
          // Exact retail PS 0x821B2AAC un-premultiply before average.
          const float inv_a = (p[3] > 0.0f) ? (1.0f / p[3]) : 1.0f;
          acc[0] += (p[3] > 0.0f) ? (p[0] * inv_a) : p[0];
          acc[1] += (p[3] > 0.0f) ? (p[1] * inv_a) : p[1];
          acc[2] += (p[3] > 0.0f) ? (p[2] * inv_a) : p[2];
          acc[3] += p[3];
        }
      }
      uint8_t* d = out_rgba8.data() + (size_t(y) * out_w + x) * 4u;
      d[0] = uint8_t(std::lround(std::clamp(acc[0] * 0.25f, 0.0f, 1.0f) * 255.0f));
      d[1] = uint8_t(std::lround(std::clamp(acc[1] * 0.25f, 0.0f, 1.0f) * 255.0f));
      d[2] = uint8_t(std::lround(std::clamp(acc[2] * 0.25f, 0.0f, 1.0f) * 255.0f));
      d[3] = uint8_t(std::lround(std::clamp(acc[3] * 0.25f, 0.0f, 1.0f) * 255.0f));
    }
  }
  return true;
}

void ConvertLinearRgbaToBytes(const float* src_rgba, uint32_t width, uint32_t height,
                              bool encode_srgb, std::vector<uint8_t>& out_rgba8) noexcept {
  const size_t n = size_t(width) * size_t(height);
  out_rgba8.resize(n * 4u);
  for (size_t i = 0u; i < n; ++i) {
    const float* s = src_rgba + i * 4u;
    uint8_t* d = out_rgba8.data() + i * 4u;
    if (encode_srgb) {
      d[0] = LiveryLinearToSrgbByte(s[0]);
      d[1] = LiveryLinearToSrgbByte(s[1]);
      d[2] = LiveryLinearToSrgbByte(s[2]);
    } else {
      d[0] = uint8_t(std::lround(std::clamp(s[0], 0.0f, 1.0f) * 255.0f));
      d[1] = uint8_t(std::lround(std::clamp(s[1], 0.0f, 1.0f) * 255.0f));
      d[2] = uint8_t(std::lround(std::clamp(s[2], 0.0f, 1.0f) * 255.0f));
    }
    d[3] = uint8_t(std::lround(std::clamp(s[3], 0.0f, 1.0f) * 255.0f));
  }
}

bool ParseGuestTiledLiveryFetch(const uint32_t fetch_words[3], uint32_t& out_phys,
                               uint32_t& out_width, uint32_t& out_height, uint32_t& out_pitch,
                               uint32_t& out_fmt, uint32_t& out_bytes) noexcept {
  out_phys = out_width = out_height = out_pitch = out_fmt = out_bytes = 0u;
  if (!fetch_words) return false;
  const uint32_t f0 = fetch_words[0];
  const uint32_t f1 = fetch_words[1];
  const uint32_t f2 = fetch_words[2];
  const uint32_t tiled = (f0 >> 31u) & 1u;
  const uint32_t pitch = ((f0 >> 22u) & 0x1FFu) * kXenosTileDim;
  const uint32_t fmt = f1 & 0x3Fu;
  const uint32_t endian = (f1 >> 6u) & 3u;
  const uint32_t phys = f1 & 0x1FFFF000u;
  const uint32_t w = (f2 & 0x1FFFu) + 1u;
  const uint32_t h = ((f2 >> 13u) & 0x1FFFu) + 1u;
  if (tiled != 1u || endian != kXenosEndian8in32 ||
      (fmt != kXenosFmt8888 && fmt != kXenosFmt8888As16)) {
    return false;
  }
  if (phys == 0u || w < 32u || h < 32u || w > 2048u || h > 2048u || pitch < w) return false;
  const uint64_t bytes = uint64_t(pitch) * uint64_t(AlignUp(h, kXenosTileDim)) * 4ull;
  if (bytes == 0ull || uint64_t(phys) + bytes > 0x20000000ull) return false;
  out_phys = phys;
  out_width = w;
  out_height = h;
  out_pitch = pitch;
  out_fmt = fmt;
  out_bytes = static_cast<uint32_t>(bytes);
  return true;
}

bool PackRgba8IntoGuestTiledLivery(uint32_t width, uint32_t height, uint32_t pitch,
                                   uint32_t fmt, uint8_t* phys_dst, size_t phys_cap,
                                   const uint8_t* src_rgba8) noexcept {
  if (!phys_dst || !src_rgba8 || width == 0u || height == 0u || pitch < width) return false;
  if (fmt != kXenosFmt8888 && fmt != kXenosFmt8888As16) return false;
  const size_t layout_bytes = size_t(pitch) * size_t(AlignUp(height, kXenosTileDim)) * 4u;
  if (phys_cap < layout_bytes) return false;
  for (uint32_t y = 0u; y < height; ++y) {
    const uint8_t* row = src_rgba8 + size_t(y) * width * 4u;
    for (uint32_t x = 0u; x < width; ++x) {
      const int32_t ofs = hostui::TiledOffset2D(int32_t(x), int32_t(y), pitch, 2u);
      if (ofs < 0 || size_t(ofs) + 4u > layout_bytes) return false;
      const uint8_t* s = row + size_t(x) * 4u;
      uint8_t* d = phys_dst + size_t(ofs);
      d[0] = s[3];
      d[1] = s[0];
      d[2] = s[1];
      d[3] = s[2];
    }
  }
  return true;
}

bool DecodeGuestTiledDxtToLinearFloat(const uint8_t* phys_src, uint32_t width, uint32_t height,
                                      uint32_t pitch_px, uint32_t fmt, uint32_t endian,
                                      std::vector<float>& out_linear_rgba) noexcept {
  if (!phys_src || width == 0u || height == 0u) return false;
  const bool is_dxt1 = (fmt == kXenosFmtDxt1 || fmt == kXenosFmtDxt1As16);
  const bool is_dxt5 = (fmt == kXenosFmtDxt5 || fmt == kXenosFmtDxt5As16);
  if (!is_dxt1 && !is_dxt5) return false;
  const uint32_t bw = (width + 3u) / 4u;
  const uint32_t bh = (height + 3u) / 4u;
  const uint32_t pitch_hint_b = (pitch_px >= width) ? ((pitch_px + 3u) / 4u) : bw;
  const uint32_t pitch_b = AlignUp(pitch_hint_b, 32u);
  const uint32_t bpb = is_dxt5 ? 16u : 8u;
  const uint32_t log2_bpb = is_dxt5 ? 4u : 3u;
  const bool swap32 = (endian == 2u);
  out_linear_rgba.assign(size_t(width) * size_t(height) * 4u, 0.0f);
  for (uint32_t by = 0u; by < bh; ++by) {
    for (uint32_t bx = 0u; bx < bw; ++bx) {
      const uint32_t bi = XenosTile2D(bx, by, pitch_b, log2_bpb);
      const uint8_t* s = phys_src + size_t(bi) * bpb;
      uint8_t blk[16]{};
      if (swap32) {
        for (uint32_t k = 0u; k < bpb; k += 4u) {
          blk[k + 0] = s[k + 3];
          blk[k + 1] = s[k + 2];
          blk[k + 2] = s[k + 1];
          blk[k + 3] = s[k + 0];
        }
      } else {
        for (uint32_t k = 0u; k < bpb; k += 2u) {
          blk[k + 0] = s[k + 1];
          blk[k + 1] = s[k + 0];
        }
      }
      uint8_t alpha_lut[8]{255, 255, 255, 255, 255, 255, 255, 255};
      uint64_t alpha_bits = 0ull;
      const uint8_t* cblk = blk;
      if (is_dxt5) {
        alpha_lut[0] = blk[0];
        alpha_lut[1] = blk[1];
        if (blk[0] > blk[1]) {
          for (int k = 1; k <= 6; ++k) {
            alpha_lut[k + 1] = uint8_t(((7 - k) * blk[0] + k * blk[1]) / 7);
          }
        } else {
          for (int k = 1; k <= 4; ++k) {
            alpha_lut[k + 1] = uint8_t(((5 - k) * blk[0] + k * blk[1]) / 5);
          }
          alpha_lut[6] = 0u;
          alpha_lut[7] = 255u;
        }
        std::memcpy(&alpha_bits, blk + 2, 6u);
        cblk = blk + 8;
      }
      uint16_t c0 = 0u, c1 = 0u;
      std::memcpy(&c0, cblk, 2u);
      std::memcpy(&c1, cblk + 2, 2u);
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
      uint32_t cbits = 0u;
      std::memcpy(&cbits, cblk + 4, 4u);
      for (uint32_t py = 0u; py < 4u; ++py) {
        const uint32_t y = by * 4u + py;
        if (y >= height) continue;
        for (uint32_t px = 0u; px < 4u; ++px) {
          const uint32_t x = bx * 4u + px;
          if (x >= width) continue;
          const uint32_t pidx = py * 4u + px;
          const uint32_t ci = (cbits >> (pidx * 2u)) & 3u;
          const uint8_t a8 = is_dxt5 ? alpha_lut[(alpha_bits >> (pidx * 3u)) & 7u] : pal[ci][3];
          float* d = out_linear_rgba.data() + (size_t(y) * width + x) * 4u;
          d[0] = float(pal[ci][0]) * (1.0f / 255.0f);
          d[1] = float(pal[ci][1]) * (1.0f / 255.0f);
          d[2] = float(pal[ci][2]) * (1.0f / 255.0f);
          d[3] = float(a8) * (1.0f / 255.0f);
        }
      }
    }
  }
  return true;
}

}  // namespace pinyon_shift::native_renderer::ui4_bridge
