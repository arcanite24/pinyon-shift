#pragma once

#include <memory>

namespace rex::ui {
class ImGuiDialog;
class ImGuiDrawer;
}

namespace pinyon_shift::diagnostics {
struct CpuProfilerSummary;
}

namespace pinyon_shift::ui {

// Draws the reusable rolling avg/p95/max/peak CPU Profiler breakdown table and
// world-coordinate spike telemetry (used by both the standalone CPU Profiler
// overlay and the F3 Debug HUD "CPU Prof" tab).
void DrawCpuProfilerPanelContents(const diagnostics::CpuProfilerSummary& summary,
                                  bool show_toggle_button);

// Creates a lightweight always-installed ImGuiDialog that immediately returns
// when pinyon_shift_cpu_profiler is false (zero overhead when off) and renders
// the live CPU Profiler HUD when pinyon_shift_cpu_profiler is true.
std::unique_ptr<rex::ui::ImGuiDialog> CreateCpuProfilerOverlay(rex::ui::ImGuiDrawer* drawer);

}  // namespace pinyon_shift::ui
