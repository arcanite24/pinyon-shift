#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "diagnostics/pcm_ring_buffer.h"
#include "diagnostics/session_recorder.h"
#include "guest_native/guest_native.h"
#include "native_audio/forzatech_audio_bridge.h"
#include "native_renderer/forzatech_bridge/forzatech_bridge.h"
#include "pinyon_shift_diagnostics.h"

namespace {

int g_failures = 0;

#define CHECK(cond)                                                                      \
  do {                                                                                   \
    if (!(cond)) {                                                                       \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);              \
      ++g_failures;                                                                      \
    }                                                                                    \
  } while (0)

std::filesystem::path g_fake_state_root =
    std::filesystem::temp_directory_path() / "pinyon_session_recorder_test_state";
std::string g_fake_session_id = "unit-test";
bool g_xenos_tap_flag = false;
bool g_render_rec_flag = false;
bool g_audio_rec_flag = false;
std::vector<pinyon_shift::diagnostics::SessionMissingEvent> g_mock_render_events;
std::vector<pinyon_shift::diagnostics::SessionMissingEvent> g_mock_audio_events;
std::vector<float> g_mock_native_pcm;
std::vector<float> g_mock_xenos_pcm;

uint32_t HostToBeBits(float v) {
  uint32_t bits = 0u;
  std::memcpy(&bits, &v, sizeof(bits));
#if defined(_MSC_VER)
  return _byteswap_ulong(bits);
#else
  return __builtin_bswap32(bits);
#endif
}

}  // namespace

// Minimal link stubs for unit testing SessionRecorder without Vulkan/DLLs.
namespace pinyon_shift::diagnostics {
const std::filesystem::path& StateRoot() { return g_fake_state_root; }
const std::string& SessionId() { return g_fake_session_id; }
void RecordEvent(std::string_view, std::initializer_list<Field>) {}
}  // namespace pinyon_shift::diagnostics

namespace pinyon_shift::guest_native {
void SetSessionXenosAudioTapEnabled(bool enabled) { g_xenos_tap_flag = enabled; }
uint32_t CopyRecentXenosPcm(float* out_lr, uint32_t max_frames, uint32_t* out_sr) {
  if (out_sr) *out_sr = 48000u;
  const uint32_t avail = static_cast<uint32_t>(g_mock_xenos_pcm.size() / 2u);
  const uint32_t n = avail < max_frames ? avail : max_frames;
  if (out_lr && n > 0u) std::memcpy(out_lr, g_mock_xenos_pcm.data(), size_t(n) * 2u * sizeof(float));
  return n;
}
}  // namespace pinyon_shift::guest_native

namespace pinyon_shift::native_renderer::forzatech_bridge {
uint32_t GetRenderAbiVersion() { return 28u; }
void SetSessionRecordingEnabled(bool enabled) { g_render_rec_flag = enabled; }
uint32_t DrainRenderMissingEvents(std::vector<diagnostics::SessionMissingEvent>& out, uint32_t) {
  const uint32_t n = static_cast<uint32_t>(g_mock_render_events.size());
  out.insert(out.end(), g_mock_render_events.begin(), g_mock_render_events.end());
  g_mock_render_events.clear();
  return n;
}
}  // namespace pinyon_shift::native_renderer::forzatech_bridge

namespace pinyon_shift::native_audio::forzatech_audio_bridge {
bool IsActive() { return true; }
uint32_t GetAudioAbiVersion() { return 10u; }
void SetAudioSessionRecordingEnabled(bool enabled) { g_audio_rec_flag = enabled; }
uint32_t CopyRecentNativePcm(float* out_lr, uint32_t max_frames, uint32_t* out_sr) {
  if (out_sr) *out_sr = 48000u;
  const uint32_t avail = static_cast<uint32_t>(g_mock_native_pcm.size() / 2u);
  const uint32_t n = avail < max_frames ? avail : max_frames;
  if (out_lr && n > 0u)
    std::memcpy(out_lr, g_mock_native_pcm.data(), size_t(n) * 2u * sizeof(float));
  return n;
}
uint32_t DrainAudioMissingEvents(std::vector<diagnostics::SessionMissingEvent>& out, uint32_t) {
  const uint32_t n = static_cast<uint32_t>(g_mock_audio_events.size());
  out.insert(out.end(), g_mock_audio_events.begin(), g_mock_audio_events.end());
  g_mock_audio_events.clear();
  return n;
}
}  // namespace pinyon_shift::native_audio::forzatech_audio_bridge

