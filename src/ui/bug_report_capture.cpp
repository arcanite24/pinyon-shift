#include "ui/bug_report_capture.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

#include <fmt/chrono.h>
#include <fmt/format.h>

#include <rex/filesystem.h>
#include <rex/logging.h>
#include <rex/ui/presenter.h>

#include "diagnostics/session_recorder.h"
#include "guest_native/guest_native.h"
#include "native_audio/forzatech_audio_bridge.h"
#include "native_renderer/forzatech_bridge/forzatech_bridge.h"
#include "pinyon_shift_diagnostics.h"
#include "ui/png_writer.h"

namespace pinyon_shift::ui {
namespace {

std::atomic<bool> g_capturing{false};

struct QuickTagState {
  std::mutex mutex;
  bool open = false;
  std::string bookmark_id;
  std::filesystem::path bookmark_dir;
  diagnostics::SessionBookmarkMeta meta;
};

QuickTagState& TagState() {
  static QuickTagState s;
  return s;
}

bool WriteFileBytes(const std::filesystem::path& p, const std::vector<uint8_t>& bytes) {
  std::ofstream f(p, std::ios::binary);
  f.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
  return bool(f);
}

void WriteTextFile(const std::filesystem::path& p, const std::string& text) {
  std::ofstream f(p, std::ios::binary);
  f.write(text.data(), std::streamsize(text.size()));
}

void SliceHalfRgba(const rex::ui::RawImage& src, uint32_t x_off, uint32_t w,
                   std::vector<uint8_t>& out) {
  out.resize(size_t(w) * size_t(src.height) * 4u);
  for (uint32_t y = 0u; y < src.height; ++y) {
    const uint8_t* row_src = src.data.data() + size_t(y) * src.stride + size_t(x_off) * 4u;
    uint8_t* row_dst = out.data() + size_t(y) * size_t(w) * 4u;
    std::memcpy(row_dst, row_src, size_t(w) * 4u);
  }
}

void QueueQuickTagIfInteractive(const std::filesystem::path& bm_dir,
                                const diagnostics::SessionBookmarkMeta& meta) {
  if (diagnostics::IsPlaytestSessionHeadless()) return;
  auto& ts = TagState();
  std::lock_guard<std::mutex> lk(ts.mutex);
  ts.open = true;
  ts.bookmark_id = meta.id;
  ts.bookmark_dir = bm_dir;
  ts.meta = meta;
}

std::string FormatBugReportMetaJson(
    const pinyon_shift::native_renderer::forzatech_bridge::DualCaptureMeta& meta,
    uint32_t single_w, uint32_t h) {
  auto esc = diagnostics::SessionJsonEscape;
  return fmt::format(
      "{{\n"
      "  \"schema\": 1,\n"
      "  \"frame_sequence\": {},\n"
      "  \"prior_renderer\": \"{}\",\n"
      "  \"single_resolution\": [{}, {}],\n"
      "  \"world\": {{\"track_id\": {}, \"name\": \"{}\", \"game_mode\": {}, \"is_paused\": {}, "
      "\"is_showroom\": {}, \"time_of_day_sec\": {:.2f}}},\n"
      "  \"camera\": {{\"mode\": {}, \"eye_world\": [{:.3f}, {:.3f}, {:.3f}]}},\n"
      "  \"player_car\": {{\"car_id\": {}, \"media_name\": \"{}\", \"world_pos\": [{:.3f}, {:.3f}, {:.3f}]}},\n"
      "  \"native_stats\": {{\"device\": \"{}\", \"msaa\": {}, \"gpu_frame_ms\": {:.2f}, "
      "\"resident_draws\": {}, \"draws_drawn\": {}, \"draws_culled\": {}, \"hiz_culled\": {}, "
      "\"shadow_draws\": {}, \"world_chunks\": {}, \"world_tex_count\": {}, \"upload_queue\": {}, "
      "\"loaded_cars\": {}, \"car_procedural_fallbacks\": {}, \"vram_used_mb\": {:.1f}, \"vram_budget_mb\": {:.1f}, "
      "\"adapted_luminance\": {:.4f}}}\n"
      "}}\n",
      meta.frame_seq, esc(meta.prior_renderer), single_w, h, meta.track_id, esc(meta.world_name),
      meta.game_mode, meta.is_paused ? "true" : "false", meta.is_showroom ? "true" : "false",
      meta.time_of_day_sec, meta.camera_mode, meta.eye_world[0], meta.eye_world[1],
      meta.eye_world[2], meta.car_id, esc(meta.car_media_name), meta.car_world[0],
      meta.car_world[1], meta.car_world[2], esc(meta.device_name), meta.msaa, meta.gpu_frame_ms,
      meta.resident_draws, meta.draws_drawn, meta.draws_culled, meta.hiz_culled, meta.shadow_draws,
      meta.world_chunks, meta.world_tex_count, meta.upload_queue, meta.loaded_cars,
      meta.car_procedural_fallbacks, double(meta.vram_used_bytes) / (1024.0 * 1024.0),
      double(meta.vram_budget_bytes) / (1024.0 * 1024.0), meta.adapted_luminance);
}

void WriteSidecarSnapshots(const std::filesystem::path& bm_dir,
                           const pinyon_shift::native_renderer::forzatech_bridge::DualCaptureMeta& meta,
                           bool deep) {
  namespace fb = pinyon_shift::native_renderer::forzatech_bridge;
  fb::DumpNativeFrameManifest(bm_dir, deep);
  WriteTextFile(
      bm_dir / "ui4_snapshot.json",
      fmt::format("{{\"frame_seq\":{},\"game_mode\":{},\"is_paused\":{},\"is_showroom\":{}}}\n",
                  meta.frame_seq, meta.game_mode, meta.is_paused ? "true" : "false",
                  meta.is_showroom ? "true" : "false"));
  WriteTextFile(
      bm_dir / "replay_breadcrumb.json",
      fmt::format("{{\"frame_seq\":{},\"world\":\"{}\",\"car\":\"{}\","
                  "\"world_pos\":[{:.3f},{:.3f},{:.3f}],\"eye_world\":[{:.3f},{:.3f},{:.3f}],"
                  "\"tod_sec\":{:.2f},\"camera_mode\":{}}}\n",
                  meta.frame_seq, diagnostics::SessionJsonEscape(meta.world_name),
                  diagnostics::SessionJsonEscape(meta.car_media_name), meta.car_world[0],
                  meta.car_world[1], meta.car_world[2], meta.eye_world[0], meta.eye_world[1],
                  meta.eye_world[2], meta.time_of_day_sec, meta.camera_mode));
  diagnostics::CapturePairedAudioClip(bm_dir, native_audio::forzatech_audio_bridge::IsActive(),
                                      diagnostics::IsPlaytestSessionActive());
}

void RunCaptureWorker(rex::ui::Presenter* presenter, bool session_mode, bool deep, bool audio_only,
                      BugReportToastFn post_toast) {
  namespace fb = pinyon_shift::native_renderer::forzatech_bridge;

  if (session_mode && audio_only) {
    fb::NativeRenderUiSnapshot nr{};
    fb::GetNativeRenderUiSnapshot(nr);
    std::string bm_id;
    const auto bm_dir = diagnostics::AllocateBookmarkDir(bm_id, 0u);
    diagnostics::SessionBookmarkMeta bmeta{};
    bmeta.id = bm_id;
    bmeta.world = "colorado";
    bmeta.tod_hours = nr.tod_hours;
    bmeta.world_pos[0] = nr.world_pos[0];
    bmeta.world_pos[1] = nr.world_pos[1];
    bmeta.world_pos[2] = nr.world_pos[2];
    bmeta.tags = {"audio"};
    bmeta.audio_only = true;
    diagnostics::CapturePairedAudioClip(bm_dir, native_audio::forzatech_audio_bridge::IsActive(),
                                        true);
    diagnostics::WriteBookmarkMeta(bm_dir, bmeta);
    diagnostics::FlushSessionMissingLedgers();
    QueueQuickTagIfInteractive(bm_dir, bmeta);
    if (post_toast) post_toast("AUDIO CLIP SAVED", "10 s paired WAV captured", bm_id);
    g_capturing = false;
    return;
  }

  std::string reason;
  if (!fb::BeginDualCapture(&reason)) {
    if (post_toast) {
      post_toast("BOOKMARK", "Capture unavailable", reason.empty() ? "No active 3D scene" : reason);
    }
    g_capturing = false;
    return;
  }

  fb::DualCaptureMeta meta{};
  const bool ready = fb::WaitForDualCaptureReady(meta, 5000u);
  rex::ui::RawImage sbs;
  bool got_sbs = false;
  if (ready && presenter) {
    for (int attempt = 0; attempt < 25; ++attempt) {
      rex::ui::RawImage probe;
      if (presenter->CaptureGuestOutput(probe) && probe.width >= 64u && probe.height >= 64u &&
          (probe.width % 2u) == 0u &&
          (meta.width == 0u || probe.width >= meta.width * 2u - 4u)) {
        sbs = std::move(probe);
        got_sbs = true;
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
  }
  fb::EndDualCapture();

  if (!ready || !got_sbs) {
    REXLOG_WARN("BugReportCapture: lockstep capture timed out (ready={}, got_sbs={})", ready,
                got_sbs);
    if (post_toast) {
      post_toast("BOOKMARK", "Capture failed",
                 ready ? "Could not read lockstep frame" : "Timed out waiting for 3D scene");
    }
    g_capturing = false;
    return;
  }

  const uint32_t single_w = sbs.width / 2u;
  const uint32_t h = sbs.height;
  std::vector<uint8_t> xenos_rgba, native_rgba;
  SliceHalfRgba(sbs, 0u, single_w, xenos_rgba);
  SliceHalfRgba(sbs, single_w, single_w, native_rgba);
  for (uint32_t y = 0u; y < h; ++y) {
    for (uint32_t dx = 0u; dx < 2u; ++dx) {
      const uint32_t cx = (single_w > 0u ? single_w - 1u : 0u) + dx;
      if (cx < sbs.width) {
        uint8_t* px = sbs.data.data() + size_t(y) * sbs.stride + size_t(cx) * 4u;
        px[0] = 242u;
        px[1] = 242u;
        px[2] = 242u;
        px[3] = 255u;
      }
    }
  }

  const auto xenos_png = EncodePng(xenos_rgba.data(), single_w, h, single_w * 4u, 4u);
  const auto native_png = EncodePng(native_rgba.data(), single_w, h, single_w * 4u, 4u);
  const auto sbs_png = EncodePng(sbs.data.data(), sbs.width, h, sbs.stride, 4u);

  std::filesystem::path out_dir;
  std::string label;
  diagnostics::SessionBookmarkMeta bmeta{};
  if (session_mode) {
    out_dir = diagnostics::AllocateBookmarkDir(label, meta.frame_seq);
  } else {
    const auto now = std::chrono::system_clock::now();
    label = fmt::format("{:%Y%m%dT%H%M%S}Z_f{}", std::chrono::floor<std::chrono::seconds>(now),
                        meta.frame_seq);
    out_dir = diagnostics::StateRoot() / "bug_reports" / label;
    std::error_code ec;
    std::filesystem::create_directories(out_dir, ec);
  }

  const bool ok_x = WriteFileBytes(out_dir / "xenos.png", xenos_png);
  const bool ok_n = WriteFileBytes(out_dir / "native.png", native_png);
  const bool ok_s = WriteFileBytes(out_dir / "side_by_side.png", sbs_png);
  WriteTextFile(out_dir / "metadata.json", FormatBugReportMetaJson(meta, single_w, h));

  if (session_mode) {
    bmeta.id = label;
    bmeta.frame_seq = meta.frame_seq;
    bmeta.world = meta.world_name;
    bmeta.car = meta.car_media_name;
    bmeta.camera_mode = meta.camera_mode;
    bmeta.game_mode = meta.game_mode;
    bmeta.tod_hours = meta.time_of_day_sec / 3600.0f;
    bmeta.world_pos[0] = meta.car_world[0];
    bmeta.world_pos[1] = meta.car_world[1];
    bmeta.world_pos[2] = meta.car_world[2];
    bmeta.tags = {"general"};
    bmeta.deep = deep;
    bmeta.audio_only = false;
    diagnostics::WriteBookmarkMeta(out_dir, bmeta);
    WriteSidecarSnapshots(out_dir, meta, deep);
    diagnostics::FlushSessionMissingLedgers();
    // Popup opens strictly AFTER screenshots & audio have been written.
    QueueQuickTagIfInteractive(out_dir, bmeta);
  }

  if (ok_x && ok_n && ok_s) {
    REXLOG_INFO("Bug report / bookmark saved: {} ({}x{} per renderer)", rex::path_to_utf8(out_dir),
                single_w, h);
    diagnostics::RecordEvent("bug_report.pair_saved",
                             {{"dir", rex::path_to_utf8(out_dir)},
                              {"width", std::to_string(single_w)},
                              {"height", std::to_string(h)},
                              {"frame_seq", std::to_string(meta.frame_seq)}});
    if (post_toast) {
      post_toast(session_mode ? (deep ? "DEEP BOOKMARK" : "BOOKMARK SAVED") : "BUG REPORT SAVED",
                 "Xenos + Native pair captured", label);
    }
  } else {
    REXLOG_ERROR("BugReportCapture: failed writing PNGs under {}", rex::path_to_utf8(out_dir));
    if (post_toast) post_toast("BOOKMARK", "Write failed", label);
  }
  g_capturing = false;
}

}  // namespace

void SaveBugReportPair(rex::ui::Presenter* presenter, BugReportToastFn post_toast) {
  SaveSessionBookmark(presenter, false, false, std::move(post_toast));
}

void SaveSessionBookmark(rex::ui::Presenter* presenter, bool deep, bool audio_only,
                         BugReportToastFn post_toast) {
  const bool session_mode = diagnostics::IsPlaytestSessionActive();
  if (!audio_only && !presenter) {
    if (post_toast) post_toast("BOOKMARK", "Capture unavailable", "Presenter not ready");
    return;
  }
  if (audio_only && !session_mode) {
    if (post_toast) post_toast("AUDIO CLIP", "Session recording is off", "Pass -RecordSession");
    return;
  }
  if (g_capturing.exchange(true)) {
    if (post_toast) post_toast("BOOKMARK", "Capture already in progress", "");
    return;
  }
  std::thread([presenter, session_mode, deep, audio_only, post_toast = std::move(post_toast)] {
    RunCaptureWorker(presenter, session_mode, deep, audio_only, post_toast);
  }).detach();
}

void WaitForBugReportCapture() {
  const auto give_up = std::chrono::steady_clock::now() + std::chrono::seconds(6);
  while (g_capturing && std::chrono::steady_clock::now() < give_up) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
}

PendingQuickTagInfo GetPendingQuickTagInfo() {
  auto& ts = TagState();
  std::lock_guard<std::mutex> lk(ts.mutex);
  PendingQuickTagInfo info{};
  info.open = ts.open;
  info.bookmark_id = ts.bookmark_id;
  info.bookmark_dir = rex::path_to_utf8(ts.bookmark_dir);
  info.deep = ts.meta.deep;
  info.audio_only = ts.meta.audio_only;
  return info;
}

void CommitPendingQuickTag(const std::vector<std::string>& tags, const std::string& note) {
  std::filesystem::path dir;
  diagnostics::SessionBookmarkMeta meta;
  {
    auto& ts = TagState();
    std::lock_guard<std::mutex> lk(ts.mutex);
    if (!ts.open) return;
    dir = ts.bookmark_dir;
    meta = ts.meta;
    meta.tags = tags.empty() ? std::vector<std::string>{"general"} : tags;
    meta.note = note;
    ts.open = false;
  }
  diagnostics::WriteBookmarkMeta(dir, meta);
  REXLOG_INFO("Session bookmark {} tagged ({} tag(s))", meta.id, meta.tags.size());
}

void DismissPendingQuickTag() {
  auto& ts = TagState();
  std::lock_guard<std::mutex> lk(ts.mutex);
  ts.open = false;
}

}  // namespace pinyon_shift::ui
