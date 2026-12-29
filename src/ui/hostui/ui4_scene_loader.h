#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "ui/hostui/xds_texture.h"

namespace pinyon_shift::hostui {

class Fh1Archive;

// 2D affine matrix in UI4 scene space (origin center, Y up):
//   x' = m00 * x + m01 * y + tx
//   y' = m10 * x + m11 * y + ty
struct Affine2D {
  float m00 = 1.0f;
  float m01 = 0.0f;
  float tx = 0.0f;
  float m10 = 0.0f;
  float m11 = 1.0f;
  float ty = 0.0f;

  static Affine2D Identity() { return {}; }
  static Affine2D Translate(float x, float y) { return {1.0f, 0.0f, x, 0.0f, 1.0f, y}; }
  static Affine2D Scale(float sx, float sy) { return {sx, 0.0f, 0.0f, 0.0f, sy, 0.0f}; }
  static Affine2D Rotate(float radians);

  static Affine2D Multiply(const Affine2D& a, const Affine2D& b);
  void TransformPoint(float x, float y, float& out_x, float& out_y) const;
};

struct Ui4TextureBinding {
  std::string horizon_member;  // relative to Horizon.zip (e.g. "DirtMasks/Pill03.xds")
  float uv_rot = 0.0f;
  float u_off = 0.0f;
  float v_off = 0.0f;
  float u_scale = 1.0f;
  float v_scale = 1.0f;
  float u_piv = 0.0f;
  float v_piv = 0.0f;
  uint32_t mapping_mode = 0;
  uint32_t color_op = 4;  // D3DTSS_COLOROP (4 = MODULATE)
  uint32_t addr_u = 0;    // 0 = WRAP, 1 = MIRROR, 2 = CLAMP (BORDERCOLOR=0 on UI4)
  uint32_t addr_v = 0;
};

struct Ui4Material {
  uint32_t id = 0;
  std::string name;
  float diffuse[4] = {1.0f, 1.0f, 1.0f, 1.0f};
  std::vector<Ui4TextureBinding> textures;
};

struct Ui4TextSpec {
  std::string font;
  uint32_t size = 15;
  uint32_t horz_align = 0;  // 0 = left, 1 = center, 2 = right
  uint32_t vert_align = 1;  // 0 = top, 1 = middle, 2 = bottom
  float box_width = -1.0f;
  float color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
};

struct Ui4Node {
  int32_t parent = -1;
  uint32_t id = 0;
  uint32_t kind = 0;  // 0=group, 1=text, 2=camera, 3=layer, 4=model, 6=light
  std::string name;
  float pos[3] = {0.0f, 0.0f, 0.0f};
  float rot[3] = {0.0f, 0.0f, 0.0f};
  float scale[3] = {1.0f, 1.0f, 1.0f};
  float pivot[3] = {0.0f, 0.0f, 0.0f};
  float bounds_min[3] = {0.0f, 0.0f, 0.0f};
  float bounds_max[3] = {0.0f, 0.0f, 0.0f};
  float opacity = 1.0f;
  int32_t material_index = -1;
  std::optional<Ui4TextSpec> text;
};

struct Ui4LocalOverride {
  bool active = false;
  float dx = 0.0f;
  float dy = 0.0f;
  float sx = 1.0f;
  float sy = 1.0f;
};

struct Ui4SpinnerSlot {
  int32_t root = -1;
  int32_t label = -1;
  int32_t current = -1;
  int32_t percent = -1;
  int32_t arrow_prev_quad = -1;
  int32_t arrow_next_quad = -1;
  int32_t sel_left = -1;
  int32_t sel_right = -1;
  int32_t empty_left = -1;
  int32_t empty_right = -1;
};

struct Ui4HelpSlot {
  int32_t root = -1;
  int32_t logo = -1;
  int32_t text = -1;
  int32_t pin = -1;
  int32_t pill = -1;
};

struct Ui4Scene {
  static constexpr size_t kMaxSpinnerSlots = 10;
  static constexpr size_t kMaxHelpSlots = 7;

  std::vector<Ui4Node> nodes;
  std::vector<Ui4Material> materials;
  bool bgf_pivot_synced = false;

  // Named widget indices resolved for 838_I_PRO_OPTIONS_SET_DIFFICULTY.
  int32_t blade_idx = -1;
  int32_t title_tape_idx = -1;
  int32_t title_text_idx = -1;
  int32_t title_clipon_idx = -1;
  int32_t title_clipon2_idx = -1;
  int32_t title_dirt_idx = -1;
  int32_t title_smudge_idx = -1;
  int32_t title_crisp_idx = -1;
  std::vector<Ui4SpinnerSlot> spinner_slots;
  int32_t nav_idx = -1;
  int32_t nav_pointer_idx = -1;
  int32_t nav_pointer_spec_idx = -1;
  int32_t nav_rail_mid_idx = -1;
  int32_t nav_rail_lcap_idx = -1;
  int32_t nav_rail_rcap_idx = -1;
  int32_t desc_group_idx = -1;
  int32_t desc_title_idx = -1;
  int32_t desc_body_idx = -1;
  int32_t desc_clipon_idx = -1;
  int32_t desc_pill_idx = -1;
  int32_t desc_panel_idx = -1;
  int32_t bg_noise_idx = -1;
  int32_t footer_idx = -1;
  std::vector<Ui4HelpSlot> help_slots;
};

// Pure parser usable with both retail UI.zip bytes and synthetic unit tests.
// When `apply_bgf_sync` is false (used only by negative-control tests), stale
// BSG transforms/pivots are left unsynced.
std::optional<Ui4Scene> LoadUi4SceneFromBuffers(std::span<const uint8_t> fbf,
                                                std::span<const uint8_t> bsg,
                                                std::span<const uint8_t> bgf,
                                                bool apply_bgf_sync = true);

std::optional<Ui4Scene> LoadUi4Scene(const Fh1Archive& ui_archive, std::string_view scene_stem);

// Computes node's world-space 2D affine matrix in UI4 space (origin center, Y up).
Affine2D ComputeNodeWorldMatrix(const Ui4Scene& scene, int32_t node_idx,
                                std::span<const Ui4LocalOverride> overrides = {});

struct BakedUi4Texture {
  RgbaImage image;
  // RE-05 two-texture pre-crop applied in local quad space:
  //   M_quad = M_world * Translate(crop_tx, crop_ty) * Scale(crop_scale_x, crop_scale_y)
  float crop_scale_x = 1.0f;
  float crop_scale_y = 1.0f;
  float crop_tx = 0.0f;
  float crop_ty = 0.0f;
};

// Resolves a Horizon.zip texture path and bakes UV offsets, mirroring,
// WRAP/CLAMP addressing, and 2-texture mask/crop products into one straight-alpha
// RGBA8 image. Returns nullopt if any required texture cannot be decoded.
std::optional<BakedUi4Texture> BakeUi4MaterialTexture(const Ui4Material& mat,
                                                      const Fh1Archive& horizon_archive);

}  // namespace pinyon_shift::hostui
