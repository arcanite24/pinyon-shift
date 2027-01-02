#include "ui/hostui/host_ui.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <utility>

#include <rex/input/input.h>
#include <rex/input/input_system.h>
#include <rex/kernel/xam/module.h>
#include <rex/logging.h>
#include <rex/filesystem.h>
#include <rex/cvar.h>
#include <rex/rex_app.h>
#include <rex/ui/presenter.h>
#include <rex/ui/ui_event.h>
#include <rex/ui/virtual_key.h>
#include <rex/ui/window.h>
#include <rex/ui/windowed_app_context.h>

#include "native_audio/forzatech_audio_bridge.h"
#include "native_renderer/forzatech_bridge/forzatech_bridge.h"
#include "pinyon_shift_diagnostics.h"
#include "ui/hostui/fh1_archive.h"
#include "ui/hostui/pad_glyphs.h"
#include "ui/hostui/xds_texture.h"

namespace pinyon_shift::hostui {
namespace {

using rex::ui::ImmediateTexture;
using rex::ui::ImmediateTextureFilter;
using rex::ui::VirtualKey;

// The title lays its UI out in 1280x720 with a 90 % safe area.
constexpr float kTitleWidth = 1280.0f;
constexpr float kTitleHeight = 720.0f;
constexpr float kSafeLeft = 64.0f;
constexpr float kSafeTop = 36.0f;
constexpr float kSafeRight = kTitleWidth - kSafeLeft;
constexpr float kSafeBottom = kTitleHeight - kSafeTop;

// Layout in title pixels, after the pause menu: a large display-font title,
// display-font rows with a slanted magenta brush behind the focused one, and
// a button help bar at the bottom.
constexpr float kTitleSize = 64.0f;
constexpr float kTitleBaseline = 150.0f;
constexpr float kRowSize = 40.0f;
constexpr float kRowPitch = 54.0f;
constexpr float kRowsTop = 196.0f;
constexpr float kRowsLeft = 128.0f;
constexpr float kValueRight = 1050.0f;
constexpr float kValueSize = 30.0f;
constexpr float kBadgeSize = 20.0f;
constexpr float kHelpSize = 26.0f;
constexpr float kHelpBaseline = kSafeBottom - 20.0f;
constexpr size_t kVisibleRows = 8;
// The panel inside DirtMasks/SelectionContainer.xds, with a little of its
// ragged border.
constexpr UvRect kSelectionMaskPanel = {0.21f, 0.12f, 0.79f, 0.87f};

constexpr uint32_t kWhite = Rgba(255, 255, 255);
constexpr uint32_t kDimWhite = Rgba(255, 255, 255, 215);
constexpr uint32_t kDisabled = Rgba(255, 255, 255, 90);
constexpr uint32_t kMagenta = Rgba(230, 0, 126);
constexpr uint32_t kOrange = Rgba(255, 106, 19);
// Dark over the left where the title's own pause menu sits (it opens behind
// the host menu when the title sees system UI), lighter towards the right.
constexpr uint32_t kBackdropLeft = Rgba(8, 6, 12, 238);
constexpr uint32_t kBackdropRight = Rgba(8, 6, 12, 150);

// Fonts.zip members; the "ru" variants add Cyrillic to the same design.
constexpr const char* kFontMembers[][2] = {
    {"eru_vector_aa.dt", "e_vector_aa.dt"},  // horizon_e: heavy italic display
    {"bru_vector_aa.dt", "b_vector_aa.dt"},  // horizon_b: condensed slab (help bar, values)
    {"dru_vector_aa.dt", "d_vector_aa.dt"},  // horizon_d: row headings & card titles
    {"aru_vector_aa.dt", "a_vector_aa.dt"},  // horizon_a: description body copy
};

// Local UI4 -> HostUi draw adapter for Ui4MenuRenderer.
constexpr uint32_t kUiCueAccept = 0u;
constexpr uint32_t kUiCueCancel = 1u;
constexpr uint32_t kUiCueMove = 2u;
constexpr uint32_t kUiCueMenuOpen = 4u;

std::unique_ptr<ImmediateTexture> LoadTexture(rex::ui::ImmediateDrawer& drawer,
                                              const Fh1Archive& archive, std::string_view name,
                                              TextureMode mode) {
  auto data = archive.Read(name);
  auto image = data ? DecodeXds(*data) : std::nullopt;
  if (!image) {
    REXLOG_WARN("Host UI: could not load texture {}", name);
    return nullptr;
  }
  if (mode != TextureMode::kColor) {
    // Masks carry their shape in alpha, glow art on black in its
    // brightness; the vertex colour tints them.
    for (size_t i = 0; i < image->rgba.size(); i += 4) {
      uint8_t* texel = &image->rgba[i];
      if (mode == TextureMode::kLuminance) {
        texel[3] = uint8_t((uint32_t(texel[0]) * 54 + uint32_t(texel[1]) * 183 +
                            uint32_t(texel[2]) * 19) >> 8);
      }
      texel[0] = texel[1] = texel[2] = 255;
    }
  }
  return drawer.CreateTexture(image->width, image->height, ImmediateTextureFilter::kLinear, false,
                              image->rgba.data());
}

// Names the input an event handler is serving until it returns.
class ScopedInputSource {
 public:
  ScopedInputSource(const char*& slot, const char* source) : slot_(slot) { slot_ = source; }
  ~ScopedInputSource() { slot_ = "app"; }