namespace {

void TestPcmRingWrapAndPlanarBe() {
  using pinyon_shift::diagnostics::LockFreePcmRing;
  LockFreePcmRing ring(8u, 48000u);
  float in[20]{};  // 10 frames (> capacity 8 -> wraps!)
  for (int i = 0; i < 10; ++i) {
    in[i * 2] = float(i) * 0.1f;
    in[i * 2 + 1] = -float(i) * 0.1f;
  }
  ring.PushInterleaved(in, 10u);
  CHECK(ring.total_frames_written() == 10u);
  float out[16]{};
  uint32_t sr = 0u;
  const uint32_t got = ring.CopyRecent(out, 8u, &sr);
  CHECK(got == 8u);
  CHECK(sr == 48000u);
  // Oldest retained frame must be frame #2 (0.2, -0.2) and newest frame #9 (0.9, -0.9).
  CHECK(std::fabs(out[0] - 0.2f) < 1e-5f);
  CHECK(std::fabs(out[1] + 0.2f) < 1e-5f);
  CHECK(std::fabs(out[14] - 0.9f) < 1e-5f);
  CHECK(std::fabs(out[15] + 0.9f) < 1e-5f);

  // Planar BE push (FMOD ring layout) + NaN clamping NC.
  ring.Reset();
  uint32_t left_be[2] = {HostToBeBits(0.5f), HostToBeBits(10.0f)};
  uint32_t right_be[2] = {HostToBeBits(-0.5f), HostToBeBits(-10.0f)};
  ring.PushPlanarBe(left_be, right_be, 2u);
  CHECK(ring.CopyRecent(out, 4u, &sr) == 2u);
  CHECK(std::fabs(out[0] - 0.5f) < 1e-5f);
  CHECK(std::fabs(out[1] + 0.5f) < 1e-5f);
  CHECK(std::fabs(out[2] - 1.0f) < 1e-5f);
  CHECK(std::fabs(out[3] + 1.0f) < 1e-5f);
}

void TestWavWriteAndNegativeControl() {
  const auto wav_path = g_fake_state_root / "test_stereo.wav";
  std::error_code ec;
  std::filesystem::remove_all(g_fake_state_root, ec);
  float pcm[8] = {0.0f, 0.0f, 0.5f, -0.5f, 1.0f, -1.0f, 0.25f, -0.25f};
  CHECK(!pinyon_shift::diagnostics::WriteWav16Stereo(wav_path, pcm, 0u, 48000u));  // NC
  CHECK(pinyon_shift::diagnostics::WriteWav16Stereo(wav_path, pcm, 4u, 48000u));
  CHECK(std::filesystem::file_size(wav_path) == 44u + 16u);
  std::ifstream f(wav_path, std::ios::binary);
  char hdr[12]{};
  f.read(hdr, 12);
  CHECK(std::memcmp(hdr, "RIFF", 4) == 0);
  CHECK(std::memcmp(hdr + 8, "WAVE", 4) == 0);
}

void TestSessionLifecycleSchemaAndAnomalyCooldown() {
  namespace d = pinyon_shift::diagnostics;
  std::error_code ec;
  std::filesystem::remove_all(g_fake_state_root, ec);
  const auto sess_dir = g_fake_state_root / "sessions" / "fh1_unit";

  // Anomaly cooldown NC: second call inside 15 s must be suppressed.
  int64_t last_ns = 0;
  CHECK(d::ShouldEmitSessionAnomaly(100'000'000'000ll, last_ns));
  CHECK(!d::ShouldEmitSessionAnomaly(105'000'000'000ll, last_ns));
  CHECK(d::ShouldEmitSessionAnomaly(116'000'000'000ll, last_ns));

  // Inject mock missing events + paired audio samples.
  d::SessionMissingEvent rev{};
  rev.category = 6u;
  rev.count = 4u;
  rev.first_frame = 100u;
  rev.last_frame = 120u;
  std::snprintf(rev.key, sizeof(rev.key), "ui4_tex_missing");
  std::snprintf(rev.detail, sizeof(rev.detail), "DigitalGauge");
  g_mock_render_events.push_back(rev);

  d::SessionMissingEvent aev{};
  aev.category = 1u;
  aev.count = 2u;
  aev.first_frame = 105u;
  aev.last_frame = 110u;
  std::snprintf(aev.key, sizeof(aev.key), "fev_missing_cue");
  g_mock_audio_events.push_back(aev);

  g_mock_native_pcm.assign(16u, 0.25f);
  g_mock_xenos_pcm.assign(16u, -0.25f);

  d::StartPlaytestSession(sess_dir);
  CHECK(d::IsPlaytestSessionActive());
  CHECK(g_xenos_tap_flag && g_render_rec_flag && g_audio_rec_flag);

  d::SessionTimelineSample ts{};
  ts.frame_seq = 120u;
  ts.world = "colorado";
  ts.car = "MAZ_MX5_94";
  ts.frame_ms = 62.5f;  // triggers hitch anomaly
  ts.fps = 16.0f;
  ts.renderer = "native";
  ts.gameplay_3d = true;
  d::TickPlaytestSession(ts);

  std::string bm_id;
  const auto bm_dir = d::AllocateBookmarkDir(bm_id, 120u);
  d::SessionBookmarkMeta bmeta{};
  bmeta.id = bm_id;
  bmeta.frame_seq = 120u;
  bmeta.world = "colorado";
  bmeta.car = "MAZ_MX5_94";
  bmeta.tags = {"visual_shader", "audio"};
  bmeta.note = "quoted \"test\" note";
  CHECK(d::WriteBookmarkMeta(bm_dir, bmeta));
  d::CapturePairedAudioClip(bm_dir, true, true, 8u);

  d::StopPlaytestSession();
  CHECK(!d::IsPlaytestSessionActive());
  CHECK(!g_xenos_tap_flag && !g_render_rec_flag && !g_audio_rec_flag);

  CHECK(std::filesystem::exists(sess_dir / "session_manifest.json"));
  CHECK(std::filesystem::exists(sess_dir / "timeline.jsonl"));
  CHECK(std::filesystem::exists(sess_dir / "missing_ledger.jsonl"));
  CHECK(std::filesystem::exists(bm_dir / "bookmark.json"));
  CHECK(std::filesystem::exists(bm_dir / "audio_last10s_native.wav"));
  CHECK(std::filesystem::exists(bm_dir / "audio_last10s_xenos.wav"));
  CHECK(std::filesystem::exists(bm_dir / "audio_state.json"));

  // Check JSON contains exact ABI versions and escaped note.
  std::ifstream mf(sess_dir / "session_manifest.json");
  const std::string mtxt((std::istreambuf_iterator<char>(mf)), {});
  CHECK(mtxt.find("\"renderer_abi\": 28") != std::string::npos);
  CHECK(mtxt.find("\"audio_abi\": 10") != std::string::npos);
  CHECK(mtxt.find("\"paired_audio\": true") != std::string::npos);

  std::ifstream bf(bm_dir / "bookmark.json");
  const std::string btxt((std::istreambuf_iterator<char>(bf)), {});
  CHECK(btxt.find("quoted \\\"test\\\" note") != std::string::npos);

  std::ifstream lf(sess_dir / "missing_ledger.jsonl");
  const std::string ltxt((std::istreambuf_iterator<char>(lf)), {});
  CHECK(ltxt.find("\"domain\":\"render\"") != std::string::npos);
  CHECK(ltxt.find("\"domain\":\"audio\"") != std::string::npos);
  CHECK(ltxt.find("ui4_tex_missing") != std::string::npos);
  CHECK(ltxt.find("fev_missing_cue") != std::string::npos);

  std::filesystem::remove_all(g_fake_state_root, ec);
}

}  // namespace

int main() {
  TestPcmRingWrapAndPlanarBe();
  TestWavWriteAndNegativeControl();
  TestSessionLifecycleSchemaAndAnomalyCooldown();
  if (g_failures > 0) {
    std::fprintf(stderr, "session_recorder_test: %d FAILURE(S)\n", g_failures);
    return 1;
  }
  std::puts("session_recorder_test: ALL PASS");
  return 0;
}
