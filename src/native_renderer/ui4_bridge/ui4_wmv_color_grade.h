#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace pinyon_shift::native_renderer::ui4_bridge {

// Verified TU4 CWMVMovie pixel shader constant block (+72..+151, 5x float4)
// populated by CWMVMovie::UpdateColorGradeConstants (sub_82F1FAA8) and uploaded
// by CWMVMovie::RenderToTexture (sub_82F29908) for PS cc84c8be72.
struct WmvColorGradeConstants {
  float c0[4]{};
  float c1[4]{};
  float c2[4]{};
  float c3[4]{};  // x=bright_scale, y=bright_bias, z=2-2*contrast, w=video_alpha
  float c4[4]{};  // x=bias_r, y=bias_g, z=bias_b, w=1-max(bias_r, bias_g, bias_b)
  bool apply_srgb_eotf = false;
};

inline WmvColorGradeConstants DefaultBt709WmvConstants() noexcept {
  WmvColorGradeConstants g{};
  // Exact full-precision Draw #79 constants (main_menu.fh1frame):
  g.c0[0] = 1.164383531f;
  g.c0[1] = 1.792741060f;
  g.c0[2] = 0.0f;
  g.c0[3] = -0.972945094f;

  g.c1[0] = 1.164383531f;
  g.c1[1] = -0.532909334f;
  g.c1[2] = -0.213248610f;
  g.c1[3] = 0.301482677f;

  g.c2[0] = 1.164383531f;
  g.c2[1] = 0.0f;
  g.c2[2] = 2.112401724f;
  g.c2[3] = -1.133402228f;

  g.c3[0] = 1.0f;
  g.c3[1] = 0.0f;
  g.c3[2] = 1.0f;
  g.c3[3] = 1.0f;

  g.c4[0] = 0.0f;
  g.c4[1] = 0.0f;
  g.c4[2] = 0.0f;
  g.c4[3] = 1.0f;

  g.apply_srgb_eotf = false;
  return g;
}

// Mirrors TU4 CWMVMovie::UpdateColorGradeConstants (sub_82F1FAA8).
inline WmvColorGradeConstants BuildWmvColorGradeConstants(bool is_hd_bt709, float alpha,
                                                          float saturation, float bias_r,
                                                          float bias_g, float bias_b,
                                                          float brightness, float contrast,
                                                          bool apply_srgb_eotf = false) noexcept {
  WmvColorGradeConstants g{};
  const float r0[4] = {1.164383531f, is_hd_bt709 ? 1.792741060f : 1.59602678f, 0.0f,
                       is_hd_bt709 ? -0.972945094f : -0.874202218f};
  const float r1[4] = {1.164383531f, is_hd_bt709 ? -0.532909334f : -0.812967647f,
                       is_hd_bt709 ? -0.213248610f : -0.39176229f,
                       is_hd_bt709 ? 0.301482677f : 0.531667823f};
  const float r2[4] = {1.164383531f, 0.0f, is_hd_bt709 ? 2.112401724f : 2.01723214f,
                       is_hd_bt709 ? -1.133402228f : -1.085630789f};

  g.c0[0] = r0[0];
  g.c0[1] = r0[1] * saturation;
  g.c0[2] = r0[2] * saturation;
  g.c0[3] = r0[3] * saturation;

  g.c1[0] = r1[0];
  g.c1[1] = r1[1] * saturation;
  g.c1[2] = r1[2] * saturation;
  g.c1[3] = r1[3] * saturation;

  g.c2[0] = r2[0];
  g.c2[1] = r2[1] * saturation;
  g.c2[2] = r2[2] * saturation;
  g.c2[3] = r2[3] * saturation;

  if (brightness >= 0.5f) {
    const float lift = (brightness - 0.5f) * 2.0f;
    g.c3[0] = 1.0f - lift;
    g.c3[1] = lift;
  } else {
    g.c3[0] = brightness;
    g.c3[1] = 0.0f;
  }
  g.c3[2] = 2.0f - 2.0f * contrast;
  g.c3[3] = alpha;

  g.c4[0] = bias_r;
  g.c4[1] = bias_g;
  g.c4[2] = bias_b;
  const float max_bias = std::max(bias_r, std::max(bias_g, bias_b));
  g.c4[3] = 1.0f - max_bias;

  g.apply_srgb_eotf = apply_srgb_eotf;
  return g;
}