 private:
  const char*& slot_;
};

}  // namespace

HostUi::HostUi(rex::ReXApp& app, rex::ui::Presenter& presenter, rex::ui::ImmediateDrawer& drawer,
               rex::ui::Window& window, rex::input::InputSystem* input_system,
               std::filesystem::path game_data_root)
    : app_(app),
      presenter_(presenter),
      drawer_(drawer),
      window_(window),
      input_system_(input_system),
      game_data_root_(std::move(game_data_root)) {}

HostUi::~HostUi() {
  alive_.reset();
  screens_.clear();
  toasts_.clear();
  FinishClose();
  ReleaseDrawer();
}

void HostUi::EnsureDrawer() {
  if (!drawer_registered_) {
    drawer_registered_ = true;
    presenter_.AddUIDrawerFromUIThread(this, kZOrder);
  }
}

void HostUi::ReleaseDrawer() {
  if (drawer_registered_) {
    drawer_registered_ = false;
    presenter_.RemoveUIDrawerFromUIThread(this);
  }
}

void HostUi::ShowToast(std::string heading, std::string title, std::string detail,
                       rex::ui::ImmediateTexture* icon) {
  if (!LoadAssets()) {
    return;
  }
  ToastSpec spec;
  spec.heading = std::move(heading);
  spec.title = std::move(title);
  spec.detail = std::move(detail);
  spec.icon = icon;
  ShowToast(std::move(spec));
}

void HostUi::ShowToast(ToastSpec spec) {
  if (!LoadAssets()) {
    return;
  }
  if (spec.style == ToastSpec::Style::kPlain) {
    auto key_for = [](const ToastSpec& s) -> std::string_view {
      if (!s.replace_key.empty()) return s.replace_key;
      if (s.heading.rfind("BUG REPORT", 0) == 0) return "BUG REPORT";
      return s.heading;
    };
    const std::string key(key_for(spec));
    const auto now = std::chrono::steady_clock::now();
    // Remove any pending queued plain toast with the same coalescing key.
    for (size_t i = 1; i < toasts_.size();) {
      if (toasts_[i].spec.style == ToastSpec::Style::kPlain && key_for(toasts_[i].spec) == key) {
        toasts_.erase(toasts_.begin() + ptrdiff_t(i));
      } else {
        ++i;
      }
    }
    // If the currently visible front toast shares the same key, update it in place.
    if (!toasts_.empty() && toasts_.front().spec.style == ToastSpec::Style::kPlain &&
        key_for(toasts_.front().spec) == key) {
      toasts_.front().spec = std::move(spec);
      // Keep full opacity on in-place update without restarting the fade-in blink.
      toasts_.front().shown = now - std::chrono::milliseconds(250);
      EnsureDrawer();
      RequestPaint();
      return;
    }
    // Cap queued plain toasts at 2 so status updates never build a multi-second backlog.
    size_t queued_plain = 0;
    for (size_t i = 1; i < toasts_.size(); ++i) {
      if (toasts_[i].spec.style == ToastSpec::Style::kPlain) ++queued_plain;
    }
    while (queued_plain >= 2u) {
      bool erased = false;
      for (size_t i = 1; i < toasts_.size(); ++i) {
        if (toasts_[i].spec.style == ToastSpec::Style::kPlain) {
          toasts_.erase(toasts_.begin() + ptrdiff_t(i));
          --queued_plain;
          erased = true;
          break;
        }
      }
      if (!erased) break;
    }
  }
  toasts_.push_back(Toast{std::move(spec)});
  EnsureDrawer();
  RequestPaint();
}

bool HostUi::LoadAssets() {
  if (assets_loaded_ || assets_failed_) {
    return assets_loaded_;
  }
  const auto started = std::chrono::steady_clock::now();
  const auto ui_root = game_data_root_ / "media" / "ui";
  auto fonts = Fh1Archive::Open(ui_root / "Fonts.zip");
  if (!fonts) {
    REXLOG_ERROR("Host UI: cannot open {}", rex::path_to_utf8(ui_root / "Fonts.zip"));
    assets_failed_ = true;
    return false;
  }
  for (size_t face = 0; face < size_t(Face::kCount); ++face) {
    for (const char* member : kFontMembers[face]) {
      if (auto data = fonts->Read(member)) {
        fonts_[face] = VectorFont::Parse(*data);
        if (fonts_[face]) {
          break;
        }
      }
    }
    if (!fonts_[face]) {
      if (face < 2u) {
        REXLOG_ERROR("Host UI: cannot load vector font {}", kFontMembers[face][1]);
        assets_failed_ = true;
        return false;
      }
      REXLOG_WARN("Host UI: optional vector font {} missing; falling back to label font",
                  kFontMembers[face][1]);
      fonts_[face] = fonts_[size_t(Face::kLabel)];
    }
  }
  {
    // XDBF and string-table languages 2 (Japanese), 7 (Korean) and 8
    // (Traditional Chinese) put their own font first; kanji are in two.
    const std::string language = rex::cvar::GetFlagByName("user_language");
    std::vector<std::string_view> names = {"JPB", "KORB", "CHTB"};
    if (language == "7") names = {"KORB", "JPB", "CHTB"};
    if (language == "8") names = {"CHTB", "JPB", "KORB"};
    for (const auto name : names) {
      if (auto font = BitmapFont::Load(ui_root / "fonts", name)) {
        fallback_fonts_.push_back(std::move(font));
      }
    }
  }
  const uint8_t white[4] = {255, 255, 255, 255};
  white_ = drawer_.CreateTexture(1, 1, ImmediateTextureFilter::kNearest, false, white);
  if (auto textures = Fh1Archive::Open(ui_root / "textures" / "Horizon.zip")) {
    selection_mask_ =
        LoadTexture(drawer_, *textures, "DirtMasks/SelectionContainer.xds", TextureMode::kMask);
    button_a_ = LoadTexture(drawer_, *textures, "Controller/A_Button.xds", TextureMode::kColor);
    button_b_ = LoadTexture(drawer_, *textures, "Controller/B_Button.xds", TextureMode::kColor);
    if (auto ui_zip = Fh1Archive::Open(game_data_root_ / "media" / "UI.zip")) {
      ui4_menu_renderer_ = Ui4MenuRenderer::Create(drawer_, *ui_zip, *textures);
    } else {
      REXLOG_WARN("Host UI: cannot open media/UI.zip; falling back to legacy menu layout");
    }
  } else {
    REXLOG_WARN("Host UI: cannot open Horizon.zip; drawing without textures");
  }
  constexpr int kGlyphSize = 64;
  const auto cross = RasterizePadGlyph(PadGlyph::kCross, kGlyphSize);
  const auto circle = RasterizePadGlyph(PadGlyph::kCircle, kGlyphSize);
  button_cross_ = drawer_.CreateTexture(kGlyphSize, kGlyphSize, ImmediateTextureFilter::kLinear,
                                        false, cross.data());
  button_circle_ = drawer_.CreateTexture(kGlyphSize, kGlyphSize, ImmediateTextureFilter::kLinear,
                                         false, circle.data());
  assets_loaded_ = true;
  REXLOG_INFO("Host UI assets loaded in {} ms",
              std::chrono::duration_cast<std::chrono::milliseconds>(
                  std::chrono::steady_clock::now() - started)
                  .count());
  return true;
}

bool HostUi::OpenDialog(std::unique_ptr<MenuScreen> screen) {
  if (is_open()) {
    Push(std::move(screen));
    return true;
  }
  dialog_mode_ = true;
  const bool opened = Open(std::move(screen));
  dialog_mode_ = opened;
  return opened;
}

void HostUi::Finish(const MenuScreen* screen) {
  if (applying_) {
    // The screen's own action is running; remove it once it returns.
    finish_pending_ = screen;
    return;
  }
  RemoveScreen(screen);
}

void HostUi::RemoveScreen(const MenuScreen* screen) {
  const auto it = std::find_if(screens_.begin(), screens_.end(),
                               [screen](const auto& entry) { return entry.get() == screen; });
  if (it == screens_.end()) {
    return;
  }
  screens_.erase(it);
  if (screens_.empty()) {
    Close();
  } else {
    SyncGuestUi4Suppression();
    RequestPaint();
  }
}

bool HostUi::Open(std::unique_ptr<MenuScreen> screen) {
  if (!screen || !LoadAssets()) {
    return false;
  }
  screens_.clear();
  screens_.push_back(std::move(screen));
  diagnostics::RecordEvent("hostui.open", {{"screen", screens_.back()->title()}});
  pad_.Reset();
  draining_ = false;
  draw_skip_reported_ = false;
  drawn_since_open_ = false;
  if (!registered_) {
    registered_ = true;
    SetGuestUiActive(true);
    EnsureDrawer();
    window_.AddInputListener(this, kZOrder);
  }
  if (ui4_menu_renderer_) {
    ui4_menu_renderer_->ResetAnimation();
  }
  SyncGuestUi4Suppression();
  native_audio::forzatech_audio_bridge::TriggerUiCue(kUiCueMenuOpen);
  RequestPaint();
  return true;
}

void HostUi::Push(std::unique_ptr<MenuScreen> screen) {
  if (is_open() && screen) {
    screens_.push_back(std::move(screen));
    SyncGuestUi4Suppression();
    diagnostics::RecordEvent("hostui.screen", {{"screen", screens_.back()->title()},
                                               {"depth", std::to_string(screens_.size())}});
    RequestPaint();
  }
}

void HostUi::ReplaceTop(std::unique_ptr<MenuScreen> screen) {
  if (!is_open() || !screen) return;
  if (applying_) {
    replace_pending_ = std::move(screen);
    return;
  }
  screens_.back() = std::move(screen);
  SyncGuestUi4Suppression();
  RequestPaint();
}

void HostUi::Close() {
  if (applying_) {
    // A row's action is running; destroying its screen now would destroy
    // the running function. Apply closes once the action returns.
    close_pending_ = true;
    return;
  }
  // Screens left without finishing (a dialog closed with Start) cancel.
  while (!screens_.empty()) {
    auto screen = std::move(screens_.back());
    screens_.pop_back();
    screen->NotifyBack();
  }
  row_rects_.clear();
  hit_rects_.clear();
  hovered_target_ = -1;
  pointer_down_ = false;
  painted_screen_ = nullptr;
  if (!registered_) {
    return;
  }
  closed_via_ = input_source_;
  // Stay registered, drawing nothing, until the input is released.
  draining_ = true;
  drain_started_ = std::chrono::steady_clock::now();
  RequestPaint();
}

void HostUi::FinishClose() {
  draining_ = false;
  dialog_mode_ = false;
  held_keys_.clear();
  if (!registered_) {
    return;
  }
  registered_ = false;
  window_.RemoveInputListener(this);
  SetGuestUiActive(false);
  native_renderer::forzatech_bridge::SetHostUiLivePreview(false);
  native_renderer::forzatech_bridge::SetHostUiSuppressingGuestUi4(false);
  if (toasts_.empty() && !HasHud()) {
    ReleaseDrawer();
  }
  // Unregistered: the drawer, the input listener and the guest input
  // capture are all released.
  diagnostics::RecordEvent("hostui.closed",
                           {{"via", closed_via_}, {"drawn", drawn_since_open_ ? "1" : "0"}});
  closed_via_ = "app";
  RequestPaint();
}

bool HostUi::InputReleased() {
  if (!held_keys_.empty()) {
    return false;
  }
  if (!input_system_) {
    return true;
  }
  rex::input::X_INPUT_STATE state = {};
  using rex::X_RESULT;  // X_ERROR_SUCCESS expands to an unqualified cast
  if (input_system_->GetHostPadState(0, &state) != X_ERROR_SUCCESS) {
    return true;
  }
  return !uint16_t(state.gamepad.buttons) && !state.gamepad.left_trigger &&
         !state.gamepad.right_trigger;
}

void HostUi::SetGuestUiActive(bool active) {
  if (guest_ui_active_ == active) {
    return;
  }
  guest_ui_active_ = active;
  if (active) {
    app_.AcquireGuestInputCapture();
    // XAM dialogs arrive with XN_SYS_UI already signalled by the dispatcher.
    signalled_system_ui_ = !dialog_mode_;
    if (signalled_system_ui_) {
      rex::kernel::xam::xeXamSetHostUIActive(true);
    }
  } else {
    app_.ReleaseGuestInputCapture();
    if (signalled_system_ui_) {
      rex::kernel::xam::xeXamSetHostUIActive(false);
    }
    signalled_system_ui_ = false;
  }
}

void HostUi::RequestPaint() {
  // SDL delivers typed characters (OnKeyChar) only while text input is on,
  // so it follows whether the top screen takes text (the XAM keyboard).
  window_.SetTextInputActive(!screens_.empty() && screens_.back()->accepts_text());
  presenter_.RequestUIPaintFromUIThread();
}

void HostUi::CaptureKey(int virtual_key) {
  RunOnTopScreen([virtual_key](MenuScreen& screen) { screen.CaptureKey(virtual_key); });
}

void HostUi::RunOnTopScreen(const std::function<void(MenuScreen&)>& callback) {
  applying_ = true;
  callback(*screens_.back());
  applying_ = false;
  if (close_pending_) {
    close_pending_ = false;
    finish_pending_ = nullptr;
    replace_pending_.reset();
    Close();
    return;
  }
  if (const MenuScreen* finished = std::exchange(finish_pending_, nullptr)) {
    RemoveScreen(finished);
    if (auto replaced = std::exchange(replace_pending_, nullptr)) {
      if (!screens_.empty()) screens_.back() = std::move(replaced);
      SyncGuestUi4Suppression();
      RequestPaint();
    }
    return;
  }
  if (auto replaced = std::exchange(replace_pending_, nullptr)) {
    if (!screens_.empty()) screens_.back() = std::move(replaced);
    SyncGuestUi4Suppression();
    RequestPaint();
    return;
  }
  RequestPaint();
}

void HostUi::SyncGuestUi4Suppression() {
  const bool live_preview =
      is_open() && screens_.back()->live_preview_mode() != LivePreviewMode::kOff;
  const bool suppress = ui4_menu_renderer_ && is_open() && !screens_.back()->painted() &&
                        screens_.back()->backdrop_gap().first >= 1.0f;
  native_renderer::forzatech_bridge::SetHostUiLivePreview(live_preview);
  native_renderer::forzatech_bridge::SetHostUiSuppressingGuestUi4(suppress || live_preview);
}

void HostUi::Apply(NavCommand command) {
  if (!is_open()) {
    return;
  }
  if (command == NavCommand::kClose) {
    native_audio::forzatech_audio_bridge::TriggerUiCue(kUiCueCancel);
    Close();
    return;
  }
  const size_t prev_focus = screens_.back()->focus();
  applying_ = true;
  const MenuScreen::Result result = screens_.back()->Handle(command);
  applying_ = false;
  if (command == NavCommand::kLeft || command == NavCommand::kRight) {
    if (ui4_menu_renderer_) {
      ui4_menu_renderer_->OnAdjust(command == NavCommand::kLeft ? -1 : 1);
    }
    if (result == MenuScreen::Result::kChanged) {
      native_audio::forzatech_audio_bridge::TriggerUiCue(kUiCueMove);
    }
  } else if (command == NavCommand::kUp || command == NavCommand::kDown) {
    if (!screens_.empty() && screens_.back()->focus() != prev_focus) {
      native_audio::forzatech_audio_bridge::TriggerUiCue(kUiCueMove);
    }
  } else if (command == NavCommand::kAccept) {
    native_audio::forzatech_audio_bridge::TriggerUiCue(kUiCueAccept);
  } else if (command == NavCommand::kAuxY) {
    if (result == MenuScreen::Result::kChanged) {
      native_audio::forzatech_audio_bridge::TriggerUiCue(kUiCueMove);
    }
  } else if (command == NavCommand::kBack) {
    native_audio::forzatech_audio_bridge::TriggerUiCue(kUiCueCancel);
  }
  if (close_pending_) {
    close_pending_ = false;
    finish_pending_ = nullptr;
    replace_pending_.reset();
    Close();
    return;
  }
  if (const MenuScreen* finished = std::exchange(finish_pending_, nullptr)) {
    RemoveScreen(finished);
    if (auto replaced = std::exchange(replace_pending_, nullptr)) {
      if (!screens_.empty()) screens_.back() = std::move(replaced);
      SyncGuestUi4Suppression();
      RequestPaint();
    }
    return;
  }
  if (auto replaced = std::exchange(replace_pending_, nullptr)) {
    if (!screens_.empty()) screens_.back() = std::move(replaced);
    SyncGuestUi4Suppression();
    RequestPaint();
    return;
  }
  if (result == MenuScreen::Result::kBack) {
    auto left = std::move(screens_.back());
    screens_.pop_back();
    left->NotifyBack();
    if (screens_.empty()) {
      Close();
      return;
    }
    SyncGuestUi4Suppression();
    diagnostics::RecordEvent("hostui.screen", {{"screen", screens_.back()->title()},
                                               {"depth", std::to_string(screens_.size())}});
  } else if (result == MenuScreen::Result::kChanged) {
    SyncGuestUi4Suppression();
  }
  RequestPaint();
}

void HostUi::PollPad() {
  if (is_open() && screens_.back()->ticks()) {
    // Polling runs inside Draw; tick after it, and keep painting so the
    // screen keeps ticking while the game does not present.
    window_.app_context().CallInUIThreadDeferred(
        [alive = std::weak_ptr<bool>(alive_), this] {
          if (alive.expired() || !is_open() || !screens_.back()->ticks()) {
            return;
          }
          RunOnTopScreen([](MenuScreen& screen) { screen.Tick(); });
        });
    pad_.Reset();
    return;
  }
  if (!input_system_) {
    return;
  }
  rex::input::X_INPUT_STATE state = {};
  using rex::X_RESULT;  // X_ERROR_SUCCESS expands to an unqualified cast
  if (input_system_->GetHostPadState(0, &state) != X_ERROR_SUCCESS) {
    return;
  }
  const auto now = uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - start_time_)
                                .count());
  std::vector<NavCommand> commands =
      pad_.Poll(uint16_t(state.gamepad.buttons), int16_t(state.gamepad.thumb_lx),
                int16_t(state.gamepad.thumb_ly), now);
  if (commands.empty()) {
    return;
  }
  // Polling runs inside Draw, where settings that resize the window or
  // recreate the swap chain must not apply; run the commands after it.
  window_.app_context().CallInUIThreadDeferred(
      [alive = std::weak_ptr<bool>(alive_), this, commands = std::move(commands)] {
        if (alive.expired()) {
          return;
        }
        input_source_ = "pad";
        for (NavCommand command : commands) {
          Apply(command);
        }
        input_source_ = "app";
      });
}

HostUi::Canvas HostUi::ComputeCanvas(rex::ui::UIDrawContext& context) const {
  float x = 0.0f, y = 0.0f;
  float width = float(context.render_target_width());
  float height = float(context.render_target_height());
  // An empty guest image falls back to the whole render target, so the menu
  // never draws at zero size.
  if (auto rect = presenter_.GetPaintedGuestOutputRectFromUIThread();
      rect && rect->width && rect->height) {
    x = float(rect->x);
    y = float(rect->y);
    width = float(rect->width);
    height = float(rect->height);
  }
  // Fit the 16:9 title space into the guest image.
  Canvas canvas;
  canvas.scale = std::min(width / kTitleWidth, height / kTitleHeight);
  canvas.x = x + (width - kTitleWidth * canvas.scale) * 0.5f;
  canvas.y = y + (height - kTitleHeight * canvas.scale) * 0.5f;
  return canvas;
}

