#pragma once

#include <cstdint>
#include <filesystem>
#include <string_view>
#include <vector>

#include "diagnostics/session_event.h"

namespace rex::system {
class IGraphicsSystem;
}

struct ShiftUi4FixedFuncCommandStream;
struct ShiftCarThumbnailDesc;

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
bool ShouldSkipRunCommandBuffer(uint32_t device, uint32_t cmdbuf, const uint8_t* base);

// Synced from PinyonShiftRuntimeHooks Hor+ / pause-map / pause-menu trackers.
void SetViewportAspectScale(float scale);
void SetNarrowView(bool narrow);
void SetGameViewActive(bool active);
void SetMapViewActive(bool active);
void SetPauseMenuOpen(bool open);

// Stage 1b native WMV9 / WMA Pro FMV lifecycle hooks.
void ObserveMovieOpened(std::string_view guest_path, bool skip_requested);
void NoteGuestMoviePoll();
bool IsNativeFmvActive();
bool ConsumeNativeFmvFinished();
void CloseNativeFmv();

// Runtime status for settings UI / diagnostics.
bool IsDllLoaded();
bool IsNativeActive();
bool IsNativeFullBypassActive();
bool IsNativePureDrivingActive();
bool IsNativeUi4ExecutorReady();

// Track 2 instant save-load Native priming hooks.
void NotifySaveDecrypted();
void NotifySignOut();
void NotifyGuestLiveryBakeCompleted() noexcept;
uint64_t GetGuestLiveryBakeGeneration() noexcept;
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
void PublishGuestWristbandTier(uint8_t tier);
void PublishGuestRaceCentralNewState(bool valid, bool is_new);

// Lockstep dual-renderer (Xenos + Native) bug-report capture coordination.
struct DualCaptureMeta {
  uint64_t frame_seq = 0u;
  uint32_t track_id = 0u;
  uint32_t game_mode = 0u;
  uint32_t camera_mode = 0u;
  uint32_t car_id = 0u;
  uint32_t width = 0u;
  uint32_t height = 0u;
  uint32_t resident_draws = 0u;
  uint32_t draws_drawn = 0u;
  uint32_t draws_culled = 0u;
  uint32_t hiz_culled = 0u;
  uint32_t shadow_draws = 0u;
  uint32_t world_chunks = 0u;
  uint32_t world_tex_count = 0u;
  uint32_t upload_queue = 0u;
  uint32_t loaded_cars = 0u;
  uint32_t car_procedural_fallbacks = 0u;
  uint32_t msaa = 0u;
  uint64_t vram_used_bytes = 0u;
  uint64_t vram_budget_bytes = 0u;
  float time_of_day_sec = 0.0f;
  float adapted_luminance = 0.0f;
  float gpu_frame_ms = 0.0f;
  double eye_world[3]{};
  double car_world[3]{};
  bool is_paused = false;
  bool is_showroom = false;
  bool valid = false;
  char car_media_name[64]{};
  char world_name[32]{};
  char prior_renderer[16]{};
  char device_name[128]{};
};

bool BeginDualCapture(std::string* reason_out = nullptr);
bool WaitForDualCaptureReady(DualCaptureMeta& out_meta, uint32_t timeout_ms = 5000u);
void EndDualCapture();
bool IsDualCaptureActive();

