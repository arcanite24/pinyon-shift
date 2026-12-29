#include "ui/cpu_profiler_overlay.h"

#include "diagnostics/cpu_profiler.h"
#include "diagnostics/frame_profiler.h"
#include "native_renderer/forzatech_bridge/forzatech_bridge.h"
#include "ui/host_style.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>

#include <imgui.h>
#include <rex/ui/imgui_dialog.h>

namespace pinyon_shift::ui {
namespace {

ImVec4 Col(int r, int g, int b, float a = 1.0f) {
  return ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, a);
}

ImVec4 StageColor(float ms, float warn_ms, float hot_ms) {
  if (ms >= hot_ms) return Col(252, 92, 86);
  if (ms >= warn_ms) return Col(250, 198, 72);
  if (ms >= 0.05f) return Col(224, 232, 242);
  return Col(128, 140, 158);
}

void DrawMetricRow(const diagnostics::CpuProfilerSummary& s, diagnostics::CpuMetricId id,
                   const char* label, float warn_ms, float hot_ms,
                   const char* extra_suffix = nullptr) {
  const auto& st = s.metrics[size_t(id)];
  ImGui::TableNextRow();
  ImGui::TableNextColumn();
  if (extra_suffix && extra_suffix[0]) {
    ImGui::Text("%s %s", label, extra_suffix);
  } else {
    ImGui::TextUnformatted(label);
  }
  ImGui::TableNextColumn();
  ImGui::TextColored(StageColor(st.last_ms, warn_ms, hot_ms), "%5.2f", st.last_ms);
  ImGui::TableNextColumn();
  ImGui::TextColored(StageColor(st.avg_ms, warn_ms, hot_ms), "%5.2f", st.avg_ms);
  ImGui::TableNextColumn();
  ImGui::TextColored(StageColor(st.p95_ms, warn_ms, hot_ms), "%5.2f", st.p95_ms);
  ImGui::TableNextColumn();
  ImGui::TextColored(StageColor(st.max_ms, warn_ms, hot_ms), "%5.2f", st.max_ms);
  ImGui::TableNextColumn();
  ImGui::TextColored(StageColor(st.peak_hold_ms, warn_ms, hot_ms), "%5.2f", st.peak_hold_ms);
}

void DrawSectionRow(const char* title, ImVec4 color) {
  ImGui::TableNextRow();
  ImGui::TableNextColumn();
  ImGui::TextColored(color, "%s", title);
  for (int i = 0; i < 5; ++i) {
    ImGui::TableNextColumn();
    ImGui::TextUnformatted("");
  }
}

class CpuProfilerOverlayDialog final : public rex::ui::ImGuiDialog {
 public:
  explicit CpuProfilerOverlayDialog(rex::ui::ImGuiDrawer* drawer) : rex::ui::ImGuiDialog(drawer) {}

 protected:
  void OnDraw(ImGuiIO& io) override {
    if (!diagnostics::IsCpuProfilerEnabled()) return;

    // Keep native render debug stats and thread CPU tracking alive while active.
    native_renderer::forzatech_bridge::NotifyDebugOverlayVisible(true);
    diagnostics::NotifyProfilerOverlayVisible(true);

    diagnostics::CpuProfilerSummary summary{};
    diagnostics::GetCpuProfilerSummary(summary);

    const float ui_scale = std::clamp(io.DisplaySize.y / 1440.0f, 0.88f, 1.20f);
    const float panel_w = std::min(536.0f * ui_scale, io.DisplaySize.x - 24.0f);
    const float max_h = std::max(240.0f, io.DisplaySize.y * 0.86f);

    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 12.0f, 12.0f), ImGuiCond_FirstUseEver,
                            ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(panel_w, 0.0f), ImVec2(panel_w, max_h));
    ImGui::SetNextWindowSize(ImVec2(panel_w, 0.0f), ImGuiCond_Always);

    ImFont* mono = DebugMonospaceFont();
    if (mono) ImGui::PushFont(mono);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 7.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f, 3.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6.0f, 3.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(4.0f, 2.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, Col(11, 14, 21, 0.90f));
    ImGui::PushStyleColor(ImGuiCol_Border, Col(72, 192, 255, 0.55f));

    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoTitleBar |
                                        ImGuiWindowFlags_NoResize |
                                        ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::Begin("PinyonCpuProfiler##cpu_prof", nullptr, kFlags)) {
      ImGui::SetWindowFontScale(ui_scale);
      ImGui::TextColored(Col(86, 216, 255), "[CPU PROFILER]");
      ImGui::SameLine();
      ImGui::TextColored(Col(156, 170, 192), "Shift+F3 toggle  |  Ctrl+Shift+F3 dump");
      ImGui::Separator();
      DrawCpuProfilerPanelContents(summary, /*show_toggle_button=*/false);
    }
    ImGui::End();

    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(5);
    if (mono) ImGui::PopFont();
  }
};

}  // namespace