HostUi::Text& HostUi::TextFor(Face face, float title_pixels) {
  const int pixels = std::max(1, int(std::lround(title_pixels * canvas_.scale)));
  const std::pair<int, int> key(int(face), pixels);
  for (auto& [existing, text] : texts_) {
    if (existing == key) {
      return text;
    }
  }
  std::vector<const BitmapFont*> fallbacks;
  for (const auto& font : fallback_fonts_) fallbacks.push_back(font.get());
  atlases_.push_back(
      std::make_unique<GlyphAtlas>(*fonts_[size_t(face)], float(pixels), std::move(fallbacks)));
  Text text;
  text.atlas = atlases_.back().get();
  texts_.emplace_back(key, std::move(text));
  return texts_.back().second;
}

void HostUi::PrepareText(Text& text, std::u32string_view string) {
  text.dirty |= text.atlas->Prepare(string);
  if (text.dirty) {
    // Batches drawn earlier this frame use the old texture; point them at the
    // replacement, which holds a superset of its glyphs.
    auto replacement = drawer_.CreateTexture(text.atlas->width(), text.atlas->height(),
                                             ImmediateTextureFilter::kLinear, false,
                                             text.atlas->rgba().data());
    if (text.texture) {
      for (Batch& batch : batches_) {
        if (batch.texture == text.texture.get()) {
          batch.texture = replacement.get();
        }
      }
    }
    text.texture = std::move(replacement);
    text.dirty = false;
  }
}

float HostUi::DrawText(Face face, float title_pixels, std::string_view string, float x,
                       float baseline, uint32_t color, float align) {
  Text& text = TextFor(face, title_pixels);
  const std::u32string decoded = DecodeUtf8(string);
  PrepareText(text, decoded);
  const GlyphAtlas& atlas = *text.atlas;
  const float width = atlas.Measure(decoded);
  // Snap the pen to whole pixels; the atlas samples at pixel centres.
  float pen_x = std::round(canvas_.x + x * canvas_.scale - width * align);
  const float pen_y = std::round(canvas_.y + baseline * canvas_.scale);
  const float inverse_width = 1.0f / float(atlas.width());
  const float inverse_height = 1.0f / float(atlas.height());
  for (char32_t code_point : decoded) {
    const GlyphAtlas::Entry* entry = atlas.Find(code_point);
    if (!entry) {
      continue;
    }
    if (entry->width && entry->height) {
      const float x0 = std::round(pen_x) + float(entry->left);
      const float y0 = pen_y + float(entry->top);
      Batch& batch = BatchFor(text.texture.get());
      const auto base = uint16_t(batch.vertices.size());
      const float u0 = float(entry->x) * inverse_width;
      const float v0 = float(entry->y) * inverse_height;
      const float u1 = float(entry->x + entry->width) * inverse_width;
      const float v1 = float(entry->y + entry->height) * inverse_height;
      const float x1 = x0 + float(entry->width);
      const float y1 = y0 + float(entry->height);
      batch.vertices.push_back({x0, y0, u0, v0, color});
      batch.vertices.push_back({x1, y0, u1, v0, color});
      batch.vertices.push_back({x1, y1, u1, v1, color});
      batch.vertices.push_back({x0, y1, u0, v1, color});
      for (uint16_t index : {0, 1, 2, 0, 2, 3}) {
        batch.indices.push_back(uint16_t(base + index));
      }
    }
    pen_x += entry->advance;
  }
  return width / canvas_.scale;
}

float HostUi::DrawWrapped(Face face, float title_pixels, std::string_view text, float x,
                          float top, float width, uint32_t color, int max_lines) {
  Text& measure = TextFor(face, title_pixels);
  const float line_height = title_pixels * 1.25f;
  float y = top;
  size_t start = 0;
  int lines = 0;
  while (start < text.size()) {
    // The longest run of whole words that fits; a hard break ends a line.
    size_t end = start, fitted = start;
    while (end < text.size()) {
      size_t next = end;
      while (next < text.size() && text[next] != ' ' && text[next] != '\n') {
        ++next;
      }
      const std::u32string candidate = DecodeUtf8(text.substr(start, next - start));
      PrepareText(measure, candidate);
      if (measure.atlas->Measure(candidate) / canvas_.scale > width) {
        if (fitted == start) {
          // One word wider than the line, as Japanese, Korean and Chinese
          // text without spaces is: break between characters.
          size_t at = start;
          while (at < next) {
            size_t step = at + 1;
            while (step < next && (uint8_t(text[step]) & 0xC0) == 0x80) ++step;
            const std::u32string prefix = DecodeUtf8(text.substr(start, step - start));
            PrepareText(measure, prefix);
            if (at != start && measure.atlas->Measure(prefix) / canvas_.scale > width) break;
            at = step;
          }
          fitted = end = at;
        }
        break;
      }
      fitted = next;
      end = next;
      if (end < text.size() && text[end] == '\n') {
        break;
      }
      ++end;
    }
    if (fitted == start) {
      fitted = std::min(text.size(), start + 1);
    }
    y += line_height;
    if (max_lines > 0 && ++lines == max_lines && fitted < text.size()) {
      // The last line allowed: end it in an ellipsis that still fits.
      std::string line(text.substr(start, fitted - start));
      const auto fits = [&](const std::string& candidate) {
        const std::u32string decoded = DecodeUtf8(candidate + "...");
        PrepareText(measure, decoded);
        return measure.atlas->Measure(decoded) / canvas_.scale <= width;
      };
      while (!line.empty() && !fits(line)) {
        const size_t space = line.find_last_of(' ');
        if (space != std::string::npos) {
          line.resize(space);
        } else {
          // Text without spaces: drop one whole character.
          size_t cut = line.size() - 1;
          while (cut > 0 && (uint8_t(line[cut]) & 0xC0) == 0x80) --cut;
          line.resize(cut);
        }
      }
      DrawText(face, title_pixels, line + "...", x, y, color);
      break;
    }
    DrawText(face, title_pixels, text.substr(start, fitted - start), x, y, color);
    start = fitted;
    while (start < text.size() && (text[start] == ' ' || text[start] == '\n')) {
      const bool hard_break = text[start] == '\n';
      ++start;
      if (hard_break) {
        break;
      }
    }
  }
  return y - top + line_height * 0.35f;
}

void HostUi::DrawRect(float x, float y, float width, float height, uint32_t color,
                      ImmediateTexture* texture, float skew, UvRect uv) {
  DrawGradient(x, y, width, height, color, color, texture, skew, uv);
}

void HostUi::DrawGradient(float x, float y, float width, float height, uint32_t left_color,
                          uint32_t right_color, ImmediateTexture* texture, float skew,
                          UvRect uv) {
  DrawQuad(x, y, width, height, {left_color, right_color, right_color, left_color}, texture,
           skew, uv);
}

void HostUi::DrawQuad(float x, float y, float width, float height,
                      const uint32_t (&colors)[4], ImmediateTexture* texture, float skew,
                      UvRect uv) {
  // Solid fills sample a white texel: the drawer's untextured path draws
  // nothing here.
  if (!texture) {
    texture = white_.get();
  }
  Batch& batch = BatchFor(texture);
  const float x0 = canvas_.x + x * canvas_.scale;
  const float y0 = canvas_.y + y * canvas_.scale;
  const float x1 = x0 + width * canvas_.scale;
  const float y1 = y0 + height * canvas_.scale;
  const float shift = skew * canvas_.scale;
  const auto base = uint16_t(batch.vertices.size());
  batch.vertices.push_back({x0 + shift, y0, uv.u0, uv.v0, colors[0]});
  batch.vertices.push_back({x1 + shift, y0, uv.u1, uv.v0, colors[1]});
  batch.vertices.push_back({x1, y1, uv.u1, uv.v1, colors[2]});
  batch.vertices.push_back({x0, y1, uv.u0, uv.v1, colors[3]});
  for (uint16_t index : {0, 1, 2, 0, 2, 3}) {
    batch.indices.push_back(uint16_t(base + index));
  }
}

HostUi::Batch& HostUi::BatchFor(ImmediateTexture* texture) {
  const auto same_clip = [this](const Batch& batch) {
    return batch.clipped == clipping_ &&
           (!clipping_ || std::equal(std::begin(clip_), std::end(clip_), batch.clip));
  };
  if (batches_.empty() || batches_.back().texture != texture || !same_clip(batches_.back()) ||
      batches_.back().vertices.size() > 60000) {
    Batch batch{.texture = texture, .clipped = clipping_};
    std::copy(std::begin(clip_), std::end(clip_), batch.clip);
    batches_.push_back(std::move(batch));
  }
  return batches_.back();
}

void HostUi::RecordLayout(const std::string& title, size_t first_batch, size_t first_vertex) {
  // Once per screen and output size: where the menu drew, against the
  // title's 90 % safe area, so scripted routes can check the layout.
  const std::string key = title + "@" + std::to_string(canvas_.x) + "," +
                          std::to_string(canvas_.y) + "," + std::to_string(canvas_.scale);
  if (key == layout_key_) {
    return;
  }
  layout_key_ = key;
  float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
  for (size_t b = first_batch; b < batches_.size(); ++b) {
    const auto& vertices = batches_[b].vertices;
    for (size_t v = b == first_batch ? first_vertex : 0; v < vertices.size(); ++v) {
      x0 = std::min(x0, vertices[v].x);
      y0 = std::min(y0, vertices[v].y);
      x1 = std::max(x1, vertices[v].x);
      y1 = std::max(y1, vertices[v].y);
    }
  }
  const float safe_x0 = canvas_.x + kSafeLeft * canvas_.scale;
  const float safe_y0 = canvas_.y + kSafeTop * canvas_.scale;
  const float safe_x1 = canvas_.x + kSafeRight * canvas_.scale;
  const float safe_y1 = canvas_.y + kSafeBottom * canvas_.scale;
  const bool inside = x0 >= safe_x0 && y0 >= safe_y0 && x1 <= safe_x1 && y1 <= safe_y1;
  const auto f = [](float value) { return std::to_string(int(std::lround(value))); };
  diagnostics::RecordEvent("hostui.layout",
                           {{"screen", title},
                            {"scale", std::to_string(canvas_.scale)},
                            {"content", f(x0) + "," + f(y0) + "," + f(x1) + "," + f(y1)},
                            {"safe", f(safe_x0) + "," + f(safe_y0) + "," + f(safe_x1) + "," +
                                         f(safe_y1)},
                            {"inside", inside ? "1" : "0"}});
}

void HostUi::Flush() {
  for (const Batch& batch : batches_) {
    if (batch.indices.empty()) {
      continue;
    }
    rex::ui::ImmediateDrawBatch draw_batch;
    draw_batch.vertices = batch.vertices.data();
    draw_batch.vertex_count = int(batch.vertices.size());
    draw_batch.indices = batch.indices.data();
    draw_batch.index_count = int(batch.indices.size());
    drawer_.BeginDrawBatch(draw_batch);
    rex::ui::ImmediateDraw draw;
    draw.count = int(batch.indices.size());
    draw.texture = batch.texture;
    if (batch.clipped) {
      draw.scissor = true;
      draw.scissor_left = batch.clip[0];
      draw.scissor_top = batch.clip[1];
      draw.scissor_right = batch.clip[2];
      draw.scissor_bottom = batch.clip[3];
    }
    drawer_.Draw(draw);
    drawer_.EndDrawBatch();
  }
  batches_.clear();
}

void HostUi::Draw(rex::ui::UIDrawContext& context) {
  if (draining_) {
    // A second is plenty for a press to end; never hold the guest longer.
    constexpr auto kMaximumDrain = std::chrono::seconds(1);
    if (InputReleased() || std::chrono::steady_clock::now() - drain_started_ > kMaximumDrain) {
      FinishClose();
    } else {
      RequestPaint();
    }
  } else if (is_open()) {
    DrawHud(context);
    PollPad();
    if (is_open()) {
      DrawMenu(context);
    }
  } else {
    DrawHud(context);
    DrawOverlay(context);
    DrawTrackChip(context);
  }
  DrawToasts(context);
  if (!registered_ && toasts_.empty()) {
    // Disc textures stay only while a menu or a notification uses them.
    horizon_textures_.clear();
    horizon_archive_.reset();
    horizon_archive_failed_ = false;
    if (!HasHud()) {
      ReleaseDrawer();
    }
  }
}

