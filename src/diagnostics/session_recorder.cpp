#include "diagnostics/session_recorder.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <fmt/chrono.h>
#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/logging.h>

#include "diagnostics/pcm_ring_buffer.h"
#include "guest_native/guest_native.h"
#include "native_audio/forzatech_audio_bridge.h"
#include "native_renderer/forzatech_bridge/forzatech_bridge.h"
#include "pinyon_shift_diagnostics.h"

REXCVAR_DEFINE_BOOL(pinyon_shift_session_record, false, "Diagnostics",
                    "Record a Desktop playtest triage session (timeline, missing asset/audio "
                    "ledger, paired 10 s WAV rings, anomalies, and F12/F11 bookmarks)")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_STRING(pinyon_shift_session_dir, "", "Diagnostics",
                      "Optional explicit directory for the playtest recording session")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(pinyon_shift_session_headless, false, "Diagnostics",
                    "Skip the ImGui Quick Tag Popup during scripted/automated session captures")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace pinyon_shift::diagnostics {
namespace {

constexpr uint32_t kTenSecondsFrames = 480000u;
constexpr int64_t kAnomalyCooldownNs = 15'000'000'000ll;
constexpr int64_t kSampleIntervalNs = 1'000'000'000ll;

int64_t SteadyNowNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

std::string UtcIsoNow() {
  const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
  return fmt::format("{:%Y-%m-%dT%H:%M:%SZ}", now);
}

std::string UtcCompactNow() {
  const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
  return fmt::format("{:%Y%m%dT%H%M%SZ}", now);
}

void AppendLine(const std::filesystem::path& p, const std::string& line) {
  std::ofstream f(p, std::ios::binary | std::ios::app);
  if (!f) return;
  f.write(line.data(), std::streamsize(line.size()));
  f.put('\n');
}

struct RecorderState {
  std::mutex mutex;
  std::atomic<bool> active{false};
  std::filesystem::path session_dir;
  int64_t started_ns = 0;
  int64_t last_tick_ns = 0;
  uint32_t bookmark_seq = 0u;
  uint32_t hitch_count = 0u;
  uint32_t anomaly_count = 0u;
  uint32_t last_car_fallbacks = 0u;
  std::string last_world;
  std::string last_renderer;
  std::set<std::pair<std::string, std::string>> unique_missing_keys;
  std::unordered_map<std::string, int64_t> anomaly_last_ns;
};

RecorderState& State() {
  static RecorderState s;
  return s;
}

}  // namespace

std::string SessionJsonEscape(std::string_view s) {
  std::string out;
  out.reserve(s.size() + 8u);
  for (unsigned char c : s) {
    if (c == '\\') out += "\\\\";
    else if (c == '"') out += "\\\"";
    else if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else if (c == '\t') out += "\\t";
    else if (c >= 0x20u) out.push_back(static_cast<char>(c));
  }
  return out;
}

std::string FormatSessionManifestJson(std::string_view game, std::string_view title,
                                      std::string_view started_utc, uint32_t renderer_abi,
                                      uint32_t audio_abi, bool paired_audio) {
  return fmt::format(
      "{{\n"
      "  \"schema\": \"shift.playtest_session.v1\",\n"
      "  \"game\": \"{}\",\n"
      "  \"title\": \"{}\",\n"
      "  \"started_utc\": \"{}\",\n"
      "  \"renderer_abi\": {},\n"
      "  \"audio_abi\": {},\n"
      "  \"paired_audio\": {}\n"
      "}}\n",
      SessionJsonEscape(game), SessionJsonEscape(title), SessionJsonEscape(started_utc),
      renderer_abi, audio_abi, paired_audio ? "true" : "false");
}

std::string FormatTimelineRowJson(const SessionTimelineSample& s) {
  return fmt::format(
      "{{\"frame_seq\":{},\"world\":\"{}\",\"car\":\"{}\",\"camera_mode\":{},\"game_mode\":{},"
      "\"tod_hours\":{:.3f},\"fps\":{:.2f},\"frame_ms\":{:.2f},\"gpu_ms\":{:.2f},"
      "\"vram_mb\":{:.1f},\"upload_queue\":{},\"renderer\":\"{}\",\"gameplay_3d\":{},"
      "\"unexpected_xenos_fallback\":{},\"fallback_reason\":\"{}\","
      "\"world_pos\":[{:.2f},{:.2f},{:.2f}]}}",
      s.frame_seq, SessionJsonEscape(s.world), SessionJsonEscape(s.car), s.camera_mode, s.game_mode,
      s.tod_hours, s.fps, s.frame_ms, s.gpu_ms, s.vram_mb, s.upload_queue,
      SessionJsonEscape(s.renderer), s.gameplay_3d ? "true" : "false",
      s.unexpected_xenos_fallback ? "true" : "false", SessionJsonEscape(s.fallback_reason),
      s.world_pos[0], s.world_pos[1], s.world_pos[2]);
}

std::string FormatMissingLedgerRowJson(std::string_view domain, const SessionMissingEvent& e) {
  return fmt::format(
      "{{\"domain\":\"{}\",\"category\":{},\"key\":\"{}\",\"detail\":\"{}\","
      "\"count\":{},\"first_frame\":{},\"last_frame\":{},\"car_id\":{},"
      "\"world_pos\":[{:.2f},{:.2f},{:.2f}],\"cumulative\":true}}",
      SessionJsonEscape(domain), e.category, SessionJsonEscape(e.key), SessionJsonEscape(e.detail),
      e.count, e.first_frame, e.last_frame, e.car_id, e.world_pos[0], e.world_pos[1],
      e.world_pos[2]);
}

std::string FormatBookmarkJson(const SessionBookmarkMeta& meta) {
  std::string tags_json = "[";
  for (size_t i = 0u; i < meta.tags.size(); ++i) {
    if (i > 0u) tags_json += ",";
    tags_json += "\"" + SessionJsonEscape(meta.tags[i]) + "\"";
  }
  tags_json += "]";
  return fmt::format(
      "{{\n"
      "  \"id\": \"{}\",\n"
      "  \"frame_seq\": {},\n"
      "  \"world\": \"{}\",\n"
      "  \"car\": \"{}\",\n"
      "  \"camera_mode\": {},\n"
      "  \"game_mode\": {},\n"
      "  \"tod_hours\": {:.3f},\n"
      "  \"world_pos\": [{:.2f}, {:.2f}, {:.2f}],\n"
      "  \"tags\": {},\n"
      "  \"note\": \"{}\",\n"
      "  \"deep\": {},\n"
      "  \"audio_only\": {}\n"
      "}}\n",
      SessionJsonEscape(meta.id), meta.frame_seq, SessionJsonEscape(meta.world),
      SessionJsonEscape(meta.car), meta.camera_mode, meta.game_mode, meta.tod_hours,
      meta.world_pos[0], meta.world_pos[1], meta.world_pos[2], tags_json,
      SessionJsonEscape(meta.note), meta.deep ? "true" : "false",
      meta.audio_only ? "true" : "false");
}

bool ShouldEmitSessionAnomaly(int64_t now_ns, int64_t& last_emit_ns, int64_t cooldown_ns) {
  if (last_emit_ns != 0 && now_ns >= last_emit_ns && (now_ns - last_emit_ns) < cooldown_ns) {
    return false;
  }
  last_emit_ns = now_ns;
  return true;
}

void StartPlaytestSession(const std::filesystem::path& explicit_dir) {
  auto& st = State();
  std::filesystem::path dir = explicit_dir;
  if (dir.empty()) {
    const std::string cvar_dir = REXCVAR_GET(pinyon_shift_session_dir);
    if (!cvar_dir.empty()) {
      dir = std::filesystem::path(cvar_dir);
    } else {
      dir = diagnostics::StateRoot() / "sessions" / ("fh1_" + UtcCompactNow());
    }
  }
  std::error_code ec;
  std::filesystem::create_directories(dir / "bookmarks", ec);
  std::filesystem::create_directories(dir / "anomalies", ec);

  const uint32_t render_abi = native_renderer::forzatech_bridge::GetRenderAbiVersion();
  const uint32_t audio_abi = native_audio::forzatech_audio_bridge::GetAudioAbiVersion();
  const std::string manifest =
      FormatSessionManifestJson("fh1", "Forza Horizon 1", UtcIsoNow(), render_abi, audio_abi, true);
  {
    std::ofstream mf(dir / "session_manifest.json", std::ios::binary);
    mf.write(manifest.data(), std::streamsize(manifest.size()));
  }

  {
    std::lock_guard<std::mutex> lk(st.mutex);
    st.session_dir = dir;
    st.started_ns = SteadyNowNs();
    st.last_tick_ns = 0;
    st.bookmark_seq = 0u;
    st.hitch_count = 0u;
    st.anomaly_count = 0u;
    st.last_car_fallbacks = 0u;
    st.last_world.clear();
    st.last_renderer.clear();
    st.unique_missing_keys.clear();
    st.anomaly_last_ns.clear();
    st.active.store(true, std::memory_order_release);
  }

  guest_native::SetSessionXenosAudioTapEnabled(true);
  native_renderer::forzatech_bridge::SetSessionRecordingEnabled(true);
  native_audio::forzatech_audio_bridge::SetAudioSessionRecordingEnabled(true);
  REXLOG_INFO("Playtest session recording started: {}", rex::path_to_utf8(dir));
}

void StopPlaytestSession() {
  auto& st = State();
  if (!st.active.load(std::memory_order_acquire)) return;
  FlushSessionMissingLedgers();
  native_renderer::forzatech_bridge::SetSessionRecordingEnabled(false);
  native_audio::forzatech_audio_bridge::SetAudioSessionRecordingEnabled(false);
  guest_native::SetSessionXenosAudioTapEnabled(false);
  std::string dir_utf8;
  {
    std::lock_guard<std::mutex> lk(st.mutex);
    st.active.store(false, std::memory_order_release);
    dir_utf8 = rex::path_to_utf8(st.session_dir);
  }
  REXLOG_INFO("Playtest session recording stopped: {}", dir_utf8);
}

bool IsPlaytestSessionActive() { return State().active.load(std::memory_order_acquire); }

bool IsPlaytestSessionHeadless() { return REXCVAR_GET(pinyon_shift_session_headless); }

std::filesystem::path GetPlaytestSessionDir() {
  auto& st = State();
  std::lock_guard<std::mutex> lk(st.mutex);
  return st.session_dir;
}

SessionStatusSnapshot GetPlaytestSessionStatus() {
  auto& st = State();
  SessionStatusSnapshot snap{};
  std::lock_guard<std::mutex> lk(st.mutex);
  snap.active = st.active.load(std::memory_order_relaxed);
  snap.headless = REXCVAR_GET(pinyon_shift_session_headless);
  if (snap.active && st.started_ns > 0) {
    snap.elapsed_s = double(std::max<int64_t>(0, SteadyNowNs() - st.started_ns)) / 1e9;
  }
  snap.bookmark_count = st.bookmark_seq;
  snap.missing_unique = static_cast<uint32_t>(st.unique_missing_keys.size());
  snap.hitch_count = st.hitch_count;
  snap.anomaly_count = st.anomaly_count;
  snap.session_dir = rex::path_to_utf8(st.session_dir);
  return snap;
}

void FlushSessionMissingLedgers() {
  auto& st = State();
  if (!st.active.load(std::memory_order_acquire)) return;
  std::vector<SessionMissingEvent> r_ev, a_ev;
  native_renderer::forzatech_bridge::DrainRenderMissingEvents(r_ev, 512u);
  native_audio::forzatech_audio_bridge::DrainAudioMissingEvents(a_ev, 512u);
  if (r_ev.empty() && a_ev.empty()) return;

  std::lock_guard<std::mutex> lk(st.mutex);
  if (st.session_dir.empty()) return;
  const auto ledger_path = st.session_dir / "missing_ledger.jsonl";
  for (const auto& e : r_ev) {
    st.unique_missing_keys.emplace("render:" + std::to_string(e.category), e.key);
    AppendLine(ledger_path, FormatMissingLedgerRowJson("render", e));
  }
  for (const auto& e : a_ev) {
    st.unique_missing_keys.emplace("audio:" + std::to_string(e.category), e.key);
    AppendLine(ledger_path, FormatMissingLedgerRowJson("audio", e));
  }
}

void TickPlaytestSession(const SessionTimelineSample& sample) {
  auto& st = State();
  if (!st.active.load(std::memory_order_acquire)) return;
  const int64_t now = SteadyNowNs();

  bool should_write = false;
  bool emit_hitch = false;
  bool emit_xenos = false;
  bool emit_fallback = false;
  std::filesystem::path dir;
  {
    std::lock_guard<std::mutex> lk(st.mutex);
    const bool transition =
        (sample.world != st.last_world) || (sample.renderer != st.last_renderer);
    if (transition || st.last_tick_ns == 0 || (now - st.last_tick_ns) >= kSampleIntervalNs) {
      should_write = true;
      st.last_tick_ns = now;
      st.last_world = sample.world;
      st.last_renderer = sample.renderer;
      dir = st.session_dir;
    }
    if (sample.frame_ms >= 50.0f) {
      ++st.hitch_count;
      emit_hitch = ShouldEmitSessionAnomaly(now, st.anomaly_last_ns["frame_hitch"], kAnomalyCooldownNs);
    }
    if (sample.unexpected_xenos_fallback) {
      emit_xenos =
          ShouldEmitSessionAnomaly(now, st.anomaly_last_ns["unexpected_xenos"], kAnomalyCooldownNs);
    }
    if (sample.car_procedural_fallbacks > st.last_car_fallbacks) {
      st.last_car_fallbacks = sample.car_procedural_fallbacks;
      emit_fallback =
          ShouldEmitSessionAnomaly(now, st.anomaly_last_ns["car_fallback"], kAnomalyCooldownNs);
    }
  }
  if (should_write && !dir.empty()) {
    AppendLine(dir / "timeline.jsonl", FormatTimelineRowJson(sample));
    FlushSessionMissingLedgers();
  }
  if (emit_hitch) {
    RecordSessionAnomaly("frame_hitch", sample.frame_seq, sample.world, "frame_ms>=50",
                         sample.frame_ms, false);
  }
  if (emit_xenos) {
    RecordSessionAnomaly("unexpected_xenos_fallback", sample.frame_seq, sample.world,
                         sample.fallback_reason, sample.frame_ms, false);
  }
  if (emit_fallback) {
    RecordSessionAnomaly("car_procedural_fallback", sample.frame_seq, sample.world,
                         "car_procedural_fallbacks_increased", sample.frame_ms, false);
  }
}

std::filesystem::path AllocateBookmarkDir(std::string& out_id, uint64_t /*frame_seq*/) {
  auto& st = State();
  std::lock_guard<std::mutex> lk(st.mutex);
  const uint32_t seq = ++st.bookmark_seq;
  out_id = fmt::format("BM_{:03d}_{}", seq, UtcCompactNow());
  const auto dir = st.session_dir / "bookmarks" / out_id;
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  return dir;
}

bool WriteBookmarkMeta(const std::filesystem::path& bm_dir, const SessionBookmarkMeta& meta) {
  const std::string json = FormatBookmarkJson(meta);
  std::ofstream f(bm_dir / "bookmark.json", std::ios::binary);
  if (!f) return false;
  f.write(json.data(), std::streamsize(json.size()));
  return bool(f);
}

void CapturePairedAudioClip(const std::filesystem::path& target_dir, bool native_active,
                            bool xenos_tap_active, uint32_t frames_target) {
  std::error_code ec;
  std::filesystem::create_directories(target_dir, ec);
  const uint32_t max_frames = frames_target > 0u ? frames_target : kTenSecondsFrames;
  std::vector<float> buf(size_t(max_frames) * 2u, 0.0f);

  uint32_t native_sr = 48000u;
  const uint32_t native_frames =
      native_audio::forzatech_audio_bridge::CopyRecentNativePcm(buf.data(), max_frames, &native_sr);
  bool wrote_native = false;
  if (native_frames > 0u) {
    wrote_native = WriteWav16Stereo(target_dir / "audio_last10s_native.wav", buf.data(),
                                    native_frames, native_sr);
  }

  uint32_t xenos_sr = 48000u;
  const uint32_t xenos_frames =
      guest_native::CopyRecentXenosPcm(buf.data(), max_frames, &xenos_sr);
  bool wrote_xenos = false;
  if (xenos_frames > 0u) {
    wrote_xenos = WriteWav16Stereo(target_dir / "audio_last10s_xenos.wav", buf.data(),
                                   xenos_frames, xenos_sr);
  }

  const std::string state_json = fmt::format(
      "{{\n"
      "  \"native_active\": {},\n"
      "  \"xenos_tap_active\": {},\n"
      "  \"native_frames\": {},\n"
      "  \"native_sample_rate\": {},\n"
      "  \"native_wav_written\": {},\n"
      "  \"xenos_frames\": {},\n"
      "  \"xenos_sample_rate\": {},\n"
      "  \"xenos_wav_written\": {}\n"
      "}}\n",
      native_active ? "true" : "false", xenos_tap_active ? "true" : "false", native_frames,
      native_sr, wrote_native ? "true" : "false", xenos_frames, xenos_sr,
      wrote_xenos ? "true" : "false");
  std::ofstream sf(target_dir / "audio_state.json", std::ios::binary);
  sf.write(state_json.data(), std::streamsize(state_json.size()));
}

void RecordSessionAnomaly(std::string_view kind, uint64_t frame_seq, std::string_view world,
                          std::string_view reason, float frame_ms, bool include_audio_clip) {
  auto& st = State();
  if (!st.active.load(std::memory_order_acquire)) return;
  std::filesystem::path dir;
  uint32_t idx = 0u;
  {
    std::lock_guard<std::mutex> lk(st.mutex);
    if (st.session_dir.empty()) return;
    idx = ++st.anomaly_count;
    dir = st.session_dir / "anomalies";
  }
  const std::string name = fmt::format("{:03d}_{}_{}", idx, kind, frame_seq);
  const std::string json = fmt::format(
      "{{\n"
      "  \"kind\": \"{}\",\n"
      "  \"frame_seq\": {},\n"
      "  \"world\": \"{}\",\n"
      "  \"frame_ms\": {:.2f},\n"
      "  \"reason\": \"{}\"\n"
      "}}\n",
      SessionJsonEscape(kind), frame_seq, SessionJsonEscape(world), frame_ms,
      SessionJsonEscape(reason));
  if (include_audio_clip) {
    const auto sub = dir / name;
    std::error_code ec;
    std::filesystem::create_directories(sub, ec);
    std::ofstream af(sub / "anomaly.json", std::ios::binary);
    af.write(json.data(), std::streamsize(json.size()));
    CapturePairedAudioClip(sub, native_audio::forzatech_audio_bridge::IsActive(), true);
  } else {
    std::ofstream af(dir / (name + ".json"), std::ios::binary);
    af.write(json.data(), std::streamsize(json.size()));
  }
}

}  // namespace pinyon_shift::diagnostics
