// Clean-room C ABI wrapper & verified TU4 fixed-function math constants for
// Anark Gameface 4.0.7 (UI4) Option C native Vulkan execution.
// Deduplicates struct/enum definitions directly against shift-engine's canonical
// <shift/forzatech_ui4_stream_api.h> (Render ABI v27+) when available.
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
#include <shift/forzatech_ui4_stream_wire.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#ifndef SHIFT_UI4_MAX_TEX_STAGES
#define SHIFT_UI4_MAX_TEX_STAGES 8u
#endif
#ifndef SHIFT_UI4_MAX_LIGHTS
#define SHIFT_UI4_MAX_LIGHTS 8u
#endif
#ifndef SHIFT_UI4_MAX_STAGES
#define SHIFT_UI4_MAX_STAGES 8u
#endif
#define SHIFT_UI4_CMD_GROUP_RING_SIZE 12u

typedef enum ShiftUi4TextureKind {
  SHIFT_UI4_TEX_NONE = 0,
  SHIFT_UI4_TEX_XDS_VFS = 1,
  SHIFT_UI4_TEX_RTT_PRESENTATION = 2,
  SHIFT_UI4_TEX_RTT_LIVERY = 3,
  SHIFT_UI4_TEX_RTT_THUMBNAIL = 4,
  SHIFT_UI4_TEX_MOVIE_YUV = 5,
  SHIFT_UI4_TEX_MAP_RT = 6,
  SHIFT_UI4_TEX_RAW_RGBA = 7,
} ShiftUi4TextureKind;

#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER

#define SHIFT_UI4_COMMAND_STREAM_ABI_VERSION SHIFT_UI4_STREAM_ABI_VERSION
// Host-diagnostic extension opcode for offscreen RTT telemetry records (JSON-only; not emitted to wire).
// Starts at 14 to avoid clashing with SHIFT_UI4_CMD_UPLOAD_RGBA_TEX (9), CLEAR_DEPTH (10),
// and MAP_PASS_BEGIN/MAP_DRAW/MAP_PASS_END (11..13, Render ABI v29).
#define SHIFT_UI4_CMD_OFFSCREEN_RTT ((ShiftUi4CmdOpcode)14)

#else  // Standalone host-only fallback when shift-engine headers are absent.

#define SHIFT_UI4_STREAM_ABI_VERSION 1u
#define SHIFT_UI4_COMMAND_STREAM_ABI_VERSION SHIFT_UI4_STREAM_ABI_VERSION
#define SHIFT_UI4_CLEAR_COLOR (1u << 0)
#define SHIFT_UI4_CLEAR_DEPTH (1u << 1)
#define SHIFT_UI4_CLEAR_STENCIL (1u << 2)
#define SHIFT_UI4_FF_FLAG_BIG_PANE01 (1u << 0)
#define SHIFT_UI4_FF_FLAG_INDEX32 (1u << 1)
#define SHIFT_UI4_FF_FLAG_GAMMA2_ENCODE (1u << 2)
#define SHIFT_UI4_FF_FLAG_FM3_PIXEL_SNAP (1u << 3)
#define SHIFT_UI4_FF_FLAG_OVERRIDE_PASS_MODES (1u << 4)

typedef struct ShiftUi4TextureRef {
  uint64_t stable_id;    // Guest CTexture* / RTT key (0 = unbound/fallback)
  uint8_t kind;          // ShiftUi4TextureKind
  uint8_t is_srgb;       // 1 = hardware sRGB fetch
  uint16_t width;
  uint16_t height;
  uint16_t reserved;
  const char* vfs_path;  // Optional canonical VFS path for kind=SHIFT_UI4_TEX_XDS_VFS
} ShiftUi4TextureRef;

typedef struct ShiftUi4FixedFuncMaterial {
  float ambient[4];        // Linearized RGBA (IEC 61966-2-1 when !is_linear_input)
  float diffuse[4];
  float emissive[4];
  float specular[4];
  float specular_power;    // g_MaterialParameters[4].x
  float opacity;           // g_MaterialParameters[4].y
  float blur_step[2];      // g_MaterialParameters[4].zw (nonzero -> 3-tap directional blur)
  uint8_t specular_enabled;
  uint8_t is_linear_input; // Mirrors guest linear-bypass state
  uint8_t reserved[2];
} ShiftUi4FixedFuncMaterial;