bool HostUi::HasHud() const {
  return (hud_source_ && !hud_source_().empty()) ||
         (track_source_ && !track_source_().title.empty()) ||
         (overlay_source_ && !overlay_source_().empty());
}

void HostUi::DrawOverlay(rex::ui::UIDrawContext& context) {
  if (!overlay_source_) return;
  const auto discs = overlay_source_();
  const auto window_width = window_.GetActualPhysicalWidth();
  const auto window_height = window_.GetActualPhysicalHeight();
  if (!window_width || !window_height) return;
  if (discs.empty() || !PrepareCanvas(context)) return;
  const float target_width = float(context.render_target_width());
  const float target_height = float(context.render_target_height());
  // The swapchain can be smaller than the window that receives touch events.
  const float scale_x = target_width / float(window_width);
  const float scale_y = target_height / float(window_height);
  drawer_.Begin(context, target_width, target_height);
  for (const auto& disc : discs) {
    const float x = disc.x * scale_x;
    const float y = disc.y * scale_y;
    const float radius_y = disc.radius * scale_y;
    DrawDisc(x, y, disc.radius * scale_x, radius_y,
             disc.pressed ? Rgba(255, 255, 255, 120) : Rgba(255, 255, 255, 45));
    if (!disc.label.empty()) {
      // Labels in title units: the canvas maps them back to these pixels.
      const float size = std::max(14.0f, radius_y / canvas_.scale * 0.55f);
      DrawText(Face::kLabel, size, disc.label, (x - canvas_.x) / canvas_.scale,
               (y - canvas_.y) / canvas_.scale + size * 0.35f, Rgba(255, 255, 255, 210),
               0.5f);
    }
  }
  Flush();
  drawer_.End();
  // The controls fade out after a while without a touch.
  RequestPaint();
}

void HostUi::DrawDisc(float x, float y, float radius_x, float radius_y, uint32_t color) {
  Batch& batch = BatchFor(white_.get());
  constexpr int kSegments = 32;
  const auto centre = uint16_t(batch.vertices.size());
  batch.vertices.push_back({x, y, 0.5f, 0.5f, color});
  for (int i = 0; i <= kSegments; ++i) {
    const float angle = float(i) * 6.2831853f / float(kSegments);
    batch.vertices.push_back(
        {x + radius_x * std::cos(angle), y + radius_y * std::sin(angle), 0.5f, 0.5f, color});
  }
  for (int i = 0; i < kSegments; ++i) {
    batch.indices.push_back(centre);
    batch.indices.push_back(uint16_t(centre + 1 + i));
    batch.indices.push_back(uint16_t(centre + 2 + i));
  }
}

void HostUi::HudChanged() {
  if (HasHud() && LoadAssets()) {
    EnsureDrawer();
  }
  RequestPaint();
}

void HostUi::DrawHud(rex::ui::UIDrawContext& context) {
  if (!hud_source_) return;
  const auto labels = hud_source_();
  if (labels.empty() || !PrepareCanvas(context)) return;
  drawer_.Begin(context, float(context.render_target_width()),
                float(context.render_target_height()));
  for (const auto& label : labels) {
    // A one-pixel shadow keeps light text readable over the sky.
    DrawText(Face::kLabel, label.size, label.text, label.x + 1.5f, label.y + 1.5f,
             Rgba(0, 0, 0, 200));
    DrawText(Face::kLabel, label.size, label.text, label.x, label.y, kWhite);
  }
  Flush();
  drawer_.End();
}

bool HostUi::PrepareCanvas(rex::ui::UIDrawContext& context) {
  canvas_ = ComputeCanvas(context);
  if (canvas_.scale <= 0.0f) {
    return false;
  }
  if (canvas_.scale != atlas_scale_) {
    // New output size: rasterize the fonts again at the new pixel sizes.
    batches_.clear();
    texts_.clear();
    atlases_.clear();
    atlas_scale_ = canvas_.scale;
  }
  return true;
}

namespace {

float EaseOut(float t) {
  t = std::clamp(t, 0.0f, 1.0f);
  return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
}

// Overshoots a little before settling at 1 (a pop).
float EaseBack(float t) {
  t = std::clamp(t, 0.0f, 1.0f);
  constexpr float kOvershoot = 1.9f;
  const float u = t - 1.0f;
  return 1.0f + u * u * ((kOvershoot + 1.0f) * u + kOvershoot);
}

}  // namespace

void HostUi::DrawToasts(rex::ui::UIDrawContext& context) {
  if (toasts_.empty() || !PrepareCanvas(context)) {
    return;
  }
  // One at a time in the top of the safe area, where the title's own
  // notifications do not sit: plain ones 5 s with a quarter-second fade,
  // achievement ones a little longer for their entrance.
  const auto now = std::chrono::steady_clock::now();
  using Style = ToastSpec::Style;
  float show_seconds = 2.0f;
  float age = 0.0f;
  while (!toasts_.empty()) {
    Toast& front = toasts_.front();
    if (front.shown == std::chrono::steady_clock::time_point{}) {
      front.shown = now;
    }
    const Style style = front.spec.style;
    const bool has_backlog = toasts_.size() > 1u;
    if (front.spec.duration_seconds > 0.0f) {
      show_seconds = front.spec.duration_seconds;
    } else if (style == Style::kPlain) {
      show_seconds = has_backlog ? 1.2f : 2.0f;
    } else if (style == Style::kMilestone) {
      show_seconds = has_backlog ? 2.2f : 4.0f;
    } else if (style == Style::kLarge) {
      show_seconds = 7.0f;
    } else {
      show_seconds = 6.0f;
    }
    age = std::chrono::duration<float>(now - front.shown).count();
    if (age >= show_seconds) {
      toasts_.pop_front();
      continue;
    }
    break;
  }
  if (toasts_.empty()) {
    RequestPaint();
    return;
  }
  Toast& toast = toasts_.front();
  const Style style = toast.spec.style;
  drawer_.Begin(context, float(context.render_target_width()),
                float(context.render_target_height()));
  if (style == Style::kPlain) {
    constexpr float kFadeSeconds = 0.25f;
    DrawPlainToast(toast,
                   std::clamp(std::min(age, show_seconds - age) / kFadeSeconds, 0.0f, 1.0f));
  } else {
    DrawAchievementToast(toast, age, show_seconds);
  }
  Flush();
  drawer_.End();
  RequestPaint();
}

void HostUi::DrawPlainToast(const Toast& toast, float alpha) {
  const auto fade = [alpha](uint32_t color) { return Fade(color, alpha); };
  const ToastSpec& spec = toast.spec;
  constexpr float kWidth = 520.0f, kHeight = 96.0f;
  const float left = (kTitleWidth - kWidth) * 0.5f;
  const float top = kSafeTop + 8.0f;
  DrawGradient(left, top, kWidth, kHeight, fade(kBackdropLeft), fade(kBackdropRight));
  DrawRect(left, top, 8.0f, kHeight, fade(kMagenta));
  float text_left = left + 28.0f;
  if (spec.icon) {
    DrawRect(left + 24.0f, top + 16.0f, 64.0f, 64.0f, fade(kWhite), spec.icon);
    text_left = left + 104.0f;
  }
  DrawText(Face::kLabel, kBadgeSize, spec.heading, text_left, top + 28.0f, fade(kMagenta));
  DrawText(Face::kDisplay, 30.0f, spec.title, text_left, top + 60.0f, fade(kWhite));
  if (!spec.detail.empty()) {
    DrawText(Face::kLabel, kBadgeSize, spec.detail, text_left, top + 84.0f, fade(kDimWhite));
  }
}

void HostUi::DrawAchievementToast(const Toast& toast, float age, float show_seconds) {
  using Style = ToastSpec::Style;
  const ToastSpec& spec = toast.spec;
  const bool large = spec.style == Style::kLarge;
  const bool milestone = spec.style == Style::kMilestone;
  const bool banner = spec.style == Style::kBanner;
  const float width = large || banner ? 640.0f : 560.0f;
  const float height = large || banner ? 124.0f : milestone ? 92.0f : 104.0f;
  // In: a 0.3 s slide down from above the screen; out: the reverse.
  const float in = EaseOut(age / 0.3f);
  const float out = EaseOut((show_seconds - age) / 0.35f);
  const float shown = std::min(in, out);
  const float alpha = std::clamp(shown * 1.4f, 0.0f, 1.0f);
  const auto fade = [alpha](uint32_t color) { return Fade(color, alpha); };
  const float left = (kTitleWidth - width) * 0.5f;
  const float rest = kSafeTop + 8.0f;
  const float top = rest - (1.0f - shown) * (height + rest);

  // A soft shadow, the panel, a grain of the title's dirt texture over it and
  // the magenta edge of the pause menu.
  if (ImmediateTexture* shadow = HorizonTexture("menu_shadow.xds", TextureMode::kColor)) {
    DrawRect(left - 24.0f, top - 12.0f, width + 48.0f, height + 40.0f,
             fade(Rgba(0, 0, 0, 170)), shadow);
  }
  DrawGradient(left, top, width, height, fade(Rgba(14, 10, 20, 245)),
               fade(Rgba(30, 14, 34, 225)));
  if (ImmediateTexture* grain = HorizonTexture("DirtMasks/Panel01.xds", TextureMode::kMask)) {
    DrawRect(left, top, width, height, fade(Rgba(255, 255, 255, 14)), grain);
  }
  DrawRect(left, top, 8.0f, height, fade(kMagenta));
  DrawRect(left + 8.0f, top + height - 3.0f, width - 8.0f, 3.0f, fade(Rgba(230, 0, 126, 120)));

  float text_left = left + 30.0f;
  const float icon_size = large || banner ? 88.0f : 72.0f;
  const float icon_x = left + 26.0f, icon_y = top + (height - icon_size) * 0.5f;
  if (large) {
    // A warm glow blooms behind the icon of the bigger unlocks.
    if (ImmediateTexture* glow = HorizonTexture("light_leak.xds", TextureMode::kLuminance)) {
      const float bloom = EaseOut((age - 0.2f) / 0.6f);
      DrawRect(icon_x - 40.0f, icon_y - 40.0f, icon_size + 80.0f, icon_size + 80.0f,
               fade(Fade(Rgba(255, 180, 60), 0.75f * bloom)), glow);
    }
  }
  if (banner && !spec.badge.empty()) {
    // The banner's badge (a wristband) slides in from the left.
    if (ImmediateTexture* badge = HorizonTexture(spec.badge, TextureMode::kColor)) {
      const float badge_height = icon_size * 0.9f;
      const float badge_width = badge_height * spec.badge_aspect;
      const float slide = (1.0f - EaseBack((age - 0.15f) / 0.5f)) * 40.0f;
      DrawRect(icon_x - slide, top + (height - badge_height) * 0.5f, badge_width, badge_height,
               fade(kWhite), badge, 0.0f, spec.badge_uv);
      text_left = icon_x + badge_width + 22.0f;
    }
  } else if (spec.icon) {
    // The icon pops in after the panel arrives.
    const float pop = EaseBack((age - 0.18f) / 0.42f);
    const float size = icon_size * std::max(pop, 0.0f);
    const float cx = icon_x + icon_size * 0.5f, cy = icon_y + icon_size * 0.5f;
    DrawRect(cx - size * 0.5f - 3.0f, cy - size * 0.5f - 3.0f, size + 6.0f, size + 6.0f,
             fade(Rgba(255, 255, 255, 60)));
    DrawRect(cx - size * 0.5f, cy - size * 0.5f, size, size, fade(kWhite), spec.icon);
    text_left = icon_x + icon_size + 22.0f;
  }

  const float title_size = large || banner ? 34.0f : 30.0f;
  const float heading_y = top + (milestone ? 26.0f : large || banner ? 34.0f : 30.0f);
  DrawText(Face::kLabel, kBadgeSize, spec.heading, text_left, heading_y,
           fade(large ? Rgba(255, 190, 70) : kMagenta));
  const float title_y = heading_y + title_size + 2.0f;
  DrawText(Face::kDisplay, title_size, spec.title, text_left, title_y, fade(kWhite));

  const float detail_y = title_y + 26.0f;
  if (milestone && spec.progress >= 0.0f) {
    // The milestone's bar fills to its new value.
    const float bar_width = left + width - 32.0f - text_left;
    const float fill = std::clamp(spec.progress, 0.0f, 1.0f) * EaseOut((age - 0.25f) / 0.8f);
    ImmediateTexture* empty = HorizonTexture("DirtTextures/StatBarEmpty.xds", TextureMode::kMask);
    ImmediateTexture* full = HorizonTexture("DirtTextures/StatBarFill.xds", TextureMode::kMask);
    constexpr UvRect kBar = {0.0f, 0.28f, 1.0f, 0.69f};
    DrawRect(text_left, detail_y - 14.0f, bar_width, 12.0f, fade(Rgba(255, 255, 255, 50)), empty,
             0.0f, kBar);
    DrawRect(text_left, detail_y - 14.0f, bar_width * fill, 12.0f, fade(kMagenta), full, 0.0f,
             {0.0f, kBar.v0, fill, kBar.v1});
    DrawText(Face::kLabel, kBadgeSize, spec.detail, left + width - 32.0f, heading_y,
             fade(kWhite), 1.0f);
  } else {
    float detail_x = text_left;
    if (spec.gamerscore) {
      // The gamerscore counts up, then the rest of the line follows.
      const float count = EaseOut((age - 0.4f) / 0.8f);
      const auto shown_score = uint32_t(std::lround(float(spec.gamerscore) * count));
      detail_x += DrawText(Face::kLabel, kValueSize - 4.0f, "+" + std::to_string(shown_score) + "G",
                           detail_x, detail_y, fade(Rgba(255, 190, 70))) +
                  14.0f;
    }
    if (!spec.detail.empty()) {
      DrawText(Face::kLabel, kBadgeSize, spec.detail, detail_x, detail_y - 2.0f,
               fade(kDimWhite));
    }
  }

  if (large && !spec.badge.empty()) {
    // The trophy sticker lands on the right.
    if (ImmediateTexture* sticker = HorizonTexture(spec.badge, TextureMode::kColor)) {
      const float land = EaseBack((age - 0.55f) / 0.45f);
      const float size = 84.0f * std::max(land, 0.0f);
      const float cx = left + width - 60.0f, cy = top + height * 0.5f;
      DrawRect(cx - size * 0.5f, cy - size * 0.5f, size, size, fade(kWhite), sticker, 0.0f,
               spec.badge_uv);
    }
  }

  // One sheen pass across the panel once it has landed.
  if (ImmediateTexture* sheen = HorizonTexture("Specular/SPEC_sheen.xds", TextureMode::kLuminance)) {
    const float pass = (age - 0.55f) / 0.7f;
    if (pass > 0.0f && pass < 1.0f) {
      const float sheen_width = 120.0f;
      const float x = left - sheen_width + (width + sheen_width) * pass;
      const float clip_left = std::max(x, left), clip_right = std::min(x + sheen_width, left + width);
      if (clip_right > clip_left) {
        const float u0 = (clip_left - x) / sheen_width, u1 = (clip_right - x) / sheen_width;
        DrawRect(clip_left, top, clip_right - clip_left, height,
                 fade(Rgba(255, 255, 255, 70)), sheen, 0.0f, {u0, 0.0f, u1, 1.0f});
      }
    }
  }
}

