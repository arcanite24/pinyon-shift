#include "ui/debug_hud_panel.h"

#include "diagnostics/session_recorder.h"

#include "diagnostics/cpu_profiler.h"
#include "diagnostics/frame_profiler.h"
#include "native_audio/forzatech_audio_bridge.h"
#include "native_renderer/forzatech_bridge/forzatech_bridge.h"
#include "ui/cpu_profiler_overlay.h"
#include "ui/host_style.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <imgui.h>
#include <rex/cvar.h>
#include <rex/perf/counter.h>
#include <rex/ui/overlay/debug_overlay.h>
#include <rex/ui/presenter.h>

namespace pinyon_shift::ui {
namespace {

using diagnostics::ProfilerFrameSnapshot;
using diagnostics::ProfilerHitchEntry;
using diagnostics::ProfilerUiSnapshot;
using native_audio::forzatech_audio_bridge::AudioDebugUiSnapshot;
using native_renderer::forzatech_bridge::NativeRenderUiSnapshot;

constexpr float kPanelBaseWidth = 486.0f;
constexpr float kCompactBaseWidth = 420.0f;

struct StickyPassRow {
  char name[24]{};
  float ema_ms = 0.0f;
  double last_seen_s = 0.0;
};

struct StickyThreadRow {
  char name[48]{};
  float ema_ms = 0.0f;
  double last_seen_s = 0.0;
};

// Canonical GPU pass display order (matches Shift Engine pipeline stages).
int CanonicalPassOrder(std::string_view name) {
  static constexpr std::string_view kOrder[] = {
      "Shadow", "Shadows", "ShadowMap", "Env",     "EnvMap",  "IBL",
      "Cull",   "HiZ",     "World",     "Terrain", "Car",     "Cars",
      "Sky",    "Water",   "VFX",       "Smoke",   "Post",    "Bloom",
      "Motion", "SSR",     "HUD",       "UI4",     "Present", "XenosHUD",
  };
  for (size_t i = 0; i < std::size(kOrder); ++i) {
    if (name.find(kOrder[i]) != std::string_view::npos) return int(i);
  }
  return 100;
}

double SteadySeconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

ImU32 ColorU32(int r, int g, int b, int a = 255) { return IM_COL32(r, g, b, a); }

ImVec4 ColorVec4(int r, int g, int b, float a = 1.0f) {
  return ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, a);
}

ImU32 FrameTimeColor(float ms) {
  if (ms <= 8.5f) return ColorU32(72, 224, 132);
  if (ms <= 16.8f) return ColorU32(250, 196, 68);
  return ColorU32(248, 86, 86);
}

struct StackedSegment {
  const char* label;
  float value;
  ImU32 color;
};

void DrawStackedBar(const char* id, const StackedSegment* segs, size_t count, float total_scale,
                    float height, float width) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  const ImVec2 p0 = ImGui::GetCursorScreenPos();
  const ImVec2 p1(p0.x + width, p0.y + height);
  ImGui::InvisibleButton(id, ImVec2(width, height));
  dl->AddRectFilled(p0, p1, ColorU32(26, 30, 38, 220), 3.0f);
  const float denom = std::max(total_scale, 0.001f);
  float x = p0.x;
  for (size_t i = 0; i < count; ++i) {
    if (segs[i].value <= 0.001f) continue;
    const float w = std::min(p1.x - x, (segs[i].value / denom) * width);
    if (w >= 1.0f) {
      dl->AddRectFilled(ImVec2(x, p0.y), ImVec2(x + w, p1.y), segs[i].color, 2.0f);
      x += w;
    }
  }
  dl->AddRect(p0, p1, ColorU32(62, 70, 86, 180), 3.0f);
  if (ImGui::IsItemHovered()) {
    ImGui::BeginTooltip();
    for (size_t i = 0; i < count; ++i) {
      if (segs[i].value <= 0.001f) continue;
      ImGui::Text("%s: %.2f ms", segs[i].label, segs[i].value);
    }
    ImGui::EndTooltip();
  }
}

void DrawFrameSparkline(const float* samples, uint32_t count, float width, float height,
                        float& smooth_max_ms, bool compact) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  const ImVec2 p0 = ImGui::GetCursorScreenPos();
  const ImVec2 p1(p0.x + width, p0.y + height);
  ImGui::InvisibleButton(compact ? "##spark_c" : "##spark_f", ImVec2(width, height));
  dl->AddRectFilled(p0, p1, ColorU32(16, 20, 28, 235), 4.0f);

  float peak = 18.0f;
  for (uint32_t i = 0; i < count; ++i) {
    peak = std::max(peak, samples[i]);
  }
  const float target_max = std::clamp(std::ceil(peak / 5.0f) * 5.0f, 18.0f, 80.0f);
  smooth_max_ms = (smooth_max_ms <= 0.0f)
                      ? target_max
                      : (smooth_max_ms + (target_max - smooth_max_ms) * 0.08f);
  const float y_max = std::max(18.0f, smooth_max_ms);

  auto y_for = [&](float ms) -> float {
    const float t = std::clamp(ms / y_max, 0.0f, 1.0f);
    return p1.y - 2.0f - t * (height - 4.0f);
  };

  auto draw_ref_line = [&](float ms, ImU32 col, const char* tag) {
    if (ms > y_max * 0.96f) return;
    const float y = y_for(ms);
    for (float x = p0.x + 2.0f; x < p1.x - 2.0f; x += 8.0f) {
      dl->AddLine(ImVec2(x, y), ImVec2(std::min(x + 4.0f, p1.x - 2.0f), y), col, 1.0f);
    }
    if (!compact && tag) {
      dl->AddText(ImVec2(p1.x - 36.0f, y - 12.0f), col, tag);
    }
  };
  draw_ref_line(6.94f, ColorU32(80, 210, 140, 110), "144");
  draw_ref_line(8.33f, ColorU32(90, 175, 245, 100), "120");
  draw_ref_line(16.67f, ColorU32(250, 190, 68, 120), "60");

  if (count >= 2u) {
    const float dx = (width - 4.0f) / float(119);
    const uint32_t offset = (count < 120u) ? (120u - count) : 0u;
    for (uint32_t i = 1; i < count; ++i) {
      const float x0 = p0.x + 2.0f + float(offset + i - 1u) * dx;
      const float x1 = p0.x + 2.0f + float(offset + i) * dx;
      const float y0 = y_for(samples[i - 1u]);
      const float y1 = y_for(samples[i]);
      const ImU32 col = FrameTimeColor(std::max(samples[i - 1u], samples[i]));
      dl->AddLine(ImVec2(x0, y0), ImVec2(x1, y1), col, compact ? 1.3f : 1.7f);
    }
  }
  dl->AddRect(p0, p1, ColorU32(62, 72, 92, 190), 4.0f);
}

