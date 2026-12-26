#include "ui/bug_report_capture.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>

#include <fmt/chrono.h>
#include <fmt/format.h>

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/logging.h>
#include <rex/ui/presenter.h>

#include "native_renderer/forzatech_bridge/forzatech_bridge.h"
#include "pinyon_shift_diagnostics.h"
#include "ui/png_writer.h"

namespace pinyon_shift::ui {
namespace {

std::atomic<bool> g_capturing{false};

std::string JsonEscape(std::string_view s) {
  std::string out;
  out.reserve(s.size() + 8u);
  for (char c : s) {
    if (c == '\\') out += "\\\\";
    else if (c == '"') out += "\\\"";
    else if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else if (static_cast<unsigned char>(c) >= 0x20u) out.push_back(c);
  }
  return out;
}

bool WriteFileBytes(const std::filesystem::path& p, const std::vector<uint8_t>& bytes) {
  std::ofstream f(p, std::ios::binary);
  f.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
  return bool(f);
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

}  // namespace

void SaveBugReportPair(rex::ui::Presenter* presenter, BugReportToastFn post_toast) {
  if (!presenter) {
    if (post_toast) post_toast("BUG REPORT", "Capture unavailable", "Presenter not ready");
    return;
  }
  if (g_capturing.exchange(true)) {
    if (post_toast) post_toast("BUG REPORT", "Capture already in progress", "");
    return;
  }
  std::thread([presenter, post_toast = std::move(post_toast)] {
    namespace fb = pinyon_shift::native_renderer::forzatech_bridge;
    std::string reason;
    if (!fb::BeginDualCapture(&reason)) {
      if (post_toast) {
        post_toast("BUG REPORT", "Capture unavailable", reason.empty() ? "No active 3D scene" : reason);
      }
      g_capturing = false;
      return;
    }

    fb::DualCaptureMeta meta{};
    const bool ready = fb::WaitForDualCaptureReady(meta, 5000u);
    rex::ui::RawImage sbs;
    bool got_sbs = false;
    if (ready) {
      // Poll briefly for the presenter mailbox to publish the 2W x H lockstep frame.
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
      REXLOG_WARN("BugReportCapture: lockstep capture timed out (ready={}, got_sbs={})", ready, got_sbs);
      if (post_toast) {
        post_toast("BUG REPORT", "Capture failed",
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
    // Draw a crisp 2-px vertical center divider on the combined side_by_side.png.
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

    const auto now = std::chrono::system_clock::now();
    const std::string dir_name = fmt::format(
        "{:%Y%m%dT%H%M%S}Z_f{}", std::chrono::floor<std::chrono::seconds>(now), meta.frame_seq);
    const auto out_dir = diagnostics::StateRoot() / "bug_reports" / dir_name;
    std::error_code ec;
    std::filesystem::create_directories(out_dir, ec);

    const bool ok_x = WriteFileBytes(out_dir / "xenos.png", xenos_png);
    const bool ok_n = WriteFileBytes(out_dir / "native.png", native_png);
    const bool ok_s = WriteFileBytes(out_dir / "side_by_side.png", sbs_png);

    const std::string meta_json = fmt::format(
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
        meta.frame_seq, JsonEscape(meta.prior_renderer), single_w, h, meta.track_id,
        JsonEscape(meta.world_name), meta.game_mode, meta.is_paused ? "true" : "false",
        meta.is_showroom ? "true" : "false", meta.time_of_day_sec, meta.camera_mode,
        meta.eye_world[0], meta.eye_world[1], meta.eye_world[2], meta.car_id,
        JsonEscape(meta.car_media_name), meta.car_world[0], meta.car_world[1], meta.car_world[2],
        JsonEscape(meta.device_name), meta.msaa, meta.gpu_frame_ms, meta.resident_draws,
        meta.draws_drawn, meta.draws_culled, meta.hiz_culled, meta.shadow_draws, meta.world_chunks,
        meta.world_tex_count, meta.upload_queue, meta.loaded_cars, meta.car_procedural_fallbacks,
        double(meta.vram_used_bytes) / (1024.0 * 1024.0),
        double(meta.vram_budget_bytes) / (1024.0 * 1024.0), meta.adapted_luminance);
    {
      std::ofstream mf(out_dir / "metadata.json", std::ios::binary);
      mf.write(meta_json.data(), std::streamsize(meta_json.size()));
    }

    if (ok_x && ok_n && ok_s) {
      REXLOG_INFO("Bug report pair saved: {} ({}x{} per renderer)", rex::path_to_utf8(out_dir),
                  single_w, h);
      diagnostics::RecordEvent("bug_report.pair_saved",
                               {{"dir", rex::path_to_utf8(out_dir)},
                                {"width", std::to_string(single_w)},
                                {"height", std::to_string(h)},
                                {"frame_seq", std::to_string(meta.frame_seq)}});
      if (post_toast) {
        post_toast("BUG REPORT SAVED", "Xenos + Native pair captured", "bug_reports/" + dir_name);
      }
    } else {
      REXLOG_ERROR("BugReportCapture: failed writing PNGs under {}", rex::path_to_utf8(out_dir));
      if (post_toast) post_toast("BUG REPORT", "Write failed", dir_name);
    }
    g_capturing = false;
  }).detach();
}

void WaitForBugReportCapture() {
  const auto give_up = std::chrono::steady_clock::now() + std::chrono::seconds(6);
  while (g_capturing && std::chrono::steady_clock::now() < give_up) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
}

}  // namespace pinyon_shift::ui