void HostUi::DrawTrackChip(rex::ui::UIDrawContext& context) {
  if (!track_source_) return;
  const TrackChip chip = track_source_();
  if (chip.title.empty() || !PrepareCanvas(context)) return;
  // Under the top-left corner of the safe area: small, out of the way of the
  // title's free-roam HUD and of the notifications at the top centre.
  constexpr float kWidth = 300.0f, kHeight = 58.0f;
  const float left = kSafeLeft, top = kSafeTop + 92.0f;
  drawer_.Begin(context, float(context.render_target_width()),
                float(context.render_target_height()));
  DrawGradient(left, top, kWidth, kHeight, Rgba(10, 8, 16, 200), Rgba(10, 8, 16, 90));
  DrawRect(left, top, 4.0f, kHeight, kMagenta);
  float text_left = left + 14.0f;
  if (chip.icon) {
    DrawRect(left + 12.0f, top + 9.0f, 40.0f, 40.0f, kWhite, chip.icon);
    text_left = left + 62.0f;
  }
  const float bar_width = left + kWidth - 12.0f - text_left;
  const float counter =
      chip.progress.empty()
          ? 0.0f
          : DrawText(Face::kLabel, kBadgeSize - 2.0f, chip.progress, left + kWidth - 12.0f,
                     top + 22.0f, Rgba(255, 190, 70), 1.0f) + 10.0f;
  // The title gets what the counter leaves, ending in an ellipsis if longer
  // (one line; DrawWrapped puts the baseline a line below its top).
  DrawWrapped(Face::kLabel, kBadgeSize, chip.title, text_left,
              top + 22.0f - kBadgeSize * 1.25f, bar_width - counter, kWhite, 1);
  DrawRect(text_left, top + 34.0f, bar_width, 6.0f, Rgba(255, 255, 255, 50));
  DrawRect(text_left, top + 34.0f, bar_width * std::clamp(chip.fraction, 0.0f, 1.0f), 6.0f,
           kMagenta);
  Flush();
  drawer_.End();
}

// Painter for a painted screen: forwards to the host UI's drawing in title
// pixels.
class ScreenPainter final : public Painter {
 public:
  explicit ScreenPainter(HostUi& host, float seconds) : host_(host), seconds_(seconds) {}

  void Rect(float x, float y, float width, float height, uint32_t color,
            ImmediateTexture* texture, float skew, UvRect uv) override {
    host_.DrawRect(x, y, width, height, color, texture, skew, uv);
  }
  void Gradient(float x, float y, float width, float height, uint32_t left, uint32_t right,
                ImmediateTexture* texture, float skew, UvRect uv) override {
    host_.DrawGradient(x, y, width, height, left, right, texture, skew, uv);
  }
  void VerticalGradient(float x, float y, float width, float height, uint32_t top,
                        uint32_t bottom) override {
    host_.DrawQuad(x, y, width, height, {top, top, bottom, bottom}, nullptr, 0.0f, {});
  }
  void Disc(float x, float y, float radius, uint32_t color) override {
    const auto& canvas = host_.canvas_;
    const float scaled_radius = radius * canvas.scale;
    host_.DrawDisc(canvas.x + x * canvas.scale, canvas.y + y * canvas.scale,
                   scaled_radius, scaled_radius, color);
  }
  float Text(Font font, float size, std::string_view text, float x, float baseline,
             uint32_t color, float align) override {
    return host_.DrawText(FaceOf(font), size, text, x, baseline, color, align);
  }
  float Measure(Font font, float size, std::string_view text) override {
    HostUi::Text& measure = host_.TextFor(FaceOf(font), size);
    const std::u32string decoded = DecodeUtf8(text);
    host_.PrepareText(measure, decoded);
    return measure.atlas->Measure(decoded) / host_.canvas_.scale;
  }
  float Wrapped(Font font, float size, std::string_view text, float x, float top, float width,
                uint32_t color, int max_lines) override {
    return host_.DrawWrapped(FaceOf(font), size, text, x, top, width, color, max_lines);
  }
  ImmediateTexture* Texture(std::string_view member, TextureMode mode) override {
    return host_.HorizonTexture(member, mode);
  }
  void Clip(float x, float y, float width, float height) override {
    const auto& canvas = host_.canvas_;
    host_.clipping_ = true;
    host_.clip_[0] = std::floor(canvas.x + x * canvas.scale);
    host_.clip_[1] = std::floor(canvas.y + y * canvas.scale);
    host_.clip_[2] = std::ceil(canvas.x + (x + width) * canvas.scale);
    host_.clip_[3] = std::ceil(canvas.y + (y + height) * canvas.scale);
  }
  void Unclip() override { host_.clipping_ = false; }
  void Hit(int target, float x, float y, float width, float height) override {
    const auto& canvas = host_.canvas_;
    float x0 = canvas.x + x * canvas.scale, y0 = canvas.y + y * canvas.scale;
    float x1 = x0 + width * canvas.scale, y1 = y0 + height * canvas.scale;
    if (host_.clipping_) {
      x0 = std::max(x0, host_.clip_[0]);
      y0 = std::max(y0, host_.clip_[1]);
      x1 = std::min(x1, host_.clip_[2]);
      y1 = std::min(y1, host_.clip_[3]);
    }
    if (x1 > x0 && y1 > y0) {
      host_.hit_rects_.push_back({target, x0, y0, x1, y1});
    }
  }
  float seconds() const override { return seconds_; }

 private:
  static HostUi::Face FaceOf(Font font) {
    return font == Font::kDisplay ? HostUi::Face::kDisplay : HostUi::Face::kLabel;
  }

  HostUi& host_;
  float seconds_;
};

ImmediateTexture* HostUi::HorizonTexture(std::string_view member, TextureMode mode) {
  std::string key(member);
  key += char('0' + int(mode));
  for (const auto& [name, texture] : horizon_textures_) {
    if (name == key) {
      return texture.get();
    }
  }
  if (!horizon_archive_ && !horizon_archive_failed_) {
    auto archive = Fh1Archive::Open(game_data_root_ / "media" / "ui" / "textures" / "Horizon.zip");
    if (archive) {
      horizon_archive_ = std::make_unique<Fh1Archive>(std::move(*archive));
    } else {
      horizon_archive_failed_ = true;
    }
  }
  auto texture =
      horizon_archive_ ? LoadTexture(drawer_, *horizon_archive_, member, mode) : nullptr;
  // A missing member is remembered too, so it is not read again every frame.
  horizon_textures_.emplace_back(std::move(key), std::move(texture));
  return horizon_textures_.back().second.get();
}

void HostUi::DrawPainted(MenuScreen& screen) {
  const auto now = std::chrono::steady_clock::now();
  if (painted_screen_ != &screen) {
    painted_screen_ = &screen;
    painted_since_ = now;
    hovered_target_ = -1;
  }
  hit_rects_.clear();
  ScreenPainter painter(*this, std::chrono::duration<float>(now - painted_since_).count());
  screen.Paint(painter);
  clipping_ = false;
}

void HostUi::DrawHelp(const std::vector<HelpEntry>& entries) {
  bool playstation = false;
  if (input_system_) {
    if (const auto device = input_system_->ActiveDevice(0)) {
      playstation = device->family == rex::input::PadFamily::kPlayStation;
    }
  }
  if (playstation && !button_square_) {
    constexpr int kGlyphSize = 64;
    const auto square = RasterizePadGlyph(PadGlyph::kSquare, kGlyphSize);
    const auto triangle = RasterizePadGlyph(PadGlyph::kTriangle, kGlyphSize);
    button_square_ = drawer_.CreateTexture(kGlyphSize, kGlyphSize,
                                           ImmediateTextureFilter::kLinear, false, square.data());
    button_triangle_ = drawer_.CreateTexture(
        kGlyphSize, kGlyphSize, ImmediateTextureFilter::kLinear, false, triangle.data());
  }
  float help_x = kRowsLeft - 16.0f;
  for (const HelpEntry& entry : entries) {
    ImmediateTexture* icon = nullptr;
    switch (entry.button) {
      case HelpButton::kA:
        icon = playstation ? button_cross_.get() : button_a_.get();
        break;
      case HelpButton::kB:
        icon = playstation ? button_circle_.get() : button_b_.get();
        break;
      case HelpButton::kX:
        icon = playstation ? button_square_.get()
                           : HorizonTexture("Controller/X_Button.xds", TextureMode::kColor);
        break;
      case HelpButton::kY:
        icon = playstation ? button_triangle_.get()
                           : HorizonTexture("Controller/Y_Button.xds", TextureMode::kColor);
        break;
      case HelpButton::kLB:
        icon = HorizonTexture("Controller/LBumper.xds", TextureMode::kColor);
        break;
      case HelpButton::kRB:
        icon = HorizonTexture("Controller/RBumper.xds", TextureMode::kColor);
        break;
    }
    if (icon) {
      DrawRect(help_x, kHelpBaseline - 24.0f, 30.0f, 30.0f, kWhite, icon);
      help_x += 36.0f;
    }
    if (entry.label.empty()) {
      continue;  // a button that shares the next entry's label
    }
    help_x += DrawText(Face::kLabel, kHelpSize, entry.label, help_x, kHelpBaseline, kWhite) + 32.0f;
  }
}