inline bool ValidateWmvColorGradeConstants(const WmvColorGradeConstants& g) noexcept {
  for (int i = 0; i < 4; ++i) {
    if (!std::isfinite(g.c0[i]) || !std::isfinite(g.c1[i]) || !std::isfinite(g.c2[i]) ||
        !std::isfinite(g.c3[i]) || !std::isfinite(g.c4[i])) {
      return false;
    }
  }
  return g.c0[0] >= 0.5f && g.c0[0] <= 2.0f && g.c1[0] >= 0.5f && g.c2[0] >= 0.5f;
}

inline float Rec709ToLinear(float x) noexcept {
  const float c = std::clamp(x, 0.0f, 1.0f);
  if (c <= 0.081200004f) return c * 0.222222224f;
  return std::pow(c * 0.909918129f + 0.090081893f, 2.222222328f);
}

inline float SrgbEotfToLinear(float x) noexcept {
  const float c = std::clamp(x, 0.0f, 1.0f);
  if (c <= 0.04045f) return c * 0.07739938f;
  return std::pow(c * 0.947867299f + 0.052132701f, 2.4f);
}

inline uint8_t LinearToXenosPwlU8(float lin) noexcept {
  // Exact Xenos k_8_8_8_8_GAMMA RT encode: 4-segment PWL with truncation
  // (verified 47/48 bit-exact vs 0x1D728000).
  const float v = std::clamp(lin, 0.0f, 1.0f) * 1023.0f;
  float out = 0.0f;
  if (v < 64.0f) {
    out = v;
  } else if (v < 128.0f) {
    out = 64.0f + (v - 64.0f) * 0.5f;
  } else if (v < 512.0f) {
    out = 96.0f + (v - 128.0f) * 0.25f;
  } else {
    out = 192.0f + (v - 512.0f) * 0.125f;
  }
  return static_cast<uint8_t>(std::clamp(static_cast<int>(std::floor(out)), 0, 255));
}

// Exact PS cc84c8be72 smoothstep contrast + bias + brightness stage.
inline float ApplyWmvPsColorGrade(float lin, float bias_c,
                                  const WmvColorGradeConstants& g) noexcept {
  const float r3 = lin * lin;
  const float r2 = lin + lin;
  const float r4 = 3.0f * r3;
  const float r1 = r3 * r2 - r4;
  float r0 = (r3 * r2 - r4 + lin) * g.c3[2] - r1;
  r0 = r0 * g.c4[3] + bias_c;
  return r0 * g.c3[0] + g.c3[1];
}