typedef struct ShiftUi4FixedFuncLight {
  float position[4];       // g_LightParameters[0] = {pos.xyz, 1.0}
  float neg_dir_is_dir[4]; // g_LightParameters[1] = {-normalize(dir), type==DIR ? 1 : 0}
  float ambient[4];        // g_LightParameters[2]
  float diffuse[4];        // g_LightParameters[3]
  float specular[4];       // g_LightParameters[4]
  float attenuation[4];    // g_LightParameters[5] = {a0, a1, a2, 1.0}
  float spot_flags[4];     // g_LightParameters[6] = {spot_scale, falloff, is_point, is_spot}
} ShiftUi4FixedFuncLight;

typedef struct ShiftUi4TexStageState {
  ShiftUi4TextureRef tex;
  float uv_transform[16];  // Row-major 4x4 (g_TextureTransforms[4*s])
  float color_stage[4];    // g_ColorTextureStages[s] exact 4-float combiner
  float alpha_stage[4];    // g_AlphaTextureStages[s] exact 4-float combiner
  float saturation;        // g_TextureSaturation[s].x (BT.709-2 0.2125 / 0.7154 / 0.0721)
  uint8_t addr_u;          // 0=WRAP, 1=MIRROR, 2=CLAMP, 3=BORDER
  uint8_t addr_v;
  uint8_t filter_min;
  uint8_t filter_mag;
  uint32_t border_argb;
} ShiftUi4TexStageState;

typedef struct ShiftUi4RenderState {
  uint8_t alpha_blend_enable;
  uint8_t src_blend;
  uint8_t dst_blend;
  uint8_t blend_op;
  uint8_t alpha_test_enable;
  uint8_t alpha_func;
  uint8_t alpha_ref;
  uint8_t cull_mode;
  uint8_t z_enable;
  uint8_t z_write_enable;
  uint8_t z_func;
  uint8_t scissor_enable;
  uint8_t stencil_enable;
  uint8_t stencil_func;
  uint8_t stencil_ref;
  uint8_t stencil_pass;
  int32_t scissor_rect[4]; // x, y, w, h
  float viewport[6];       // x, y, w, h, min_z, max_z
} ShiftUi4RenderState;

typedef struct ShiftUi4TextEffects {
  uint8_t shadow_enabled;
  uint8_t outline_enabled;
  uint8_t bevel_enabled;
  uint8_t wordwrap;
  uint32_t shadow_argb;
  uint32_t outline_argb;
  float shadow_offset[2];
  float outline_thickness;
  float bevel_offset[2];
  float bevel_strength;
} ShiftUi4TextEffects;

typedef enum ShiftUi4CmdOpcode {
  SHIFT_UI4_CMD_BEGIN_PASS = 1,
  SHIFT_UI4_CMD_END_PASS = 2,
  SHIFT_UI4_CMD_DRAW_FF_MESH = 3,
  SHIFT_UI4_CMD_DRAW_TEXT = 4,
  SHIFT_UI4_CMD_DRAW_OVERLAY = 5,
  SHIFT_UI4_CMD_CUSTOM_MAP = 6,
  SHIFT_UI4_CMD_CUSTOM_MOVIE = 7,
  SHIFT_UI4_CMD_CUSTOM_PRESENT = 8,
  SHIFT_UI4_CMD_OFFSCREEN_RTT = 9,
} ShiftUi4CmdOpcode;

typedef struct ShiftUi4FixedFuncCommandStream {
  uint32_t abi_version;    // SHIFT_UI4_COMMAND_STREAM_ABI_VERSION
  uint32_t frame_index;
  uint32_t canvas_width;   // 1280 authored canvas
  uint32_t canvas_height;  // 720 authored canvas
  uint8_t projection_mode; // 0 = exact 1280x720 D3D9 half-pixel (oracle), 1 = native swapchain
  uint8_t reserved[3];
  uint32_t command_count;
  const uint8_t* command_bytes;
  uint32_t command_bytes_size;
} ShiftUi4FixedFuncCommandStream;

typedef struct ShiftUi4CmdHeader {
  uint32_t opcode;
  uint32_t total_bytes;
} ShiftUi4CmdHeader;

typedef struct ShiftUi4CmdBeginPass {
  ShiftUi4CmdHeader hdr;
  uint64_t rt_target_id;
  uint32_t rt_width;
  uint32_t rt_height;
  uint32_t clear_flags;
  uint32_t clear_argb;
  uint8_t ortho_half_pixel_mode;
  uint8_t gamma2_encode;
  uint8_t fm3_pixel_snap;
  uint8_t pass_mode;
} ShiftUi4CmdBeginPass;