void HostUi::DrawTransformedQuad(const Affine2D& world_ui4, float half_w, float half_h,
                                 uint32_t color, ImmediateTexture* texture) {
  if (!texture) {
    texture = white_.get();
  }
  Batch& batch = BatchFor(texture);
  const float lx[4] = {-half_w, half_w, half_w, -half_w};
  const float ly[4] = {half_h, half_h, -half_h, -half_h};
  const float u[4] = {0.0f, 1.0f, 1.0f, 0.0f};
  const float v[4] = {0.0f, 0.0f, 1.0f, 1.0f};
  const auto base = uint16_t(batch.vertices.size());
  for (int i = 0; i < 4; ++i) {
    float ux = 0.0f, uy = 0.0f;
    world_ui4.TransformPoint(lx[i], ly[i], ux, uy);
    const float sx = canvas_.x + (640.0f + ux) * canvas_.scale;
    const float sy = canvas_.y + (360.0f - uy) * canvas_.scale;
    batch.vertices.push_back({sx, sy, u[i], v[i], color});
  }
  for (uint16_t index : {0, 1, 2, 0, 2, 3}) {
    batch.indices.push_back(uint16_t(base + index));
  }
}

void HostUi::ToWindowPoint(float ui4_x, float ui4_y, float& out_x, float& out_y) const {
  out_x = canvas_.x + (640.0f + ui4_x) * canvas_.scale;
  out_y = canvas_.y + (360.0f - ui4_y) * canvas_.scale;
}

float HostUi::MeasureTextTitlePx(Face face, float title_pixels, std::string_view string) {
  Text& text = TextFor(face, title_pixels);
  const std::u32string decoded = DecodeUtf8(string);
  PrepareText(text, decoded);
  return text.atlas->Measure(decoded) / canvas_.scale;
}

float HostUi::DrawTextTransformed(Face face, float title_pixels, std::string_view string,
                                  const Affine2D& world_ui4, uint32_t color, float align,
                                  bool vertical_center) {
  Text& text = TextFor(face, title_pixels);
  const std::u32string decoded = DecodeUtf8(string);
  PrepareText(text, decoded);
  const GlyphAtlas& atlas = *text.atlas;
  const float width_px = atlas.Measure(decoded);
  const float inv_scale = 1.0f / std::max(canvas_.scale, 0.001f);
  const float width_ui4 = width_px * inv_scale;
  // Vertical middle of cap/body box relative to baseline (Y up in UI4 space).
  const float baseline_y_ui4 = vertical_center ? (-title_pixels * 0.30f) : 0.0f;
  float pen_x = -width_ui4 * align;
  const float inverse_width = 1.0f / float(atlas.width());
  const float inverse_height = 1.0f / float(atlas.height());

  for (char32_t code_point : decoded) {
    const GlyphAtlas::Entry* entry = atlas.Find(code_point);
    if (!entry) continue;
    if (entry->width && entry->height) {
      const float x0 = pen_x + float(entry->left) * inv_scale;
      const float x1 = x0 + float(entry->width) * inv_scale;
      // GlyphAtlas `top` is offset from baseline in Y-down pixels (negative above baseline).
      const float y_top = baseline_y_ui4 - float(entry->top) * inv_scale;
      const float y_bot = y_top - float(entry->height) * inv_scale;
      const float u0 = float(entry->x) * inverse_width;
      const float v0 = float(entry->y) * inverse_height;
      const float u1 = float(entry->x + entry->width) * inverse_width;
      const float v1 = float(entry->y + entry->height) * inverse_height;

      Batch& batch = BatchFor(text.texture.get());
      const auto base = uint16_t(batch.vertices.size());
      const float lx[4] = {x0, x1, x1, x0};
      const float ly[4] = {y_top, y_top, y_bot, y_bot};
      const float us[4] = {u0, u1, u1, u0};
      const float vs[4] = {v0, v0, v1, v1};
      for (int i = 0; i < 4; ++i) {
        float ux = 0.0f, uy = 0.0f;
        world_ui4.TransformPoint(lx[i], ly[i], ux, uy);
        batch.vertices.push_back({canvas_.x + (640.0f + ux) * canvas_.scale,
                                  canvas_.y + (360.0f - uy) * canvas_.scale, us[i], vs[i], color});
      }
      for (uint16_t index : {0, 1, 2, 0, 2, 3}) {
        batch.indices.push_back(uint16_t(base + index));
      }
    }
    pen_x += entry->advance * inv_scale;
  }
  return width_ui4;
}

float HostUi::DrawWrappedTransformed(Face face, float title_pixels, std::string_view text,
                                     const Affine2D& world_ui4, float max_width, uint32_t color,
                                     int max_lines) {
  Text& measure = TextFor(face, title_pixels);
  const float line_height = title_pixels * 1.25f;
  float y = 0.0f;
  size_t start = 0;
  int lines = 0;
  while (start < text.size()) {
    size_t end = start, fitted = start;
    while (end < text.size()) {
      size_t next = end;
      while (next < text.size() && text[next] != ' ' && text[next] != '\n') ++next;
      const std::u32string candidate = DecodeUtf8(text.substr(start, next - start));
      PrepareText(measure, candidate);
      if (measure.atlas->Measure(candidate) / canvas_.scale > max_width) {
        if (fitted == start) {
          size_t at = start;
          while (at < next) {
            size_t step = at + 1;
            while (step < next && (uint8_t(text[step]) & 0xC0) == 0x80) ++step;
            const std::u32string prefix = DecodeUtf8(text.substr(start, step - start));
            PrepareText(measure, prefix);
            if (at != start && measure.atlas->Measure(prefix) / canvas_.scale > max_width) break;
            at = step;
          }
          fitted = end = at;
        }
        break;
      }
      fitted = next;
      end = next;
      if (end < text.size() && text[end] == '\n') break;
      ++end;
    }
    if (fitted == start) fitted = std::min(text.size(), start + 1);
    const Affine2D line_m = Affine2D::Multiply(world_ui4, Affine2D::Translate(0.0f, -y));
    if (max_lines > 0 && ++lines == max_lines && fitted < text.size()) {
      std::string line(text.substr(start, fitted - start));
      const auto fits = [&](const std::string& candidate) {
        const std::u32string decoded = DecodeUtf8(candidate + "...");
        PrepareText(measure, decoded);
        return measure.atlas->Measure(decoded) / canvas_.scale <= max_width;
      };
      while (!line.empty() && !fits(line)) {
        const size_t space = line.find_last_of(' ');
        if (space != std::string::npos) {
          line.resize(space);
        } else {
          size_t cut = line.size() - 1;
          while (cut > 0 && (uint8_t(line[cut]) & 0xC0) == 0x80) --cut;
          line.resize(cut);
        }
      }
      DrawTextTransformed(face, title_pixels, line + "...", line_m, color, 0.0f, true);
      y += line_height;
      break;
    }
    DrawTextTransformed(face, title_pixels, text.substr(start, fitted - start), line_m, color,
                        0.0f, true);
    y += line_height;
    start = fitted;
    while (start < text.size() && (text[start] == ' ' || text[start] == '\n')) {
      const bool hard_break = text[start] == '\n';
      ++start;
      if (hard_break) break;
    }
  }
  return y;
}

ImmediateTexture* HostUi::HelpButtonIconFor(HelpButton button) {
  bool playstation = false;
  if (input_system_) {
    if (const auto device = input_system_->ActiveDevice(0)) {
      playstation = device->family == rex::input::PadFamily::kPlayStation;
    }
  }
  if (playstation && !button_square_) {
    constexpr int kGlyphSize = 64;
    const auto square = RasterizePadGlyph(PadGlyph::kSquare, kGlyphSize);
    const auto triangle = RasterizePadGlyph(PadGlyph::kTriangle, kGlyphSize);
    button_square_ = drawer_.CreateTexture(kGlyphSize, kGlyphSize,
                                           ImmediateTextureFilter::kLinear, false, square.data());
    button_triangle_ = drawer_.CreateTexture(
        kGlyphSize, kGlyphSize, ImmediateTextureFilter::kLinear, false, triangle.data());
  }
  switch (button) {
    case HelpButton::kA: return playstation ? button_cross_.get() : button_a_.get();
    case HelpButton::kB: return playstation ? button_circle_.get() : button_b_.get();
    case HelpButton::kX:
      return playstation ? button_square_.get()
                         : HorizonTexture("Controller/X_Button.xds", TextureMode::kColor);
    case HelpButton::kY:
      return playstation ? button_triangle_.get()
                         : HorizonTexture("Controller/Y_Button.xds", TextureMode::kColor);
    case HelpButton::kLB: return HorizonTexture("Controller/LBumper.xds", TextureMode::kColor);
    case HelpButton::kRB: return HorizonTexture("Controller/RBumper.xds", TextureMode::kColor);
  }
  return nullptr;
}

void HostUi::DrawLiveStatsPill(const MenuScreen& screen) {
  const std::string stats = screen.live_stats();
  const std::string label =
      stats.empty() ? std::string("LIVE PREVIEW") : ("LIVE PREVIEW | " + stats);
  const float text_w = MeasureTextTitlePx(Face::kLabel, 18.0f, label);
  const float pill_w = std::min(520.0f, text_w + 38.0f);
  constexpr float kPillH = 28.0f;
  const float pill_x = kSafeRight - pill_w;
  const float pill_y = kSafeTop + 6.0f;
  DrawGradient(pill_x, pill_y, pill_w, kPillH, Rgba(12, 12, 16, 215), Rgba(18, 14, 22, 195));
  DrawRect(pill_x, pill_y, 4.0f, kPillH, kMagenta);
  DrawRect(pill_x + 11.0f, pill_y + 10.0f, 8.0f, 8.0f, kMagenta);
  DrawText(Face::kLabel, 18.0f, label, pill_x + 26.0f, pill_y + 20.0f, kWhite);
}

void HostUi::DrawSideBySideDescriptionBar(const MenuScreen& screen) {
  const auto& rows = screen.rows();
  const MenuRow* focused =
      (!rows.empty() && screen.focus() < rows.size()) ? &rows[screen.focus()] : nullptr;
  std::string desc = screen.body();
  if (focused && !focused->description.empty()) {
    if (!desc.empty()) desc += " ";
    desc += focused->description;
  }
  const std::string note = screen.note();
  if (desc.empty() && note.empty()) {
    return;
  }
  constexpr float kBarX = 76.0f;
  constexpr float kBarY = 556.0f;
  constexpr float kBarW = 514.0f;
  const float bar_h = (!desc.empty() && !note.empty()) ? 76.0f : 56.0f;
  DrawGradient(kBarX, kBarY, kBarW, bar_h, Rgba(12, 12, 16, 220), Rgba(16, 14, 20, 190));
  DrawRect(kBarX, kBarY, 4.0f, bar_h, kMagenta);
  float text_y = kBarY + 5.0f;
  if (!desc.empty()) {
    text_y += DrawWrapped(Face::kBody, 15.0f, desc, kBarX + 14.0f, text_y, kBarW - 26.0f,
                          Rgba(218, 218, 224, 255), 2);
  }
  if (!note.empty()) {
    DrawWrapped(Face::kLabel, 14.0f, note, kBarX + 14.0f, text_y - 2.0f, kBarW - 26.0f,
                kOrange, 1);
  }
}

