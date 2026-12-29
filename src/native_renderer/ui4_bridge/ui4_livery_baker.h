// Clean-room CPU execution of FH1 TU4's embedded retail livery pixel shaders
// (0x821B1AC0, 0x821B21B8, 0x821B24DC, 0x821B28BC, 0x821B2AAC) and tiled
// k_8_8_8_8 / k_8_8_8_8_AS_16_16_16_16 (fmt 0x06 / 0x32) writeback.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace pinyon_shift::native_renderer::ui4_bridge {

struct LiveryVertex {
  float clip_x = 0.0f;
  float clip_y = 0.0f;
  float clip_z = 0.0f;
  float clip_w = 1.0f;
  float u = 0.0f;
  float v = 0.0f;
  float alpha = 1.0f;  // iTexCoord0.z weight from retail VS -> PS 0x821B1AC0
};

struct LiveryTextureRgba8 {
  uint32_t width = 0u;
  uint32_t height = 0u;
  const uint8_t* pixels = nullptr;  // width * height * 4 bytes, straight or premul per shader
};

struct LiveryLeafDraw {
  std::vector<LiveryVertex> vertices;  // Already expanded as TRIANGLELIST (3 * tri_count)
  float vinyl_color[4] = {1.0f, 1.0f, 1.0f, 1.0f};  // Linear RGB + straight A (c0 g_VinylColor)
  bool use_src2_texture = false;                    // b0 g_bTextureSrc2Weight
  LiveryTextureRgba8 src2{};
};

struct LiveryBlitSectionParams {
  uint32_t dst_x = 0u;
  uint32_t dst_y = 0u;
  uint32_t width = 0u;
  uint32_t height = 0u;
  uint32_t mask_width = 0u;
  uint32_t mask_height = 0u;
  const uint8_t* mask_k8 = nullptr;          // g_TextureSrc3.w (linear k_8, 1 B/px)
  const uint8_t* edit_mask_k8 = nullptr;     // g_TextureSrc4.w (optional)
  const uint8_t* stripe_mask_k8 = nullptr;   // g_TextureSrc5.w (optional)
  float edit_color_weight = 0.0f;            // g_fEditColorWeight.x
  float edit_color[4] = {0.0f, 0.0f, 0.0f, 0.0f};
  float stripe_color[4] = {0.0f, 0.0f, 0.0f, 0.0f};
};

// Exact TU4 sub_82427F48 sRGB-to-linear transfer function.
float LiverySrgbToLinear(float c) noexcept;

// Exact inverse linear-to-sRGB clamped to [0, 255].
uint8_t LiveryLinearToSrgbByte(float c) noexcept;

// Expands Xbox 360 indexed vertices (prim_type 4=list, 5=fan, 6=strip, handling
// 0xFFFF/0xFFFFFFFF primitive restarts) and transforms positions by row-vector MVP.
bool BuildLiveryLeafTriangles(const uint8_t* vb_be, size_t vb_bytes, uint32_t vb_stride,
                            const uint8_t* ib_le, uint32_t index_count, bool idx32,
                            uint32_t prim_type, const float mvp_row_major[16],
                            std::vector<LiveryVertex>& out_tris) noexcept;

// Exact retail PS 0x821B1AC0 rasterizer with tight AABB clipping into float RGBA
// premultiplied side target (dst_w * dst_h * 4 floats).
bool RasterizeLiveryLeavesPremul(const std::vector<LiveryLeafDraw>& leaves, uint32_t dst_w,
                                 uint32_t dst_h, std::vector<float>& dst_premul_rgba,
                                 uint32_t* out_written_pixels = nullptr) noexcept;

// Exact retail PS 0x821B21B8 (BlitSectionToLivery): composites a premul side buffer
// (src1) over an atlas buffer (src2/dst) through mask (src3.w), optional stripe (src5.w),
// and optional edit tint (src4.w).
bool BlitSectionToLiveryAtlas(const float* src1_premul, uint32_t src_w, uint32_t src_h,
                              std::vector<float>& dst_atlas_rgba, uint32_t atlas_w,
                              uint32_t atlas_h, const LiveryBlitSectionParams& params,
                              uint32_t* out_written_pixels = nullptr) noexcept;

// Exact retail PS 0x821B24DC (pristine=true) and 0x821B28BC (pristine=false / damage).
bool CompositeLiveryOverBase(const float* livery_atlas_rgba, const float* base_rgba,
                             uint32_t width, uint32_t height, float livery_scale, bool pristine,
                             std::vector<float>& out_rgba) noexcept;

// Exact retail PS 0x821B2AAC (BlitRemovePreMultipliedAlpha) + 2x2 box downsample.
bool UnpremultiplyAndDownsample2x(const float* src_premul, uint32_t src_w, uint32_t src_h,
                                  std::vector<uint8_t>& out_rgba8, uint32_t& out_w,
                                  uint32_t& out_h) noexcept;

// Converts linear float RGBA buffer to RGBA8 bytes (optionally sRGB-encoded).
void ConvertLinearRgbaToBytes(const float* src_rgba, uint32_t width, uint32_t height,
                              bool encode_srgb, std::vector<uint8_t>& out_rgba8) noexcept;

// Parses Xbox 360 D3DBaseTexture fetch words (f0=+28, f1=+32, f2=+36) for tiled
// k_8_8_8_8 (fmt=0x06) or k_8_8_8_8_AS_16_16_16_16 (fmt=0x32), endian=2 (8in32).
bool ParseGuestTiledLiveryFetch(const uint32_t fetch_words[3], uint32_t& out_phys,
                               uint32_t& out_width, uint32_t& out_height, uint32_t& out_pitch,
                               uint32_t& out_fmt, uint32_t& out_bytes) noexcept;

// Packs RGBA8 straight pixels into tiled Xbox 360 fmt=0x06/0x32 endian=2 guest RAM
// bytes BE [A, R, G, B].
bool PackRgba8IntoGuestTiledLivery(uint32_t width, uint32_t height, uint32_t pitch,
                                   uint32_t fmt, uint8_t* phys_dst, size_t phys_cap,
                                   const uint8_t* src_rgba8) noexcept;

// Decodes tiled Xbox 360 DXT5 (fmt=0x14/0x35) or DXT1 (fmt=0x12/0x33) into linear float RGBA.
bool DecodeGuestTiledDxtToLinearFloat(const uint8_t* phys_src, uint32_t width, uint32_t height,
                                      uint32_t pitch_px, uint32_t fmt, uint32_t endian,
                                      std::vector<float>& out_linear_rgba) noexcept;

}  // namespace pinyon_shift::native_renderer::ui4_bridge
