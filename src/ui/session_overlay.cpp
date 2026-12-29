#include "ui/session_overlay.h"

#include <array>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <imgui.h>
#include <rex/input/input.h>
#include <rex/input/input_system.h>
#include <rex/ui/imgui_dialog.h>

#include "diagnostics/session_recorder.h"
#include "native_renderer/forzatech_bridge/forzatech_bridge.h"
#include "ui/bug_report_capture.h"

namespace pinyon_shift::ui {
namespace {

constexpr std::array<const char*, 7> kTagKeys = {
    "visual_shader", "missing_asset", "cockpit_hands", "hud_ui4",
    "audio",         "hitch_perf",    "gameplay_camera",
};
constexpr std::array<const char*, 7> kTagLabels = {
    "[1] Visual/Shader", "[2] Missing Asset/Prop", "[3] Cockpit/Hands", "[4] HUD/UI4",
    "[5] Audio",         "[6] Hitch/Perf",         "[7] Gameplay/Camera",
};

constexpr uint16_t kPadBack = 0x0020u;
constexpr uint16_t kPadDpadUp = 0x0001u;
constexpr uint16_t kPadDpadDown = 0x0002u;
constexpr uint16_t kPadLB = 0x0100u;
constexpr uint16_t kPadRB = 0x0200u;
constexpr uint16_t kPadA = 0x1000u;
constexpr uint16_t kPadB = 0x2000u;
constexpr uint16_t kPadX = 0x4000u;

class SessionOverlayDialog final : public rex::ui::ImGuiDialog {
 public:
  SessionOverlayDialog(rex::ui::ImGuiDrawer* drawer, rex::input::InputSystem* input_system,
                       SessionOverlayCallbacks callbacks)
      : rex::ui::ImGuiDialog(drawer),
        input_system_(input_system),
        callbacks_(std::move(callbacks)) {}

 protected:
  void OnDraw(ImGuiIO& io) override {
    if (!diagnostics::IsPlaytestSessionActive()) return;

    // Poll gamepad chords (View+RB=Quick, View+LB=Deep, View+X=Audio) and popup nav.
    uint16_t buttons = 0u;
    if (input_system_) {
      rex::input::X_INPUT_STATE st{};
      if (input_system_->GetState(0u, &st) == 0u) {
        buttons = st.gamepad.buttons;
      }
    }
    const uint16_t pressed = uint16_t(buttons & ~prev_buttons_);
    prev_buttons_ = buttons;

    const auto pending = GetPendingQuickTagInfo();
    if (!pending.open) {
      if ((buttons & kPadBack) != 0u) {
        if ((pressed & kPadRB) != 0u && callbacks_.capture_quick) callbacks_.capture_quick();
        if ((pressed & kPadLB) != 0u && callbacks_.capture_deep) callbacks_.capture_deep();
        if ((pressed & kPadX) != 0u && callbacks_.capture_audio_only) callbacks_.capture_audio_only();
      }
    }

    // Feed 1 Hz timeline metrics + missing-event ledgers.
    if (io.DeltaTime > 0.0f && io.DeltaTime < 5.0f) {
      native_renderer::forzatech_bridge::NativeRenderUiSnapshot nr{};
      native_renderer::forzatech_bridge::GetNativeRenderUiSnapshot(nr);
      diagnostics::SessionTimelineSample sample{};
      sample.frame_seq = ++ui_frame_seq_;
      sample.world = "colorado";
      sample.tod_hours = nr.tod_hours;
      sample.frame_ms = io.DeltaTime * 1000.0f;
      sample.fps = io.DeltaTime > 1e-4f ? (1.0f / io.DeltaTime) : 0.0f;
      sample.gpu_ms = nr.gpu_frame_ms;
      sample.vram_mb = double(nr.vram_used_bytes) / (1024.0 * 1024.0);
      sample.upload_queue = nr.upload_queue;
      sample.car_procedural_fallbacks = nr.car_procedural_fallbacks;
      sample.renderer = nr.native_active ? "native" : "xenos";
      sample.gameplay_3d = nr.renderer_ready;
      sample.world_pos[0] = nr.world_pos[0];
      sample.world_pos[1] = nr.world_pos[1];
      sample.world_pos[2] = nr.world_pos[2];
      diagnostics::TickPlaytestSession(sample);
    }

    DrawCornerBadge(io);
    DrawQuickTagPopup(io, pending, pressed);
  }