// Verified TU4 draw #79 (PS cc84c8be72) studio-range YUV420 -> Rec.709 OETF^-1
// -> optional sRGB EOTF -> smoothstep/bias/brightness -> k_8_8_8_8_GAMMA
// 4-segment Xenos PWL encode (s0=Y, s1=V/Cr, s2=U/Cb), sampled by draw #84
// with TextureSign::kGamma (sign=[3,3,3,0]).
// Draw #79 VS (18cca8e413) outputs un-offset UV (iPos.xy), so pixel (x,y) samples
// Y at (x - 0.5, y - 0.5) and V/U at (x * 0.5 - 0.5, y * 0.5 - 0.5) with bilinear filtering.
inline void ConvertGuestYuv420ToRgba(const uint8_t* y_plane, uint32_t y_pitch,
                                     const uint8_t* v_plane, uint32_t v_pitch,
                                     const uint8_t* u_plane, uint32_t u_pitch, uint32_t w,
                                     uint32_t h, const WmvColorGradeConstants& grade,
                                     std::vector<uint8_t>& out_rgba) {
  const uint32_t uv_w = w / 2u;
  const uint32_t uv_h = h / 2u;
  out_rgba.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);

  const int max_yx = static_cast<int>(w) - 1;
  const int max_yy = static_cast<int>(h) - 1;
  const int max_ux = static_cast<int>(uv_w) - 1;
  const int max_uy = static_cast<int>(uv_h) - 1;
  constexpr float kInv255 = 1.0f / 255.0f;

  const bool is_identity_grade =
      (grade.c3[0] == 1.0f && grade.c3[1] == 0.0f && grade.c3[2] == 1.0f &&
       grade.c4[0] == 0.0f && grade.c4[1] == 0.0f && grade.c4[2] == 0.0f &&
       grade.c4[3] == 1.0f);
  const bool do_srgb = grade.apply_srgb_eotf;
  const uint8_t out_a = static_cast<uint8_t>(
      std::clamp(static_cast<int>(std::floor(grade.c3[3] * 255.0f + 0.5f)), 0, 255));

  for (uint32_t y = 0; y < h; ++y) {
    const float sy_f = static_cast<float>(y) - 0.5f;
    const int yy0 = std::clamp(static_cast<int>(std::floor(sy_f)), 0, max_yy);
    const int yy1 = std::min(yy0 + 1, max_yy);
    const float yfy = std::clamp(sy_f - static_cast<float>(yy0), 0.0f, 1.0f);
    const float ywy0 = 1.0f - yfy;

    const float cy = static_cast<float>(y) * 0.5f - 0.5f;
    const int y0 = std::clamp(static_cast<int>(std::floor(cy)), 0, max_uy);
    const int y1 = std::min(y0 + 1, max_uy);
    const float fy = std::clamp(cy - static_cast<float>(y0), 0.0f, 1.0f);
    const float wy0 = 1.0f - fy;

    const uint8_t* y_row0 = y_plane + static_cast<size_t>(yy0) * y_pitch;
    const uint8_t* y_row1 = y_plane + static_cast<size_t>(yy1) * y_pitch;
    const uint8_t* v_row0 = v_plane + static_cast<size_t>(y0) * v_pitch;
    const uint8_t* v_row1 = v_plane + static_cast<size_t>(y1) * v_pitch;
    const uint8_t* u_row0 = u_plane + static_cast<size_t>(y0) * u_pitch;
    const uint8_t* u_row1 = u_plane + static_cast<size_t>(y1) * u_pitch;
    uint8_t* dst = out_rgba.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 4u;

    for (uint32_t x = 0; x < w; ++x) {
      const float sx_f = static_cast<float>(x) - 0.5f;
      const int yx0 = std::clamp(static_cast<int>(std::floor(sx_f)), 0, max_yx);
      const int yx1 = std::min(yx0 + 1, max_yx);
      const float yfx = std::clamp(sx_f - static_cast<float>(yx0), 0.0f, 1.0f);
      const float ywx0 = 1.0f - yfx;

      const float cx = static_cast<float>(x) * 0.5f - 0.5f;
      const int x0 = std::clamp(static_cast<int>(std::floor(cx)), 0, max_ux);
      const int x1 = std::min(x0 + 1, max_ux);
      const float fx = std::clamp(cx - static_cast<float>(x0), 0.0f, 1.0f);
      const float wx0 = 1.0f - fx;

      const float w00 = wx0 * wy0;
      const float w10 = fx * wy0;
      const float w01 = wx0 * fy;
      const float w11 = fx * fy;

      const float Y = (ywx0 * ywy0 * y_row0[yx0] + yfx * ywy0 * y_row0[yx1] +
                       ywx0 * yfy * y_row1[yx0] + yfx * yfy * y_row1[yx1]) *
                      kInv255;
      const float V = (w00 * v_row0[x0] + w10 * v_row0[x1] +
                       w01 * v_row1[x0] + w11 * v_row1[x1]) *
                      kInv255;
      const float U = (w00 * u_row0[x0] + w10 * u_row0[x1] +
                       w01 * u_row1[x0] + w11 * u_row1[x1]) *
                      kInv255;

      const float r = grade.c0[0] * Y + grade.c0[1] * V + grade.c0[2] * U + grade.c0[3];
      const float g = grade.c1[0] * Y + grade.c1[1] * V + grade.c1[2] * U + grade.c1[3];
      const float b = grade.c2[0] * Y + grade.c2[1] * V + grade.c2[2] * U + grade.c2[3];

      float lin_r = Rec709ToLinear(r);
      float lin_g = Rec709ToLinear(g);
      float lin_b = Rec709ToLinear(b);
      if (do_srgb) {
        lin_r = SrgbEotfToLinear(lin_r);
        lin_g = SrgbEotfToLinear(lin_g);
        lin_b = SrgbEotfToLinear(lin_b);
      }
      if (!is_identity_grade) {
        lin_r = ApplyWmvPsColorGrade(lin_r, grade.c4[0], grade);
        lin_g = ApplyWmvPsColorGrade(lin_g, grade.c4[1], grade);
        lin_b = ApplyWmvPsColorGrade(lin_b, grade.c4[2], grade);
      }

      dst[x * 4u + 0u] = LinearToXenosPwlU8(lin_r);
      dst[x * 4u + 1u] = LinearToXenosPwlU8(lin_g);
      dst[x * 4u + 2u] = LinearToXenosPwlU8(lin_b);
      dst[x * 4u + 3u] = out_a;
    }
  }
}

}  // namespace pinyon_shift::native_renderer::ui4_bridge
