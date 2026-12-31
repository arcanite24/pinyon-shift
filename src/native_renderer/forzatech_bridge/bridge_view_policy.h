#pragma once

#include <algorithm>
#include <cmath>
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
  (void)narrow_view;
  if (map_active || !has_player || !load_game_ready || !camera_valid) return false;
  if (is_showroom || pause_open || rewind_active) return true;
  if (world_pass9_ever && !world_pass9_recent) return false;
  if (game_view_active) return true;
  // Cover the 24-frame cutscene transition debounce window between game_view_active
  // dropping (frame +6) and narrow_view asserting (frame +30) while TU4 is still
  // actively rendering pass_id == 9 world 3D (Barn Find / scripted cutscenes).
  return world_pass9_recent && !host_ui_open;
}

// Pure 2D-only UI4 swap routing policy: routes to hud_only_diff_mode=1 (black
// 2D background behind UI4) ONLY when valid_3d is false under UI4 ownership.
inline bool ShouldAllow2dUi4Only(bool valid_3d, bool ui4_owns_hud, uint32_t compare_mode,
                                 bool has_submit_ui4_stream, bool has_ui4_frame) {
  if (valid_3d) return false;
  return (ui4_owns_hud && compare_mode == 0u) ||
         (has_submit_ui4_stream &&
          (compare_mode == 4u || compare_mode == 5u || ui4_owns_hud) && has_ui4_frame);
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

// Pure separate-HUD-overlay policy: never allocate/composite the legacy
// synthesized Stage 4 HUD overlay (`record_hud_overlay`) over the same frame
// when the guest-authoritative UI4 stream owns the HUD (ui4_native_elide=true
// with submit_ui4_stream available), preventing double-drawn tach/minimap
// under temporal upscalers such as SGSR2 on Odin 2 Portal.
inline bool ShouldUseSeparateLegacyHudOverlay(bool compare_is_normal, bool host_ui_open,
                                              bool draw_native_hud,
                                              bool has_record_hud_overlay_api,
                                              bool upscaler_or_fg_active,
                                              bool ui4_owns_hud) {
  return compare_is_normal && !host_ui_open && draw_native_hud &&
         has_record_hud_overlay_api && upscaler_or_fg_active && !ui4_owns_hud;
}

inline bool ShouldRecordSeparateLegacyHudOverlay(bool separate_hud_overlay,
                                                 bool ui4_stream_submitted) {
  return separate_hud_overlay && !ui4_stream_submitted;
}

// Pure ShiftFrameDesc::hud_only_diff_mode policy:
//   1 = compare=4/5 HUD-only diff pass
//   2 = suppress legacy synthesized Stage 4 HUD (either because separate_hud_overlay
//       owns it, or because guest-authoritative UI4 native elision owns the HUD and
//       must NEVER fall back to game_hud_core's generic 0 2 4 6 8 10 dial).
//   0 = normal legacy Stage 4 HUD inside record_frame.
inline uint32_t ResolveHudOnlyDiffMode(bool hud_only_diff, bool separate_hud_overlay,
                                       bool ui4_owns_hud) {
  if (hud_only_diff) return 1u;
  if (separate_hud_overlay || ui4_owns_hud) return 2u;
  return 0u;
}

// Pure Zero-Xenos UI4 bypass policy: keeps full Xenos bypass (3D + HUD + 2D)
// active across all game states when native UI4 elision owns the entire frame,
// while strictly disabling it for lockstep compare=1..5, F12 dual-capture, and
// parity-bundle captures.
inline bool ShouldEnableUi4ZeroXenosBypass(bool renderer_is_native, bool renderer_ready,
                                           bool ui4_elide_enabled, uint32_t compare_mode,
                                           bool dual_cap_active, bool parity_force) {
  return renderer_is_native && renderer_ready && ui4_elide_enabled && compare_mode == 0u &&
         !dual_cap_active && !parity_force;
}

// Pure Xenos HUD composite suppression policy: skips Stage 3 Xenos HUD
// compositing whenever the host UI is open or native UI4 owns the HUD in
// normal native rendering (compare_mode == 0).
inline bool ShouldSkipXenosHudComposite(bool host_ui_open, bool ui4_owns_hud,
                                        uint32_t compare_mode) {
  return host_ui_open || (ui4_owns_hud && compare_mode == 0u);
}

// Pure FH1 cockpit steering-wheel angle policy (radians, +/-90 deg):
// Authoritative TU4 dynamics.controls.steer (dyn + 3904 + 8, [-1, +1]) provides
// full lock-to-lock cockpit wheel motion even at highway speed, where front_steer_rad
// shrinks to ~0.04 rad (~0.09 rad * 2.4). Falls back to front_steer_rad * 2.4f only
// if steer_in is non-finite.
inline float ResolveCockpitSteerWheelRad(float steer_in, bool has_front_steer,
                                         float front_steer_rad) {
  constexpr float kHalfPi = 1.5707963f;
  if (std::isfinite(steer_in)) {
    return std::clamp(steer_in, -1.0f, 1.0f) * kHalfPi;
  }
  if (has_front_steer && std::isfinite(front_steer_rad)) {
    return std::clamp(front_steer_rad * 2.4f, -kHalfPi, kHalfPi);
  }
  return 0.0f;
}

// Pure minimap car-blip tint policy verified against retail MapProfileMinimap.xml
// and decoded MapIconSheetSmall.xds cell (5,3) (neutral grey/white R==G==B):
// free-roam vehicle_ai / vehicle_festival_traffic stay neutral untinted grey/white,
// while active race opponents use retail Horizon Hot Pink (#F90064: R=249, G=0, B=100).
inline uint32_t ResolveMinimapCarBlipColorRgba(bool is_traffic, bool in_race) {
  // ABGR layout: A=0xFF, B=0x64 (100), G=0x00 (0), R=0xF9 (249).
  return (is_traffic || !in_race) ? 0xE8D8D8D8u : 0xFF6400F9u;
}

// Pure TU4 ToD wrap policy (sub_8265A428 writes unwrapped tod+10488 before the
// >86400s wrap at midnight crossing during fast FirstTimeCareer ramps).
inline float WrapTimeOfDaySeconds(float sec, float fallback_sec) noexcept {
  if (std::isfinite(sec) && sec >= -86400.0f && sec <= 172800.0f) {
    float wrapped = std::fmod(sec, 86400.0f);
    if (wrapped < 0.0f) wrapped += 86400.0f;
    return wrapped;
  }
  return fallback_sec;
}

// Pure TU4 auth-lighting ToD divergence tolerance: during fast scripted ToD
// transitions (tod+10508 != 0, rate at tod+10492 up to ~5760 game-sec/s), scale
// the tolerance window with |rate| * 0.5s so thread lag never drops AUTH_LIGHTING.
inline float AuthLightingTodToleranceSec(bool transition_active, float tod_rate) noexcept {
  if (!transition_active || !std::isfinite(tod_rate)) return 300.0f;
  return std::clamp(std::fabs(tod_rate) * 1.5f, 300.0f, 18000.0f);
}

// Pure non-16:9 native aspect sizing policy:
//   - "auto" (Fill Screen): adapts the chosen resolution tier to match the live
//     panel aspect ratio when display_surface_w/h >= 640x360 (filling 16:10,
//     20:9, 21:9, etc. with square pixels and zero letterboxing).
//   - Explicit aspect ("16:9", "16:10", "21:9", "32:9"): constrains within the
//     requested aspect (e.g. "16:9" produces clean letterbox/pillarbox).
inline void ResolveNativeOutputAspectSizing(uint32_t& out_w, uint32_t& out_h,
                                            uint32_t surf_w, uint32_t surf_h,
                                            std::string_view aspect_str) noexcept {
  auto round_even = [](double v, uint32_t lo, uint32_t hi) -> uint32_t {
    uint32_t r = uint32_t(std::clamp(std::llround(v), (long long)lo, (long long)hi));
    r &= ~1u;
    return std::max(r, lo);
  };
  if (out_w == 0u || out_h == 0u) {
    if (surf_w >= 640u && surf_h >= 360u) {
      out_w = surf_w;
      out_h = surf_h;
    } else {
      out_w = 1280u;
      out_h = 720u;
    }
  }
  out_w = round_even(double(out_w), 640u, 7680u);
  out_h = round_even(double(out_h), 360u, 4320u);
  double forced_aspect = 0.0;
  if (aspect_str == "16:9") forced_aspect = 16.0 / 9.0;
  else if (aspect_str == "16:10") forced_aspect = 16.0 / 10.0;
  else if (aspect_str == "21:9") forced_aspect = 21.0 / 9.0;
  else if (aspect_str == "32:9") forced_aspect = 32.0 / 9.0;
  if (forced_aspect > 0.0) {
    const double cur_aspect = double(out_w) / double(out_h);
    if (cur_aspect > forced_aspect) {
      out_w = round_even(double(out_h) * forced_aspect, 640u, out_w);
    } else {
      out_h = round_even(double(out_w) / forced_aspect, 360u, out_h);
    }
    return;
  }
  // "auto" (Fill Screen): match live panel aspect ratio.
  if (surf_w >= 640u && surf_h >= 360u) {
    const double surf_aspect = double(surf_w) / double(surf_h);
    const double cur_aspect = double(out_w) / double(out_h);
    if (std::fabs(surf_aspect - cur_aspect) > 0.02) {
      if (surf_aspect > cur_aspect) {
        // Wider than 16:9 (e.g. 20:9 / 21:9 phone): keep height tier, widen width.
        out_w = round_even(double(out_h) * surf_aspect, 640u, 7680u);
      } else {
        // Taller than 16:9 (e.g. 16:10 RedMagic Astra 2400x1504): keep width tier,
        // expand height (clamped to panel height so we never supersample past panel).
        const uint32_t target_h = round_even(double(out_w) / surf_aspect, 360u, 4320u);
        if (target_h <= surf_h) {
          out_h = target_h;
        } else {
          out_h = round_even(double(surf_h), 360u, 4320u);
          out_w = round_even(double(out_h) * surf_aspect, 640u, 7680u);
        }
      }
    }
  }
}

// Pure loading-screen priming hold policy: hold loading transitions behind the
// retail loading screen while Native streams the destination world in both normal
// gameplay (compare=0) and 3D lockstep parity (compare=3, preventing race-entry
// void frames such as suite_04_race/race_01_grid_flyby), while never holding on
// Title Screen sign-out (sub_828538D0 mode-2) or UI4-only/bisect modes.
inline bool ShouldHoldLoadingScreenForPriming(bool renderer_is_native, uint32_t compare_mode,
                                              bool save_decrypted,
                                              bool title_signout_active = false) {
  if (!renderer_is_native || !save_decrypted || title_signout_active) return false;
  return compare_mode == 0u || compare_mode == 3u;
}

// Pure TU4 racecentral "NEW" badge predicate matching CMapRenderProfileLayerCareerIcon
// vt[+28] (TU4 sub_82A682A8, mode=4 / icon_facing_career_new) Branch 3:
//   - Requires g_users ([0x833F4A80]) +40 == 2 (sub_82916FE8).
//   - Shows NEW when profile handle is absent or resume_data +88 == 0 (sub_824AC908).
//   - Otherwise falls back to sub_824B9718()->vt[+40](&count): NEW when ok && count <= 0.
inline bool ShouldMarkRaceCentralNew(bool users_valid, uint32_t user_state, bool profile_known,
                                     bool resume_flag88_set, bool fallback_ok,
                                     int32_t fallback_count) {
  if (!users_valid || user_state != 2u) return false;
  if (!profile_known || !resume_flag88_set) return true;
  return fallback_ok && fallback_count <= 0;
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

// Pure tonemapper & max-LOD Retail Pure lock policy:
// Retail Pure (quality_preset == 4) and strict retail parity lock tonemapper to
// 0 (Hable Retail) and max_lod to 0 (Off). All other Native presets (0..3,
// 5=Custom, 6=Next-Gen, 7=Retail Next-Gen) pass live user selections through.
inline uint8_t ResolveNativeTonemapperForPreset(uint8_t quality_preset, uint8_t requested,
                                                bool strict_retail = false) noexcept {
  if (quality_preset == 4u || strict_retail) return 0u;
  return requested <= 3u ? requested : 0u;
}

inline uint8_t ResolveNativeMaxLodForPreset(uint8_t quality_preset, bool requested,
                                            bool strict_retail = false) noexcept {
  if (quality_preset == 4u || strict_retail) return 0u;
  return requested ? 1u : 0u;
}

}  // namespace pinyon_shift::native_renderer::forzatech_bridge
