#pragma once

#include <cstdint>
#include <string>

#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
#include <shift/forzatech_render_stats.h>
#endif

namespace pinyon_shift::diagnostics {

struct NativeRecordSample {
  uint64_t frame_seq = 0;
  float capture_guest_ms = 0.0f;
  float mutex_wait_ms = 0.0f;
  float livery_sync_ms = 0.0f;
  float tod_lut_ms = 0.0f;
  float stream_poll_ms = 0.0f;
  float car_drain_ms = 0.0f;
  float world_life_ms = 0.0f;
  float hud_build_ms = 0.0f;
  float vk_record_ms = 0.0f;
  float total_native_cpu_ms = 0.0f;
  float native_gpu_ms = 0.0f;
  uint32_t gpu_pass_count = 0u;
  struct Pass {
    char name[24];
    float gpu_ms;
  } gpu_passes[16]{};
};

// Initializes the frame profiler and registers its F3 debug overlay section.
void InstallFrameProfiler();
void UninstallFrameProfiler();

// Called once per frame from ObserveVdSwap (guest render thread) to capture
// ShiftGlue CPU/GPU/Thread counters, classify hitches, and export traces.
void RecordProfilerFrame(uint64_t frame_seq, float capture_guest_ms, bool native_active);

// Called from ForzaTech's Vulkan record callback with ABI v4 CPU + GPU pass timings.
void RecordNativeRenderSample(const NativeRecordSample& sample);

// Triggers an immediate asynchronous Perfetto/Chrome trace JSON dump of the
// last 256 frames into <state_root>/logs/traces/.
void RequestManualTraceDump(const char* reason = "manual");

// Returns the path of the most recently written trace JSON (empty if none).
std::string LastTraceDumpPath();

struct ProfilerThreadSample {
  char name[48]{};
  int64_t tid = 0;
  float cpu_ms = 0.0f;
};

struct ProfilerHitchEntry {
  uint64_t frame_seq = 0;
  int64_t recorded_ns = 0;
  float frame_ms = 0.0f;
  float total_gpu_ms = 0.0f;
  float native_cpu_ms = 0.0f;
  char culprit[64]{};
  char top_gpu_pass[32]{};
  char top_thread[48]{};
  char stack_summary[160]{};
};

struct ProfilerFrameSnapshot {
  uint64_t frame_seq = 0;
  float frame_ms = 0.0f;
  float present_ms = 0.0f;
  bool native_active = false;
  float capture_guest_ms = 0.0f;
  float mutex_wait_ms = 0.0f;
  float livery_sync_ms = 0.0f;
  float tod_lut_ms = 0.0f;
  float stream_poll_ms = 0.0f;
  float car_drain_ms = 0.0f;
  float world_life_ms = 0.0f;
  float hud_build_ms = 0.0f;
  float vk_record_ms = 0.0f;
  float native_cpu_total_ms = 0.0f;
  float xenos_decode_cpu_ms = 0.0f;
  float xenos_record_busy_ms = 0.0f;
  float xenos_submit_busy_ms = 0.0f;
  float gpu_fence_wait_ms = 0.0f;
  float native_record_stall_ms = 0.0f;
  float gpu_wait_only_ms = 0.0f;
  float title_fence_wait_ms = 0.0f;
  float crit_region_ms = 0.0f;
  float file_io_ms = 0.0f;
  float lzx_ms = 0.0f;
  float total_gpu_ms = 0.0f;
  float native_scene_gpu_ms = 0.0f;
  float present_gpu_ms = 0.0f;
  float xenos_hud_gpu_ms = 0.0f;
  uint32_t gpu_pass_count = 0u;
  NativeRecordSample::Pass gpu_passes[16]{};
  int64_t draw_calls = 0;
  int64_t decoded_draws = 0;
  int64_t renderings = 0;
  int64_t xma_stalls = 0;
  uint32_t thread_count = 0u;
  ProfilerThreadSample threads[8]{};
};

struct ProfilerUiSnapshot {
  bool has_frame = false;
  int64_t now_ns = 0;
  ProfilerFrameSnapshot latest{};
  uint32_t history_count = 0;
  float frame_ms_history[120]{};
  uint64_t total_hitches = 0;
  uint64_t boot_loading_hitches = 0;
  uint32_t hitch_log_count = 0;
  ProfilerHitchEntry hitch_log[8]{};
  std::string last_dump_path;
};

bool GetProfilerUiSnapshot(ProfilerUiSnapshot& out);
void NotifyProfilerOverlayVisible(bool visible);

}  // namespace pinyon_shift::diagnostics
