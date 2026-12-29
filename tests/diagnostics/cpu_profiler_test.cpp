#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "diagnostics/cpu_profiler.h"
#include "pinyon_shift_diagnostics.h"

namespace {

int g_failures = 0;

#define CHECK(cond)                                                         \
  do {                                                                      \
    if (!(cond)) {                                                          \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
      ++g_failures;                                                         \
    }                                                                       \
  } while (0)

#define CHECK_NEAR(a, b, eps)                                                          \
  do {                                                                                 \
    const double _va = double(a);                                                      \
    const double _vb = double(b);                                                      \
    if (std::fabs(_va - _vb) > double(eps)) {                                          \
      std::fprintf(stderr, "FAIL %s:%d: %s (%.4f) != %s (%.4f)\n", __FILE__, __LINE__, \
                   #a, _va, #b, _vb);                                                  \
      ++g_failures;                                                                    \
    }                                                                                  \
  } while (0)

std::filesystem::path g_fake_state_root =
    std::filesystem::temp_directory_path() / "pinyon_cpu_profiler_test_state";
std::string g_fake_session_id = "cpu-prof-unit-test";
int g_events_recorded = 0;

}  // namespace

// Minimal link stubs for unit testing cpu_profiler without full host app.
namespace pinyon_shift::diagnostics {
const std::filesystem::path& StateRoot() { return g_fake_state_root; }
const std::string& SessionId() { return g_fake_session_id; }
void RecordEvent(std::string_view, std::initializer_list<Field>) { ++g_events_recorded; }
}  // namespace pinyon_shift::diagnostics

namespace {

using namespace pinyon_shift::diagnostics;

void TestZeroOverheadOffPath() {
  // Ensure global off-path drops all stage timings & SQL counts without mutating state.
  SetCpuProfilerEnabled(false);
  CHECK(!IsCpuProfilerEnabled());

  AddCpuStageNs(CpuStage::kSimStep, 5'000'000);
  AddCpuStageNs(CpuStage::kUiUpdate, 3'000'000);
  AddCpuStageNs(CpuStage::kSceneCull, 2'000'000);
  RecordCpuSqlQueryCall();
  {
    ScopedCpuStageTimer t(CpuStage::kAudioUpdate);
    volatile int spin = 0;
    for (int i = 0; i < 2000; ++i) spin += i;
    (void)spin;
  }

  for (size_t i = 0; i < size_t(CpuStage::kCount); ++i) {
    CHECK(detail::g_cpu_stage_ns[i].load(std::memory_order_relaxed) == 0);
  }
  CHECK(detail::g_cpu_sql_query_count.load(std::memory_order_relaxed) == 0u);

  // Disabled CpuProfilerCore must ignore pushed frames completely.
  CpuProfilerCore core;
  CHECK(!core.IsEnabled());
  CpuProfileFrame f{};
  f.frame_seq = 1u;
  f.total_frame_ms = 99.0f;
  f.sim_step_ms = 40.0f;
  CHECK(!core.PushFrame(f, 16.6, 1'000'000));
  CHECK(core.TotalFrames() == 0u);
  CHECK(core.SpikeCount() == 0u);
  const auto summary = core.ComputeSummary(16.6, 1'000'000);
  CHECK(!summary.has_data);
  CHECK(summary.window_frames == 0u);
}

void TestRingAggregationP95MaxAndPeakHold() {
  CpuProfilerCore core;
  core.SetEnabled(true);

  // Push 20 frames of 50.0 ms first so peak_hold captures 50.0 ms, then push
  // 120 frames of 1.0..120.0 ms scaled by 0.1 (0.1 ms to 12.0 ms) to wrap the
  // entire 120-frame ring completely.
  for (uint64_t i = 1; i <= 20; ++i) {
    CpuProfileFrame f{};
    f.frame_seq = i;
    f.total_frame_ms = 50.0f;
    f.sim_step_ms = 22.0f;
    f.vk_record_ms = 12.0f;
    core.PushFrame(f, 16.6, int64_t(i) * 16'000'000ll);
  }

  for (uint64_t i = 1; i <= 120; ++i) {
    CpuProfileFrame f{};
    f.frame_seq = 20u + i;
    f.total_frame_ms = float(i) * 0.1f;        // 0.1 .. 12.0 ms
    f.sim_step_ms = float(i) * 0.05f;          // 0.05 .. 6.0 ms
    f.capture_guest_ms = float(i) * 0.01f;     // 0.01 .. 1.2 ms
    f.vk_record_ms = float(i) * 0.02f;         // 0.02 .. 2.4 ms
    f.total_native_cpu_ms = float(i) * 0.03f;  // 0.03 .. 3.6 ms
    const bool spiked = core.PushFrame(f, 16.6, int64_t(20u + i) * 16'000'000ll);
    // Negative control: none of 0.1..12.0 ms should trigger a 16.6 ms spike.
    CHECK(!spiked);
  }

  CHECK(core.TotalFrames() == 140u);
  CHECK(core.SpikeCount() == 20u);

  const auto s = core.ComputeSummary(16.6, 150ll * 16'000'000ll);
  CHECK(s.has_data);
  CHECK(s.window_frames == 120u);

  // Rolling window contains exactly 0.1, 0.2, ..., 12.0 ms:
  //   avg = (0.1 + 12.0) / 2 = 6.05 ms
  //   p95 (ceil(0.95 * 120) = 114th element, 1-based) = 11.4 ms
  //   max = 12.0 ms
  //   peak_hold retains earlier 50.0 ms peak!
  const auto& tot = s.metrics[size_t(CpuMetricId::kTotalFrame)];
  CHECK_NEAR(tot.last_ms, 12.0f, 1e-3);
  CHECK_NEAR(tot.avg_ms, 6.05f, 1e-3);
  CHECK_NEAR(tot.p95_ms, 11.4f, 1e-3);
  CHECK_NEAR(tot.max_ms, 12.0f, 1e-3);
  CHECK_NEAR(tot.peak_hold_ms, 50.0f, 1e-3);

  const auto& sim = s.metrics[size_t(CpuMetricId::kSimStep)];
  CHECK_NEAR(sim.avg_ms, 3.025f, 1e-3);
  CHECK_NEAR(sim.p95_ms, 5.70f, 1e-3);
  CHECK_NEAR(sim.max_ms, 6.0f, 1e-3);
  CHECK_NEAR(sim.peak_hold_ms, 22.0f, 1e-3);
  CHECK(std::strcmp(s.dominant_stage, "Guest Sim Step") == 0);

  // ResetPeaks clears peak_hold and spike list without wiping window history.
  core.ResetPeaks();
  const auto s2 = core.ComputeSummary(16.6, 151ll * 16'000'000ll);
  CHECK(s2.spike_count == 0u);
  CHECK(s2.worst_spike_count == 0u);
  CHECK_NEAR(s2.metrics[size_t(CpuMetricId::kTotalFrame)].peak_hold_ms, 0.0f, 1e-5);
  CHECK(s2.window_frames == 120u);
}

void TestSpikeDetectionWorldCorrelationAndReportWrite() {
  CpuProfilerCore core;
  core.SetEnabled(true);

  // Baseline smooth frames (8.0 ms) -> must not trigger spikes.
  for (uint64_t i = 1; i <= 10; ++i) {
    CpuProfileFrame f{};
    f.frame_seq = i;
    f.total_frame_ms = 8.0f;
    f.sim_step_ms = 2.0f;
    f.world_pos[0] = 100.0;
    f.world_pos[1] = 10.0;
    f.world_pos[2] = 200.0;
    f.has_world_pos = true;
    CHECK(!core.PushFrame(f, 16.6, int64_t(i) * 8'000'000ll));
  }
  CHECK(core.SpikeCount() == 0u);

  // Inject 40 spikes of varying severity; ensure the worst spike (38.5 ms at
  // exact coordinates (1234.50, 42.00, -987.25) with capture_guest_ms = 19.2 ms)
  // is ranked #1 and never evicted when 32+ milder spikes follow!
  CpuProfileFrame worst{};
  worst.frame_seq = 500u;
  worst.timestamp_us = 5000000;
  worst.native_active = true;
  worst.total_frame_ms = 38.5f;
  worst.present_ms = 1.2f;
  worst.sim_step_ms = 4.1f;
  worst.capture_guest_ms = 19.2f;
  worst.capture_sub.anim_ms = 11.4f;
  worst.capture_sub.oids_ms = 6.3f;
  worst.vk_record_ms = 5.0f;
  worst.total_native_cpu_ms = 8.5f;
  worst.world_pos[0] = 1234.5;
  worst.world_pos[1] = 42.0;
  worst.world_pos[2] = -987.25;
  worst.has_world_pos = true;
  worst.world_chunks = 64u;
  worst.loaded_cars = 12u;
  worst.prop_count = 480u;
  worst.draw_count = 1420u;
  worst.resident_draws = 3900u;
  worst.upload_queue = 5u;
  std::snprintf(worst.top_thread_name, sizeof(worst.top_thread_name), "RenderThread");
  worst.top_thread_ms = 22.4f;

  CHECK(core.PushFrame(worst, 16.6, 5'000'000'000ll));

  for (uint32_t k = 0; k < 40u; ++k) {
    CpuProfileFrame mild{};
    mild.frame_seq = 501u + k;
    mild.total_frame_ms = 17.0f + float(k) * 0.25f;  // 17.0 .. 26.75 ms
    mild.sql_query_ms = 11.0f;
    mild.sql_query_count = 3u;
    mild.world_pos[0] = double(k) * 10.0;
    mild.world_pos[1] = 5.0;
    mild.world_pos[2] = -double(k) * 5.0;
    mild.has_world_pos = true;
    CHECK(core.PushFrame(mild, 16.6, 5'000'000'000ll + int64_t(k + 1) * 20'000'000ll));
  }

  CHECK(core.SpikeCount() == 41u);
  CHECK(core.WorstSpikes().size() == CpuProfilerCore::kMaxWorstSpikes);
  const auto& top = core.WorstSpikes()[0];
  CHECK(top.frame.frame_seq == 500u);
  CHECK_NEAR(top.frame.total_frame_ms, 38.5f, 1e-3);
  CHECK(std::strcmp(top.dominant_stage, "capture_guest_ms") == 0);
  CHECK_NEAR(top.dominant_ms, 19.2f, 1e-3);
  CHECK_NEAR(top.frame.world_pos[0], 1234.5, 1e-3);
  CHECK_NEAR(top.frame.world_pos[2], -987.25, 1e-3);
  CHECK(top.frame.world_chunks == 64u);
  CHECK(top.frame.prop_count == 480u);

  // Verify report JSON & CSV write cleanly to disk with exact spike metadata.
  std::error_code ec;
  const auto test_logs = g_fake_state_root / "logs";
  std::filesystem::remove_all(g_fake_state_root, ec);

  std::string json_path;
  std::string csv_path;
  CHECK(core.WriteReportFiles(test_logs, 16.6, 6'000'000'000ll, "unit_test", &json_path,
                              &csv_path));
  CHECK(!json_path.empty() && std::filesystem::exists(json_path));
  CHECK(!csv_path.empty() && std::filesystem::exists(csv_path));

  std::ifstream jf(json_path, std::ios::binary);
  std::ostringstream jss;
  jss << jf.rdbuf();
  const std::string jtext = jss.str();
  CHECK(jtext.find("\"schema\": 1") != std::string::npos);
  CHECK(jtext.find("\"reason\": \"unit_test\"") != std::string::npos);
  CHECK(jtext.find("\"dominant_stage\": \"capture_guest_ms\"") != std::string::npos);
  CHECK(jtext.find("[1234.50, 42.00, -987.25]") != std::string::npos);
  CHECK(jtext.find("\"chunks\": 64") != std::string::npos);
  CHECK(jtext.find("\"props\": 480") != std::string::npos);
  CHECK(jtext.find("\"anim\": 11.400") != std::string::npos);
  CHECK(jtext.find("\"oids\": 6.300") != std::string::npos);

  std::ifstream cf(csv_path, std::ios::binary);
  std::ostringstream css;
  css << cf.rdbuf();
  const std::string ctext = css.str();
  CHECK(ctext.find("frame_seq,total_frame_ms,present_ms,dominant_stage,world_x") !=
        std::string::npos);
  CHECK(ctext.find("500,38.500,1.200,capture_guest_ms,1234.50,42.00,-987.25") !=
        std::string::npos);

  std::filesystem::remove_all(g_fake_state_root, ec);
}

void TestRuntimeAccumulatorsDrainWhenEnabled() {
  SetCpuProfilerEnabled(true);
  CHECK(IsCpuProfilerEnabled());
  AddCpuStageNs(CpuStage::kSimStep, 3'500'000);
  AddCpuStageNs(CpuStage::kUiUpdate, 1'250'000);
  AddCpuStageNs(CpuStage::kAudioUpdate, 500'000);
  AddCpuStageNs(CpuStage::kSceneCull, 2'000'000);
  AddCpuStageNs(CpuStage::kSqlQuery, 4'000'000);
  AddCpuStageNs(CpuStage::kUi4Record, 750'000);
  RecordCpuSqlQueryCall();
  RecordCpuSqlQueryCall();

  CpuProfileFrame f{};
  f.frame_seq = 77u;
  f.total_frame_ms = 21.0f;
  f.streaming_io_ms = 1.5f;
  RecordCpuProfilerFrame(f);

  CHECK_NEAR(f.sim_step_ms, 3.5f, 1e-3);
  CHECK_NEAR(f.ui_update_ms, 1.25f, 1e-3);
  CHECK_NEAR(f.audio_update_ms, 0.5f, 1e-3);
  CHECK_NEAR(f.scene_cull_ms, 2.0f, 1e-3);
  CHECK_NEAR(f.sql_query_ms, 4.0f, 1e-3);
  CHECK_NEAR(f.ui4_record_ms, 0.75f, 1e-3);
  CHECK(f.sql_query_count == 2u);

  // Accumulators must be drained to zero after RecordCpuProfilerFrame.
  for (size_t i = 0; i < size_t(CpuStage::kCount); ++i) {
    CHECK(detail::g_cpu_stage_ns[i].load(std::memory_order_relaxed) == 0);
  }
  CHECK(detail::g_cpu_sql_query_count.load(std::memory_order_relaxed) == 0u);

  // Clean up test state root if toggle-off writes a report.
  std::error_code ec;
  SetCpuProfilerEnabled(false);
  std::filesystem::remove_all(g_fake_state_root, ec);
}

void TestOffThreadAudioDoesNotMaskCriticalPathDominantStage() {
  CpuProfilerCore core;
  core.SetEnabled(true);
  // Push 40 frames where background CAudioThread reports 11.0 ms (10.67 ms FMOD
  // cadence) every 8th frame while critical-path vk_record_ms is 7.5 ms.
  for (uint64_t i = 1; i <= 40; ++i) {
    CpuProfileFrame f{};
    f.frame_seq = i;
    f.total_frame_ms = (i == 40) ? 20.0f : 8.5f;
    f.audio_update_ms = (i % 8 == 0) ? 11.2f : 0.0f;
    f.vk_record_ms = (i == 40) ? 12.0f : 7.5f;
    f.sim_step_ms = 3.5f;
    core.PushFrame(f, 16.6, int64_t(i) * 16'000'000ll, /*warmup_frames=*/0u);
  }
  const auto summary = core.ComputeSummary(16.6, 50 * 16'000'000ll);
  // audio_update_ms MUST still be recorded accurately in metrics...
  CHECK_NEAR(summary.metrics[size_t(CpuMetricId::kAudioUpdate)].p95_ms, 11.2f, 1e-3);
  // ...but MUST NOT mask critical-path Native VkRec as dominant_stage!
  CHECK(std::strcmp(summary.dominant_stage, "Native VkRec") == 0);
  CHECK_NEAR(summary.dominant_p95_ms, 7.5f, 1e-3);
  // And the spike on frame 40 must attribute to vk_record_ms, not audio_update_ms.
  CHECK(summary.worst_spike_count == 1u);
  CHECK(std::strcmp(summary.worst_spikes[0].dominant_stage, "vk_record_ms") == 0);
}

}  // namespace

int main() {
  TestZeroOverheadOffPath();
  TestRingAggregationP95MaxAndPeakHold();
  TestSpikeDetectionWorldCorrelationAndReportWrite();
  TestRuntimeAccumulatorsDrainWhenEnabled();
  TestOffThreadAudioDoesNotMaskCriticalPathDominantStage();
  if (g_failures != 0) {
    std::fprintf(stderr, "cpu_profiler_test: %d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("cpu_profiler_test: ALL PASSED\n");
  return 0;
}
