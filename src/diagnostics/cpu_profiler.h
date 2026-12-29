#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace pinyon_shift::diagnostics {

// Lock-free per-frame hook accumulator stages (nanoseconds).
enum class CpuStage : uint8_t {
  kSimStep = 0,
  kUiUpdate = 1,
  kAudioUpdate = 2,
  kSceneCull = 3,
  kSqlQuery = 4,
  kStreamingIo = 5,
  kUi4Record = 6,
  kCount = 7,
};

// Fast inline off-path check: a single relaxed atomic load when disabled.
namespace detail {
extern std::atomic<bool> g_cpu_profiler_enabled;
extern std::array<std::atomic<int64_t>, size_t(CpuStage::kCount)> g_cpu_stage_ns;
extern std::atomic<uint32_t> g_cpu_sql_query_count;
}  // namespace detail

inline bool IsCpuProfilerEnabled() noexcept {
  return detail::g_cpu_profiler_enabled.load(std::memory_order_relaxed);
}

inline int64_t CpuProfilerSteadyNowNs() noexcept {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

inline void AddCpuStageNs(CpuStage stage, int64_t delta_ns) noexcept {
  if (delta_ns <= 0 || !IsCpuProfilerEnabled()) return;
  const size_t idx = size_t(stage);
  if (idx < size_t(CpuStage::kCount)) {
    detail::g_cpu_stage_ns[idx].fetch_add(delta_ns, std::memory_order_relaxed);
  }
}

inline void RecordCpuSqlQueryCall() noexcept {
  if (!IsCpuProfilerEnabled()) return;
  detail::g_cpu_sql_query_count.fetch_add(1u, std::memory_order_relaxed);
}

// Zero-overhead RAII scope timer: single relaxed atomic load when profiler is off.
class ScopedCpuStageTimer {
 public:
  explicit ScopedCpuStageTimer(CpuStage stage) noexcept
      : stage_(stage), active_(IsCpuProfilerEnabled()) {
    if (active_) {
      start_ns_ = CpuProfilerSteadyNowNs();
    }
  }
  ~ScopedCpuStageTimer() noexcept {
    if (active_) {
      AddCpuStageNs(stage_, CpuProfilerSteadyNowNs() - start_ns_);
    }
  }
  ScopedCpuStageTimer(const ScopedCpuStageTimer&) = delete;
  ScopedCpuStageTimer& operator=(const ScopedCpuStageTimer&) = delete;

 private:
  CpuStage stage_;
  bool active_;
  int64_t start_ns_ = 0;
};

struct CaptureGuestSubTimings {
  float cars_ms = 0.0f;
  float anim_ms = 0.0f;
  float part_ms = 0.0f;
  float skid_ms = 0.0f;
  float smash_ms = 0.0f;
  float oids_ms = 0.0f;
  float hud_ms = 0.0f;
  float audio_ms = 0.0f;
};

struct CpuProfilerWorldContext {
  double world_pos[3]{0.0, 0.0, 0.0};
  bool has_world_pos = false;
  uint32_t world_chunks = 0u;
  uint32_t loaded_cars = 0u;
  uint32_t prop_count = 0u;
  uint32_t draw_count = 0u;
  uint32_t resident_draws = 0u;
  uint32_t upload_queue = 0u;
  CaptureGuestSubTimings capture_sub{};
};

struct CpuProfileFrame {
  uint64_t frame_seq = 0u;
  int64_t timestamp_us = 0;
  bool native_active = false;

  // Overall frame + presenter
  float total_frame_ms = 0.0f;
  float present_ms = 0.0f;

  // Guest PPC / hooks
  float sim_step_ms = 0.0f;
  float ui_update_ms = 0.0f;
  float audio_update_ms = 0.0f;
  float scene_cull_ms = 0.0f;
  float sql_query_ms = 0.0f;
  float streaming_io_ms = 0.0f;
  uint32_t sql_query_count = 0u;

  // Bridge handoff
  float capture_guest_ms = 0.0f;
  float mutex_wait_ms = 0.0f;
  float livery_sync_ms = 0.0f;
  float ui4_record_ms = 0.0f;
  CaptureGuestSubTimings capture_sub{};

  // Native ForzaTech CPU sub-stages
  float tod_lut_ms = 0.0f;
  float stream_poll_ms = 0.0f;
  float car_drain_ms = 0.0f;
  float world_life_ms = 0.0f;
  float hud_build_ms = 0.0f;
  float vk_record_ms = 0.0f;
  float total_native_cpu_ms = 0.0f;

  // Map/scene correlation context
  double world_pos[3]{0.0, 0.0, 0.0};
  bool has_world_pos = false;
  uint32_t world_chunks = 0u;
  uint32_t loaded_cars = 0u;
  uint32_t prop_count = 0u;
  uint32_t draw_count = 0u;
  uint32_t resident_draws = 0u;
  uint32_t upload_queue = 0u;

  // Top host thread for this frame (when thread CPU tracking is active)
  char top_thread_name[48]{};
  float top_thread_ms = 0.0f;
};

struct CpuStageStats {
  float last_ms = 0.0f;
  float avg_ms = 0.0f;
  float p95_ms = 0.0f;
  float max_ms = 0.0f;
  float peak_hold_ms = 0.0f;
};

// All tracked numeric metrics in canonical table order.
enum class CpuMetricId : uint8_t {
  kTotalFrame = 0,
  kPresent = 1,
  kSimStep = 2,
  kUiUpdate = 3,
  kAudioUpdate = 4,
  kSceneCull = 5,
  kSqlQuery = 6,
  kStreamingIo = 7,
  kCaptureGuest = 8,
  kMutexWait = 9,
  kLiverySync = 10,
  kUi4Record = 11,
  kNativeTotal = 12,
  kTodLut = 13,
  kStreamPoll = 14,
  kCarDrain = 15,
  kWorldLife = 16,
  kHudBuild = 17,
  kVkRecord = 18,
  kCount = 19,
};

struct CpuSpikeEntry {
  CpuProfileFrame frame{};
  int64_t recorded_ns = 0;
  char dominant_stage[32]{};
  float dominant_ms = 0.0f;
};

struct CpuProfilerSummary {
  bool enabled = false;
  bool has_data = false;
  uint64_t total_frames = 0u;
  uint32_t window_frames = 0u;
  uint64_t spike_count = 0u;
  double spike_threshold_ms = 16.6;
  int64_t now_ns = 0;

  std::array<CpuStageStats, size_t(CpuMetricId::kCount)> metrics{};
  CpuProfileFrame latest{};
  char dominant_stage[32]{};
  float dominant_p95_ms = 0.0f;

  uint32_t worst_spike_count = 0u;
  std::array<CpuSpikeEntry, 8> worst_spikes{};
  std::string last_dump_path;
};

const char* CpuMetricName(CpuMetricId id) noexcept;
const char* CpuMetricJsonKey(CpuMetricId id) noexcept;
float CpuFrameMetricValue(const CpuProfileFrame& f, CpuMetricId id) noexcept;
void ClassifyDominantCpuStage(const CpuProfileFrame& f, char out_name[32], float& out_ms) noexcept;

// Pure, lock-free-of-OS/UI aggregation engine (unit-testable in isolation).
class CpuProfilerCore {
 public:
  static constexpr size_t kWindowSize = 120u;
  static constexpr size_t kMaxWorstSpikes = 32u;

  void SetEnabled(bool enabled) noexcept { enabled_ = enabled; }
  bool IsEnabled() const noexcept { return enabled_; }

  void Reset() noexcept;
  void ResetPeaks() noexcept;

  // Pushes a frame into the 120-frame ring buffer. Returns true if the frame
  // was classified as a spike (>= spike_threshold_ms). When disabled, returns
  // false immediately without mutating any state.
  bool PushFrame(const CpuProfileFrame& frame, double spike_threshold_ms, int64_t now_ns,
                 uint64_t warmup_frames = 0u) noexcept;

  CpuProfilerSummary ComputeSummary(double spike_threshold_ms, int64_t now_ns) const;

  const std::vector<CpuSpikeEntry>& WorstSpikes() const noexcept { return worst_spikes_; }
  uint64_t TotalFrames() const noexcept { return total_frames_; }
  uint64_t SpikeCount() const noexcept { return spike_count_; }

  std::string SerializeReportJson(double spike_threshold_ms, int64_t now_ns,
                                  std::string_view reason) const;
  std::string SerializeReportCsv() const;

  bool WriteReportFiles(const std::filesystem::path& logs_dir, double spike_threshold_ms,
                        int64_t now_ns, std::string_view reason, std::string* out_json_path,
                        std::string* out_csv_path = nullptr) const;

 private:
  bool enabled_ = false;
  std::array<CpuProfileFrame, kWindowSize> ring_{};
  size_t ring_head_ = 0u;
  uint64_t total_frames_ = 0u;
  uint64_t spike_count_ = 0u;
  std::array<float, size_t(CpuMetricId::kCount)> peak_hold_{};
  std::vector<CpuSpikeEntry> worst_spikes_;
};

// Global runtime lifecycle & hooks.
void InstallCpuProfiler();
void UninstallCpuProfiler();
void FlushCpuProfilerOnShutdown();

void SetCpuProfilerEnabled(bool enabled);
void ToggleCpuProfiler();
void ResetCpuProfilerPeaks();
void RequestCpuProfilerDump(const char* reason = "manual");
std::string LastCpuProfilerDumpPath();

// Publishes the latest world/scene correlation context from ObserveVdSwap.
void PublishCpuProfilerWorldContext(const CpuProfilerWorldContext& ctx);

// Called once per frame from FrameProfiler::RecordFrame. Immediately returns
// (after checking a single atomic bool) when CPU Profiler Mode is disabled.
void RecordCpuProfilerFrame(CpuProfileFrame& frame);

bool GetCpuProfilerSummary(CpuProfilerSummary& out);

}  // namespace pinyon_shift::diagnostics