typedef struct ShiftUi4CmdEndPass {
  ShiftUi4CmdHeader hdr;
  uint64_t rt_target_id;
} ShiftUi4CmdEndPass;

typedef struct ShiftUi4CmdDrawFfMesh {
  ShiftUi4CmdHeader hdr;
  float world[16];
  float view[16];
  float proj[16];
  ShiftUi4FixedFuncMaterial material;
  ShiftUi4RenderState rs;
  uint32_t light_count;
  uint32_t stage_count;
  uint32_t prim_type;
  int32_t base_vertex;
  uint32_t start_index;
  uint32_t prim_count;
  uint32_t vertex_count;
  uint32_t index_count;
  uint32_t vertex_stride;
  uint32_t flags;
  float big_pane_u0;
  uint32_t reserved;
} ShiftUi4CmdDrawFfMesh;

typedef struct ShiftUi4CmdDrawText {
  ShiftUi4CmdHeader hdr;
  float world[16];
  float view[16];
  float proj[16];
  ShiftUi4RenderState rs;
  ShiftUi4TextEffects effects;
  uint32_t font_style_id;
  int32_t box_w;
  int32_t box_h;
  float explicit_w;
  float explicit_h;
  uint32_t box_mode;
  uint32_t horz_align;
  uint32_t vert_align;
  float size_px;
  float tracking;
  float leading;
  float scroll_h;
  float scroll_v;
  uint32_t color_argb;
  int32_t xy_offset[2];
  uint32_t font_name_bytes;
  uint32_t utf16_chars;
} ShiftUi4CmdDrawText;

typedef struct ShiftUi4CmdDrawOverlay {
  ShiftUi4CmdHeader hdr;
  uint32_t prim_type;
  uint32_t vertex_count;
  uint32_t vertex_stride;
  uint32_t tex_path_bytes;
  float transform[16];
  float transform_wit[12];
  float uv_scale[2];
  float uv_offset[2];
  float diffuse_color[4];
  float diffuse_color_weight;
  float texture_weight;
  float override_tex_alpha;
  float override_tex_alpha_weight;
  float ambient_color[4];
  float global_alpha;
  uint32_t reserved[3];
  ShiftUi4TextureRef tex;
  ShiftUi4RenderState rs;
} ShiftUi4CmdDrawOverlay;

typedef struct ShiftUi4CmdCustomMap {
  ShiftUi4CmdHeader hdr;
  float viewport[4];
  uint32_t map_id;
  uint32_t profile_id;
  float alpha;
  uint32_t reserved;
  ShiftUi4RenderState rs;
} ShiftUi4CmdCustomMap;

typedef struct ShiftUi4CmdCustomMovie {
  ShiftUi4CmdHeader hdr;
  uint64_t movie_id;
  float rect[4];
  float alpha;
  uint32_t reserved;
  ShiftUi4RenderState rs;
} ShiftUi4CmdCustomMovie;

typedef struct ShiftUi4CmdCustomPresent {
  ShiftUi4CmdHeader hdr;
  uint64_t view_id;
  float rect[4];
  float alpha;
  uint32_t reserved;
  ShiftUi4RenderState rs;
} ShiftUi4CmdCustomPresent;

#endif  // PINYON_SHIFT_HAS_FORZATECH_RENDER

#ifdef __cplusplus
}  // extern "C"

