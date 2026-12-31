#pragma once

// The on-screen controller for touch screens (AP-4.2): a steering stick on
// the left, throttle, brake and the face buttons on the right, and Back and
// Start at the top, drawn over the game by the host UI and read by the title
// as a synthetic pad on user 0 beside any real controller. It shows itself on
// the first touch and hides after a while without one, so a player with a
// controller never sees it.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <rex/input/input.h>
#include <rex/input/input_driver.h>
#include <rex/ui/window_listener.h>

namespace pinyon_shift::ui {

class TouchPad final : public rex::ui::WindowInputListener {
 public:
  enum class Mode : uint8_t {
    kAuto = 0,  // Show on touch; hide immediately on physical gamepad input or 20 s idle.
    kOn = 1,    // Always show (unless host menu suspended); ignore gamepad auto-hide.
    kOff = 2,   // Disabled; never draw or inject synthetic touch inputs.
  };

  // One control drawn as a disc, in window pixels.
  struct Shape {
    float x = 0.0f, y = 0.0f, radius = 0.0f;
    std::string label;
    bool pressed = false;
    bool stick = false;
    float stick_x = 0.0f, stick_y = 0.0f;  // the knob, for the stick
  };

  static TouchPad& Get();
  static Mode ParseMode(std::string_view mode_str, bool legacy_enabled = true);

  // The synthetic pad the title reads; owned by the input system.
  std::unique_ptr<rex::input::InputDriver> CreateDriver();

  // Called when the overlay should be drawn again (state or visibility).
  void SetChangedCallback(std::function<void()> callback);
  // While the host menus are open they take the touches (as mouse clicks).
  void SetSuspended(bool suspended);
  void SetMode(Mode mode);
  Mode GetMode() const;
  // Called from InputSystem when any physical gamepad produces non-neutral input.
  void OnGamepadInput();
  // Reset transient visibility / gesture state (used by unit tests and restart).
  void ResetForTesting();

  void OnTouchEvent(rex::ui::TouchEvent& e) override;
  // Deterministic touch input entry point (used by OnTouchEvent and unit tests).
  void ProcessTouch(rex::ui::TouchEvent::Action action, uint32_t pointer_id, float x, float y,
                    float width, float height, std::chrono::steady_clock::time_point now);

  bool Visible() const;
  bool VisibleAt(std::chrono::steady_clock::time_point now) const;
  std::vector<Shape> Shapes(float width, float height) const;
  rex::input::X_INPUT_GAMEPAD State() const;

 private:
  enum class Control : uint8_t {
    kNone,
    kStick,
    kThrottle,
    kBrake,
    kA,
    kB,
    kX,
    kY,
    kLeftBumper,
    kRightBumper,
    kBack,
    kStart,
  };
  struct Finger {
    Control control = Control::kNone;
    float origin_x = 0.0f, origin_y = 0.0f;  // the stick's centre
    float x = 0.0f, y = 0.0f;
  };
  struct Layout {
    Control control;
    const char* label;
    float x, y;    // fraction of the window width and height
    float radius;  // fraction of the window height
  };

  static const std::vector<Layout>& Controls();
  // A control's centre in window pixels, inside the safe area.
  void Place(const Layout& control, float width, float height, float& x, float& y) const;
  Control Hit(float x, float y, float width, float height) const;
  void Changed();

  mutable std::mutex mutex_;
  std::map<uint32_t, Finger> fingers_;
  // Active touch pointers held while hidden_by_gamepad_ is true, mapped to their
  // kDown timestamp so we require an intentional two-finger tap, double-tap
  // (<= 400 ms), or >= 250 ms hold to re-show touch controls.
  std::map<uint32_t, std::chrono::steady_clock::time_point> hidden_pointers_;
  std::chrono::steady_clock::time_point last_hidden_down_{};
  float width_ = 0.0f, height_ = 0.0f;
  // The display cutout's margins (Window::GetSafeAreaInsets), in pixels.
  float safe_left_ = 0.0f, safe_top_ = 0.0f, safe_right_ = 0.0f, safe_bottom_ = 0.0f;
  bool suspended_ = false;
  bool hidden_by_gamepad_ = false;
  std::atomic<uint8_t> mode_{static_cast<uint8_t>(Mode::kAuto)};
  std::atomic<bool> visible_hint_{false};
  std::chrono::steady_clock::time_point last_touch_{};
  std::function<void()> changed_;
};

}  // namespace pinyon_shift::ui
