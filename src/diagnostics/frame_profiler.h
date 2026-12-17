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

}  // namespace pinyon_shift::diagnostics
