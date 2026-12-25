#pragma once

#include <cstdint>

namespace pinyon_shift::native_renderer::forzatech_bridge {

// Pure view-ownership policy deciding when Native 3D may take over the frame.
// Prevents Native from staying active over full-screen Xenos 2D screens where
// game_mode remains 17 and is_paused remains false (e.g. post-race World Map
// unlock cinematics, f59830) and TU4 stops issuing pass_id == 9 world renders.
inline bool ShouldAllowNativeValid3d(bool has_player, bool load_game_ready, bool camera_valid,
                                     bool is_showroom, bool pause_open, bool rewind_active,
                                     bool game_view_active, bool narrow_view, bool host_ui_open,
                                     bool world_pass9_ever, bool world_pass9_recent,
                                     bool map_active) {
  if (map_active || !has_player || !load_game_ready || !camera_valid) return false;
  if (is_showroom || pause_open || rewind_active) return true;
  if (world_pass9_ever && !world_pass9_recent) return false;
  if (game_view_active) return true;
  return narrow_view && world_pass9_recent && !host_ui_open;
}

// Pure HUD-ownership policy deciding when Native composites the Stage 4 HUD.
// Keeps CLI --compare=3 3D-only for run-global-parity.py suites 01..04 while
// enabling Stage 4 Native HUD inside user-initiated F12 dual captures.
inline bool ShouldDrawNativeHud(uint32_t compare_mode, bool dual_capture_active,
                                uint32_t bypass_stage, bool full_bypass_active,
                                bool holding_stage4_exit, bool pure_driving_stage4,
                                bool req_has_hud, bool hud_enabled) {
  if (!hud_enabled) return false;
  if (compare_mode == 4u || compare_mode == 5u) return true;
  if (dual_capture_active && compare_mode == 3u && bypass_stage >= 4u && pure_driving_stage4) {
    return true;
  }
  return compare_mode == 0u && (full_bypass_active || holding_stage4_exit) &&
         pure_driving_stage4 && !req_has_hud;
}

// Pure FMV-ownership termination policy preventing fullscreen splash/intro FMVs
// from remaining latched across menus or 3D gameplay when guest XMedia finishes
// first, is skipped, or native FMV reaches end-of-stream without a follow-up
// XMedia poll.
inline bool ShouldCloseNativeFmv(bool native_finished, bool valid_3d_active,
                                 bool guest_poll_seen, uint64_t now_ns,
                                 uint64_t last_guest_poll_ns,
                                 uint64_t poll_timeout_ns = 400'000'000ull) {
  if (native_finished || valid_3d_active) return true;
  if (guest_poll_seen && last_guest_poll_ns > 0u && now_ns > last_guest_poll_ns &&
      (now_ns - last_guest_poll_ns) >= poll_timeout_ns) {
    return true;
  }
  return false;
}

}  // namespace pinyon_shift::native_renderer::forzatech_bridge
