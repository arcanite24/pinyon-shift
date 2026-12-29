#pragma once

#include <functional>
#include <memory>

namespace rex::input {
class InputSystem;
}
namespace rex::ui {
class ImGuiDialog;
class ImGuiDrawer;
}

namespace pinyon_shift::ui {

struct SessionOverlayCallbacks {
  std::function<void()> capture_quick;
  std::function<void()> capture_deep;
  std::function<void()> capture_audio_only;
};

// Creates an always-on lightweight ImGuiDialog that:
//   - samples 1 Hz timeline metrics + missing-event ledgers while recording
//   - polls View(Back)+RB / View(Back)+LB / View(Back)+X gamepad chords
//   - renders the compact corner REC badge
//   - displays the non-blocking Quick Tag Popup after a bookmark finishes snapping
std::unique_ptr<rex::ui::ImGuiDialog> CreateSessionOverlay(
    rex::ui::ImGuiDrawer* drawer, rex::input::InputSystem* input_system,
    SessionOverlayCallbacks callbacks);

}  // namespace pinyon_shift::ui