class DebugHudState {
 public:
  void Install(DebugHudCallbacks callbacks) {
    std::lock_guard<std::mutex> lk(cb_mutex_);
    callbacks_ = std::move(callbacks);
    rex::ui::SetDebugOverlayCustomRenderer(
        [this](ImGuiIO& io, const rex::ui::DebugOverlayFrameMetrics& m,
               rex::ui::Presenter* presenter) { Draw(io, m, presenter); });
  }

  void Uninstall() {
    rex::ui::SetDebugOverlayCustomRenderer({});
    std::lock_guard<std::mutex> lk(cb_mutex_);
    callbacks_ = {};
  }

 private:
  void UpdateSmoothedMetrics(const rex::ui::DebugOverlayFrameMetrics& m,
                             const ProfilerUiSnapshot& prof, double now_s) {
    const double dt = (last_tick_s_ > 0.0) ? std::clamp(now_s - last_tick_s_, 0.001, 0.25) : 0.016;
    last_tick_s_ = now_s;
    const float alpha = 1.0f - std::exp(float(-dt / 0.25));  // 0.25 s EMA time constant
    auto ema = [&](float& dst, float sample) {
      if (!ema_init_) {
        dst = sample;
      } else {
        dst += (sample - dst) * alpha;
      }
    };

    const float raw_fps = float(m.shown_fps > 0.1 ? m.shown_fps : m.guest.fps);
    const float raw_real_fps = float(m.real_fps > 0.0 ? m.real_fps : m.guest.fps);
    const float raw_gen_fps = float(std::max(0.0, m.generated_fps));
    const float raw_ms = prof.has_frame
                             ? prof.latest.frame_ms
                             : (raw_fps > 0.1f ? 1000.0f / raw_fps : float(m.guest.frame_time_ms));
    ema(ema_fps_, raw_fps);
    ema(ema_real_fps_, raw_real_fps);
    ema(ema_gen_fps_, raw_gen_fps);
    ema(ema_frame_ms_, raw_ms);

    if (prof.history_count > 0u) {
      std::array<float, 120> sorted{};
      std::memcpy(sorted.data(), prof.frame_ms_history, prof.history_count * sizeof(float));
      std::sort(sorted.begin(), sorted.begin() + prof.history_count);
      const size_t p99_idx = std::min<size_t>(prof.history_count - 1u,
                                              size_t(std::ceil(prof.history_count * 0.99)) - 1u);
      ema(ema_p99_ms_, sorted[p99_idx]);
    }

    if (prof.has_frame) {
      const ProfilerFrameSnapshot& f = prof.latest;
      ema(ema_total_gpu_ms_, f.total_gpu_ms);
      ema(ema_native_gpu_ms_, f.native_scene_gpu_ms);
      ema(ema_present_gpu_ms_, f.present_gpu_ms);
      ema(ema_xenos_hud_gpu_ms_, f.xenos_hud_gpu_ms);
      ema(ema_native_cpu_ms_, f.native_cpu_total_ms);
      ema(ema_xenos_dec_ms_, f.xenos_decode_cpu_ms);
      ema(ema_xenos_rec_ms_, f.xenos_record_busy_ms);
      ema(ema_xenos_sub_ms_, f.xenos_submit_busy_ms);
      ema(ema_waits_ms_, f.crit_region_ms + f.file_io_ms + f.lzx_ms + f.gpu_fence_wait_ms);
      ema(ema_cap_ms_, f.capture_guest_ms);
      ema(ema_mutex_ms_, f.mutex_wait_ms);
      ema(ema_liv_ms_, f.livery_sync_ms);
      ema(ema_tod_ms_, f.tod_lut_ms);
      ema(ema_strm_ms_, f.stream_poll_ms);
      ema(ema_car_ms_, f.car_drain_ms);
      ema(ema_life_ms_, f.world_life_ms);
      ema(ema_hud_ms_, f.hud_build_ms);
      ema(ema_vkrec_ms_, f.vk_record_ms);

      // Update sticky GPU pass rows (stable order, 2.0 s retention).
      for (uint32_t i = 0; i < f.gpu_pass_count; ++i) {
        if (!f.gpu_passes[i].name[0]) continue;
        bool found = false;
        for (auto& row : sticky_passes_) {
          if (std::strcmp(row.name, f.gpu_passes[i].name) == 0) {
            row.ema_ms += (f.gpu_passes[i].gpu_ms - row.ema_ms) * alpha;
            row.last_seen_s = now_s;
            found = true;
            break;
          }
        }
        if (!found) {
          StickyPassRow row{};
          std::snprintf(row.name, sizeof(row.name), "%s", f.gpu_passes[i].name);
          row.ema_ms = f.gpu_passes[i].gpu_ms;
          row.last_seen_s = now_s;
          sticky_passes_.push_back(row);
        }
      }
      std::erase_if(sticky_passes_,
                    [&](const StickyPassRow& r) { return (now_s - r.last_seen_s) > 2.0; });
      std::sort(sticky_passes_.begin(), sticky_passes_.end(),
                [](const StickyPassRow& a, const StickyPassRow& b) {
                  const int oa = CanonicalPassOrder(a.name);
                  const int ob = CanonicalPassOrder(b.name);
                  if (oa != ob) return oa < ob;
                  return std::strcmp(a.name, b.name) < 0;
                });

      // Update sticky host threads (2.0 s retention, max 6 tracked).
      for (uint32_t i = 0; i < f.thread_count; ++i) {
        if (!f.threads[i].name[0]) continue;
        bool found = false;
        for (auto& row : sticky_threads_) {
          if (std::strcmp(row.name, f.threads[i].name) == 0) {
            row.ema_ms += (f.threads[i].cpu_ms - row.ema_ms) * alpha;
            row.last_seen_s = now_s;
            found = true;
            break;
          }
        }
        if (!found && sticky_threads_.size() < 12u) {
          StickyThreadRow row{};
          std::snprintf(row.name, sizeof(row.name), "%s", f.threads[i].name);
          row.ema_ms = f.threads[i].cpu_ms;
          row.last_seen_s = now_s;
          sticky_threads_.push_back(row);
        }
      }
      std::erase_if(sticky_threads_,
                    [&](const StickyThreadRow& r) { return (now_s - r.last_seen_s) > 2.0; });
      std::sort(sticky_threads_.begin(), sticky_threads_.end(),
                [](const StickyThreadRow& a, const StickyThreadRow& b) {
                  return std::strcmp(a.name, b.name) < 0;
                });
    }
    ema_init_ = true;
  }