// Thread-safe render telemetry snapshot for the overhauled F3 Debug UI.
struct NativeRenderUiSnapshot {
  bool dll_loaded = false;
  bool renderer_ready = false;
  bool native_active = false;
  bool full_bypass = false;
  bool has_stats = false;
  bool streaming_active = false;
  bool has_tod = false;
  bool has_lut = false;
  uint32_t render_w = 0u;
  uint32_t render_h = 0u;
  uint32_t output_w = 0u;
  uint32_t output_h = 0u;
  uint32_t msaa = 0u;
  uint32_t resident_draws = 0u;
  uint32_t draws_drawn = 0u;
  uint32_t draws_culled = 0u;
  uint32_t hiz_culled = 0u;
  uint32_t shadow_draws = 0u;
  uint32_t world_triangles = 0u;
  uint32_t world_chunks = 0u;
  uint32_t world_tex_count = 0u;
  uint32_t upload_queue = 0u;
  uint32_t loaded_cars = 0u;
  uint32_t car_procedural_fallbacks = 0u;
  uint32_t live_particles = 0u;
  uint32_t skid_segments = 0u;
  uint32_t crowd_spectators = 0u;
  uint32_t active_debris = 0u;
  uint32_t broken_props = 0u;
  uint64_t vram_used_bytes = 0u;
  uint64_t vram_budget_bytes = 0u;
  uint64_t world_tex_bytes = 0u;
  float tod_hours = 0.0f;
  float adapted_luminance = 0.0f;
  float gpu_frame_ms = 0.0f;
  float live_fps = 0.0f;
  double capture_ms = 0.0;
  double world_pos[3]{};
  char device_name[128]{};
  char features[96]{};
};
void GetNativeRenderUiSnapshot(NativeRenderUiSnapshot& out);
void NotifyDebugOverlayVisible(bool visible);

// Live TU4 CParticleSystemManagerNew* (comp + 16) observed from sub_82DCDA80 / sub_82EAC430
// and cleared on ~CParticleManagerComponent (sub_82EABD18).
void ObserveParticleSystemManager(uint32_t pmgr_guest_addr);
void ClearParticleSystemManager(uint32_t pmgr_guest_addr);

// Live TU4 main-view CDrawContext (self + 59712) observed from sub_82469B18 (pass_id == 9).
void ObserveWorldDrawContext(uint32_t draw_ctx_guest_addr);

// TU4 main/sim-thread post-step coherent pose snapshot (loc_8241DAD0, called
// from PinyonShiftTraceFrameTelemetry before sub_824ADE68 waits for next step).
// Captures camera view matrix, FOV, and all active vehicles' CG/basis/wheel hubs
// together into a wait-free 4-slot seqlock ring before the next sim step starts.
void PublishCoherentSimPoseSnapshot();

// Requests a named Paired Parity Bundle dump when pinyon_shift_parity_bundle_dir is set.
void RequestParityBundle(std::string_view name);

// Submits an opt-in Wave P2-2 Anark UI4 fixed-function command stream to
// shift_forzatech_render.dll (Render ABI v27+). Returns true on acceptance.
bool SubmitUi4CommandStream(const ::ShiftUi4FixedFuncCommandStream& stream);

// When HostUi displays a full-screen native retail UI4 menu (e.g., Settings),
// suppress guest UI4 stream playback (and legacy HUD overlay) so 925_PAUSE_MENU
// does not bleed underneath; restore immediately on close.
void SetHostUiSuppressingGuestUi4(bool suppress) noexcept;
bool IsHostUiSuppressingGuestUi4() noexcept;

// When HostUi displays the live real-time Graphics Preview (Split View or
// Fullscreen Peek), keep the 3D scene unblurred (is_paused = false) and use
// snappy live graphics hot-reload debounce (~100 ms).
void SetHostUiLivePreview(bool active) noexcept;
bool IsHostUiLivePreview() noexcept;
std::string GetLivePreviewStatsSummary();

// Renders a native Vulkan car thumbnail (UIThumBig 303 / UIThumbnail 302) to
// tightly packed straight-alpha RGBA8 pixels (serialized under ctx_mutex_).
bool RenderNativeCarThumbnailRgba(const ::ShiftCarThumbnailDesc& desc,
                                  std::vector<uint8_t>& out_rgba,
                                  std::string* err_out = nullptr);

// Render ABI v28+ playtest session recording & frame manifest dump.
uint32_t GetRenderAbiVersion();
void SetSessionRecordingEnabled(bool enabled);
uint32_t DrainRenderMissingEvents(std::vector<diagnostics::SessionMissingEvent>& out,
                                    uint32_t max_events = 512u);
bool DumpNativeFrameManifest(const std::filesystem::path& output_dir, bool include_depth = false);

}  // namespace pinyon_shift::native_renderer::forzatech_bridge
