#include "ui/touch_pad.h"

#include <algorithm>
#include <cmath>

#include <rex/logging.h>
#include <rex/ui/ui_event.h>
#include <rex/ui/window.h>

namespace pinyon_shift::ui {
namespace {

using rex::input::DeviceId;
using rex::X_RESULT;
using rex::X_STATUS;

constexpr DeviceId kTouchDevice = static_cast<DeviceId>(0x54434850);  // TCHP
// Hidden this long after the last touch: a controller player never sees it.
constexpr auto kVisibleAfterTouch = std::chrono::seconds(20);
// Intentional re-show gesture thresholds after physical gamepad activity hid the overlay.
constexpr auto kReshowDoubleTapWindow = std::chrono::milliseconds(400);
constexpr auto kReshowHoldDuration = std::chrono::milliseconds(250);
// The stick's travel, as a fraction of the window height.
constexpr float kStickTravel = 0.11f;

class TouchPadDriver final : public rex::input::InputDriver {
 public:
  explicit TouchPadDriver(TouchPad& pad) : InputDriver(nullptr, 0), pad_(pad) {}
  X_STATUS Setup() override { return X_STATUS_SUCCESS; }
  void EnumerateDevices(std::vector<rex::input::DeviceInfo>& out) override {
    rex::input::DeviceInfo info;
    info.id = kTouchDevice;
    info.name = "Touch screen controls";
    info.synthetic = true;
    out.push_back(std::move(info));
  }
  X_RESULT GetDeviceState(DeviceId id, rex::input::X_INPUT_STATE* out) override {
    if (id != kTouchDevice) {
      return X_ERROR_DEVICE_NOT_CONNECTED;
    }
    if (out) {
      *out = {};
      out->gamepad = pad_.State();
      out->packet_number = ++packet_;
    }
    return X_ERROR_SUCCESS;
  }
  X_RESULT GetDeviceCapabilities(DeviceId id, uint32_t,
                                 rex::input::X_INPUT_CAPABILITIES* out) override {
    if (id != kTouchDevice) {
      return X_ERROR_DEVICE_NOT_CONNECTED;
    }
    if (out) {
      *out = {};
      out->type = 1;
      out->sub_type = 1;
      out->gamepad.buttons = UINT16_MAX;
      out->gamepad.left_trigger = UINT8_MAX;
      out->gamepad.right_trigger = UINT8_MAX;
      out->gamepad.thumb_lx = INT16_MAX;
      out->gamepad.thumb_ly = INT16_MAX;
    }
    return X_ERROR_SUCCESS;
  }
  X_RESULT SetDeviceVibration(DeviceId id, rex::input::X_INPUT_VIBRATION*) override {
    return id == kTouchDevice ? X_ERROR_SUCCESS : X_ERROR_DEVICE_NOT_CONNECTED;
  }
  X_RESULT GetDeviceKeystroke(DeviceId id, uint32_t, rex::input::X_INPUT_KEYSTROKE*) override {
    return id == kTouchDevice ? X_ERROR_EMPTY : X_ERROR_DEVICE_NOT_CONNECTED;
  }

