#pragma once

#include <cstdint>
#include <filesystem>
#include <string_view>
#include <vector>

namespace rex::system {
class IGraphicsSystem;
}

namespace pinyon_shift::native_renderer::forzatech_bridge {

struct MountConfig {
  std::filesystem::path game_root;
  std::filesystem::path tu_path;
  std::filesystem::path dlc_dir;
  std::vector<std::filesystem::path> mod_roots;
};

// Installs the borrowed-VkDevice native ForzaTech renderer bridge on the active
// ShiftGlue graphics system. Safe to call when the DLL is absent (falls back to
// Xenos cleanly).
void Install(rex::system::IGraphicsSystem* graphics_system, const MountConfig& mount);
void Uninstall(rex::system::IGraphicsSystem* graphics_system);

// Called on the guest render thread at VdSwap (PinyonShiftObserveGraphicsFrame).
// Snapshots immutable camera/car/ToD state into a lock-free SPSC ring and
// updates the Xenos 3D bypass state for the upcoming frame.
void ObserveVdSwap(uint64_t source_frame_seq);

// Fast atomic check queried by Stage 2 (D3DDevice_RunCommandBuffer) and Stage 3
// (direct D3D draw elision) guest hooks on the render thread.
bool ShouldBypassGuest3dDisplayLists();
bool ShouldBypassGuestDirect3dDraws();
bool ShouldSkipDirect3dDraw(uint32_t device, const uint8_t* base);

// Synced from PinyonShiftRuntimeHooks Hor+ / pause-map / pause-menu trackers.
void SetViewportAspectScale(float scale);
void SetNarrowView(bool narrow);
void SetGameViewActive(bool active);
void SetMapViewActive(bool active);
void SetPauseMenuOpen(bool open);

// Stage 1b native WMV9 / WMA Pro FMV lifecycle hooks.
void ObserveMovieOpened(std::string_view guest_path, bool skip_requested);
bool IsNativeFmvActive();
bool ConsumeNativeFmvFinished();
void CloseNativeFmv();

// Runtime status for settings UI / diagnostics.
bool IsDllLoaded();
bool IsNativeActive();
bool IsNativeFullBypassActive();

// Track 2 instant save-load Native priming hooks.
void NotifySaveDecrypted();
void PrewarmPlayerCar(int32_t car_id, const char* media_name, uint64_t stable_id);
bool ShouldHoldLoadingScreenForPriming();
void RegisterLoadingScreenDeadline(uint32_t renderer_guest_addr);
void TriggerCollisionVfx(const double pos[3], const float normal[3], const float vel[3],
                         float rel_speed_mps, bool should_spark, bool glass_shatter);

// Published on the guest game thread from CRaceStatistics (sub_8262B348) & ForzaProfile.
struct GuestRaceStatsSnapshot {
  double race_time_s = 0.0;
  double final_time_s = 0.0;
  float progress_01 = 0.0f;
  uint32_t place = 0u;
  uint32_t total_cars = 0u;
  uint8_t ended = 0u;
  uint8_t valid = 0u;
};
void PublishGuestRaceStats(const GuestRaceStatsSnapshot& stats);

struct GuestProfileHudSettings {
  uint8_t metric_units = 1u;
  uint8_t tcs_enabled = 1u;
  uint8_t stm_enabled = 0u;
  uint8_t valid = 0u;
};
void PublishGuestProfileSettings(const GuestProfileHudSettings& settings);

}  // namespace pinyon_shift::native_renderer::forzatech_bridge