 private:
  void DrawCornerBadge(const ImGuiIO& io) {
    const auto st = diagnostics::GetPlaytestSessionStatus();
    const int mins = int(st.elapsed_s) / 60;
    const int secs = int(st.elapsed_s) % 60;
    char buf[128];
    std::snprintf(buf, sizeof(buf), "REC %02d:%02d | %u BMs | %u missing | %u hitches", mins, secs,
                  st.bookmark_count, st.missing_unique, st.hitch_count);
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 14.0f, 12.0f), ImGuiCond_Always,
                            ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.70f);
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration |
                                        ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoInputs |
                                        ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoFocusOnAppearing;
    if (ImGui::Begin("##session_rec_badge", nullptr, kFlags)) {
      ImGui::TextColored(ImVec4(1.0f, 0.34f, 0.25f, 1.0f), "%s", buf);
    }
    ImGui::End();
  }

  void DrawQuickTagPopup(const ImGuiIO& io, const PendingQuickTagInfo& pending, uint16_t pressed) {
    if (!pending.open) {
      active_bm_id_.clear();
      return;
    }
    if (pending.bookmark_id != active_bm_id_) {
      active_bm_id_ = pending.bookmark_id;
      selected_.fill(false);
      if (pending.audio_only) selected_[4] = true;
      cursor_idx_ = pending.audio_only ? 4 : 0;
      note_buf_[0] = '\0';
    }

    // Keyboard 1..7 quick toggle + Enter save / Escape default dismiss.
    for (int i = 0; i < 7; ++i) {
      const ImGuiKey key = static_cast<ImGuiKey>(ImGuiKey_1 + i);
      if (!io.WantTextInput && ImGui::IsKeyPressed(key, false)) {
        selected_[i] = !selected_[i];
        cursor_idx_ = i;
      }
    }
    if ((pressed & kPadDpadUp) != 0u) cursor_idx_ = (cursor_idx_ + 6) % 7;
    if ((pressed & kPadDpadDown) != 0u) cursor_idx_ = (cursor_idx_ + 1) % 7;
    if ((pressed & kPadA) != 0u) selected_[cursor_idx_] = !selected_[cursor_idx_];

    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.16f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.92f);
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoCollapse |
                                        ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::Begin("Quick Tag Bookmark##session_qtag", nullptr, kFlags)) {
      ImGui::Text("%s (%s)", pending.bookmark_id.c_str(),
                  pending.audio_only ? "Audio 10 s" : (pending.deep ? "Deep RE" : "Quick Pair"));
      ImGui::Separator();
      for (int i = 0; i < 7; ++i) {
        const bool hi = (i == cursor_idx_);
        if (hi) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.85f, 0.35f, 1.0f));
        ImGui::Checkbox(kTagLabels[i], &selected_[i]);
        if (hi) ImGui::PopStyleColor();
      }
      ImGui::SetNextItemWidth(340.0f);
      const bool enter_note = ImGui::InputText("Note", note_buf_, sizeof(note_buf_),
                                               ImGuiInputTextFlags_EnterReturnsTrue);
      const bool do_save = enter_note || ImGui::Button("Save (Enter)") ||
                           (!io.WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Enter, false));
      ImGui::SameLine();
      const bool do_esc = ImGui::Button("Skip (Esc)") ||
                          ImGui::IsKeyPressed(ImGuiKey_Escape, false) ||
                          ((pressed & kPadB) != 0u);
      if (do_save) {
        std::vector<std::string> tags;
        for (int i = 0; i < 7; ++i) {
          if (selected_[i]) tags.emplace_back(kTagKeys[i]);
        }
        CommitPendingQuickTag(tags, note_buf_);
      } else if (do_esc) {
        CommitPendingQuickTag({}, "");
      }
    }
    ImGui::End();
  }

  rex::input::InputSystem* input_system_ = nullptr;
  SessionOverlayCallbacks callbacks_;
  uint16_t prev_buttons_ = 0u;
  uint64_t ui_frame_seq_ = 0u;
  std::string active_bm_id_;
  std::array<bool, 7> selected_{};
  int cursor_idx_ = 0;
  char note_buf_[256]{};
};

}  // namespace

std::unique_ptr<rex::ui::ImGuiDialog> CreateSessionOverlay(
    rex::ui::ImGuiDrawer* drawer, rex::input::InputSystem* input_system,
    SessionOverlayCallbacks callbacks) {
  if (!drawer) return nullptr;
  return std::make_unique<SessionOverlayDialog>(drawer, input_system, std::move(callbacks));
}

}  // namespace pinyon_shift::ui