void HostUi::DrawFullscreenPeekBar(const MenuScreen& screen) {
  const auto& rows = screen.rows();
  row_rects_.assign(rows.size(), RowRect{0.0f, 0.0f, -1.0f, -1.0f});
  const MenuRow* focused =
      (!rows.empty() && screen.focus() < rows.size()) ? &rows[screen.focus()] : nullptr;

  constexpr float kBarW = 760.0f;
  const float bar_x = (kTitleWidth - kBarW) * 0.5f;
  const std::string desc =
      (focused && !focused->description.empty()) ? focused->description : std::string();
  const float bar_h = desc.empty() ? 38.0f : 52.0f;
  constexpr float kHintH = 22.0f;
  const float hint_y = kSafeBottom - kHintH;
  const float bar_y = hint_y - 4.0f - bar_h;

  if (focused) {
    DrawGradient(bar_x, bar_y, kBarW, bar_h, Rgba(12, 12, 16, 215), Rgba(18, 14, 22, 195));
    DrawRect(bar_x, bar_y, 5.0f, bar_h, kMagenta);
    DrawRect(bar_x + 5.0f, bar_y + bar_h - 2.0f, kBarW - 5.0f, 2.0f, Rgba(250, 0, 100, 150));

    const float main_baseline = bar_y + 24.0f;
    const std::string counter =
        "[" + std::to_string(screen.focus() + 1u) + "/" + std::to_string(rows.size()) + "]";
    float pen_x = bar_x + 16.0f;
    pen_x += DrawText(Face::kLabel, 17.0f, counter, pen_x, main_baseline, kMagenta) + 10.0f;

    const bool enabled = focused->is_enabled();
    const uint32_t label_color = enabled ? kWhite : kDisabled;
    pen_x += DrawText(Face::kHeading, 20.0f, focused->label, pen_x, main_baseline, label_color);

    const bool pending = focused->restart_pending && focused->restart_pending();
    if (focused->restart_required || pending) {
      DrawText(Face::kLabel, 14.0f, "RESTART", pen_x + 10.0f, main_baseline - 2.0f,
               pending ? kOrange : kDisabled);
    }

    if (focused->value) {
      const std::string val = focused->value();
      const float val_right = bar_x + kBarW - 16.0f;
      if (focused->adjust && enabled) {
        const float arrow_w = DrawText(Face::kLabel, 20.0f, ">", val_right, main_baseline,
                                       kMagenta, 1.0f);
        const float val_x = val_right - arrow_w - 8.0f;
        const float val_w =
            DrawText(Face::kLabel, 20.0f, val, val_x, main_baseline, kWhite, 1.0f);
        DrawText(Face::kLabel, 20.0f, "<", val_x - val_w - 8.0f, main_baseline, kMagenta, 1.0f);
      } else {
        DrawText(Face::kLabel, 20.0f, val, val_right, main_baseline, label_color, 1.0f);
      }
    }

    if (!desc.empty()) {
      DrawWrapped(Face::kBody, 13.0f, desc, bar_x + 16.0f, bar_y + 27.0f, kBarW - 32.0f,
                  Rgba(205, 205, 212, 240), 1);
    }

    row_rects_[screen.focus()] = RowRect{
        canvas_.x + bar_x * canvas_.scale,
        canvas_.y + bar_y * canvas_.scale,
        canvas_.x + (bar_x + kBarW) * canvas_.scale,
        canvas_.y + (bar_y + bar_h) * canvas_.scale,
    };
  }

  constexpr std::string_view kHints =
      "[Y/TAB] MENU   [A / < >] CHANGE   [UP/DN] SETTING   [B] BACK";
  const float hint_baseline = hint_y + 16.0f;
  DrawText(Face::kLabel, 15.0f, kHints, kTitleWidth * 0.5f + 1.2f, hint_baseline + 1.2f,
           Rgba(0, 0, 0, 215), 0.5f);
  DrawText(Face::kLabel, 15.0f, kHints, kTitleWidth * 0.5f, hint_baseline,
           Rgba(242, 242, 246, 245), 0.5f);
}

void HostUi::DrawMenu(rex::ui::UIDrawContext& context) {
  if (!PrepareCanvas(context)) {
    if (!draw_skip_reported_) {
      draw_skip_reported_ = true;
      diagnostics::RecordEvent(
          "hostui.draw_skipped",
          {{"screen", screens_.back()->title()},
           {"target", std::to_string(context.render_target_width()) + "x" +
                          std::to_string(context.render_target_height())}});
    }
    return;
  }
  drawn_since_open_ = true;
  const MenuScreen& screen = *screens_.back();
  const LivePreviewMode preview_mode = screen.live_preview_mode();

  drawer_.Begin(context, float(context.render_target_width()),
                float(context.render_target_height()));
  // Dim the title behind the menu across the whole guest image, except for
  // the screen's gap or Live Preview mode (Side-by-Side fades only the left
  // panel 0..54%; Fullscreen Peek has zero dimming).
  const auto [gap_top, gap_bottom] = screen.backdrop_gap();
  const auto dim = [this, gap_top, gap_bottom, preview_mode](float width, float height) {
    if (preview_mode == LivePreviewMode::kFullscreenPeek) {
      return;
    }
    if (preview_mode == LivePreviewMode::kSideBySide) {
      const float solid_w = width * 0.46f;
      const float fade_w = width * 0.08f;
      DrawGradient(0.0f, 0.0f, solid_w, height, Rgba(8, 6, 12, 215), Rgba(8, 6, 12, 165));
      DrawGradient(solid_w, 0.0f, fade_w, height, Rgba(8, 6, 12, 165), Rgba(8, 6, 12, 0));
      return;
    }
    DrawGradient(0.0f, 0.0f, width, height * gap_top, kBackdropLeft, kBackdropRight);
    if (gap_bottom < 1.0f) {
      DrawGradient(0.0f, height * gap_bottom, width, height * (1.0f - gap_bottom),
                   kBackdropLeft, kBackdropRight);
    }
  };
  if (auto rect = presenter_.GetPaintedGuestOutputRectFromUIThread()) {
    const Canvas saved = canvas_;
    canvas_ = Canvas{float(rect->x), float(rect->y), 1.0f};
    dim(float(rect->width), float(rect->height));
    canvas_ = saved;
  } else {
    dim(kTitleWidth, kTitleHeight);
  }
  const size_t content_batch = batches_.empty() ? 0u : (batches_.size() - 1u);
  const size_t content_vertex = batches_.empty() ? 0u : batches_.back().vertices.size();

  if (screen.painted()) {
    // The screen lays out its own title and content.
    DrawPainted(*screens_.back());
    DrawHelp(screen.help());
    RecordLayout(screen.title(), content_batch, content_vertex);
    Flush();
    drawer_.End();
    RequestPaint();
    return;
  }
  painted_screen_ = nullptr;
  hit_rects_.clear();

  if (preview_mode == LivePreviewMode::kFullscreenPeek) {
    DrawLiveStatsPill(screen);
    DrawFullscreenPeekBar(screen);
    RecordLayout(screen.title(), content_batch, content_vertex);
    Flush();
    drawer_.End();
    RequestPaint();
    return;
  }

  if (ui4_menu_renderer_ && gap_top >= 1.0f) {
    struct Adapter final : Ui4MenuDrawContext {
      HostUi* self = nullptr;
      static Face MapFace(Ui4FontFace f) {
        switch (f) {
          case Ui4FontFace::kDisplay: return Face::kDisplay;
          case Ui4FontFace::kHeading: return Face::kHeading;
          case Ui4FontFace::kBody: return Face::kBody;
          case Ui4FontFace::kLabel:
          case Ui4FontFace::kCount:
            break;
        }
        return Face::kLabel;
      }
      void DrawTransformedQuad(const Affine2D& world_ui4, float half_w, float half_h,
                               uint32_t color, ImmediateTexture* texture) override {
        self->DrawTransformedQuad(world_ui4, half_w, half_h, color, texture);
      }
      float DrawTextTransformed(Ui4FontFace face, float title_pixels, std::string_view text,
                                const Affine2D& world_ui4, uint32_t color, float align,
                                bool vertical_center) override {
        return self->DrawTextTransformed(MapFace(face), title_pixels, text, world_ui4, color,
                                         align, vertical_center);
      }
      float MeasureText(Ui4FontFace face, float title_pixels, std::string_view text) override {
        return self->MeasureTextTitlePx(MapFace(face), title_pixels, text);
      }
      float DrawWrappedTransformed(Ui4FontFace face, float title_pixels, std::string_view text,
                                   const Affine2D& world_ui4, float max_width, uint32_t color,
                                   int max_lines) override {
        return self->DrawWrappedTransformed(MapFace(face), title_pixels, text, world_ui4,
                                            max_width, color, max_lines);
      }
      void ToWindowPoint(float ui4_x, float ui4_y, float& out_x, float& out_y) const override {
        self->ToWindowPoint(ui4_x, ui4_y, out_x, out_y);
      }
      ImmediateTexture* HelpButtonIcon(HelpButton button) override {
        return self->HelpButtonIconFor(button);
      }
    };
    Adapter adapter;
    adapter.self = this;
    std::vector<Ui4RowHitRect> hit_rects;
    ui4_menu_renderer_->Draw(screen, screens_.size() == 1u, hit_rects, adapter);
    row_rects_.resize(hit_rects.size());
    for (size_t i = 0; i < hit_rects.size(); ++i) {
      row_rects_[i] = RowRect{hit_rects[i].x0, hit_rects[i].y0, hit_rects[i].x1, hit_rects[i].y1};
    }
    if (preview_mode == LivePreviewMode::kSideBySide) {
      DrawSideBySideDescriptionBar(screen);
      DrawLiveStatsPill(screen);
    }
    RecordLayout(screen.title(), content_batch, content_vertex);
    Flush();
    drawer_.End();
    RequestPaint();
    return;
  }

  const bool side_by_side = (preview_mode == LivePreviewMode::kSideBySide);
  const float title_size = side_by_side ? 44.0f : kTitleSize;
  const float title_baseline = side_by_side ? 112.0f : kTitleBaseline;
  const float rows_left = side_by_side ? 86.0f : kRowsLeft;
  const float value_right = side_by_side ? 556.0f : kValueRight;
  const float row_size = side_by_side ? 26.0f : kRowSize;
  const float value_size = side_by_side ? 22.0f : kValueSize;
  const float row_pitch = side_by_side ? 42.0f : kRowPitch;
  const float rows_top_base = side_by_side ? 148.0f : kRowsTop;

  DrawText(Face::kDisplay, title_size, screen.title(), rows_left - 16.0f, title_baseline, kWhite);
  // A dialog's text sits between the title and its rows.
  float rows_top = rows_top_base;
  if (!screen.body().empty()) {
    const float body_width = side_by_side ? (value_right - rows_left) : (kSafeRight - rows_left - 64.0f);
    rows_top += DrawWrapped(Face::kLabel, value_size, screen.body(), rows_left, rows_top_base,
                            body_width, kDimWhite) +
                16.0f;
  }

  const auto& rows = screen.rows();
  // A note takes the last row's place, above the button help.
  const std::string note = screen.note();
  // The body takes the place of the rows it pushes down, so the last rows
  // scroll into view instead of sliding under the button help.
  const size_t body_rows = size_t(std::ceil((rows_top - rows_top_base) / row_pitch));
  const size_t max_rows = side_by_side ? 10u : kVisibleRows;
  const size_t room = max_rows > body_rows + 1 ? max_rows - body_rows : 1;
  const size_t visible_rows = note.empty() || room == 1 ? room : room - 1;
  size_t first = 0;
  if (rows.size() > visible_rows && screen.focus() >= visible_rows / 2) {
    first = std::min(screen.focus() - visible_rows / 2, rows.size() - visible_rows);
  }
  row_rects_.assign(rows.size(), RowRect{0, 0, -1, -1});
  for (size_t i = first; i < rows.size() && i < first + visible_rows; ++i) {
    const MenuRow& row = rows[i];
    const bool focused = i == screen.focus();
    const bool enabled = row.is_enabled();
    const float top = rows_top + float(i - first) * row_pitch;
    const float baseline = top + row_pitch * 0.72f;
    const float row_right =
        row.value ? (value_right + (side_by_side ? 24.0f : 40.0f))
                  : (side_by_side ? (value_right + 24.0f) : (rows_left + 560.0f));
    const float pad_left = side_by_side ? 16.0f : 36.0f;
    const float pad_right = side_by_side ? 16.0f : 36.0f;
    if (focused) {
      DrawRect(rows_left - pad_left, top + 2.0f, row_right - rows_left + pad_left + pad_right,
               row_pitch - 4.0f, kMagenta, selection_mask_.get(), side_by_side ? 6.0f : 10.0f,
               kSelectionMaskPanel);
    }
    const uint32_t label_color = !enabled ? kDisabled : (focused ? kWhite : kDimWhite);
    const float label_width =
        DrawText(Face::kDisplay, row_size, row.label, rows_left, baseline, label_color);
    // Rows that usually apply at once show the badge only while a change
    // still waits for a restart.
    const bool pending = row.restart_pending && row.restart_pending();
    if (row.restart_required || pending) {
      DrawText(Face::kLabel, side_by_side ? 14.0f : kBadgeSize, "RESTART",
               rows_left + label_width + 12.0f, baseline - 10.0f,
               pending ? kOrange : kDisabled);
    }
    if (row.value) {
      const std::string value = row.value();
      const float value_baseline = baseline - 2.0f;
      const float value_width =
          DrawText(Face::kLabel, value_size, value, value_right, value_baseline, label_color, 1.0f);
      if (focused && row.adjust) {
        const float arrow_gap = side_by_side ? 10.0f : 16.0f;
        DrawText(Face::kLabel, value_size, "<", value_right - value_width - arrow_gap,
                 value_baseline, kWhite, 1.0f);
        DrawText(Face::kLabel, value_size, ">", value_right + arrow_gap, value_baseline, kWhite);
      }
    }
    row_rects_[i] = RowRect{canvas_.x + (rows_left - pad_left) * canvas_.scale,
                            canvas_.y + top * canvas_.scale,
                            canvas_.x + (row_right + pad_right) * canvas_.scale,
                            canvas_.y + (top + row_pitch) * canvas_.scale};
  }

  if (side_by_side) {
    DrawLiveStatsPill(screen);
  }
  if (!note.empty()) {
    const float note_top = rows_top + float(std::min(rows.size(), visible_rows)) * row_pitch;
    const float max_note_width = side_by_side ? (value_right - rows_left) : (kSafeRight - rows_left);
    Text& measure = TextFor(Face::kLabel, value_size);
    const std::u32string decoded = DecodeUtf8(note);
    PrepareText(measure, decoded);
    if (!side_by_side && measure.atlas->Measure(decoded) / canvas_.scale <= max_note_width) {
      DrawText(Face::kLabel, value_size, note, rows_left, note_top + 44.0f, kOrange);
    } else {
      DrawWrapped(Face::kLabel, side_by_side ? 15.0f : 22.0f, note, rows_left, note_top + 2.0f,
                  max_note_width, kOrange, 2);
    }
  }

  // Button help bar, with the marks of the pad in hand.
  std::vector<HelpEntry> help_entries = {
      {HelpButton::kA, "SELECT"},
      {HelpButton::kB, screens_.size() > 1 ? "BACK" : "RESUME"}};
  if (screen.live_preview_supported()) {
    help_entries.push_back(
        {HelpButton::kY, side_by_side ? "PEEK WORLD [TAB]" : "LIVE PREVIEW [TAB]"});
  }
  DrawHelp(help_entries);

  RecordLayout(screen.title(), content_batch, content_vertex);
  Flush();
  drawer_.End();
  // Keep painting while open so the pad is polled even when the title is
  // paused and presents nothing new.
  RequestPaint();
}