  const char* BottleneckLabel(ImVec4& out_col) const {
    const float cpu_main = std::max(ema_native_cpu_ms_, ema_xenos_dec_ms_ + ema_xenos_sub_ms_);
    if (ema_waits_ms_ > 3.0f && ema_waits_ms_ >= ema_total_gpu_ms_ * 0.5f) {
      out_col = ColorVec4(250, 145, 70);
      return "SYNC";
    }
    if (ema_total_gpu_ms_ > 0.5f && ema_total_gpu_ms_ >= ema_frame_ms_ * 0.72f) {
      out_col = ColorVec4(250, 96, 96);
      return "GPU";
    }
    if (cpu_main > 0.5f && cpu_main >= ema_frame_ms_ * 0.60f) {
      out_col = ColorVec4(250, 200, 72);
      return "CPU";
    }
    out_col = ColorVec4(78, 224, 142);
    return "BAL";
  }

  void Draw(ImGuiIO& io, const rex::ui::DebugOverlayFrameMetrics& m,
            rex::ui::Presenter* presenter) {
    // Keep backend telemetry alive while F3 is visible.
    native_renderer::forzatech_bridge::NotifyDebugOverlayVisible(true);
    diagnostics::NotifyProfilerOverlayVisible(true);

    ProfilerUiSnapshot prof{};
    diagnostics::GetProfilerUiSnapshot(prof);
    NativeRenderUiSnapshot nr{};
    native_renderer::forzatech_bridge::GetNativeRenderUiSnapshot(nr);
    AudioDebugUiSnapshot aud{};
    native_audio::forzatech_audio_bridge::GetAudioDebugUiSnapshot(aud);

    const double now_s = SteadySeconds();
    UpdateSmoothedMetrics(m, prof, now_s);

    const float ui_scale = std::clamp(io.DisplaySize.y / 1440.0f, 0.90f, 1.25f);
    const float panel_w =
        std::min((compact_mode_ ? kCompactBaseWidth : kPanelBaseWidth) * ui_scale,
                 io.DisplaySize.x - 24.0f);
    const float max_h = std::max(180.0f, io.DisplaySize.y * 0.76f);

    ImGui::SetNextWindowPos(ImVec2(12.0f, 12.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(panel_w, 0.0f), ImVec2(panel_w, max_h));
    if (!compact_mode_) {
      ImGui::SetNextWindowSize(ImVec2(panel_w, 0.0f), ImGuiCond_Always);
    } else {
      ImGui::SetNextWindowSize(ImVec2(panel_w, 0.0f), ImGuiCond_Always);
    }

    ImFont* mono = DebugMonospaceFont();
    if (mono) ImGui::PushFont(mono);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 7.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f, 3.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6.0f, 4.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(5.0f, 2.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ColorVec4(12, 15, 22, 0.88f));
    ImGui::PushStyleColor(ImGuiCol_Border, ColorVec4(255, 106, 19, 0.50f));

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar |
                                   ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::Begin("PinyonDebugHud##f3", nullptr, flags)) {
      ImGui::SetWindowFontScale(ui_scale);
      DrawHeader(nr, prof);
      if (compact_mode_) {
        DrawCompactStrip(presenter, prof, panel_w - 20.0f);
      } else {
        DrawFullTabs(m, presenter, prof, nr, aud, panel_w - 20.0f, max_h - 56.0f);
      }
    }
    ImGui::End();

    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(5);
    if (mono) ImGui::PopFont();
  }

