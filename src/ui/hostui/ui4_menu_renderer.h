#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "ui/hostui/menu.h"
#include "ui/hostui/ui4_scene_loader.h"

namespace rex::ui {
class ImmediateDrawer;
class ImmediateTexture;
}  // namespace rex::ui

namespace pinyon_shift::hostui {

class Fh1Archive;

// Font faces matching retail Horizon.zip / Fonts.zip vector fonts.
enum class Ui4FontFace : uint8_t {
  kDisplay = 0,  // horizon_e (eru_vector_aa.dt)
  kHeading = 1,  // horizon_d (dru_vector_aa.dt)
  kLabel = 2,    // horizon_b (bru_vector_aa.dt)
  kBody = 3,     // horizon_a (aru_vector_aa.dt)
  kCount = 4,
};

struct Ui4RowHitRect {
  float x0 = 0.0f;
  float y0 = 0.0f;
  float x1 = 0.0f;
  float y1 = 0.0f;
};

struct Ui4MenuDrawContext {
  virtual ~Ui4MenuDrawContext() = default;

  virtual void DrawTransformedQuad(const Affine2D& world_ui4, float half_w, float half_h,
                                   uint32_t color, rex::ui::ImmediateTexture* texture) = 0;
  virtual float DrawTextTransformed(Ui4FontFace face, float title_pixels, std::string_view text,
                                    const Affine2D& world_ui4, uint32_t color, float align,
                                    bool vertical_center) = 0;
  virtual float MeasureText(Ui4FontFace face, float title_pixels, std::string_view text) = 0;
  virtual float DrawWrappedTransformed(Ui4FontFace face, float title_pixels, std::string_view text,
                                       const Affine2D& world_ui4, float max_width,
                                       uint32_t color, int max_lines) = 0;
  virtual void ToWindowPoint(float ui4_x, float ui4_y, float& out_x, float& out_y) const = 0;
  virtual rex::ui::ImmediateTexture* HelpButtonIcon(HelpButton button) = 0;
};

// Renders HostUi MenuScreens using the authentic retail FH1 UI4 scene
// `Scenes/ui4/838_I_PRO_OPTIONS_SET_DIFFICULTY.{fbf,bsg,bgf}`.
class Ui4MenuRenderer {
 public:
  static std::unique_ptr<Ui4MenuRenderer> Create(rex::ui::ImmediateDrawer& drawer,
                                                 const Fh1Archive& ui_archive,
                                                 const Fh1Archive& horizon_archive);

  void OnAdjust(int direction);
  void ResetAnimation();

  void Draw(const MenuScreen& screen, bool is_root_screen,
            std::vector<Ui4RowHitRect>& out_row_rects, Ui4MenuDrawContext& ctx);

  // Exposed for layout & negative-control verification.
  const Ui4Scene& scene() const { return scene_; }

 private:
  struct MaterialGpu {
    std::unique_ptr<rex::ui::ImmediateTexture> texture;
    float crop_scale_x = 1.0f;
    float crop_scale_y = 1.0f;
    float crop_tx = 0.0f;
    float crop_ty = 0.0f;
  };

  Ui4MenuRenderer(Ui4Scene scene, std::vector<MaterialGpu> materials);

  void DrawModelNode(int32_t node_idx, uint32_t color,
                     std::span<const Ui4LocalOverride> overrides,
                     Ui4MenuDrawContext& ctx) const;
  void DrawTitleTape(const MenuScreen& screen, Ui4MenuDrawContext& ctx) const;
  void DrawRowsAndNav(const MenuScreen& screen, std::vector<Ui4RowHitRect>& out_row_rects,
                      Ui4MenuDrawContext& ctx, float dt_sec);
  void DrawDescriptionCard(const MenuScreen& screen, Ui4MenuDrawContext& ctx) const;
  void DrawButtonBar(const MenuScreen& screen, bool is_root_screen,
                     Ui4MenuDrawContext& ctx) const;

  Ui4Scene scene_;
  std::vector<MaterialGpu> materials_;
  float focus_anim_ = 0.0f;
  float arrow_nudge_l_ = 0.0f;
  float arrow_nudge_r_ = 0.0f;
  const MenuScreen* last_screen_ = nullptr;
  std::chrono::steady_clock::time_point last_frame_time_{};
};

}  // namespace pinyon_shift::hostui