void DrawCpuProfilerPanelContents(const diagnostics::CpuProfilerSummary& s,
                                  bool show_toggle_button) {
  using diagnostics::CpuMetricId;

  if (show_toggle_button) {
    if (s.enabled) ImGui::PushStyleColor(ImGuiCol_Button, Col(38, 148, 86));
    if (ImGui::SmallButton(s.enabled ? "CPU Profiler: ON (Shift+F3)###cp_tog"
                                     : "CPU Profiler: OFF (Shift+F3)###cp_tog")) {
      diagnostics::ToggleCpuProfiler();
    }
    if (s.enabled) ImGui::PopStyleColor();
    ImGui::SameLine();
  }

  if (ImGui::SmallButton("Dump JSON/CSV###cp_dump")) {
    diagnostics::RequestCpuProfilerDump("manual");
  }
  ImGui::SameLine();
  if (ImGui::SmallButton("Reset Peaks###cp_rst")) {
    diagnostics::ResetCpuProfilerPeaks();
  }
  ImGui::SameLine();
  ImGui::TextColored(s.spike_count > 0 ? Col(252, 114, 92) : Col(148, 164, 184),
                     "Spikes(>%.1fms): %llu", s.spike_threshold_ms,
                     static_cast<unsigned long long>(s.spike_count));

  if (!s.enabled && !s.has_data) {
    ImGui::TextColored(Col(164, 178, 198),
                       "Off (zero overhead). Enable via --pinyon_shift_cpu_profiler, Shift+F3, "
                       "or button above.");
    return;
  }

  if (!s.has_data) {
    ImGui::TextColored(Col(164, 178, 198), "Collecting frame timings...");
    return;
  }

  const auto& tot = s.metrics[size_t(CpuMetricId::kTotalFrame)];
  const float avg_fps = (tot.avg_ms > 0.05f) ? (1000.0f / tot.avg_ms) : 0.0f;
  ImGui::Text("Win:%3u/120  %5.1f FPS  Avg:%5.2f  P95:%5.2f  Max:%5.2f  Peak:%5.2f ms",
              s.window_frames, avg_fps, tot.avg_ms, tot.p95_ms, tot.max_ms, tot.peak_hold_ms);
  ImGui::TextColored(Col(250, 206, 86), "Top P95 Stage: %s (%.2f ms)", s.dominant_stage,
                     s.dominant_p95_ms);

  // World & scene correlation strip
  const auto& f = s.latest;
  if (f.has_world_pos) {
    ImGui::TextColored(Col(130, 214, 252), "World XYZ: (%.1f, %.1f, %.1f)  %s", f.world_pos[0],
                       f.world_pos[1], f.world_pos[2], f.native_active ? "NATIVE" : "XENOS");
  } else {
    ImGui::TextColored(Col(148, 162, 182), "World XYZ: (menu/loading)  %s",
                       f.native_active ? "NATIVE" : "XENOS");
  }
  ImGui::Text("Chunks:%u  Cars:%u  Props:%u  Draws:%u/%u  UpQ:%u", f.world_chunks, f.loaded_cars,
              f.prop_count, f.draw_count, f.resident_draws, f.upload_queue);
  if (f.top_thread_name[0] != '\0') {
    ImGui::TextColored(Col(176, 192, 212), "Top Thread: %-24.24s %5.2f ms", f.top_thread_name,
                       f.top_thread_ms);
  }

  ImGui::Separator();
  if (ImGui::BeginTable("##cpu_prof_tbl", 6,
                        ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg |
                            ImGuiTableFlags_SizingFixedFit)) {
    ImGui::TableSetupColumn("Stage (ms)", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("Cur", ImGuiTableColumnFlags_WidthFixed, 46.0f);
    ImGui::TableSetupColumn("Avg", ImGuiTableColumnFlags_WidthFixed, 46.0f);
    ImGui::TableSetupColumn("P95", ImGuiTableColumnFlags_WidthFixed, 46.0f);
    ImGui::TableSetupColumn("Max", ImGuiTableColumnFlags_WidthFixed, 46.0f);
    ImGui::TableSetupColumn("Peak", ImGuiTableColumnFlags_WidthFixed, 46.0f);
    ImGui::TableHeadersRow();

    const float sp_thr = float(s.spike_threshold_ms);
    DrawMetricRow(s, CpuMetricId::kTotalFrame, "Total Frame", sp_thr * 0.75f, sp_thr);
    DrawMetricRow(s, CpuMetricId::kPresent, "Present / Sync", 4.0f, 10.0f);

    DrawSectionRow("-- Guest PPC / Hooks --", Col(116, 214, 250));
    DrawMetricRow(s, CpuMetricId::kSimStep, "  Sim Step", 4.0f, 8.0f);
    DrawMetricRow(s, CpuMetricId::kUiUpdate, "  UI Update", 2.0f, 5.0f);
    DrawMetricRow(s, CpuMetricId::kAudioUpdate, "  Audio Update", 1.5f, 4.0f);
    DrawMetricRow(s, CpuMetricId::kSceneCull, "  Scene Cull", 2.0f, 5.0f);
    char sql_tag[24];
    std::snprintf(sql_tag, sizeof(sql_tag), "(%u)", f.sql_query_count);
    DrawMetricRow(s, CpuMetricId::kSqlQuery, "  SQLite", 1.5f, 5.0f, sql_tag);
    DrawMetricRow(s, CpuMetricId::kStreamingIo, "  Stream IO/LZX", 2.0f, 6.0f);

    DrawSectionRow("-- Bridge Handoff --", Col(246, 186, 86));
    DrawMetricRow(s, CpuMetricId::kCaptureGuest, "  CaptureGuest", 1.5f, 4.0f);
    DrawMetricRow(s, CpuMetricId::kMutexWait, "  Mutex Wait", 1.0f, 3.0f);
    DrawMetricRow(s, CpuMetricId::kLiverySync, "  Livery Sync", 1.0f, 4.0f);
    DrawMetricRow(s, CpuMetricId::kUi4Record, "  UI4 Record", 1.5f, 4.0f);

    DrawSectionRow("-- Native ForzaTech CPU --", Col(96, 232, 152));
    DrawMetricRow(s, CpuMetricId::kNativeTotal, "  Native Total", 4.0f, 8.0f);
    DrawMetricRow(s, CpuMetricId::kTodLut, "  ToD LUT", 0.8f, 2.0f);
    DrawMetricRow(s, CpuMetricId::kStreamPoll, "  Stream Poll", 1.5f, 4.0f);
    DrawMetricRow(s, CpuMetricId::kCarDrain, "  Car Drain", 1.5f, 4.0f);
    DrawMetricRow(s, CpuMetricId::kWorldLife, "  World Life", 1.5f, 4.0f);
    DrawMetricRow(s, CpuMetricId::kHudBuild, "  HUD Build", 1.0f, 3.0f);
    DrawMetricRow(s, CpuMetricId::kVkRecord, "  Vk Record", 2.5f, 6.0f);
    ImGui::EndTable();
  }

  // CaptureGuestScene sub-breakdown line (compact so it never clips at right border).
  const auto& cs = f.capture_sub;
  ImGui::TextColored(
      Col(150, 166, 188),
      "Cap: car %.2f ani %.2f oid %.2f prt %.2f skd %.2f sms %.2f hud %.2f",
      cs.cars_ms, cs.anim_ms, cs.oids_ms, cs.part_ms, cs.skid_ms, cs.smash_ms, cs.hud_ms);

  if (s.worst_spike_count > 0u) {
    ImGui::Separator();
    ImGui::TextColored(Col(252, 126, 98), "Worst Spikes (top %u):",
                       std::min<uint32_t>(s.worst_spike_count, 3u));
    const uint32_t show = std::min<uint32_t>(s.worst_spike_count, 3u);
    for (uint32_t i = 0; i < show; ++i) {
      const auto& sp = s.worst_spikes[i];
      ImGui::Text("  #%llu %5.1fms %-16.16s @(%.0f,%.0f,%.0f) C%u P%u",
                  static_cast<unsigned long long>(sp.frame.frame_seq), sp.frame.total_frame_ms,
                  sp.dominant_stage, sp.frame.world_pos[0], sp.frame.world_pos[1],
                  sp.frame.world_pos[2], sp.frame.world_chunks, sp.frame.prop_count);
    }
  }

  if (!s.last_dump_path.empty()) {
    const auto fname = std::filesystem::path(s.last_dump_path).filename().string();
    ImGui::TextColored(Col(126, 224, 166), "Report: %s", fname.c_str());
  }
}

std::unique_ptr<rex::ui::ImGuiDialog> CreateCpuProfilerOverlay(rex::ui::ImGuiDrawer* drawer) {
  if (!drawer) return nullptr;
  return std::make_unique<CpuProfilerOverlayDialog>(drawer);
}

}  // namespace pinyon_shift::ui