  void DrawHeader(const NativeRenderUiSnapshot& nr, const ProfilerUiSnapshot& prof) {
    const char* mode_tag = nr.native_active ? (nr.full_bypass ? "NATIVE S4" : "NATIVE+HUD")
                                            : "XENOS";
    const ImVec4 mode_col = nr.native_active ? ColorVec4(68, 228, 138) : ColorVec4(250, 186, 66);
    ImGui::TextColored(mode_col, "[%s]", mode_tag);
    ImGui::SameLine();
    ImVec4 bn_col{};
    const char* bn = BottleneckLabel(bn_col);
    ImGui::TextColored(bn_col, "LIM:%s", bn);
    ImGui::SameLine();
    ImGui::TextColored(prof.total_hitches > 0 ? ColorVec4(250, 120, 96) : ColorVec4(150, 162, 180),
                       "H:%llu", static_cast<unsigned long long>(prof.total_hitches));
    if (ImGui::IsItemHovered()) {
      ImGui::SetTooltip("Gameplay hitches: %llu\nBoot/loading hitches: %llu",
                        static_cast<unsigned long long>(prof.total_hitches),
                        static_cast<unsigned long long>(prof.boot_loading_hitches));
    }
    ImGui::SameLine();
    const float btn_w = 62.0f;
    const float avail = ImGui::GetContentRegionAvail().x;
    if (avail > btn_w) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + avail - btn_w);
    if (ImGui::SmallButton(compact_mode_ ? "Full###dbg_mode" : "Strip###dbg_mode")) {
      compact_mode_ = !compact_mode_;
    }
  }

  void DrawCompactStrip(rex::ui::Presenter* presenter, const ProfilerUiSnapshot& prof,
                        float inner_w) {
    const auto p =
        presenter ? presenter->GetPresentStatsFromUIThread() : rex::ui::Presenter::PresentStats{};
    const bool fg_on = !p.frame_generation.empty() || ema_gen_fps_ > 0.1f;
    if (fg_on) {
      ImGui::Text("%5.1f FPS (%4.1fR+%4.1fG)  %4.1fms  GPU %4.1f", ema_fps_, ema_real_fps_,
                  ema_gen_fps_, ema_frame_ms_, ema_total_gpu_ms_);
    } else {
      ImGui::Text("%5.1f FPS  %5.2f ms (P99 %4.1f)  GPU %4.1f  CPU %4.1f", ema_fps_, ema_frame_ms_,
                  ema_p99_ms_, ema_total_gpu_ms_,
                  std::max(ema_native_cpu_ms_, ema_xenos_dec_ms_ + ema_xenos_sub_ms_));
    }
    if (prof.history_count > 1u) {
      DrawFrameSparkline(prof.frame_ms_history, prof.history_count, inner_w, 34.0f, spark_max_ms_,
                         true);
    }
  }

  void DrawFullTabs(const rex::ui::DebugOverlayFrameMetrics& m, rex::ui::Presenter* presenter,
                    const ProfilerUiSnapshot& prof, const NativeRenderUiSnapshot& nr,
                    const AudioDebugUiSnapshot& aud, float inner_w, float tab_max_h) {
    if (!ImGui::BeginTabBar("##f3_tabs", ImGuiTabBarFlags_None)) return;

    if (ImGui::BeginTabItem("Overview###t_ov")) {
      DrawOverviewTab(m, presenter, prof, nr, inner_w);
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("GPU/CPU###t_gc")) {
      ImGui::BeginChild("##gc_scroll", ImVec2(0.0f, std::min(tab_max_h, 360.0f)), false);
      DrawGpuCpuTab(prof, inner_w - 8.0f);
      ImGui::EndChild();
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("CPU Prof###t_cp")) {
      ImGui::BeginChild("##cp_scroll", ImVec2(0.0f, std::min(tab_max_h, 380.0f)), false);
      diagnostics::CpuProfilerSummary cp{};
      diagnostics::GetCpuProfilerSummary(cp);
      DrawCpuProfilerPanelContents(cp, /*show_toggle_button=*/true);
      ImGui::EndChild();
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Hitches###t_hi")) {
      ImGui::BeginChild("##hi_scroll", ImVec2(0.0f, std::min(tab_max_h, 340.0f)), false);
      DrawHitchesTab(prof);
      ImGui::EndChild();
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Scene###t_sc")) {
      ImGui::BeginChild("##sc_scroll", ImVec2(0.0f, std::min(tab_max_h, 360.0f)), false);
      DrawSceneAudioTab(nr, aud, prof);
      ImGui::EndChild();
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Controls###t_ct")) {
      DrawControlsTab(nr, aud);
      ImGui::EndTabItem();
    }
    ImGui::EndTabBar();
  }

  static std::string FormatUpscalerSummary(const rex::ui::Presenter::PresentStats& p,
                                           const NativeRenderUiSnapshot& nr) {
    const std::string eff = rex::cvar::GetFlagByName("present_effect");
    const uint32_t rw = nr.render_w ? nr.render_w : p.render_width;
    const uint32_t rh = nr.render_h ? nr.render_h : p.render_height;
    const uint32_t ow = nr.output_w ? nr.output_w : p.output_width;
    const uint32_t oh = nr.output_h ? nr.output_h : p.output_height;
    const int pct = (oh > 0u && rh > 0u) ? int(std::lround(100.0 * double(rh) / double(oh))) : 100;

    std::string name = p.upscaler;
    const bool temporal = !name.empty();
    if (name.empty()) {
      if (eff == "fsr") name = "FSR 1";
      else if (eff == "cas") name = "CAS";
      else if (eff == "bilinear" || eff.empty()) name = "OFF (Bilinear)";
      else name = eff + " (fallback FSR 1)";
    }

    std::string detail;
    if (temporal) {
      const std::string qm = rex::cvar::GetFlagByName("present_fsr_quality_mode");
      if (qm == "nativeaa") detail = "Native AA";
      else if (qm == "quality") detail = "Quality";
      else if (qm == "balanced") detail = "Balanced";
      else if (qm == "performance") detail = "Perf";
      else if (qm == "ultra_performance") detail = "Ultra Perf";
      else detail = "Custom";

      if (eff == "dlss") {
        const std::string preset = rex::cvar::GetFlagByName("present_dlss_preset");
        if (preset == "auto" || preset.empty()) {
          const char* mapped = (qm == "performance")         ? "M"
                               : (qm == "ultra_performance") ? "L"
                                                             : "K";
          detail += std::string(" | Preset:Auto->") + mapped;
        } else {
          std::string up = preset;
          for (char& c : up) c = char(std::toupper(static_cast<unsigned char>(c)));
          detail += " | Preset:" + up;
        }
      }
    }

    if (eff != "bilinear" && !eff.empty()) {
      const std::string sr_str = rex::cvar::GetFlagByName("present_fsr_sharpness_reduction");
      double red = 0.2;
      if (!sr_str.empty()) {
        try {
          red = std::stod(sr_str);
        } catch (...) {
        }
      }
      const int sharp_pct = int(std::lround(std::clamp(1.0 - red * 0.5, 0.0, 1.0) * 100.0));
      if (!detail.empty()) detail += " | ";
      detail += (sharp_pct > 0) ? ("Sharp:" + std::to_string(sharp_pct) + "%") : "Sharp:Off";
    }

    if (temporal && rw > 0u && ow > rw) {
      const float auto_mip = std::clamp(std::log2(float(rw) / float(ow)), -2.0f, 0.0f);
      char mbuf[24];
      std::snprintf(mbuf, sizeof(mbuf), " | Mip:%.2f", auto_mip);
      detail += mbuf;
    }

    char buf[256];
    if (rw > 0u && ow > 0u) {
      std::snprintf(buf, sizeof(buf), "%s  (%ux%u->%ux%u %d%%)%s%s", name.c_str(), rw, rh, ow, oh,
                    pct, detail.empty() ? "" : "\n  ", detail.c_str());
    } else {
      std::snprintf(buf, sizeof(buf), "%s%s%s", name.c_str(), detail.empty() ? "" : "  ",
                    detail.c_str());
    }
    return std::string(buf);
  }

  void DrawOverviewTab(const rex::ui::DebugOverlayFrameMetrics& m, rex::ui::Presenter* presenter,
                       const ProfilerUiSnapshot& prof, const NativeRenderUiSnapshot& nr,
                       float inner_w) {
    const auto p =
        presenter ? presenter->GetPresentStatsFromUIThread() : rex::ui::Presenter::PresentStats{};
    const bool fg_enabled = !p.frame_generation.empty();

    if (ImGui::BeginTable("##kpi", 4, ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchSame)) {
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      ImGui::TextColored(ColorVec4(150, 162, 182), "SHOWN FPS");
      ImGui::TextColored(ColorVec4(240, 244, 250), "%5.1f", ema_fps_);
      ImGui::TableNextColumn();
      ImGui::TextColored(ColorVec4(150, 162, 182), "REN + GEN");
      if (fg_enabled || ema_gen_fps_ > 0.1f) {
        ImGui::TextColored(ColorVec4(104, 232, 168), "%4.1f+%4.1f", ema_real_fps_, ema_gen_fps_);
      } else {
        ImGui::Text("%4.1f + 0.0", ema_real_fps_);
      }
      ImGui::TableNextColumn();
      ImGui::TextColored(ColorVec4(150, 162, 182), "FRAME / P99");
      ImGui::Text("%4.1f / %4.1f", ema_frame_ms_, ema_p99_ms_);
      ImGui::TableNextColumn();
      ImGui::TextColored(ColorVec4(150, 162, 182), "GPU / CPU");
      ImGui::Text("%4.1f / %4.1f", ema_total_gpu_ms_, ema_native_cpu_ms_);
      ImGui::EndTable();
    }

    if (prof.history_count > 1u) {
      DrawFrameSparkline(prof.frame_ms_history, prof.history_count, inner_w, 62.0f, spark_max_ms_,
                         false);
    }

    // Stacked GPU bar
    const float bar_scale = std::max({ema_frame_ms_, ema_total_gpu_ms_, 8.33f});
    ImGui::TextColored(ColorVec4(160, 172, 192), "GPU  Native %.2f  XenosHUD %.2f  Pres %.2f",
                       ema_native_gpu_ms_, ema_xenos_hud_gpu_ms_, ema_present_gpu_ms_);
    const StackedSegment gpu_segs[] = {
        {"Native Scene GPU", ema_native_gpu_ms_, ColorU32(64, 196, 130)},
        {"Xenos HUD GPU", ema_xenos_hud_gpu_ms_, ColorU32(250, 142, 48)},
        {"Present GPU", ema_present_gpu_ms_, ColorU32(96, 164, 248)},
    };
    DrawStackedBar("##gpu_bar", gpu_segs, std::size(gpu_segs), bar_scale, 10.0f, inner_w);

    // Stacked CPU bar
    const float xenos_cpu = ema_xenos_dec_ms_ + ema_xenos_rec_ms_ + ema_xenos_sub_ms_;
    ImGui::TextColored(ColorVec4(160, 172, 192), "CPU  Native %.2f  Xenos %.2f  Waits %.2f",
                       ema_native_cpu_ms_, xenos_cpu, ema_waits_ms_);
    const StackedSegment cpu_segs[] = {
        {"Native CPU", ema_native_cpu_ms_, ColorU32(84, 176, 250)},
        {"Xenos Decode/Rec/Sub", xenos_cpu, ColorU32(236, 178, 58)},
        {"Sync/IO Waits", ema_waits_ms_, ColorU32(236, 86, 98)},
    };
    DrawStackedBar("##cpu_bar", cpu_segs, std::size(cpu_segs), bar_scale, 10.0f, inner_w);

    // Upscaler + Frame Generation live state
    if (presenter) {
      ImGui::Separator();
      const std::string up_summary = FormatUpscalerSummary(p, nr);
      ImGui::TextColored(ColorVec4(130, 212, 250), "Upscaler: %s", up_summary.c_str());

      if (fg_enabled) {
        const std::string& fg_name =
            p.frame_generation_name.empty() ? p.frame_generation : p.frame_generation_name;
        const bool fg_making = p.frame_generation_waiting.empty() && m.generated_fps > 0.1;
        const ImVec4 fg_col = fg_making ? ColorVec4(82, 232, 148) : ColorVec4(250, 196, 72);
        const char* fg_state = fg_making ? "ACTIVE"
                                         : (p.frame_generation_waiting.empty()
                                                ? "WAITING"
                                                : p.frame_generation_waiting.c_str());
        std::string fg_cfg;
        if (p.frame_generation == "lsfg") {
          const bool perf = rex::cvar::GetFlagByName("present_lsfg_performance") == "true";
          const bool fp16 = rex::cvar::GetFlagByName("present_lsfg_fp16") != "false";
          const std::string fl_str = rex::cvar::GetFlagByName("present_lsfg_flow_scale");
          double fl = 1.0;
          if (!fl_str.empty()) {
            try {
              fl = std::stod(fl_str);
            } catch (...) {
            }
          }
          char fbuf[96];
          std::snprintf(fbuf, sizeof(fbuf), "Mode:%s | FP16:%s | Flow:%d%%",
                        perf ? "Perf" : "Quality", fp16 ? "ON" : "OFF",
                        int(std::lround(std::clamp(fl, 0.25, 1.0) * 100.0)));
          fg_cfg = fbuf;
        } else {
          fg_cfg = "2x Motion-Interpolated";
        }
        ImGui::TextColored(fg_col, "FG: %s [%s]", fg_name.c_str(), fg_state);
        ImGui::TextColored(ColorVec4(180, 194, 212),
                           "  %s | Tot %lluR + %lluG%s", fg_cfg.c_str(),
                           static_cast<unsigned long long>(p.real_presents),
                           static_cast<unsigned long long>(p.generated_presents),
                           m.failed_per_second > 0.1 ? " (skips!)" : "");
      } else {
        ImGui::TextColored(ColorVec4(142, 154, 172), "FG: OFF  (Rendered %llu frames)",
                           static_cast<unsigned long long>(p.real_presents));
      }

      ImGui::TextColored(ColorVec4(175, 186, 204),
                         "MSAA:%ux  %s  VSync:%s  Speed:%4.1f%%", nr.msaa,
                         p.hdr ? "HDR" : "SDR", p.vsync ? "ON" : "OFF", m.title_speed * 100.0);
    }

    if (prof.hitch_log_count > 0u) {
      const ProfilerHitchEntry& h = prof.hitch_log[0];
      const double age_s = std::max(0.0, double(prof.now_ns - h.recorded_ns) / 1e9);
      const ImVec4 col = (age_s < 5.0) ? ColorVec4(255, 92, 84) : ColorVec4(236, 188, 86);
      ImGui::TextColored(col, "Last hitch %.1fms (%.0fs ago): %s", h.frame_ms, age_s, h.culprit);
    }
  }

  void DrawGpuCpuTab(const ProfilerUiSnapshot& prof, float inner_w) {
    ImGui::TextColored(ColorVec4(110, 212, 250), "GPU Passes (EMA 0.25s, canonical order)");
    if (!sticky_passes_.empty()) {
      if (ImGui::BeginTable("##gpass", 4,
                            ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("Pass", ImGuiTableColumnFlags_WidthFixed, 132.0f);
        ImGui::TableSetupColumn("ms", ImGuiTableColumnFlags_WidthFixed, 56.0f);
        ImGui::TableSetupColumn("%", ImGuiTableColumnFlags_WidthFixed, 46.0f);
        ImGui::TableSetupColumn("Bar", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        const float denom = std::max(ema_total_gpu_ms_, 0.1f);
        for (const auto& row : sticky_passes_) {
          ImGui::TableNextRow();
          ImGui::TableNextColumn();
          ImGui::TextUnformatted(row.name);
          ImGui::TableNextColumn();
          ImGui::Text("%5.2f", row.ema_ms);
          ImGui::TableNextColumn();
          ImGui::Text("%4.0f%%", std::clamp(row.ema_ms * 100.0f / denom, 0.0f, 100.0f));
          ImGui::TableNextColumn();
          const float frac = std::clamp(row.ema_ms / denom, 0.0f, 1.0f);
          ImGui::ProgressBar(frac, ImVec2(-1.0f, 10.0f), "");
        }
        ImGui::EndTable();
      }
    } else {
      ImGui::TextColored(ColorVec4(150, 160, 176), "  No native GPU pass timestamps active");
    }

    ImGui::Separator();
    ImGui::TextColored(ColorVec4(110, 212, 250), "CPU Breakdown (ms)");
    ImGui::Text("Native: Cap %.2f  Mtx %.2f  Liv %.2f  ToD %.2f  Strm %.2f", ema_cap_ms_,
                ema_mutex_ms_, ema_liv_ms_, ema_tod_ms_, ema_strm_ms_);
    ImGui::Text("        Car %.2f  Life %.2f  HUD %.2f  VkRec %.2f", ema_car_ms_, ema_life_ms_,
                ema_hud_ms_, ema_vkrec_ms_);
    ImGui::Text("Xenos:  Dec %.2f  Rec %.2f  Sub %.2f  (Draws %lld / Dec %lld)", ema_xenos_dec_ms_,
                ema_xenos_rec_ms_, ema_xenos_sub_ms_,
                static_cast<long long>(prof.latest.draw_calls),
                static_cast<long long>(prof.latest.decoded_draws));
    ImGui::Text("Waits:  Crit %.2f  IO+LZX %.2f  GpuFence %.2f  TitleFence %.2f",
                prof.latest.crit_region_ms, prof.latest.file_io_ms + prof.latest.lzx_ms,
                prof.latest.gpu_fence_wait_ms, prof.latest.title_fence_wait_ms);

    if (!sticky_threads_.empty()) {
      ImGui::Separator();
      ImGui::TextColored(ColorVec4(110, 212, 250), "Top Host Threads (CPU ms/frame)");
      std::vector<const StickyThreadRow*> top;
      top.reserve(sticky_threads_.size());
      for (const auto& t : sticky_threads_) top.push_back(&t);
      std::sort(top.begin(), top.end(),
                [](const StickyThreadRow* a, const StickyThreadRow* b) {
                  return a->ema_ms > b->ema_ms;
                });
      const size_t n = std::min<size_t>(top.size(), 5u);
      for (size_t i = 0; i < n; ++i) {
        ImGui::Text("  %-26.26s %5.2f ms", top[i]->name, top[i]->ema_ms);
      }
    }
    (void)inner_w;
  }

  void DrawHitchesTab(const ProfilerUiSnapshot& prof) {
    const bool trace_on = rex::cvar::GetFlagByName("pinyon_shift_perf_trace") == "true";
    if (trace_on) ImGui::PushStyleColor(ImGuiCol_Button, ColorVec4(38, 148, 86));
    if (ImGui::SmallButton(trace_on ? "Trace Mode: ON###hi_tr" : "Trace Mode: OFF###hi_tr")) {
      rex::cvar::SetFlagByName("pinyon_shift_perf_trace", trace_on ? "false" : "true");
    }
    if (trace_on) ImGui::PopStyleColor();
    ImGui::SameLine();
    if (ImGui::SmallButton("Dump Perfetto###hi_dp")) {
      diagnostics::RequestManualTraceDump("manual");
    }
    ImGui::SameLine();
    ImGui::Text("Gameplay: %llu  Boot/Load: %llu", static_cast<unsigned long long>(prof.total_hitches),
                static_cast<unsigned long long>(prof.boot_loading_hitches));
    if (!prof.last_dump_path.empty()) {
      const auto fname = std::filesystem::path(prof.last_dump_path).filename().string();
      ImGui::TextColored(ColorVec4(145, 224, 175), "Last trace: %s", fname.c_str());
    }

    ImGui::Separator();
    if (prof.hitch_log_count == 0u) {
      ImGui::TextColored(ColorVec4(150, 164, 182), "No hitches recorded above threshold.");
      return;
    }

    if (ImGui::BeginTable("##hlog", 4,
                          ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg |
                              ImGuiTableFlags_SizingFixedFit)) {
      ImGui::TableSetupColumn("Age", ImGuiTableColumnFlags_WidthFixed, 48.0f);
      ImGui::TableSetupColumn("ms", ImGuiTableColumnFlags_WidthFixed, 54.0f);
      ImGui::TableSetupColumn("GPU", ImGuiTableColumnFlags_WidthFixed, 50.0f);
      ImGui::TableSetupColumn("Culprit", ImGuiTableColumnFlags_WidthStretch);
      ImGui::TableHeadersRow();
      for (uint32_t i = 0; i < prof.hitch_log_count; ++i) {
        const ProfilerHitchEntry& h = prof.hitch_log[i];
        const double age_s = std::max(0.0, double(prof.now_ns - h.recorded_ns) / 1e9);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        char row_id[32];
        std::snprintf(row_id, sizeof(row_id), "%.0fs##hl_%u", age_s, i);
        if (ImGui::Selectable(row_id, selected_hitch_ == int(i),
                              ImGuiSelectableFlags_SpanAllColumns)) {
          selected_hitch_ = int(i);
        }
        ImGui::TableNextColumn();
        ImGui::TextColored(ColorVec4(255, 110, 95), "%5.1f", h.frame_ms);
        ImGui::TableNextColumn();
        ImGui::Text("%4.1f", h.total_gpu_ms);
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(h.culprit);
      }
      ImGui::EndTable();
    }

    const int idx = std::clamp(selected_hitch_, 0, int(prof.hitch_log_count) - 1);
    const ProfilerHitchEntry& sel = prof.hitch_log[idx];
    ImGui::Separator();
    ImGui::Text("Frame #%llu  TopPass:%s  TopThread:%s",
                static_cast<unsigned long long>(sel.frame_seq),
                sel.top_gpu_pass[0] ? sel.top_gpu_pass : "-",
                sel.top_thread[0] ? sel.top_thread : "-");
    if (sel.stack_summary[0]) {
      ImGui::TextWrapped("Stack: %s", sel.stack_summary);
    }
  }

  void DrawSceneAudioTab(const NativeRenderUiSnapshot& nr, const AudioDebugUiSnapshot& aud,
                         const ProfilerUiSnapshot& prof) {
    if (ImGui::BeginTable("##sc_tbl", 2, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingFixedFit)) {
      ImGui::TableSetupColumn("Metric", ImGuiTableColumnFlags_WidthFixed, 138.0f);
      ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);
      auto row = [](const char* k, const std::string& v) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextColored(ColorVec4(152, 166, 188), "%s", k);
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(v.c_str());
      };

      char buf[160];
      std::snprintf(buf, sizeof(buf), "%ux%u -> %ux%u  MSAA %ux", nr.render_w, nr.render_h,
                    nr.output_w, nr.output_h, nr.msaa);
      row("Resolution", buf);
      std::snprintf(buf, sizeof(buf), "%llu / %llu MiB  (Tex %u / %llu MiB)",
                    static_cast<unsigned long long>(nr.vram_used_bytes >> 20),
                    static_cast<unsigned long long>(nr.vram_budget_bytes >> 20),
                    nr.world_tex_count, static_cast<unsigned long long>(nr.world_tex_bytes >> 20));
      row("VRAM / Textures", buf);
      std::snprintf(buf, sizeof(buf), "%u / %u  (Cull %u  HiZ %u  Shdw %u)", nr.draws_drawn,
                    nr.resident_draws, nr.draws_culled, nr.hiz_culled, nr.shadow_draws);
      row("Native Draws", buf);
      std::snprintf(buf, sizeof(buf), "%.1fK tris  Chunks %u  UploadQ %u  Cars %u (Fb %u)",
                    nr.world_triangles / 1000.0f, nr.world_chunks, nr.upload_queue, nr.loaded_cars,
                    nr.car_procedural_fallbacks);
      row("World / Stream", buf);
      std::snprintf(buf, sizeof(buf), "VFX %u  Skids %u  Crowds %u  Debris %u  Brk %u",
                    nr.live_particles, nr.skid_segments, nr.crowd_spectators, nr.active_debris,
                    nr.broken_props);
      row("Life / VFX", buf);
      const int h = int(nr.tod_hours) % 24;
      const int mn = int((nr.tod_hours - std::floor(nr.tod_hours)) * 60.0f);
      std::snprintf(buf, sizeof(buf), "%02d:%02d %s  Lum %.3f  XYZ %.0f, %.0f, %.0f", h, mn,
                    nr.has_lut ? "LUT" : "PROC", nr.adapted_luminance, nr.world_pos[0],
                    nr.world_pos[1], nr.world_pos[2]);
      row("ToD / Position", buf);
      if (nr.device_name[0]) row("GPU Device", nr.device_name);
      if (nr.features[0]) row("Features", nr.features);
      std::snprintf(buf, sizeof(buf), "Draws %lld  Decoded %lld  Renderings %lld  XMAStall %lld",
                    static_cast<long long>(prof.latest.draw_calls),
                    static_cast<long long>(prof.latest.decoded_draws),
                    static_cast<long long>(prof.latest.renderings),
                    static_cast<long long>(prof.latest.xma_stalls));
      row("Xenos Counters", buf);

      const char* astatus = !aud.enabled ? "OFF (RETAIL FMOD)"
                                         : (aud.active ? "ACTIVE (FMOD IDLE)"
                                                       : (aud.ready ? "STANDBY" : "LOADING"));
      row("Native Audio", astatus);
      if (aud.has_stats) {
        std::snprintf(buf, sizeof(buf), "%s  Blk %llu  Peak %.2f  Avg %.2fms",
                      aud.active_car[0] ? aud.active_car : "?",
                      static_cast<unsigned long long>(aud.blocks_rendered), aud.peak,
                      aud.avg_block_ms);
        row("Audio Mix", buf);
        if (aud.now_playing[0]) row("Radio", aud.now_playing);
      }
      ImGui::EndTable();
    }
  }

  void DrawControlsTab(const NativeRenderUiSnapshot& nr, const AudioDebugUiSnapshot& aud) {
    DebugHudCallbacks cbs;
    {
      std::lock_guard<std::mutex> lk(cb_mutex_);
      cbs = callbacks_;
    }
    if (ImGui::Button("Toggle Xenos / Native (F5)###ctl_tr") && cbs.toggle_renderer) {
      cbs.toggle_renderer();
    }
    ImGui::SameLine();
    if (ImGui::Button("Capture Pair (F12)###ctl_cp") && cbs.capture_dual_pair) {
      cbs.capture_dual_pair();
    }
    const bool cp_on = diagnostics::IsCpuProfilerEnabled();
    if (cp_on) ImGui::PushStyleColor(ImGuiCol_Button, ColorVec4(42, 146, 92));
    if (ImGui::SmallButton(cp_on ? "CPU Profiler: ON (Shift+F3)###ctl_cp_on"
                                 : "CPU Profiler: OFF (Shift+F3)###ctl_cp_on")) {
      diagnostics::ToggleCpuProfiler();
    }
    if (cp_on) ImGui::PopStyleColor();
    ImGui::SameLine();
    if (ImGui::SmallButton("Dump CPU Report###ctl_cp_dmp")) {
      diagnostics::RequestCpuProfilerDump("manual");
    }
    const auto sess = diagnostics::GetPlaytestSessionStatus();
    if (sess.active) {
      ImGui::TextColored(ColorVec4(255, 92, 72),
                         "REC %02d:%02d | %u BMs | %u missing | %u hitches",
                         int(sess.elapsed_s) / 60, int(sess.elapsed_s) % 60, sess.bookmark_count,
                         sess.missing_unique, sess.hitch_count);
      if (ImGui::SmallButton("Deep RE (Shift+F12)###ctl_deep") && cbs.capture_deep_pair) {
        cbs.capture_deep_pair();
      }
      ImGui::SameLine();
      if (ImGui::SmallButton("Audio 10s (F11)###ctl_aud10") && cbs.capture_audio_clip) {
        cbs.capture_audio_clip();
      }
    }

    ImGui::Separator();
    ImGui::TextColored(ColorVec4(152, 166, 188), "Compare Mode:");
    const std::string cur_cmp = rex::cvar::GetFlagByName("pinyon_shift_native_renderer_compare");
    static constexpr const char* kCmpLabels[] = {"Off", "Split", "Diff", "Side-by-Side"};
    static constexpr const char* kCmpVals[] = {"0", "1", "2", "3"};
    for (int i = 0; i < 4; ++i) {
      if (i > 0) ImGui::SameLine();
      const bool active = (cur_cmp == kCmpVals[i]) || (i == 0 && cur_cmp.empty());
      if (active) ImGui::PushStyleColor(ImGuiCol_Button, ColorVec4(42, 146, 92));
      char label[32];
      std::snprintf(label, sizeof(label), "%s###cmp_%d", kCmpLabels[i], i);
      if (ImGui::SmallButton(label)) {
        rex::cvar::SetFlagByName("pinyon_shift_native_renderer_compare", kCmpVals[i]);
      }
      if (active) ImGui::PopStyleColor();
    }
    if (cur_cmp == "1") {
      float split = 0.5f;
      const std::string s = rex::cvar::GetFlagByName("pinyon_shift_native_renderer_compare_split");
      if (!s.empty()) {
        try {
          split = std::clamp(std::stof(s), 0.05f, 0.95f);
        } catch (...) {
        }
      }
      if (ImGui::SliderFloat("Split###cmp_sl", &split, 0.05f, 0.95f, "%.2f")) {
        char buf[24];
        std::snprintf(buf, sizeof(buf), "%.3f", split);
        rex::cvar::SetFlagByName("pinyon_shift_native_renderer_compare_split", buf);
      }
    }

    ImGui::Separator();
    ImGui::TextColored(ColorVec4(152, 166, 188), "Native Quality Preset:");
    const std::string cur_q = rex::cvar::GetFlagByName("pinyon_shift_native_renderer_quality");
    static constexpr const char* kQLabels[] = {"Retail", "Low", "Med", "High", "Ultra", "Next-Gen", "Retail NG", "Custom"};
    static constexpr const char* kQVals[] = {"4", "0", "1", "2", "3", "6", "7", "5"};
    for (int i = 0; i < 8; ++i) {
      if (i > 0 && i != 5) ImGui::SameLine();
      const bool active = (cur_q == kQVals[i]);
      if (active) ImGui::PushStyleColor(ImGuiCol_Button, ColorVec4(42, 146, 92));
      char label[32];
      std::snprintf(label, sizeof(label), "%s###nq_%d", kQLabels[i], i);
      if (ImGui::SmallButton(label)) {
        rex::cvar::SetFlagByName("pinyon_shift_native_renderer_quality", kQVals[i]);
      }
      if (active) ImGui::PopStyleColor();
    }

    if (cur_q == "6" || cur_q == "7" || cur_q == "5") {
      ImGui::TextColored(ColorVec4(152, 166, 188), "Weather Preset:");
      const std::string cur_wp = rex::cvar::GetFlagByName("pinyon_shift_native_weather_preset");
      static constexpr const char* kWpLabels[] = {"Dry", "Dyn", "Ovrcst", "Rain", "Storm"};
      static constexpr const char* kWpVals[] = {"0", "1", "2", "3", "4"};
      for (int i = 0; i < 5; ++i) {
        ImGui::SameLine();
        const bool active = (cur_wp == kWpVals[i]) || (i == 1 && cur_wp.empty());
        if (active) ImGui::PushStyleColor(ImGuiCol_Button, ColorVec4(42, 146, 92));
        char label[32];
        std::snprintf(label, sizeof(label), "%s###nwp_%d", kWpLabels[i], i);
        if (ImGui::SmallButton(label)) {
          rex::cvar::SetFlagByName("pinyon_shift_native_weather_preset", kWpVals[i]);
        }
        if (active) ImGui::PopStyleColor();
      }
      float wet_ov = -1.0f;
      const std::string ws = rex::cvar::GetFlagByName("pinyon_shift_native_wetness_override");
      if (!ws.empty()) {
        try {
          wet_ov = std::clamp(std::stof(ws), -1.0f, 1.0f);
        } catch (...) {
        }
      }
      const bool auto_wet = (wet_ov < 0.0f);
      if (ImGui::SmallButton(auto_wet ? "Wet:Auto###nwet_auto" : "Reset Auto###nwet_auto")) {
        rex::cvar::SetFlagByName("pinyon_shift_native_wetness_override", "-1.0");
      }
      ImGui::SameLine();
      float wet_ui = auto_wet ? 0.0f : wet_ov;
      ImGui::SetNextItemWidth(170.0f);
      if (ImGui::SliderFloat("Wetness###nwet_sl", &wet_ui, 0.0f, 1.0f,
                             auto_wet ? "Auto" : "%.0f%%")) {
        char buf[24];
        std::snprintf(buf, sizeof(buf), "%.2f", wet_ui);
        rex::cvar::SetFlagByName("pinyon_shift_native_wetness_override", buf);
      }
    }

    ImGui::TextColored(ColorVec4(152, 166, 188), "Native MSAA:");
    static constexpr const char* kMsaaLabels[] = {"1x", "2x", "4x"};
    static constexpr const char* kMsaaVals[] = {"1", "2", "4"};
    const std::string cur_msaa = rex::cvar::GetFlagByName("pinyon_shift_native_renderer_msaa");
    for (int i = 0; i < 3; ++i) {
      ImGui::SameLine();
      const bool active = (cur_msaa == kMsaaVals[i]);
      if (active) ImGui::PushStyleColor(ImGuiCol_Button, ColorVec4(42, 146, 92));
      char label[32];
      std::snprintf(label, sizeof(label), "%s###nms_%d", kMsaaLabels[i], i);
      if (ImGui::SmallButton(label)) {
        rex::cvar::SetFlagByName("pinyon_shift_native_renderer_msaa", kMsaaVals[i]);
      }
      if (active) ImGui::PopStyleColor();
    }

    ImGui::Separator();
    if (aud.enabled) ImGui::PushStyleColor(ImGuiCol_Button, ColorVec4(42, 146, 92));
    if (ImGui::SmallButton(aud.enabled ? "Native Audio: ON###ctl_aud"
                                       : "Native Audio: OFF###ctl_aud")) {
      rex::cvar::SetFlagByName("pinyon_shift_native_audio", aud.enabled ? "false" : "true");
    }
    if (aud.enabled) ImGui::PopStyleColor();
    ImGui::SameLine();
    if (ImGui::SmallButton("Radio <###ctl_rp")) {
      native_audio::forzatech_audio_bridge::PressRadioFromUi(-1);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Radio >###ctl_rn")) {
      native_audio::forzatech_audio_bridge::PressRadioFromUi(+1);
    }
    (void)nr;
  }

  std::mutex cb_mutex_;
  DebugHudCallbacks callbacks_{};

  bool compact_mode_ = false;
  bool ema_init_ = false;
  double last_tick_s_ = 0.0;
  float spark_max_ms_ = 20.0f;
  int selected_hitch_ = 0;

  float ema_fps_ = 0.0f;
  float ema_real_fps_ = 0.0f;
  float ema_gen_fps_ = 0.0f;
  float ema_frame_ms_ = 0.0f;
  float ema_p99_ms_ = 0.0f;
  float ema_total_gpu_ms_ = 0.0f;
  float ema_native_gpu_ms_ = 0.0f;
  float ema_present_gpu_ms_ = 0.0f;
  float ema_xenos_hud_gpu_ms_ = 0.0f;
  float ema_native_cpu_ms_ = 0.0f;
  float ema_xenos_dec_ms_ = 0.0f;
  float ema_xenos_rec_ms_ = 0.0f;
  float ema_xenos_sub_ms_ = 0.0f;
  float ema_waits_ms_ = 0.0f;
  float ema_cap_ms_ = 0.0f;
  float ema_mutex_ms_ = 0.0f;
  float ema_liv_ms_ = 0.0f;
  float ema_tod_ms_ = 0.0f;
  float ema_strm_ms_ = 0.0f;
  float ema_car_ms_ = 0.0f;
  float ema_life_ms_ = 0.0f;
  float ema_hud_ms_ = 0.0f;
  float ema_vkrec_ms_ = 0.0f;

  std::vector<StickyPassRow> sticky_passes_;
  std::vector<StickyThreadRow> sticky_threads_;
};

DebugHudState& Hud() {
  static DebugHudState state;
  return state;
}

}  // namespace

void InstallDebugHudPanel(DebugHudCallbacks callbacks) { Hud().Install(std::move(callbacks)); }
void UninstallDebugHudPanel() { Hud().Uninstall(); }

}  // namespace pinyon_shift::ui