void HostUi::OnKeyDown(rex::ui::KeyEvent& e) {
  const VirtualKey key = e.virtual_key();
  if (is_open() && screens_.back()->captures_keys()) {
    e.set_handled(true);
    if (!e.prev_state() && key != VirtualKey::kShift && key != VirtualKey::kControl &&
        key != VirtualKey::kMenu && key != VirtualKey::kLWin && key != VirtualKey::kRWin) {
      const ScopedInputSource source(input_source_, "key");
      CaptureKey(int(key));
    }
    return;
  }
  if (key >= VirtualKey::kF1 && key <= VirtualKey::kF24) {
    return;  // keybinds stay live
  }
  if (std::find(held_keys_.begin(), held_keys_.end(), int(key)) == held_keys_.end()) {
    held_keys_.push_back(int(key));
  }
  if (!is_open()) {
    return;
  }
  e.set_handled(true);
  const ScopedInputSource source(input_source_, "key");
  switch (key) {
    case VirtualKey::kUp:
    case VirtualKey::kNumpad8:
      Apply(NavCommand::kUp);
      break;
    case VirtualKey::kDown:
    case VirtualKey::kNumpad2:
      Apply(NavCommand::kDown);
      break;
    case VirtualKey::kLeft:
    case VirtualKey::kNumpad4:
      Apply(NavCommand::kLeft);
      break;
    case VirtualKey::kRight:
    case VirtualKey::kNumpad6:
      Apply(NavCommand::kRight);
      break;
    case VirtualKey::kSpace:
      // Typed as a character (OnKeyChar) on text-entry screens.
      if (!e.prev_state() && !screens_.back()->accepts_text()) {
        Apply(NavCommand::kAccept);
      }
      break;
    case VirtualKey::kReturn:
      if (!e.prev_state()) {
        Apply(NavCommand::kAccept);
      }
      break;
    case VirtualKey::kBack:
      if (screens_.back()->accepts_text()) {
        screens_.back()->InputText(U'\b');
        RequestPaint();
        break;
      }
      [[fallthrough]];
    case VirtualKey::kEscape:
      if (!e.prev_state()) {
        Apply(NavCommand::kBack);
      }
      break;
    default:
      // A painted screen's tabs and actions (LB/RB, X and Y on a pad),
      // or Live Preview mode cycling (Tab / T -> kAuxY) on supported menus.
      if (!e.prev_state() && !screens_.back()->accepts_text()) {
        if (screens_.back()->painted()) {
          switch (key) {
            case VirtualKey::kQ:
            case VirtualKey::kPrior:
              Apply(NavCommand::kPrevTab);
              break;
            case VirtualKey::kE:
            case VirtualKey::kNext:
            case VirtualKey::kTab:
              Apply(NavCommand::kNextTab);
              break;
            case VirtualKey::kR:
              Apply(NavCommand::kAuxX);
              break;
            case VirtualKey::kT:
              Apply(NavCommand::kAuxY);
              break;
            default:
              break;
          }
        } else if (screens_.back()->live_preview_supported() &&
                   (key == VirtualKey::kTab || key == VirtualKey::kT)) {
          Apply(NavCommand::kAuxY);
        }
      }
      break;
  }
}

int HostUi::HitTarget(float x, float y) const {
  // The last registered target on top wins.
  for (auto it = hit_rects_.rbegin(); it != hit_rects_.rend(); ++it) {
    if (x >= it->x0 && x < it->x1 && y >= it->y0 && y < it->y1) {
      return it->target;
    }
  }
  return -1;
}

void HostUi::OnKeyUp(rex::ui::KeyEvent& e) {
  held_keys_.erase(std::remove(held_keys_.begin(), held_keys_.end(), int(e.virtual_key())),
                   held_keys_.end());
  if (is_open() && !(e.virtual_key() >= VirtualKey::kF1 && e.virtual_key() <= VirtualKey::kF24)) {
    e.set_handled(true);
  }
}

void HostUi::OnKeyChar(rex::ui::KeyEvent& e) {
  if (!is_open()) {
    return;
  }
  e.set_handled(true);
  // The virtual key slot holds the typed code point.
  const auto code_point = char32_t(e.virtual_key());
  if (screens_.back()->accepts_text() && code_point >= 0x20 && code_point != 0x7F) {
    screens_.back()->InputText(code_point);
    RequestPaint();
  }
}

void HostUi::OnMouseMove(rex::ui::MouseEvent& e) {
  if (!is_open()) {
    return;
  }
  e.set_handled(true);
  if (screens_.back()->painted()) {
    const int target = HitTarget(float(e.x()), float(e.y()));
    if (target != hovered_target_ && !pointer_down_) {
      hovered_target_ = target;
      if (target >= 0 && screens_.back()->PointerAt(target, MenuScreen::Pointer::kHover)) {
        RequestPaint();
      }
    }
    return;
  }
  for (size_t i = 0; i < row_rects_.size(); ++i) {
    const RowRect& rect = row_rects_[i];
    if (float(e.x()) >= rect.x0 && float(e.x()) < rect.x1 && float(e.y()) >= rect.y0 &&
        float(e.y()) < rect.y1) {
      if (screens_.back()->focus() != i && screens_.back()->SetFocus(i)) {
        RequestPaint();
      }
      return;
    }
  }
}

void HostUi::OnMouseDown(rex::ui::MouseEvent& e) {
  if (!is_open()) {
    return;
  }
  e.set_handled(true);
  const ScopedInputSource source(input_source_, "mouse");
  if (screens_.back()->captures_keys()) {
    switch (e.button()) {
      case rex::ui::MouseEvent::Button::kLeft:
        CaptureKey(int(VirtualKey::kLButton));
        break;
      case rex::ui::MouseEvent::Button::kRight:
        CaptureKey(int(VirtualKey::kRButton));
        break;
      case rex::ui::MouseEvent::Button::kMiddle:
        CaptureKey(int(VirtualKey::kMButton));
        break;
      default:
        break;
    }
    return;
  }
  if (e.button() == rex::ui::MouseEvent::Button::kRight) {
    Apply(NavCommand::kBack);
    return;
  }
  if (e.button() != rex::ui::MouseEvent::Button::kLeft) {
    return;
  }
  if (screens_.back()->painted()) {
    // Acted on at release: a short press is a click on the target under it,
    // a long horizontal drag (a swipe on a touch screen) switches tabs.
    pointer_down_ = true;
    pointer_down_x_ = float(e.x());
    pointer_down_y_ = float(e.y());
    return;
  }
  // The row under the pointer, focused first: a mouse has hovered it
  // already, but a tap on a touch screen arrives with no hover (AP-4.3).
  size_t focus = row_rects_.size();
  for (size_t i = 0; i < row_rects_.size(); ++i) {
    const RowRect& rect = row_rects_[i];
    if (float(e.x()) >= rect.x0 && float(e.x()) < rect.x1 && float(e.y()) >= rect.y0 &&
        float(e.y()) < rect.y1) {
      focus = i;
      break;
    }
  }
  if (focus >= row_rects_.size() || focus >= screens_.back()->rows().size()) {
    return;
  }
  if (focus != screens_.back()->focus() && !screens_.back()->SetFocus(focus)) {
    return;  // not a row that takes focus
  }
  const MenuRow& row = screens_.back()->rows()[focus];
  if (row.value && row.adjust) {
    // Clicking a value row steps it: on the value's left part backwards,
    // anywhere else forwards.
    const RowRect& rect = row_rects_[focus];
    const LivePreviewMode preview_mode = screens_.back()->live_preview_mode();
    const float split =
        (preview_mode == LivePreviewMode::kFullscreenPeek)
            ? (rect.x0 + (rect.x1 - rect.x0) * 0.72f)
            : ((ui4_menu_renderer_ || preview_mode == LivePreviewMode::kSideBySide)
                   ? (rect.x0 + (rect.x1 - rect.x0) * 0.77f)
                   : (canvas_.x + (kValueRight - 60.0f) * canvas_.scale));
    Apply(float(e.x()) < split ? NavCommand::kLeft : NavCommand::kRight);
  } else {
    Apply(NavCommand::kAccept);
  }
}

void HostUi::OnMouseUp(rex::ui::MouseEvent& e) {
  if (!is_open()) {
    return;
  }
  e.set_handled(true);
  if (!pointer_down_ || e.button() != rex::ui::MouseEvent::Button::kLeft) {
    return;
  }
  pointer_down_ = false;
  if (!screens_.back()->painted()) {
    return;
  }
  const ScopedInputSource source(input_source_, "mouse");
  const float dx = float(e.x()) - pointer_down_x_;
  const float dy = float(e.y()) - pointer_down_y_;
  const float swipe = 0.1f * kTitleWidth * std::max(canvas_.scale, 0.01f);
  if (std::abs(dx) > swipe && std::abs(dx) > 2.0f * std::abs(dy)) {
    Apply(dx < 0.0f ? NavCommand::kNextTab : NavCommand::kPrevTab);
    return;
  }
  const int target = HitTarget(pointer_down_x_, pointer_down_y_);
  if (target >= 0) {
    hovered_target_ = target;
    applying_ = true;
    const bool changed = screens_.back()->PointerAt(target, MenuScreen::Pointer::kClick);
    applying_ = false;
    if (close_pending_) {
      close_pending_ = false;
      finish_pending_ = nullptr;
      Close();
      return;
    }
    if (const MenuScreen* finished = std::exchange(finish_pending_, nullptr)) {
      RemoveScreen(finished);
      return;
    }
    if (changed) {
      RequestPaint();
    }
  }
}

void HostUi::OnMouseWheel(rex::ui::MouseEvent& e) {
  if (!is_open()) {
    return;
  }
  e.set_handled(true);
  const ScopedInputSource source(input_source_, "mouse");
  if (screens_.back()->painted() && e.scroll_y() != 0) {
    if (screens_.back()->Scroll(e.scroll_y() > 0 ? -1 : 1)) {
      RequestPaint();
      return;
    }
  }
  if (e.scroll_y() > 0) {
    Apply(NavCommand::kUp);
  } else if (e.scroll_y() < 0) {
    Apply(NavCommand::kDown);
  }
}

}  // namespace pinyon_shift::hostui