namespace pinyon_shift::native_renderer::ui4_bridge {

// Exact BT.709-2 luminance weights verified from retail fixed-function PS microcode
// (IEEE-754 hex: 0x3E59999A, 0x3F372474, 0x3D93A92A).
inline constexpr float kUi4LumaR = 0.2125f;
inline constexpr float kUi4LumaG = 0.7154f;
inline constexpr float kUi4LumaB = 0.0721f;

// Maps D3DTSS_COLOROP enum values to the exact 4-float combiner constant.
// Returns true if the stage color combiner is enabled.
inline bool ResolveColorTextureStageOp(uint32_t d3d_color_op, float out_stage[4]) noexcept {
  switch (d3d_color_op) {
    case 4u:  // D3DTOP_MODULATE
      out_stage[0] = 1.0f; out_stage[1] = 1.0f; out_stage[2] = 0.0f; out_stage[3] = 0.0f;
      return true;
    case 5u:  // D3DTOP_MODULATE2X
      out_stage[0] = 1.0f; out_stage[1] = 2.0f; out_stage[2] = 0.0f; out_stage[3] = 0.0f;
      return true;
    case 6u:  // D3DTOP_MODULATE4X
      out_stage[0] = 1.0f; out_stage[1] = 4.0f; out_stage[2] = 0.0f; out_stage[3] = 0.0f;
      return true;
    case 7u:  // D3DTOP_ADD
      out_stage[0] = 0.0f; out_stage[1] = 1.0f; out_stage[2] = 1.0f; out_stage[3] = 0.0f;
      return true;
    case 8u:  // D3DTOP_ADDSIGNED
      out_stage[0] = 0.0f; out_stage[1] = 1.0f; out_stage[2] = 1.0f; out_stage[3] = -0.5f;
      return true;
    case 9u:  // D3DTOP_ADDSIGNED2X
      out_stage[0] = 0.0f; out_stage[1] = 2.0f; out_stage[2] = 1.0f; out_stage[3] = -0.5f;
      return true;
    case 10u: // D3DTOP_SUBTRACT
      out_stage[0] = 0.0f; out_stage[1] = 1.0f; out_stage[2] = -1.0f; out_stage[3] = 0.0f;
      return true;
    default:  // DISABLE / pass-through
      out_stage[0] = 0.0f; out_stage[1] = 1.0f; out_stage[2] = 0.0f; out_stage[3] = 0.0f;
      return false;
  }
}

// Maps D3DTSS_ALPHAOP + D3DTSS_ALPHAARG2 to the exact 4-float alpha combiner constant.
// Returns true if the stage alpha combiner is enabled.
inline bool ResolveAlphaTextureStageOp(uint32_t d3d_alpha_op, uint32_t arg2,
                                       float out_stage[4]) noexcept {
  bool enabled = true;
  switch (d3d_alpha_op) {
    case 4u:  // D3DTOP_MODULATE
      out_stage[0] = 1.0f; out_stage[1] = 1.0f; out_stage[2] = 0.0f; out_stage[3] = 0.0f;
      break;
    case 5u:  // D3DTOP_MODULATE2X
      out_stage[0] = 1.0f; out_stage[1] = 2.0f; out_stage[2] = 0.0f; out_stage[3] = 0.0f;
      break;
    case 6u:  // D3DTOP_MODULATE4X
      out_stage[0] = 1.0f; out_stage[1] = 4.0f; out_stage[2] = 0.0f; out_stage[3] = 0.0f;
      break;
    default:  // DISABLE
      out_stage[0] = 0.0f; out_stage[1] = 0.0f; out_stage[2] = 0.0f; out_stage[3] = 0.0f;
      enabled = false;
      break;
  }
  // Exact arg2 == 3 override: replaces cur_a with opacity * tex.a on stage 0.
  if (arg2 == 3u) {
    out_stage[1] = 0.0f;
    out_stage[2] = 1.0f;
  }
  return enabled;
}

// Exact IEC 61966-2-1 sRGB -> linear decode matching CPU material/light packing.
inline float SrgbToLinearChannel(float c) noexcept {
  if (c <= 0.04045f) {
    return c * (1.0f / 12.92f);
  }
  return std::pow((c + 0.055f) * (1.0f / 1.055f), 2.4f);
}

inline void SrgbToLinearRgba(const float in[4], float out[4], bool bypass_linear) noexcept {
  if (bypass_linear) {
    for (int i = 0; i < 4; ++i) out[i] = in[i];
    return;
  }
  out[0] = SrgbToLinearChannel(in[0]);
  out[1] = SrgbToLinearChannel(in[1]);
  out[2] = SrgbToLinearChannel(in[2]);
  out[3] = in[3];  // Alpha channel remains linear.
}

// Builds exact D3D9 half-pixel orthographic projection matrix (row-major).
inline void BuildD3D9HalfPixelOrtho(float l, float r, float b, float t, float zn, float zf,
                                    float out[16]) noexcept {
  for (int i = 0; i < 16; ++i) out[i] = 0.0f;
  const float w = r - l;
  const float h = t - b;
  const float d = zf - zn;
  if (w == 0.0f || h == 0.0f || d == 0.0f) return;
  out[0] = 2.0f / w;
  out[5] = 2.0f / h;
  out[10] = 1.0f / d;
  out[12] = (-1.0f - (l + r)) / w;
  out[13] = (1.0f - (t + b)) / h;
  out[14] = -zn / d;
  out[15] = 1.0f;
}

}  // namespace pinyon_shift::native_renderer::ui4_bridge
#endif
