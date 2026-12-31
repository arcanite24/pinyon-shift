#include "ui/hostui/ui4_menu_renderer.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>

#include <rex/logging.h>
#include <rex/ui/immediate_drawer.h>

#include "ui/hostui/fh1_archive.h"
#include "ui/hostui/painter.h"

namespace pinyon_shift::hostui {
namespace {

using rex::ui::ImmediateTextureFilter;

// Retail point-to-pixel scale verified for FH1 UI4 vector fonts at 1280x720.
constexpr float kPointToPixel = 4.0f / 3.0f;

// Verified retail BGF colors from 838_I_PRO_OPTIONS_SET_DIFFICULTY.bgf.
constexpr uint32_t kFocusedPill = Rgba(250, 0, 100, 255);    // #FA0064
constexpr uint32_t kUnfocusedPill = Rgba(33, 33, 33, 240);   // #212121
constexpr uint32_t kEmptyPill = Rgba(33, 33, 33, 128);       // #212121 @ 0.5
constexpr uint32_t kFocusedText = Rgba(255, 255, 255, 255);  // #FFFFFF
constexpr uint32_t kRowText = Rgba(233, 233, 233, 255);      // #E9E9E9
constexpr uint32_t kDisabledText = Rgba(233, 233, 233, 96);
constexpr uint32_t kTitleText = Rgba(233, 233, 233, 255);
constexpr uint32_t kDescHeaderBg = Rgba(224, 224, 224, 255);
constexpr uint32_t kDescHeaderText = Rgba(33, 33, 33, 255);
constexpr uint32_t kDescPanelBg = Rgba(15, 15, 15, 230);     // PANEL01 @ 0.9
constexpr uint32_t kDescBodyText = Rgba(192, 192, 192, 255); // #C0C0C0
constexpr uint32_t kButtonPillBg = Rgba(33, 33, 33, 240);
constexpr uint32_t kButtonText = Rgba(215, 215, 215, 255);   // #D7D7D7
constexpr uint32_t kTapeDark = Rgba(14, 14, 16, 255);
constexpr uint32_t kOrange = Rgba(255, 106, 19, 255);
constexpr uint32_t kNavRail = Rgba(33, 33, 33, 220);
constexpr uint32_t kNavPointer = Rgba(250, 0, 100, 255);
constexpr uint32_t kBgNoiseTint = Rgba(0, 0, 0, 48);
constexpr uint32_t kWhite = Rgba(255, 255, 255, 255);

Ui4FontFace MapFontFace(std::string_view font_name) {
  if (font_name.find("horizon_e") != std::string_view::npos) return Ui4FontFace::kDisplay;
  if (font_name.find("horizon_d") != std::string_view::npos) return Ui4FontFace::kHeading;
  if (font_name.find("horizon_a") != std::string_view::npos) return Ui4FontFace::kBody;
  return Ui4FontFace::kLabel;
}

float TextPixels(const Ui4Node& node, float fallback_pt) {
  const float pt = node.text ? float(node.text->size) : fallback_pt;
  return pt * kPointToPixel;
}

float TextAlign(const Ui4Node& node, float fallback_align) {
  if (!node.text) return fallback_align;
  if (node.text->horz_align == 1u) return 0.5f;
  if (node.text->horz_align == 2u) return 1.0f;
  return 0.0f;
}

void ExpandHitRect(Ui4RowHitRect& rect, const Affine2D& world_ui4, float half_w, float half_h,
                   const Ui4MenuDrawContext& ctx) {
  const float xs[4] = {-half_w, half_w, half_w, -half_w};
  const float ys[4] = {-half_h, -half_h, half_h, half_h};
  for (int i = 0; i < 4; ++i) {
    float ux = 0.0f, uy = 0.0f, wx = 0.0f, wy = 0.0f;
    world_ui4.TransformPoint(xs[i], ys[i], ux, uy);
    ctx.ToWindowPoint(ux, uy, wx, wy);
    rect.x0 = std::min(rect.x0, wx);
    rect.y0 = std::min(rect.y0, wy);
    rect.x1 = std::max(rect.x1, wx);
    rect.y1 = std::max(rect.y1, wy);
  }
}

uint32_t LerpColor(uint32_t a, uint32_t b, float t) {
  t = std::clamp(t, 0.0f, 1.0f);
  auto ch = [t](uint32_t x, uint32_t y) -> uint32_t {
    return uint32_t(float(x) + (float(y) - float(x)) * t + 0.5f);
  };
  return Rgba(ch(a & 0xFFu, b & 0xFFu), ch((a >> 8) & 0xFFu, (b >> 8) & 0xFFu),
              ch((a >> 16) & 0xFFu, (b >> 16) & 0xFFu),
              ch((a >> 24) & 0xFFu, (b >> 24) & 0xFFu));
}

}  // namespace

Ui4MenuRenderer::Ui4MenuRenderer(Ui4Scene scene, std::vector<MaterialGpu> materials)
    : scene_(std::move(scene)), materials_(std::move(materials)) {}

std::unique_ptr<Ui4MenuRenderer> Ui4MenuRenderer::Create(rex::ui::ImmediateDrawer& drawer,
                                                         const Fh1Archive& ui_archive,
                                                         const Fh1Archive& horizon_archive) {
  auto scene = LoadUi4Scene(ui_archive, "838_I_PRO_OPTIONS_SET_DIFFICULTY");
  if (!scene || scene->spinner_slots.empty() || scene->title_text_idx < 0) {
    REXLOG_WARN("UI4 menu renderer: failed to load 838_I_PRO_OPTIONS_SET_DIFFICULTY");
    return nullptr;
  }

  std::vector<MaterialGpu> materials(scene->materials.size());
  size_t loaded_count = 0;
  for (size_t i = 0; i < scene->materials.size(); ++i) {
    const auto baked = BakeUi4MaterialTexture(scene->materials[i], horizon_archive);
    if (!baked) continue;
    materials[i].crop_scale_x = baked->crop_scale_x;
    materials[i].crop_scale_y = baked->crop_scale_y;
    materials[i].crop_tx = baked->crop_tx;
    materials[i].crop_ty = baked->crop_ty;
    materials[i].texture = drawer.CreateTexture(int(baked->image.width), int(baked->image.height),
                                                ImmediateTextureFilter::kLinear, false,
                                                baked->image.rgba.data());
    if (materials[i].texture) {
      ++loaded_count;
    }
  }
  REXLOG_INFO(
      "UI4 menu renderer loaded 838_I_PRO_OPTIONS_SET_DIFFICULTY ({} nodes, {} spinner rows, "
      "{}/{} material textures baked)",
      scene->nodes.size(), scene->spinner_slots.size(), loaded_count, scene->materials.size());
  return std::unique_ptr<Ui4MenuRenderer>(
      new Ui4MenuRenderer(std::move(*scene), std::move(materials)));
}

void Ui4MenuRenderer::OnAdjust(int direction) {
  if (direction < 0) {
    arrow_nudge_l_ = 5.0f;
  } else if (direction > 0) {
    arrow_nudge_r_ = 5.0f;
  }
}

void Ui4MenuRenderer::ResetAnimation() {
  last_screen_ = nullptr;
  last_frame_time_ = {};
  arrow_nudge_l_ = 0.0f;
  arrow_nudge_r_ = 0.0f;
}

void Ui4MenuRenderer::DrawModelNode(int32_t node_idx, uint32_t color,
                                    std::span<const Ui4LocalOverride> overrides,
                                    Ui4MenuDrawContext& ctx) const {
  if (node_idx < 0 || size_t(node_idx) >= scene_.nodes.size()) return;
  const Ui4Node& node = scene_.nodes[size_t(node_idx)];
  rex::ui::ImmediateTexture* tex = nullptr;
  float crop_sx = 1.0f;
  float crop_sy = 1.0f;
  float crop_tx = 0.0f;
  float crop_ty = 0.0f;
  if (node.material_index >= 0 && size_t(node.material_index) < materials_.size()) {
    const MaterialGpu& mat = materials_[size_t(node.material_index)];
    tex = mat.texture.get();
    crop_sx = mat.crop_scale_x;
    crop_sy = mat.crop_scale_y;
    crop_tx = mat.crop_tx;
    crop_ty = mat.crop_ty;
  }
  Affine2D m = ComputeNodeWorldMatrix(scene_, node_idx, overrides);
  if (std::fabs(crop_sx - 1.0f) > 1e-4f || std::fabs(crop_sy - 1.0f) > 1e-4f ||
      std::fabs(crop_tx) > 1e-4f || std::fabs(crop_ty) > 1e-4f) {
    m = Affine2D::Multiply(m, Affine2D::Multiply(Affine2D::Translate(crop_tx, crop_ty),
                                                 Affine2D::Scale(crop_sx, crop_sy)));
  }
  ctx.DrawTransformedQuad(m, 50.0f, 50.0f, color, tex);
}

void Ui4MenuRenderer::DrawTitleTape(const MenuScreen& screen, Ui4MenuDrawContext& ctx) const {
  // Measure title to grow tape strip horizontally when needed (SUPER_STACKER rule).
  std::vector<Ui4LocalOverride> overrides(scene_.nodes.size());
  if (scene_.title_text_idx >= 0) {
    const Ui4Node& tnode = scene_.nodes[size_t(scene_.title_text_idx)];
    const float px = TextPixels(tnode, 40.0f);
    const Ui4FontFace face = tnode.text ? MapFontFace(tnode.text->font) : Ui4FontFace::kDisplay;
    const float text_w = ctx.MeasureText(face, px, screen.title());
    const float base_w = 240.0f;
    if (text_w > base_w) {
      const float extra = std::min(text_w - base_w, 260.0f);
      if (scene_.title_dirt_idx >= 0) {
        auto& ov = overrides[size_t(scene_.title_dirt_idx)];
        ov.active = true;
        ov.sx = (620.0f + extra) / 620.0f;
        ov.dx = extra * 0.5f;
      }
      if (scene_.title_crisp_idx >= 0) {
        auto& ov = overrides[size_t(scene_.title_crisp_idx)];
        ov.active = true;
        ov.dx = extra * 0.5f;
      }
      if (scene_.title_smudge_idx >= 0) {
        auto& ov = overrides[size_t(scene_.title_smudge_idx)];
        ov.active = true;
        ov.dx = extra * 0.5f;
      }
    }
  }

  DrawModelNode(scene_.title_dirt_idx, kTapeDark, overrides, ctx);
  DrawModelNode(scene_.title_smudge_idx, kTapeDark, overrides, ctx);
  DrawModelNode(scene_.title_crisp_idx, kTapeDark, overrides, ctx);
  DrawModelNode(scene_.title_clipon_idx, kTapeDark, overrides, ctx);
  DrawModelNode(scene_.title_clipon2_idx, kTapeDark, overrides, ctx);

  if (scene_.title_text_idx >= 0) {
    const Ui4Node& tnode = scene_.nodes[size_t(scene_.title_text_idx)];
    const Ui4FontFace face = tnode.text ? MapFontFace(tnode.text->font) : Ui4FontFace::kDisplay;
    const float px = TextPixels(tnode, 40.0f);
    const Affine2D m = ComputeNodeWorldMatrix(scene_, scene_.title_text_idx, overrides);
    ctx.DrawTextTransformed(face, px, screen.title(), m, kTitleText, TextAlign(tnode, 0.0f), true);
  }
}

void Ui4MenuRenderer::DrawRowsAndNav(const MenuScreen& screen,
                                     std::vector<Ui4RowHitRect>& out_row_rects,
                                     Ui4MenuDrawContext& ctx, float dt_sec) {
  const auto& rows = screen.rows();
  const size_t slot_count = scene_.spinner_slots.size();
  out_row_rects.assign(rows.size(), Ui4RowHitRect{0.0f, 0.0f, -1.0f, -1.0f});

  size_t first = 0;
  if (rows.size() > slot_count && screen.focus() >= slot_count / 2) {
    first = std::min(screen.focus() - slot_count / 2, rows.size() - slot_count);
  }

  const float target_vis =
      rows.size() > 0 ? float(screen.focus() - std::min(screen.focus(), first)) : 0.0f;
  const float blend = 1.0f - std::exp(-std::clamp(dt_sec, 0.0f, 0.1f) * 24.0f);
  focus_anim_ += (target_vis - focus_anim_) * blend;
  arrow_nudge_l_ = std::max(0.0f, arrow_nudge_l_ - dt_sec * 35.0f);
  arrow_nudge_r_ = std::max(0.0f, arrow_nudge_r_ - dt_sec * 35.0f);

  std::vector<Ui4LocalOverride> overrides(scene_.nodes.size());

  // Pass 1: Draw all row backgrounds (SELECTION_BAR / EMPTY_BAR).
  for (size_t s = 0; s < slot_count; ++s) {
    const Ui4SpinnerSlot& slot = scene_.spinner_slots[s];
    const size_t row_idx = first + s;
    if (row_idx >= rows.size()) {
      DrawModelNode(slot.empty_left, kEmptyPill, {}, ctx);
      DrawModelNode(slot.empty_right, kEmptyPill, {}, ctx);
      continue;
    }
    const bool focused = (row_idx == screen.focus());
    const float prox =
        focused ? 1.0f : std::clamp(1.0f - std::fabs(float(s) - focus_anim_), 0.0f, 0.25f);
    const uint32_t bar_color = focused ? kFocusedPill : LerpColor(kUnfocusedPill, kFocusedPill, prox * 0.6f);
    DrawModelNode(slot.sel_left, bar_color, {}, ctx);
    DrawModelNode(slot.sel_right, bar_color, {}, ctx);

    // Record exact transformed row bounding box for mouse/touch input.
    Ui4RowHitRect rect{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                       -std::numeric_limits<float>::max(), -std::numeric_limits<float>::max()};
    if (slot.sel_left >= 0) {
      ExpandHitRect(rect, ComputeNodeWorldMatrix(scene_, slot.sel_left), 50.0f, 50.0f, ctx);
    }
    if (slot.sel_right >= 0) {
      ExpandHitRect(rect, ComputeNodeWorldMatrix(scene_, slot.sel_right), 50.0f, 50.0f, ctx);
    }
    if (rect.x1 > rect.x0) {
      out_row_rects[row_idx] = rect;
    }
  }

  // Pass 2: Draw row text, value, RESTART badge, and retail OPT_BAR_ARROW arrows.
  for (size_t s = 0; s < slot_count; ++s) {
    const size_t row_idx = first + s;
    if (row_idx >= rows.size()) break;
    const Ui4SpinnerSlot& slot = scene_.spinner_slots[s];
    const MenuRow& row = rows[row_idx];
    const bool focused = (row_idx == screen.focus());
    const bool enabled = row.is_enabled();
    const uint32_t text_color = !enabled ? kDisabledText : (focused ? kFocusedText : kRowText);

    if (slot.label >= 0) {
      const Ui4Node& lnode = scene_.nodes[size_t(slot.label)];
      const Ui4FontFace face = lnode.text ? MapFontFace(lnode.text->font) : Ui4FontFace::kHeading;
      ctx.DrawTextTransformed(face, TextPixels(lnode, 15.0f), row.label,
                              ComputeNodeWorldMatrix(scene_, slot.label), text_color,
                              TextAlign(lnode, 0.0f), true);
    }

    if (row.value && slot.current >= 0) {
      const Ui4Node& vnode = scene_.nodes[size_t(slot.current)];
      const Ui4FontFace face = vnode.text ? MapFontFace(vnode.text->font) : Ui4FontFace::kLabel;
      const std::string val_text = row.value();
      ctx.DrawTextTransformed(face, TextPixels(vnode, 15.0f), val_text,
                              ComputeNodeWorldMatrix(scene_, slot.current), text_color,
                              TextAlign(vnode, 0.5f), true);
    }

    if (focused && row.adjust && enabled) {
      if (slot.arrow_prev_quad >= 0) {
        auto& ov = overrides[size_t(slot.arrow_prev_quad)];
        ov.active = true;
        ov.dx = -arrow_nudge_l_;
        DrawModelNode(slot.arrow_prev_quad, kWhite, overrides, ctx);
        ov.active = false;
      }
      if (slot.arrow_next_quad >= 0) {
        auto& ov = overrides[size_t(slot.arrow_next_quad)];
        ov.active = true;
        ov.dx = arrow_nudge_r_;
        DrawModelNode(slot.arrow_next_quad, kWhite, overrides, ctx);
        ov.active = false;
      }
    }

    const bool pending = row.restart_pending && row.restart_pending();
    if ((row.restart_required || pending) && slot.percent >= 0) {
      const Ui4Node& pnode = scene_.nodes[size_t(slot.percent)];
      const Ui4FontFace face = pnode.text ? MapFontFace(pnode.text->font) : Ui4FontFace::kLabel;
      ctx.DrawTextTransformed(face, TextPixels(pnode, 12.0f) * 0.85f, "RESTART",
                              ComputeNodeWorldMatrix(scene_, slot.percent),
                              pending ? kOrange : kDisabledText, 0.0f, true);
    }
  }

  // Pass 3: Vertical NAV_POSITION_INDICATOR scrollbar on left edge of list.
  if (scene_.nav_idx >= 0) {
    DrawModelNode(scene_.nav_rail_lcap_idx, kNavRail, {}, ctx);
    DrawModelNode(scene_.nav_rail_mid_idx, kNavRail, {}, ctx);
    DrawModelNode(scene_.nav_rail_rcap_idx, kNavRail, {}, ctx);
    if (scene_.nav_pointer_idx >= 0) {
      const float frac =
          rows.size() > 1 ? float(screen.focus()) / float(rows.size() - 1) : 0.0f;
      // NAV_POSITION_INDICATOR is rotated -pi/2 so its local +X runs down the list.
      std::vector<Ui4LocalOverride> nav_ov(scene_.nodes.size());
      nav_ov[size_t(scene_.nav_pointer_idx)].active = true;
      nav_ov[size_t(scene_.nav_pointer_idx)].dx = frac * 252.0f;
      DrawModelNode(scene_.nav_pointer_idx, kNavPointer, nav_ov, ctx);
      DrawModelNode(scene_.nav_pointer_spec_idx, Fade(kWhite, 0.5f), nav_ov, ctx);
    }
  }
}

void Ui4MenuRenderer::DrawDescriptionCard(const MenuScreen& screen,
                                          Ui4MenuDrawContext& ctx) const {
  if (scene_.desc_group_idx < 0) return;

  DrawModelNode(scene_.desc_panel_idx, kDescPanelBg, {}, ctx);
  DrawModelNode(scene_.desc_pill_idx, kDescHeaderBg, {}, ctx);
  DrawModelNode(scene_.desc_clipon_idx, kDescHeaderBg, {}, ctx);

  const auto& rows = screen.rows();
  const MenuRow* focused_row = screen.focus() < rows.size() ? &rows[screen.focus()] : nullptr;
  const std::string heading = focused_row ? focused_row->label : screen.title();

  if (scene_.desc_title_idx >= 0) {
    const Ui4Node& tnode = scene_.nodes[size_t(scene_.desc_title_idx)];
    const Ui4FontFace face = tnode.text ? MapFontFace(tnode.text->font) : Ui4FontFace::kHeading;
    ctx.DrawTextTransformed(face, TextPixels(tnode, 16.0f), heading,
                            ComputeNodeWorldMatrix(scene_, scene_.desc_title_idx), kDescHeaderText,
                            TextAlign(tnode, 0.0f), true);
  }

  if (scene_.desc_body_idx >= 0) {
    const Ui4Node& bnode = scene_.nodes[size_t(scene_.desc_body_idx)];
    const Ui4FontFace face = bnode.text ? MapFontFace(bnode.text->font) : Ui4FontFace::kBody;
    const float px = TextPixels(bnode, 14.0f);
    // Panel01 spans ~287 UI4 units wide; leave comfortable inner padding.
    constexpr float kDescWrapWidth = 250.0f;
    // Push first line below Pill02 bottom edge (y=-32) with crisp inner padding.
    Affine2D m = Affine2D::Multiply(ComputeNodeWorldMatrix(scene_, scene_.desc_body_idx),
                                    Affine2D::Translate(0.0f, -18.0f));
    float used = 0.0f;

    std::string body = screen.body();
    if (focused_row && !focused_row->description.empty()) {
      if (!body.empty()) body += "\n\n";
      body += focused_row->description;
    }
    if (!body.empty()) {
      used += ctx.DrawWrappedTransformed(face, px, body, m, kDescWrapWidth, kDescBodyText, 9);
    }

    const std::string note = screen.note();
    if (!note.empty()) {
      const float gap = body.empty() ? 0.0f : (used + 10.0f);
      const Affine2D note_m = Affine2D::Multiply(m, Affine2D::Translate(0.0f, -gap));
      ctx.DrawWrappedTransformed(Ui4FontFace::kLabel, 13.0f * kPointToPixel, note, note_m,
                                 kDescWrapWidth, kOrange, 4);
    }
  }
}

void Ui4MenuRenderer::DrawButtonBar(const MenuScreen& screen, bool is_root_screen,
                                    Ui4MenuDrawContext& ctx) const {
  if (scene_.help_slots.empty()) return;
  const auto& rows = screen.rows();
  const MenuRow* focused = screen.focus() < rows.size() ? &rows[screen.focus()] : nullptr;

  struct Entry {
    HelpButton button;
    const char* label;
  };
  std::vector<Entry> entries;
  if (focused && focused->value && focused->adjust) {
    entries.push_back({HelpButton::kA, "CHANGE"});
  } else {
    entries.push_back({HelpButton::kA, "SELECT"});
  }
  entries.push_back({HelpButton::kB, is_root_screen ? "RESUME" : "BACK"});
  if (screen.live_preview_supported()) {
    entries.push_back(
        {HelpButton::kY, screen.live_preview_mode() == LivePreviewMode::kSideBySide
                             ? "PEEK WORLD [TAB]"
                             : "LIVE PREVIEW [TAB]"});
  }

  std::vector<Ui4LocalOverride> overrides(scene_.nodes.size());
  const size_t count = std::min(entries.size(), scene_.help_slots.size());
  for (size_t i = 0; i < count; ++i) {
    const Ui4HelpSlot& hs = scene_.help_slots[i];
    if (hs.pill >= 0 && hs.text >= 0) {
      const Ui4Node& tnode = scene_.nodes[size_t(hs.text)];
      const Ui4FontFace face = tnode.text ? MapFontFace(tnode.text->font) : Ui4FontFace::kLabel;
      const float text_w = ctx.MeasureText(face, TextPixels(tnode, 14.0f), entries[i].label);
      const Ui4Node& pnode = scene_.nodes[size_t(hs.pill)];
      float crop_sx = 1.0f;
      if (pnode.material_index >= 0 && size_t(pnode.material_index) < materials_.size()) {
        crop_sx = materials_[size_t(pnode.material_index)].crop_scale_x;
      }
      const float pill_w = std::max(40.0f, std::fabs(pnode.scale[0]) * 100.0f * crop_sx);
      const float avail_w = std::max(40.0f, pill_w - 40.0f);
      if (text_w > avail_w) {
        const float extra = std::min(text_w - avail_w + 14.0f, 160.0f);
        auto& ov = overrides[size_t(hs.pill)];
        ov.active = true;
        ov.sx = (pill_w + extra) / pill_w;
        ov.dx = extra * 0.5f;
      }
    }
    DrawModelNode(hs.pill, kButtonPillBg, overrides, ctx);
    DrawModelNode(hs.pin, kButtonPillBg, {}, ctx);
    if (hs.pill >= 0) {
      overrides[size_t(hs.pill)].active = false;
    }

    if (hs.logo >= 0) {
      rex::ui::ImmediateTexture* icon = ctx.HelpButtonIcon(entries[i].button);
      if (icon) {
        ctx.DrawTransformedQuad(ComputeNodeWorldMatrix(scene_, hs.logo), 50.0f, 50.0f, kWhite,
                                icon);
      }
    }
    if (hs.text >= 0) {
      const Ui4Node& tnode = scene_.nodes[size_t(hs.text)];
      const Ui4FontFace face = tnode.text ? MapFontFace(tnode.text->font) : Ui4FontFace::kLabel;
      ctx.DrawTextTransformed(face, TextPixels(tnode, 14.0f), entries[i].label,
                              ComputeNodeWorldMatrix(scene_, hs.text), kButtonText,
                              TextAlign(tnode, 0.0f), true);
    }
  }
}

void Ui4MenuRenderer::Draw(const MenuScreen& screen, bool is_root_screen,
                           std::vector<Ui4RowHitRect>& out_row_rects, Ui4MenuDrawContext& ctx) {
  const auto now = std::chrono::steady_clock::now();
  float dt_sec = 0.0f;
  if (last_screen_ != &screen) {
    last_screen_ = &screen;
    last_frame_time_ = now;
    focus_anim_ = float(screen.focus());
  } else if (last_frame_time_.time_since_epoch().count() != 0) {
    dt_sec = std::chrono::duration<float>(now - last_frame_time_).count();
    last_frame_time_ = now;
  }

  const bool side_by_side = (screen.live_preview_mode() == LivePreviewMode::kSideBySide);
  if (!side_by_side) {
    DrawModelNode(scene_.bg_noise_idx, kBgNoiseTint, {}, ctx);
  }
  DrawTitleTape(screen, ctx);
  DrawRowsAndNav(screen, out_row_rects, ctx, dt_sec);
  if (!side_by_side) {
    DrawDescriptionCard(screen, ctx);
  }
  DrawButtonBar(screen, is_root_screen, ctx);
}

}  // namespace pinyon_shift::hostui
