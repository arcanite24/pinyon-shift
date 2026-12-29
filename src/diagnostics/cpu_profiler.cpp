#include "diagnostics/cpu_profiler.h"

#include "pinyon_shift_diagnostics.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <optional>
#include <sstream>
#include <thread>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/logging/macros.h>

REXCVAR_DEFINE_BOOL(
    pinyon_shift_cpu_profiler, false, "Perf",
    "Enable low-overhead live CPU Profiler Mode with per-stage rolling avg/p95/max breakdown, "
    "world coordinate correlation, and automatic JSON/CSV spike reports in <state_root>/logs/")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_DOUBLE(
    pinyon_shift_cpu_profiler_spike_ms, 16.6, "Perf",
    "Frame duration threshold (ms) for CPU Profiler Mode spike capture and automatic report dump")
    .range(4.0, 500.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace pinyon_shift::diagnostics {

namespace detail {
std::atomic<bool> g_cpu_profiler_enabled{false};
std::array<std::atomic<int64_t>, size_t(CpuStage::kCount)> g_cpu_stage_ns{};
std::atomic<uint32_t> g_cpu_sql_query_count{0u};
}  // namespace detail

namespace {

constexpr int64_t kAutoDumpCooldownNs = 5'000'000'000ll;
constexpr uint64_t kRuntimeWarmupFrames = 30u;

std::string JsonEscape(std::string_view s) {
  std::string out;
  out.reserve(s.size() + 8);
  for (unsigned char c : s) {
    switch (c) {
      case '\\':
        out += "\\\\";
        break;
      case '"':
        out += "\\\"";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      case '\t':
        out += "\\t";
        break;
      default:
        if (c >= 0x20u) out.push_back(static_cast<char>(c));
        break;
    }
  }
  return out;
}

std::string FileTimestampUtc() {
  const auto now = std::chrono::system_clock::now();
  const auto secs = std::chrono::system_clock::to_time_t(now);
  const auto ms =
      std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000;
  std::tm utc{};
#if defined(_WIN32)
  gmtime_s(&utc, &secs);
#else
  gmtime_r(&secs, &utc);
#endif
  std::ostringstream oss;
  oss << std::put_time(&utc, "%Y%m%dT%H%M%S") << '_' << std::setw(3) << std::setfill('0') << ms
      << 'Z';
  return oss.str();
}

float SanitizeMs(float v) noexcept {
  return (std::isfinite(v) && v > 0.0f) ? v : 0.0f;
}

}  // namespace

const char* CpuMetricName(CpuMetricId id) noexcept {
  switch (id) {
    case CpuMetricId::kTotalFrame: return "Total Frame";
    case CpuMetricId::kPresent: return "Present/Wait";
    case CpuMetricId::kSimStep: return "Guest Sim Step";
    case CpuMetricId::kUiUpdate: return "Guest UI Upd";
    case CpuMetricId::kAudioUpdate: return "Guest Audio";
    case CpuMetricId::kSceneCull: return "Guest Cull";
    case CpuMetricId::kSqlQuery: return "Guest SQLite";
    case CpuMetricId::kStreamingIo: return "Stream/IO+LZX";
    case CpuMetricId::kCaptureGuest: return "Bridge Capture";
    case CpuMetricId::kMutexWait: return "Bridge Mutex";
    case CpuMetricId::kLiverySync: return "Bridge Livery";
    case CpuMetricId::kUi4Record: return "Bridge UI4 Rec";
    case CpuMetricId::kNativeTotal: return "Native Total";
    case CpuMetricId::kTodLut: return "Native ToD LUT";
    case CpuMetricId::kStreamPoll: return "Native Stream";
    case CpuMetricId::kCarDrain: return "Native CarDrn";
    case CpuMetricId::kWorldLife: return "Native Life";
    case CpuMetricId::kHudBuild: return "Native HUD";
    case CpuMetricId::kVkRecord: return "Native VkRec";
    case CpuMetricId::kCount: break;
  }
  return "Unknown";
}

const char* CpuMetricJsonKey(CpuMetricId id) noexcept {
  switch (id) {
    case CpuMetricId::kTotalFrame: return "total_frame_ms";
    case CpuMetricId::kPresent: return "present_ms";
    case CpuMetricId::kSimStep: return "sim_step_ms";
    case CpuMetricId::kUiUpdate: return "ui_update_ms";
    case CpuMetricId::kAudioUpdate: return "audio_update_ms";
    case CpuMetricId::kSceneCull: return "scene_cull_ms";
    case CpuMetricId::kSqlQuery: return "sql_query_ms";
    case CpuMetricId::kStreamingIo: return "streaming_io_ms";
    case CpuMetricId::kCaptureGuest: return "capture_guest_ms";
    case CpuMetricId::kMutexWait: return "mutex_wait_ms";
    case CpuMetricId::kLiverySync: return "livery_sync_ms";
    case CpuMetricId::kUi4Record: return "ui4_record_ms";
    case CpuMetricId::kNativeTotal: return "total_native_cpu_ms";
    case CpuMetricId::kTodLut: return "tod_lut_ms";
    case CpuMetricId::kStreamPoll: return "stream_poll_ms";
    case CpuMetricId::kCarDrain: return "car_drain_ms";
    case CpuMetricId::kWorldLife: return "world_life_ms";
    case CpuMetricId::kHudBuild: return "hud_build_ms";
    case CpuMetricId::kVkRecord: return "vk_record_ms";
    case CpuMetricId::kCount: break;
  }
  return "unknown";
}

float CpuFrameMetricValue(const CpuProfileFrame& f, CpuMetricId id) noexcept {
  switch (id) {
    case CpuMetricId::kTotalFrame: return SanitizeMs(f.total_frame_ms);
    case CpuMetricId::kPresent: return SanitizeMs(f.present_ms);
    case CpuMetricId::kSimStep: return SanitizeMs(f.sim_step_ms);
    case CpuMetricId::kUiUpdate: return SanitizeMs(f.ui_update_ms);
    case CpuMetricId::kAudioUpdate: return SanitizeMs(f.audio_update_ms);
    case CpuMetricId::kSceneCull: return SanitizeMs(f.scene_cull_ms);
    case CpuMetricId::kSqlQuery: return SanitizeMs(f.sql_query_ms);
    case CpuMetricId::kStreamingIo: return SanitizeMs(f.streaming_io_ms);
    case CpuMetricId::kCaptureGuest: return SanitizeMs(f.capture_guest_ms);
    case CpuMetricId::kMutexWait: return SanitizeMs(f.mutex_wait_ms);
    case CpuMetricId::kLiverySync: return SanitizeMs(f.livery_sync_ms);
    case CpuMetricId::kUi4Record: return SanitizeMs(f.ui4_record_ms);
    case CpuMetricId::kNativeTotal: return SanitizeMs(f.total_native_cpu_ms);
    case CpuMetricId::kTodLut: return SanitizeMs(f.tod_lut_ms);
    case CpuMetricId::kStreamPoll: return SanitizeMs(f.stream_poll_ms);
    case CpuMetricId::kCarDrain: return SanitizeMs(f.car_drain_ms);
    case CpuMetricId::kWorldLife: return SanitizeMs(f.world_life_ms);
    case CpuMetricId::kHudBuild: return SanitizeMs(f.hud_build_ms);
    case CpuMetricId::kVkRecord: return SanitizeMs(f.vk_record_ms);
    case CpuMetricId::kCount: break;
  }
  return 0.0f;
}

void ClassifyDominantCpuStage(const CpuProfileFrame& f, char out_name[32],
                              float& out_ms) noexcept {
  // Rank concrete critical-path leaf stages (excluding total_frame_ms,
  // total_native_cpu_ms, and off-critical-path kAudioUpdate on CAudioThread
  // whose 10.67 ms cadence wait does not stall frame pacing).
  static constexpr CpuMetricId kLeafStages[] = {
      CpuMetricId::kSimStep,      CpuMetricId::kUiUpdate,   CpuMetricId::kSceneCull,
      CpuMetricId::kSqlQuery,     CpuMetricId::kStreamingIo, CpuMetricId::kCaptureGuest,
      CpuMetricId::kMutexWait,    CpuMetricId::kLiverySync, CpuMetricId::kUi4Record,
      CpuMetricId::kTodLut,       CpuMetricId::kStreamPoll, CpuMetricId::kCarDrain,
      CpuMetricId::kWorldLife,    CpuMetricId::kHudBuild,   CpuMetricId::kVkRecord,
      CpuMetricId::kPresent,
  };
  const char* best_name = "unknown";
  float best_ms = 0.0f;
  for (CpuMetricId id : kLeafStages) {
    const float v = CpuFrameMetricValue(f, id);
    if (v > best_ms) {
      best_ms = v;
      best_name = CpuMetricJsonKey(id);
    }
  }
  if (best_ms <= 0.05f && f.top_thread_name[0] != '\0' && f.top_thread_ms > 0.05f) {
    std::snprintf(out_name, 32, "thr:%.26s", f.top_thread_name);
    out_ms = f.top_thread_ms;
    return;
  }
  std::snprintf(out_name, 32, "%s", best_name);
  out_ms = best_ms;
}

void CpuProfilerCore::Reset() noexcept {
  ring_head_ = 0u;
  total_frames_ = 0u;
  spike_count_ = 0u;
  peak_hold_.fill(0.0f);
  worst_spikes_.clear();
}

void CpuProfilerCore::ResetPeaks() noexcept {
  peak_hold_.fill(0.0f);
  worst_spikes_.clear();
  spike_count_ = 0u;
}

bool CpuProfilerCore::PushFrame(const CpuProfileFrame& frame, double spike_threshold_ms,
                                int64_t now_ns, uint64_t warmup_frames) noexcept {
  if (!enabled_) return false;
  ring_[ring_head_ % kWindowSize] = frame;
  ++ring_head_;
  ++total_frames_;

  for (size_t i = 0; i < size_t(CpuMetricId::kCount); ++i) {
    const float v = CpuFrameMetricValue(frame, static_cast<CpuMetricId>(i));
    if (v > peak_hold_[i]) {
      peak_hold_[i] = v;
    }
  }

  const bool is_spike = (total_frames_ > warmup_frames) &&
                        (double(SanitizeMs(frame.total_frame_ms)) >= spike_threshold_ms);
  if (is_spike) {
    ++spike_count_;
    CpuSpikeEntry entry{};
    entry.frame = frame;
    entry.recorded_ns = now_ns;
    ClassifyDominantCpuStage(frame, entry.dominant_stage, entry.dominant_ms);

    if (worst_spikes_.size() < kMaxWorstSpikes) {
      worst_spikes_.push_back(entry);
    } else if (entry.frame.total_frame_ms > worst_spikes_.back().frame.total_frame_ms) {
      worst_spikes_.back() = entry;
    }
    std::sort(worst_spikes_.begin(), worst_spikes_.end(),
              [](const CpuSpikeEntry& a, const CpuSpikeEntry& b) {
                if (a.frame.total_frame_ms != b.frame.total_frame_ms) {
                  return a.frame.total_frame_ms > b.frame.total_frame_ms;
                }
                return a.frame.frame_seq > b.frame.frame_seq;
              });
  }
  return is_spike;
}

CpuProfilerSummary CpuProfilerCore::ComputeSummary(double spike_threshold_ms,
                                                   int64_t now_ns) const {
  CpuProfilerSummary out{};
  out.enabled = enabled_;
  out.total_frames = total_frames_;
  out.spike_count = spike_count_;
  out.spike_threshold_ms = spike_threshold_ms;
  out.now_ns = now_ns;

  const size_t n = std::min<size_t>(ring_head_, kWindowSize);
  out.window_frames = uint32_t(n);
  if (n == 0u) return out;

  out.has_data = true;
  out.latest = ring_[(ring_head_ - 1u) % kWindowSize];

  const size_t start = ring_head_ - n;
  std::array<float, kWindowSize> buf{};
  const size_t p95_idx = std::min<size_t>(n - 1u, size_t(std::ceil(double(n) * 0.95)) - 1u);

  for (size_t m = 0; m < size_t(CpuMetricId::kCount); ++m) {
    const auto id = static_cast<CpuMetricId>(m);
    double sum = 0.0;
    float max_v = 0.0f;
    for (size_t i = 0; i < n; ++i) {
      const float v = CpuFrameMetricValue(ring_[(start + i) % kWindowSize], id);
      buf[i] = v;
      sum += double(v);
      if (v > max_v) max_v = v;
    }
    std::sort(buf.begin(), buf.begin() + ptrdiff_t(n));
    CpuStageStats& st = out.metrics[m];
    st.last_ms = CpuFrameMetricValue(out.latest, id);
    st.avg_ms = float(sum / double(n));
    st.p95_ms = buf[p95_idx];
    st.max_ms = max_v;
    st.peak_hold_ms = peak_hold_[m];
  }

  // Dominant critical-path leaf stage by rolling p95 (kAudioUpdate runs off
  // the critical path on CAudioThread and stays visible in the table/JSON).
  static constexpr CpuMetricId kLeafStages[] = {
      CpuMetricId::kSimStep,      CpuMetricId::kUiUpdate,   CpuMetricId::kSceneCull,
      CpuMetricId::kSqlQuery,     CpuMetricId::kStreamingIo, CpuMetricId::kCaptureGuest,
      CpuMetricId::kMutexWait,    CpuMetricId::kLiverySync, CpuMetricId::kUi4Record,
      CpuMetricId::kTodLut,       CpuMetricId::kStreamPoll, CpuMetricId::kCarDrain,
      CpuMetricId::kWorldLife,    CpuMetricId::kHudBuild,   CpuMetricId::kVkRecord,
      CpuMetricId::kPresent,
  };
  const char* best_name = "none";
  float best_p95 = 0.0f;
  for (CpuMetricId id : kLeafStages) {
    const float v = out.metrics[size_t(id)].p95_ms;
    if (v > best_p95) {
      best_p95 = v;
      best_name = CpuMetricName(id);
    }
  }
  std::snprintf(out.dominant_stage, sizeof(out.dominant_stage), "%s", best_name);
  out.dominant_p95_ms = best_p95;

  out.worst_spike_count = uint32_t(std::min<size_t>(worst_spikes_.size(), out.worst_spikes.size()));
  for (uint32_t i = 0; i < out.worst_spike_count; ++i) {
    out.worst_spikes[i] = worst_spikes_[i];
  }
  return out;
}

std::string CpuProfilerCore::SerializeReportJson(double spike_threshold_ms, int64_t now_ns,
                                                 std::string_view reason) const {
  const CpuProfilerSummary s = ComputeSummary(spike_threshold_ms, now_ns);
  std::string j;
  j.reserve(8192);
  j += "{\n";
  j += fmt::format("  \"schema\": 1,\n");
  j += fmt::format("  \"reason\": \"{}\",\n", JsonEscape(reason));
  j += fmt::format("  \"frames_captured\": {},\n", s.total_frames);
  j += fmt::format("  \"window_frames\": {},\n", s.window_frames);
  j += fmt::format("  \"spike_threshold_ms\": {:.2f},\n", s.spike_threshold_ms);
  j += fmt::format("  \"spike_count\": {},\n", s.spike_count);
  j += fmt::format("  \"dominant_p95_stage\": \"{}\",\n", JsonEscape(s.dominant_stage));
  j += fmt::format("  \"dominant_p95_ms\": {:.3f},\n", s.dominant_p95_ms);

  j += fmt::format(
      "  \"latest_world\": {{\"valid\": {}, \"x\": {:.2f}, \"y\": {:.2f}, \"z\": {:.2f}, "
      "\"chunks\": {}, \"cars\": {}, \"props\": {}, \"draws\": {}, \"resident_draws\": {}, "
      "\"upload_queue\": {}}},\n",
      s.latest.has_world_pos ? "true" : "false", s.latest.world_pos[0], s.latest.world_pos[1],
      s.latest.world_pos[2], s.latest.world_chunks, s.latest.loaded_cars, s.latest.prop_count,
      s.latest.draw_count, s.latest.resident_draws, s.latest.upload_queue);

  j += "  \"rolling_120f\": {\n";
  for (size_t i = 0; i < size_t(CpuMetricId::kCount); ++i) {
    const auto id = static_cast<CpuMetricId>(i);
    const auto& st = s.metrics[i];
    j += fmt::format(
        "    \"{}\": {{\"last_ms\": {:.3f}, \"avg_ms\": {:.3f}, \"p95_ms\": {:.3f}, "
        "\"max_ms\": {:.3f}, \"peak_hold_ms\": {:.3f}}}{}\n",
        CpuMetricJsonKey(id), st.last_ms, st.avg_ms, st.p95_ms, st.max_ms, st.peak_hold_ms,
        (i + 1u < size_t(CpuMetricId::kCount)) ? "," : "");
  }
  j += "  },\n";

  j += "  \"worst_spikes\": [\n";
  for (size_t i = 0; i < worst_spikes_.size(); ++i) {
    const CpuSpikeEntry& sp = worst_spikes_[i];
    const CpuProfileFrame& f = sp.frame;
    j += fmt::format(
        "    {{\"frame_seq\": {}, \"timestamp_us\": {}, \"total_frame_ms\": {:.3f}, "
        "\"present_ms\": {:.3f}, \"dominant_stage\": \"{}\", \"dominant_ms\": {:.3f}, "
        "\"native_active\": {}, "
        "\"world_pos\": [{:.2f}, {:.2f}, {:.2f}], \"has_world_pos\": {}, "
        "\"chunks\": {}, \"cars\": {}, \"props\": {}, \"draws\": {}, \"resident_draws\": {}, "
        "\"upload_queue\": {}, \"top_thread\": \"{}\", \"top_thread_ms\": {:.3f}, "
        "\"guest\": {{\"sim_step_ms\": {:.3f}, \"ui_update_ms\": {:.3f}, "
        "\"audio_update_ms\": {:.3f}, \"scene_cull_ms\": {:.3f}, \"sql_query_ms\": {:.3f}, "
        "\"sql_query_count\": {}, \"streaming_io_ms\": {:.3f}}}, "
        "\"bridge\": {{\"capture_guest_ms\": {:.3f}, \"mutex_wait_ms\": {:.3f}, "
        "\"livery_sync_ms\": {:.3f}, \"ui4_record_ms\": {:.3f}, "
        "\"capture_sub_ms\": {{\"cars\": {:.3f}, \"anim\": {:.3f}, \"part\": {:.3f}, "
        "\"skid\": {:.3f}, \"smash\": {:.3f}, \"oids\": {:.3f}, \"hud\": {:.3f}, "
        "\"audio\": {:.3f}}}}}, "
        "\"native\": {{\"tod_lut_ms\": {:.3f}, \"stream_poll_ms\": {:.3f}, "
        "\"car_drain_ms\": {:.3f}, \"world_life_ms\": {:.3f}, \"hud_build_ms\": {:.3f}, "
        "\"vk_record_ms\": {:.3f}, \"total_native_cpu_ms\": {:.3f}}}}}{}\n",
        f.frame_seq, f.timestamp_us, f.total_frame_ms, f.present_ms,
        JsonEscape(sp.dominant_stage), sp.dominant_ms, f.native_active ? "true" : "false",
        f.world_pos[0], f.world_pos[1], f.world_pos[2], f.has_world_pos ? "true" : "false",
        f.world_chunks, f.loaded_cars, f.prop_count, f.draw_count, f.resident_draws,
        f.upload_queue, JsonEscape(f.top_thread_name), f.top_thread_ms, f.sim_step_ms,
        f.ui_update_ms, f.audio_update_ms, f.scene_cull_ms, f.sql_query_ms, f.sql_query_count,
        f.streaming_io_ms, f.capture_guest_ms, f.mutex_wait_ms, f.livery_sync_ms, f.ui4_record_ms,
        f.capture_sub.cars_ms, f.capture_sub.anim_ms, f.capture_sub.part_ms,
        f.capture_sub.skid_ms, f.capture_sub.smash_ms, f.capture_sub.oids_ms,
        f.capture_sub.hud_ms, f.capture_sub.audio_ms, f.tod_lut_ms, f.stream_poll_ms,
        f.car_drain_ms, f.world_life_ms, f.hud_build_ms, f.vk_record_ms, f.total_native_cpu_ms,
        (i + 1u < worst_spikes_.size()) ? "," : "");
  }
  j += "  ]\n";
  j += "}\n";
  return j;
}

std::string CpuProfilerCore::SerializeReportCsv() const {
  std::string csv;
  csv.reserve(4096);
  csv +=
      "frame_seq,total_frame_ms,present_ms,dominant_stage,world_x,world_y,world_z,"
      "chunks,cars,props,draws,upload_queue,sim_step_ms,ui_update_ms,audio_update_ms,"
      "scene_cull_ms,sql_query_ms,sql_queries,streaming_io_ms,capture_guest_ms,mutex_wait_ms,"
      "livery_sync_ms,ui4_record_ms,tod_lut_ms,stream_poll_ms,car_drain_ms,world_life_ms,"
      "hud_build_ms,vk_record_ms,total_native_cpu_ms,top_thread,top_thread_ms\n";
  auto emit_row = [&](const CpuProfileFrame& f, const char* dom) {
    csv += fmt::format(
        "{},{:.3f},{:.3f},{},{:.2f},{:.2f},{:.2f},{},{},{},{},{},"
        "{:.3f},{:.3f},{:.3f},{:.3f},{:.3f},{},{:.3f},{:.3f},{:.3f},{:.3f},{:.3f},"
        "{:.3f},{:.3f},{:.3f},{:.3f},{:.3f},{:.3f},{:.3f},{},{:.3f}\n",
        f.frame_seq, f.total_frame_ms, f.present_ms, dom, f.world_pos[0], f.world_pos[1],
        f.world_pos[2], f.world_chunks, f.loaded_cars, f.prop_count, f.draw_count, f.upload_queue,
        f.sim_step_ms, f.ui_update_ms, f.audio_update_ms, f.scene_cull_ms, f.sql_query_ms,
        f.sql_query_count, f.streaming_io_ms, f.capture_guest_ms, f.mutex_wait_ms,
        f.livery_sync_ms, f.ui4_record_ms, f.tod_lut_ms, f.stream_poll_ms, f.car_drain_ms,
        f.world_life_ms, f.hud_build_ms, f.vk_record_ms, f.total_native_cpu_ms,
        f.top_thread_name[0] ? f.top_thread_name : "-", f.top_thread_ms);
  };
  if (!worst_spikes_.empty()) {
    for (const auto& sp : worst_spikes_) {
      emit_row(sp.frame, sp.dominant_stage);
    }
  } else {
    const size_t n = std::min<size_t>(ring_head_, kWindowSize);
    const size_t start = ring_head_ - n;
    for (size_t i = 0; i < n; ++i) {
      const CpuProfileFrame& f = ring_[(start + i) % kWindowSize];
      char dom[32]{};
      float dom_ms = 0.0f;
      ClassifyDominantCpuStage(f, dom, dom_ms);
      emit_row(f, dom);
    }
  }
  return csv;
}

bool CpuProfilerCore::WriteReportFiles(const std::filesystem::path& logs_dir,
                                       double spike_threshold_ms, int64_t now_ns,
                                       std::string_view reason, std::string* out_json_path,
                                       std::string* out_csv_path) const {
  std::error_code ec;
  std::filesystem::create_directories(logs_dir, ec);
  const std::string stem = "cpu_profile_" + FileTimestampUtc();
  const std::filesystem::path json_path = logs_dir / (stem + ".json");
  const std::filesystem::path csv_path = logs_dir / (stem + ".csv");

  const std::string json_text = SerializeReportJson(spike_threshold_ms, now_ns, reason);
  {
    std::ofstream jf(json_path, std::ios::binary | std::ios::trunc);
    if (!jf) return false;
    jf.write(json_text.data(), std::streamsize(json_text.size()));
    jf.flush();
    if (!jf.good()) return false;
  }

  const std::string csv_text = SerializeReportCsv();
  {
    std::ofstream cf(csv_path, std::ios::binary | std::ios::trunc);
    if (cf) {
      cf.write(csv_text.data(), std::streamsize(csv_text.size()));
      cf.flush();
    }
  }

  if (out_json_path) *out_json_path = json_path.string();
  if (out_csv_path) *out_csv_path = csv_path.string();
  return true;
}

namespace {

class CpuProfilerRuntime {
 public:
  void Install() {
    if (installed_.exchange(true, std::memory_order_acq_rel)) return;
    const bool initial = REXCVAR_GET(pinyon_shift_cpu_profiler);
    ApplyEnabled(initial, false);
    rex::cvar::RegisterChangeCallback(
        "pinyon_shift_cpu_profiler",
        [this](std::string_view, std::string_view val) {
          ApplyEnabled(val == "true" || val == "1", true);
        });
  }

  void Uninstall() {
    if (!installed_.exchange(false, std::memory_order_acq_rel)) return;
    rex::cvar::UnregisterChangeCallbacks("pinyon_shift_cpu_profiler");
    FlushSync("shutdown");
    detail::g_cpu_profiler_enabled.store(false, std::memory_order_release);
    {
      std::lock_guard<std::mutex> lk(dump_mutex_);
      dump_stop_ = true;
      pending_job_.reset();
    }
    dump_cv_.notify_one();
    if (dump_thread_.joinable()) dump_thread_.join();
  }

  void FlushOnShutdown() { FlushSync("shutdown"); }

  void SetEnabled(bool enabled) {
    rex::cvar::SetFlagByName("pinyon_shift_cpu_profiler", enabled ? "true" : "false");
    ApplyEnabled(enabled, true);
  }

  void Toggle() { SetEnabled(!IsCpuProfilerEnabled()); }

  void ResetPeaks() {
    std::lock_guard<std::mutex> lk(core_mutex_);
    core_.ResetPeaks();
  }

  void PublishWorldContext(const CpuProfilerWorldContext& ctx) {
    if (!IsCpuProfilerEnabled()) return;
    std::lock_guard<std::mutex> lk(world_mutex_);
    world_ctx_ = ctx;
    has_world_ctx_ = true;
  }

  void RecordFrame(CpuProfileFrame& frame) {
    if (!IsCpuProfilerEnabled()) return;

    // Drain lock-free hook accumulators atomically.
    auto drain_ms = [](CpuStage st) -> float {
      const int64_t ns =
          detail::g_cpu_stage_ns[size_t(st)].exchange(0, std::memory_order_relaxed);
      return (ns > 0) ? float(double(ns) * 1e-6) : 0.0f;
    };
    frame.sim_step_ms += drain_ms(CpuStage::kSimStep);
    frame.ui_update_ms += drain_ms(CpuStage::kUiUpdate);
    frame.audio_update_ms += drain_ms(CpuStage::kAudioUpdate);
    frame.scene_cull_ms += drain_ms(CpuStage::kSceneCull);
    frame.sql_query_ms += drain_ms(CpuStage::kSqlQuery);
    frame.streaming_io_ms += drain_ms(CpuStage::kStreamingIo);
    frame.ui4_record_ms += drain_ms(CpuStage::kUi4Record);
    frame.sql_query_count =
        detail::g_cpu_sql_query_count.exchange(0u, std::memory_order_relaxed);

    {
      std::lock_guard<std::mutex> wlk(world_mutex_);
      if (has_world_ctx_) {
        if (world_ctx_.has_world_pos) {
          std::memcpy(frame.world_pos, world_ctx_.world_pos, sizeof(frame.world_pos));
          frame.has_world_pos = true;
        }
        frame.world_chunks = world_ctx_.world_chunks;
        frame.loaded_cars = world_ctx_.loaded_cars;
        frame.prop_count = world_ctx_.prop_count;
        if (world_ctx_.draw_count > 0u) frame.draw_count = world_ctx_.draw_count;
        frame.resident_draws = world_ctx_.resident_draws;
        frame.upload_queue = world_ctx_.upload_queue;
        frame.capture_sub = world_ctx_.capture_sub;
      }
    }

    const int64_t now_ns = CpuProfilerSteadyNowNs();
    const double threshold = REXCVAR_GET(pinyon_shift_cpu_profiler_spike_ms);
    bool should_auto_dump = false;
    {
      std::lock_guard<std::mutex> lk(core_mutex_);
      if (!core_.IsEnabled()) core_.SetEnabled(true);
      const bool spiked = core_.PushFrame(frame, threshold, now_ns, kRuntimeWarmupFrames);
      if (spiked && (now_ns - last_auto_dump_ns_ >= kAutoDumpCooldownNs)) {
        last_auto_dump_ns_ = now_ns;
        should_auto_dump = true;
      }
    }
    if (should_auto_dump) {
      RequestDump("auto_spike");
    }
  }

  void RequestDump(const char* reason) {
    const std::string tag = reason ? std::string(reason) : "manual";
    const bool is_auto = (tag == "auto_spike");
    {
      std::lock_guard<std::mutex> dlk(dump_mutex_);
      if (dump_stop_) return;
      if (is_auto && (dump_busy_ || pending_job_.has_value())) return;
    }
    CpuProfilerCore snapshot;
    {
      std::lock_guard<std::mutex> lk(core_mutex_);
      if (core_.TotalFrames() == 0u) return;
      snapshot = core_;
    }
    const double threshold = REXCVAR_GET(pinyon_shift_cpu_profiler_spike_ms);
    const int64_t now_ns = CpuProfilerSteadyNowNs();
    const std::filesystem::path logs_dir = ResolveLogsDir();
    {
      std::lock_guard<std::mutex> dlk(dump_mutex_);
      if (dump_stop_) return;
      if (!dump_thread_.joinable()) {
        dump_thread_ = std::thread([this]() { DumpWorkerLoop(); });
      }
      pending_job_ = DumpJob{logs_dir, std::move(snapshot), threshold, now_ns, tag};
    }
    dump_cv_.notify_one();
  }

  bool GetSummary(CpuProfilerSummary& out) {
    const double threshold = REXCVAR_GET(pinyon_shift_cpu_profiler_spike_ms);
    const int64_t now_ns = CpuProfilerSteadyNowNs();
    {
      std::lock_guard<std::mutex> lk(core_mutex_);
      out = core_.ComputeSummary(threshold, now_ns);
    }
    out.enabled = IsCpuProfilerEnabled();
    out.last_dump_path = LastDumpPath();
    return out.has_data;
  }

  std::string LastDumpPath() const {
    std::lock_guard<std::mutex> lk(path_mutex_);
    return last_dump_path_;
  }

 private:
  static std::filesystem::path ResolveLogsDir() {
    const auto& root = StateRoot();
    return root.empty() ? std::filesystem::path("logs") : (root / "logs");
  }

  void ClearAccumulators() noexcept {
    for (auto& acc : detail::g_cpu_stage_ns) {
      acc.store(0, std::memory_order_relaxed);
    }
    detail::g_cpu_sql_query_count.store(0u, std::memory_order_relaxed);
  }

  void ApplyEnabled(bool enabled, bool dump_on_disable) {
    const bool prev = detail::g_cpu_profiler_enabled.exchange(enabled, std::memory_order_acq_rel);
    if (prev == enabled) {
      std::lock_guard<std::mutex> lk(core_mutex_);
      core_.SetEnabled(enabled);
      return;
    }
    if (enabled) {
      ClearAccumulators();
      {
        std::lock_guard<std::mutex> lk(core_mutex_);
        core_.Reset();
        core_.SetEnabled(true);
      }
      REXLOG_INFO("CpuProfiler: ENABLED (spike threshold={:.1f} ms)",
                  REXCVAR_GET(pinyon_shift_cpu_profiler_spike_ms));
    } else {
      if (dump_on_disable) {
        FlushSync("toggle_off");
      }
      {
        std::lock_guard<std::mutex> lk(core_mutex_);
        core_.SetEnabled(false);
      }
      ClearAccumulators();
      REXLOG_INFO("CpuProfiler: DISABLED");
    }
  }

  void FlushSync(const char* reason) {
    CpuProfilerCore snapshot;
    {
      std::lock_guard<std::mutex> lk(core_mutex_);
      if (core_.TotalFrames() == 0u) return;
      snapshot = core_;
    }
    const double threshold = REXCVAR_GET(pinyon_shift_cpu_profiler_spike_ms);
    const int64_t now_ns = CpuProfilerSteadyNowNs();
    WriteAndLog(ResolveLogsDir(), snapshot, threshold, now_ns, reason ? reason : "flush");
  }

  void WriteAndLog(const std::filesystem::path& logs_dir, const CpuProfilerCore& snapshot,
                   double threshold, int64_t now_ns, std::string_view reason) {
    std::string json_path;
    std::string csv_path;
    if (snapshot.WriteReportFiles(logs_dir, threshold, now_ns, reason, &json_path, &csv_path)) {
      {
        std::lock_guard<std::mutex> plk(path_mutex_);
        last_dump_path_ = json_path;
      }
      REXLOG_INFO("CpuProfiler: wrote report ({} frames, {} spikes, reason={}) -> {}",
                  snapshot.TotalFrames(), snapshot.SpikeCount(), reason, json_path);
      RecordEvent("perf.cpu_profile_dumped",
                  {{"path", json_path},
                   {"csv_path", csv_path},
                   {"reason", reason},
                   {"frames", std::to_string(snapshot.TotalFrames())},
                   {"spikes", std::to_string(snapshot.SpikeCount())}});
    } else {
      REXLOG_WARN("CpuProfiler: failed to write report in {}", logs_dir.string());
    }
  }

  struct DumpJob {
    std::filesystem::path logs_dir;
    CpuProfilerCore snapshot;
    double threshold_ms = 16.6;
    int64_t now_ns = 0;
    std::string reason;
  };

  void DumpWorkerLoop() {
    std::unique_lock<std::mutex> lk(dump_mutex_);
    for (;;) {
      dump_cv_.wait(lk, [this]() { return dump_stop_ || pending_job_.has_value(); });
      if (dump_stop_) return;
      DumpJob job = std::move(*pending_job_);
      pending_job_.reset();
      dump_busy_ = true;
      lk.unlock();
      WriteAndLog(job.logs_dir, job.snapshot, job.threshold_ms, job.now_ns, job.reason);
      lk.lock();
      dump_busy_ = false;
    }
  }

  std::atomic<bool> installed_{false};
  std::mutex core_mutex_;
  CpuProfilerCore core_;
  int64_t last_auto_dump_ns_ = 0;

  std::mutex world_mutex_;
  CpuProfilerWorldContext world_ctx_{};
  bool has_world_ctx_ = false;

  std::mutex dump_mutex_;
  std::condition_variable dump_cv_;
  std::thread dump_thread_;
  std::optional<DumpJob> pending_job_;
  bool dump_busy_ = false;
  bool dump_stop_ = false;

  mutable std::mutex path_mutex_;
  std::string last_dump_path_;
};

CpuProfilerRuntime& Runtime() {
  static CpuProfilerRuntime instance;
  return instance;
}

}  // namespace

void InstallCpuProfiler() { Runtime().Install(); }
void UninstallCpuProfiler() { Runtime().Uninstall(); }
void FlushCpuProfilerOnShutdown() { Runtime().FlushOnShutdown(); }
void SetCpuProfilerEnabled(bool enabled) { Runtime().SetEnabled(enabled); }
void ToggleCpuProfiler() { Runtime().Toggle(); }
void ResetCpuProfilerPeaks() { Runtime().ResetPeaks(); }
void RequestCpuProfilerDump(const char* reason) { Runtime().RequestDump(reason); }
std::string LastCpuProfilerDumpPath() { return Runtime().LastDumpPath(); }
void PublishCpuProfilerWorldContext(const CpuProfilerWorldContext& ctx) {
  Runtime().PublishWorldContext(ctx);
}
void RecordCpuProfilerFrame(CpuProfileFrame& frame) { Runtime().RecordFrame(frame); }
bool GetCpuProfilerSummary(CpuProfilerSummary& out) { return Runtime().GetSummary(out); }

}  // namespace pinyon_shift::diagnostics