 private:
  TouchPad& pad_;
  uint32_t packet_ = 0;
};

}  // namespace

TouchPad& TouchPad::Get() {
  static TouchPad pad;
  return pad;
}

TouchPad::Mode TouchPad::ParseMode(std::string_view mode_str, bool legacy_enabled) {
  if (mode_str == "on" || mode_str == "ON" || mode_str == "always") return Mode::kOn;
  if (mode_str == "off" || mode_str == "OFF") return Mode::kOff;
  if (mode_str == "auto" || mode_str == "AUTO") {
    return legacy_enabled ? Mode::kAuto : Mode::kOff;
  }
  return legacy_enabled ? Mode::kAuto : Mode::kOff;
}

const std::vector<TouchPad::Layout>& TouchPad::Controls() {
  // Thumb reach on a landscape phone or handheld: throttle under the right
  // thumb with brake beside it, the face buttons above, the stick anywhere
  // in the lower left (its centre is where the finger lands).
  static const std::vector<Layout> controls = {
      {Control::kThrottle, "RT", 0.905f, 0.78f, 0.13f},
      {Control::kBrake, "LT", 0.745f, 0.84f, 0.10f},
      {Control::kA, "A", 0.83f, 0.52f, 0.075f},
      {Control::kB, "B", 0.93f, 0.43f, 0.075f},
      {Control::kX, "X", 0.73f, 0.43f, 0.075f},
      {Control::kY, "Y", 0.83f, 0.34f, 0.075f},
      {Control::kLeftBumper, "LB", 0.07f, 0.20f, 0.075f},
      {Control::kRightBumper, "RB", 0.93f, 0.20f, 0.075f},
      {Control::kBack, "BACK", 0.40f, 0.08f, 0.06f},
      {Control::kStart, "START", 0.60f, 0.08f, 0.06f},
  };
  return controls;
}

std::unique_ptr<rex::input::InputDriver> TouchPad::CreateDriver() {
  return std::make_unique<TouchPadDriver>(*this);
}

void TouchPad::SetChangedCallback(std::function<void()> callback) {
  std::lock_guard lock(mutex_);
  changed_ = std::move(callback);
}

void TouchPad::SetSuspended(bool suspended) {
  {
    std::lock_guard lock(mutex_);
    if (suspended_ == suspended) {
      return;
    }
    suspended_ = suspended;
    if (suspended) {
      fingers_.clear();  // the menus take over; nothing stays held
      hidden_pointers_.clear();
    }
  }
  Changed();
}

void TouchPad::SetMode(Mode mode) {
  const auto prev = static_cast<Mode>(mode_.exchange(static_cast<uint8_t>(mode),
                                                     std::memory_order_acq_rel));
  if (prev == mode) return;
  {
    std::lock_guard lock(mutex_);
    if (mode == Mode::kOff) {
      fingers_.clear();
      hidden_pointers_.clear();
      last_touch_ = {};
      hidden_by_gamepad_ = false;
      visible_hint_.store(false, std::memory_order_release);
    } else if (mode == Mode::kOn) {
      hidden_by_gamepad_ = false;
      hidden_pointers_.clear();
      visible_hint_.store(!suspended_, std::memory_order_release);
    } else {
      visible_hint_.store(!suspended_ && last_touch_ != std::chrono::steady_clock::time_point{},
                          std::memory_order_release);
    }
  }
  Changed();
}

TouchPad::Mode TouchPad::GetMode() const {
  return static_cast<Mode>(mode_.load(std::memory_order_acquire));
}

void TouchPad::OnGamepadInput() {
  if (GetMode() != Mode::kAuto) return;
  // Fast lock-free exit when already hidden by gamepad or never shown.
  if (!visible_hint_.load(std::memory_order_acquire)) {
    // Still latch hidden_by_gamepad_ once if never set, so subsequent stray screen brushes
    // while using a physical controller require an intentional re-show gesture.
    std::lock_guard lock(mutex_);
    if (hidden_by_gamepad_) return;
    hidden_by_gamepad_ = true;
    hidden_pointers_.clear();
    last_hidden_down_ = {};
    return;
  }
  bool changed = false;
  {
    std::lock_guard lock(mutex_);
    const bool was_visible =
        (last_touch_ != std::chrono::steady_clock::time_point{}) || !fingers_.empty();
    hidden_by_gamepad_ = true;
    last_touch_ = {};
    fingers_.clear();
    hidden_pointers_.clear();
    last_hidden_down_ = {};
    visible_hint_.store(false, std::memory_order_release);
    changed = was_visible;
  }
  if (changed) {
    Changed();
  }
}

void TouchPad::ResetForTesting() {
  std::lock_guard lock(mutex_);
  fingers_.clear();
  hidden_pointers_.clear();
  last_hidden_down_ = {};
  last_touch_ = {};
  suspended_ = false;
  hidden_by_gamepad_ = false;
  mode_.store(static_cast<uint8_t>(Mode::kAuto), std::memory_order_release);
  visible_hint_.store(false, std::memory_order_release);
}

void TouchPad::Place(const Layout& control, float width, float height, float& x,
                     float& y) const {
  // The layout's fractions span the safe area, so no control sits under a
  // camera cutout or a rounded corner.
  const float safe_width = std::max(1.0f, width - safe_left_ - safe_right_);
  const float safe_height = std::max(1.0f, height - safe_top_ - safe_bottom_);
  x = safe_left_ + control.x * safe_width;
  y = safe_top_ + control.y * safe_height;
}

TouchPad::Control TouchPad::Hit(float x, float y, float width, float height) const {
  Control best = Control::kNone;
  float best_distance = 0.0f;
  for (const Layout& control : Controls()) {
    float control_x, control_y;
    Place(control, width, height, control_x, control_y);
    const float dx = x - control_x;
    const float dy = y - control_y;
    // A generous target: a thumb lands off-centre.
    const float reach = control.radius * height * 1.25f;
    const float distance = std::sqrt(dx * dx + dy * dy);
    if (distance <= reach && (best == Control::kNone || distance < best_distance)) {
      best = control.control;
      best_distance = distance;
    }
  }
  if (best == Control::kNone && x < width * 0.45f && y > height * 0.35f) {
    return Control::kStick;
  }
  return best;
}

void TouchPad::OnTouchEvent(rex::ui::TouchEvent& e) {
  const auto* window = e.target();
  if (!window) {
    return;
  }
  const float width = float(window->GetActualPhysicalWidth());
  const float height = float(window->GetActualPhysicalHeight());
  if (width <= 0.0f || height <= 0.0f) {
    return;
  }
  {
    std::lock_guard lock(mutex_);
    const auto insets = window->GetSafeAreaInsets();
    if (float(insets.left) != safe_left_ || float(insets.top) != safe_top_ ||
        float(insets.right) != safe_right_ || float(insets.bottom) != safe_bottom_) {
      REXLOG_INFO("Touch controls: safe area insets left {} top {} right {} bottom {}",
                  insets.left, insets.top, insets.right, insets.bottom);
    }
    safe_left_ = float(insets.left);
    safe_top_ = float(insets.top);
    safe_right_ = float(insets.right);
    safe_bottom_ = float(insets.bottom);
  }
  ProcessTouch(e.action(), e.pointer_id(), e.x(), e.y(), width, height,
               std::chrono::steady_clock::now());
}

void TouchPad::ProcessTouch(rex::ui::TouchEvent::Action action, uint32_t pointer_id, float x,
                            float y, float width, float height,
                            std::chrono::steady_clock::time_point now) {
  if (width <= 0.0f || height <= 0.0f) return;
  const Mode mode = GetMode();
  if (mode == Mode::kOff) return;
  bool notify = false;
  {
    std::lock_guard lock(mutex_);
    width_ = width;
    height_ = height;
    if (suspended_) {
      return;
    }
    if (mode == Mode::kAuto && hidden_by_gamepad_) {
      // Require an intentional gesture (two-finger tap, double-tap <= 400 ms, or >= 250 ms hold)
      // to bring back touch controls after physical gamepad input hid them, ignoring stray
      // single-finger brushes.
      bool reshow = false;
      switch (action) {
        case rex::ui::TouchEvent::Action::kDown: {
          hidden_pointers_[pointer_id] = now;
          const bool two_finger = hidden_pointers_.size() >= 2u;
          const bool double_tap =
              last_hidden_down_ != std::chrono::steady_clock::time_point{} &&
              (now >= last_hidden_down_) && (now - last_hidden_down_ <= kReshowDoubleTapWindow);
          last_hidden_down_ = now;
          reshow = two_finger || double_tap;
          break;
        }
        case rex::ui::TouchEvent::Action::kMove: {
          auto it = hidden_pointers_.find(pointer_id);
          if (it != hidden_pointers_.end() && now >= it->second &&
              (now - it->second >= kReshowHoldDuration)) {
            reshow = true;
          }
          break;
        }
        case rex::ui::TouchEvent::Action::kUp: {
          auto it = hidden_pointers_.find(pointer_id);
          if (it != hidden_pointers_.end() && now >= it->second &&
              (now - it->second >= kReshowHoldDuration)) {
            reshow = true;
          }
          hidden_pointers_.erase(pointer_id);
          break;
        }
        case rex::ui::TouchEvent::Action::kCancel:
          hidden_pointers_.erase(pointer_id);
          break;
      }
      if (!reshow) {
        return;
      }
      hidden_by_gamepad_ = false;
      hidden_pointers_.clear();
      last_hidden_down_ = {};
      last_touch_ = now;
      visible_hint_.store(true, std::memory_order_release);
      notify = true;
    } else {
      last_touch_ = now;
      visible_hint_.store(true, std::memory_order_release);
      switch (action) {
        case rex::ui::TouchEvent::Action::kDown: {
          Finger finger;
          finger.control = Hit(x, y, width, height);
          finger.origin_x = finger.x = x;
          finger.origin_y = finger.y = y;
          fingers_[pointer_id] = finger;
          break;
        }
        case rex::ui::TouchEvent::Action::kMove: {
          auto it = fingers_.find(pointer_id);
          if (it != fingers_.end()) {
            it->second.x = x;
            it->second.y = y;
          }
          break;
        }
        case rex::ui::TouchEvent::Action::kUp:
        case rex::ui::TouchEvent::Action::kCancel:
          fingers_.erase(pointer_id);
          break;
      }
      notify = true;
    }
  }
  if (notify) {
    Changed();
  }
}

void TouchPad::Changed() {
  std::function<void()> changed;
  {
    std::lock_guard lock(mutex_);
    changed = changed_;
  }
  if (changed) {
    changed();
  }
}

bool TouchPad::Visible() const {
  return VisibleAt(std::chrono::steady_clock::now());
}

bool TouchPad::VisibleAt(std::chrono::steady_clock::time_point now) const {
  const Mode mode = GetMode();
  if (mode == Mode::kOff) return false;
  std::lock_guard lock(mutex_);
  if (suspended_) return false;
  if (mode == Mode::kOn) return true;
  if (hidden_by_gamepad_) return false;
  return last_touch_ != std::chrono::steady_clock::time_point{} &&
         now >= last_touch_ && (now - last_touch_) < kVisibleAfterTouch;
}

rex::input::X_INPUT_GAMEPAD TouchPad::State() const {
  rex::input::X_INPUT_GAMEPAD pad = {};
  if (GetMode() == Mode::kOff) return pad;
  std::lock_guard lock(mutex_);
  if (suspended_ || hidden_by_gamepad_) {
    return pad;
  }
  uint16_t buttons = 0;
  for (const auto& [id, finger] : fingers_) {
    switch (finger.control) {
      case Control::kStick: {
        const float travel = std::max(1.0f, kStickTravel * height_);
        const float x = std::clamp((finger.x - finger.origin_x) / travel, -1.0f, 1.0f);
        const float y = std::clamp((finger.y - finger.origin_y) / travel, -1.0f, 1.0f);
        pad.thumb_lx = int16_t(x * 32767.0f);
        pad.thumb_ly = int16_t(-y * 32767.0f);
        break;
      }
      case Control::kThrottle:
        pad.right_trigger = 255;
        break;
      case Control::kBrake:
        pad.left_trigger = 255;
        break;
      case Control::kA:
        buttons |= rex::input::X_INPUT_GAMEPAD_A;
        break;
      case Control::kB:
        buttons |= rex::input::X_INPUT_GAMEPAD_B;
        break;
      case Control::kX:
        buttons |= rex::input::X_INPUT_GAMEPAD_X;
        break;
      case Control::kY:
        buttons |= rex::input::X_INPUT_GAMEPAD_Y;
        break;
      case Control::kLeftBumper:
        buttons |= rex::input::X_INPUT_GAMEPAD_LEFT_SHOULDER;
        break;
      case Control::kRightBumper:
        buttons |= rex::input::X_INPUT_GAMEPAD_RIGHT_SHOULDER;
        break;
      case Control::kBack:
        buttons |= rex::input::X_INPUT_GAMEPAD_BACK;
        break;
      case Control::kStart:
        buttons |= rex::input::X_INPUT_GAMEPAD_START;
        break;
      case Control::kNone:
        break;
    }
  }
  pad.buttons = buttons;
  return pad;
}

std::vector<TouchPad::Shape> TouchPad::Shapes(float width, float height) const {
  std::vector<Shape> shapes;
  std::lock_guard lock(mutex_);
  for (const Layout& control : Controls()) {
    Shape shape;
    Place(control, width, height, shape.x, shape.y);
    shape.radius = control.radius * height;
    shape.label = control.label;
    for (const auto& [id, finger] : fingers_) {
      shape.pressed |= finger.control == control.control;
    }
    shapes.push_back(std::move(shape));
  }
  // The stick where the finger holds it, or its resting place.
  Shape stick;
  stick.stick = true;
  Place({Control::kStick, "", 0.16f, 0.70f, kStickTravel}, width, height, stick.x, stick.y);
  stick.radius = kStickTravel * height;
  stick.stick_x = stick.x;
  stick.stick_y = stick.y;
  for (const auto& [id, finger] : fingers_) {
    if (finger.control == Control::kStick) {
      stick.pressed = true;
      stick.x = finger.origin_x;
      stick.y = finger.origin_y;
      const float dx = finger.x - finger.origin_x, dy = finger.y - finger.origin_y;
      const float length = std::sqrt(dx * dx + dy * dy);
      const float scale = length > stick.radius ? stick.radius / length : 1.0f;
      stick.stick_x = stick.x + dx * scale;
      stick.stick_y = stick.y + dy * scale;
    }
  }
  shapes.push_back(std::move(stick));
  return shapes;
}

}  // namespace pinyon_shift::ui
