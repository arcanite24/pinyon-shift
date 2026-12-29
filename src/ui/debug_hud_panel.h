#pragma once

#include <functional>

namespace pinyon_shift::ui {

struct DebugHudCallbacks {
  std::function<void()> toggle_renderer;
  std::function<void()> capture_dual_pair;
  std::function<void()> capture_deep_pair;
  std::function<void()> capture_audio_clip;
};

// Registers the fixed-geometry, anti-flicker, 5-tab F3 Debug HUD (plus Compact
// strip mode) as the ShiftGlue DebugOverlay custom renderer.
void InstallDebugHudPanel(DebugHudCallbacks callbacks);
void UninstallDebugHudPanel();

}  // namespace pinyon_shift::ui
