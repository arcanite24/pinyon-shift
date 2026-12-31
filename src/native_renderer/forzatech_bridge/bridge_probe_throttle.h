#pragma once

#include <cstdint>

namespace pinyon_shift::native_renderer::forzatech_bridge {

// Pure, testable throttle predicates for high-frequency CaptureGuestScene probes
// so 144+ Hz desktop runs do not redundantly re-walk 4,000+ static spectators,
// 4,096 world tile slots, or 512 static map POI entities on every frame.

constexpr uint64_t kCrowdProbeMinIntervalNs = 30'000'000ull;       // ~33 Hz (> 30 Hz console)
constexpr double kCrowdProbeMoveThresholdSq = 2.5 * 2.5;           // 2.5 m displacement
constexpr uint64_t kAnimSceneProbeMinIntervalNs = 14'000'000ull;   // ~71 Hz (> 60 Hz WorldAnimWorker)
constexpr double kAnimSceneProbeMoveThresholdSq = 4.0 * 4.0;       // 4.0 m displacement
constexpr uint64_t kRetailPoiProbeMinIntervalNs = 66'000'000ull;   // ~15 Hz
constexpr double kRetailPoiProbeMoveThresholdSq = 8.0 * 8.0;       // 8.0 m displacement

inline bool ShouldRefreshCrowdProbe(bool cache_valid, uint64_t now_ns, uint64_t last_ns,
                                    double focus_x, double focus_z, double last_focus_x,
                                    double last_focus_z, uint32_t track_id, uint32_t last_track_id,
                                    uint32_t game_mode, uint32_t last_game_mode,
                                    uint8_t show_extra_crowds, uint8_t last_show_extra_crowds,
                                    bool is_showroom) noexcept {
  if (!cache_valid || is_showroom) return true;
  if (track_id != last_track_id || game_mode != last_game_mode ||
      show_extra_crowds != last_show_extra_crowds) {
    return true;
  }
  if (now_ns < last_ns || (now_ns - last_ns) >= kCrowdProbeMinIntervalNs) return true;
  const double dx = focus_x - last_focus_x;
  const double dz = focus_z - last_focus_z;
  return (dx * dx + dz * dz) > kCrowdProbeMoveThresholdSq;
}

inline bool ShouldRefreshAnimSceneProbe(bool cache_valid, uint64_t now_ns, uint64_t last_ns,
                                        double focus_x, double focus_z, double last_focus_x,
                                        double last_focus_z, uint32_t track_id,
                                        uint32_t last_track_id, uint32_t game_mode,
                                        uint32_t last_game_mode, uint32_t skip_airborne,
                                        uint32_t last_skip_airborne, bool is_showroom,
                                        bool is_cutscene = false) noexcept {
  if (!cache_valid || is_showroom || is_cutscene) return true;
  if (track_id != last_track_id || game_mode != last_game_mode ||
      skip_airborne != last_skip_airborne) {
    return true;
  }
  if (now_ns < last_ns || (now_ns - last_ns) >= kAnimSceneProbeMinIntervalNs) return true;
  const double dx = focus_x - last_focus_x;
  const double dz = focus_z - last_focus_z;
  return (dx * dx + dz * dz) > kAnimSceneProbeMoveThresholdSq;
}

inline bool ShouldRefreshRetailMapPoi(bool cache_valid, uint64_t now_ns, uint64_t last_ns,
                                      double px, double pz, double last_px, double last_pz,
                                      uint32_t track_id, uint32_t last_track_id,
                                      uint32_t game_mode, uint32_t last_game_mode,
                                      uint8_t race_central_state,
                                      uint8_t last_race_central_state) noexcept {
  if (!cache_valid) return true;
  if (track_id != last_track_id || game_mode != last_game_mode ||
      race_central_state != last_race_central_state) {
    return true;
  }
  if (now_ns < last_ns || (now_ns - last_ns) >= kRetailPoiProbeMinIntervalNs) return true;
  const double dx = px - last_px;
  const double dz = pz - last_pz;
  return (dx * dx + dz * dz) > kRetailPoiProbeMoveThresholdSq;
}

}  // namespace pinyon_shift::native_renderer::forzatech_bridge
