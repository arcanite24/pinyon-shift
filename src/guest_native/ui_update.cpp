// User interface update at a lower rate (#1071 P3).
//
// The simulation thread updates the user interface once a frame through
// CUserInterface4's update slot (base sub_82E71F90, v4 sub_82F339E0;
// slot 48 in the base vtable, 51 in v4). It takes the frame time in f1 and
// walks the scene manager, the custom controls (the minimap renderer and
// its symbol layers, the HUD stackers) and the HUD. Profiles put it at
// about 40 % of the simulation thread outside physics, on the desktop, the
// Deck and the Odin.
//
// pinyon_shift_ui_update_interval N > 1 runs that update on one frame in N
// and skips the others, passing the skipped frames' time to the next update
// so animations and timers keep their speed. The HUD then moves at 1/N of
// the frame rate.
//
// The custom renderer controls (CCustomRendererCtrl slot 20, base
// sub_827DAA40, v4 sub_8288D9C0; the minimap is one) submit their drawing
// every frame from inside the update, and a frame without that submission
// shows garbage where the minimap goes. The submission reads only the
// control's own fields, so on skipped frames each control seen in the last
// full update is submitted again on its own.
//
// Measured with in-run A/B on fh1-race-sustained: one frame in two took
// 0.46 and 0.70 ms of CPU a frame off the simulation thread on the Steam
// Deck LCD (2026-11-13), so it is the default on Linux; on the Odin 2
// Portal (v4) the change was within noise (-0.16 +- 1.06 ms) and Android
// and the other platforms keep every frame. SETTINGS > GRAPHICS > HUD
// UPDATES sets it.

#include <array>
#include <cstdint>

#include <rex/cvar.h>
#include <rex/input/input_system.h>
#include <rex/platform.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>

#include "diagnostics/cpu_profiler.h"
#include "fh1_guest_address.h"
#include "guest_native/guest_native.h"
#include "guest_native/render_profile.h"
#include "native_renderer/forzatech_bridge/forzatech_bridge.h"
#include "native_renderer/ui4_bridge/ui4_passive_hooks.h"
#include "pinyon_shift_runtime_hooks.h"

REXCVAR_DEFINE_UINT32(pinyon_shift_ui_update_interval,
                      REX_PLATFORM_LINUX && !REX_PLATFORM_ANDROID ? 2 : 1, "Pinyon Shift",
                      "Run the user interface update on one frame in N, carrying the "
                      "skipped frames' time; custom renderer controls such as the minimap "
                      "still draw every frame (#1071; 1 = every frame)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(pinyon_shift_ui_update_max_hz,
                      (REX_PLATFORM_LINUX && !REX_PLATFORM_ANDROID) ? 30 : 60, "Pinyon Shift",
                      "Cap CUserInterface4 per-frame update rate in Hz when running at high "
                      "frame rates (0 = uncapped; default 60 Hz saves ~1 ms/frame during 144 fps "
                      "driving with instant wake on any controller button press)")
    .range(0, 240)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

#if defined(PINYON_SHIFT_TITLE_UPDATE_V4) && PINYON_SHIFT_TITLE_UPDATE_V4
extern "C" REX_FUNC(__imp__sub_8288D9C0);
#define PINYON_CUSTOM_RENDERER_SUBMIT __imp__sub_8288D9C0
#else
extern "C" REX_FUNC(__imp__sub_827DAA40);
#define PINYON_CUSTOM_RENDERER_SUBMIT __imp__sub_827DAA40
#endif

namespace pinyon_shift::guest_native {
namespace {

constexpr bool kV4 = pinyon_shift::fh1::kTitleUpdateV4;

uint32_t Interval() { return REXCVAR_GET(pinyon_shift_ui_update_interval); }
uint32_t MaxHz() { return REXCVAR_GET(pinyon_shift_ui_update_max_hz); }
bool Enabled() {
  return Interval() > 1 || MaxHz() > 0 ||
         pinyon_shift::native_renderer::forzatech_bridge::IsNativeFullBypassActive();
}

// Only the simulation thread runs the update and the controls' submissions.
constexpr size_t kMaxControls = 16;
struct State {
  uint32_t ui_object = 0;
  uint32_t skipped = 0;
  double carried = 0.0;
  uint16_t last_buttons = 0u;
  // Controls submitted during the last full update, and the one running.
  std::array<uint32_t, kMaxControls> controls{};
  size_t control_count = 0;
  std::array<uint32_t, kMaxControls> recording{};
  size_t recording_count = 0;
  bool recording_open = false;
};
State state;

void CloseRecording() {
  if (!state.recording_open) return;
  state.recording_open = false;
  state.controls = state.recording;
  state.control_count = state.recording_count;
}

bool UiUpdateNative(PPCContext& ctx, uint8_t* base) {
  CloseRecording();
  if (ctx.r3.u32 != state.ui_object) {
    state = State{};
    state.ui_object = ctx.r3.u32;
  }
  const uint32_t explicit_interval = Interval();
  const uint32_t max_hz = MaxHz();
  const double dt = ctx.f1.f64;
  uint16_t cur_buttons = 0u;
  if (auto* input = rex::input::InputSystem::Live()) {
    rex::input::X_INPUT_STATE st{};
    if (input->GetState(0u, &st) == 0u) {
      cur_buttons |= static_cast<uint16_t>(st.gamepad.buttons);
    }
    for (uint32_t port = 0u; port < 4u; ++port) {
      rex::input::X_INPUT_STATE pad{};
      if (input->GetHostPadState(port, &pad) == 0u) {
        cur_buttons |= static_cast<uint16_t>(pad.gamepad.buttons);
      }
    }
  }
  const bool button_activity = (cur_buttons != state.last_buttons);
  state.last_buttons = cur_buttons;
  const bool pure_driving =
      pinyon_shift::native_renderer::forzatech_bridge::IsNativePureDrivingActive();
  const bool stage4_hud =
      pinyon_shift::native_renderer::forzatech_bridge::IsNativeFullBypassActive();
  const bool native_ui4_elide =
      pinyon_shift::native_renderer::ui4_bridge::Ui4PassiveBridge::Instance()
          .IsNativeElideEnabled();
  // Determine whether this frame should skip the full UI4 tree walk:
  // Only allow skipping during pure driving with no controller button edge so menus
  // (Garage Upgrades, Autoshow, Pause, Map, Pre-Race) never drop rising-edge inputs,
  // and desktop max_hz=0 runs smoothly every frame without Period-3 CPU sawtooth.
  bool should_skip = false;
  if (native_ui4_elide) {
    if (pure_driving && !PinyonShiftIsNarrowView() && !button_activity) {
      if (explicit_interval > 1) {
        should_skip = (state.skipped + 1) < explicit_interval;
      } else if (max_hz > 0 && dt > 0.0 && dt < 0.05) {
        const double min_period = 0.92 / double(max_hz);
        should_skip = (state.carried + dt) < min_period && state.skipped < 7;
      }
    }
  } else if (stage4_hud && pure_driving && !PinyonShiftIsNarrowView() && !button_activity &&
             dt > 0.0 && dt < 0.05) {
    // During Stage 4 native driving HUD, keep guest UI4 tree walk at ~60 Hz
    // (<= 16 ms steps so Anark prompt Hide/Show timelines and [X] event activations
    // never miss a callback or hit CUserInterface4::Update's max_dt clamp, while
    // CustomRendererNative still skips minimap Xenos submissions).
    // Allow up to 7 skips so unlocked 250-500 FPS stays smoothly at ~60 Hz instead of bursting every 5th frame.
    should_skip = (state.carried + dt) < 0.015 && state.skipped < 7;
  } else if (state.control_count != 0 && !button_activity) {
    if (explicit_interval > 1) {
      should_skip = (state.skipped + 1) < explicit_interval;
    } else if (max_hz > 0 && !PinyonShiftIsNarrowView() && dt > 0.0 && dt < 0.05) {
      const double min_period = 0.92 / double(max_hz);
      should_skip = (state.carried + dt) < min_period && state.skipped < 3;
    }
  }
  if (should_skip) {
    GetRenderProfileCounters().ui_skip_calls.fetch_add(1u, std::memory_order_relaxed);
    ++state.skipped;
    state.carried += dt;
    if (!stage4_hud) {
      for (size_t i = 0; i < state.control_count; ++i) {
        PPCContext call = ctx;
        call.r3.u64 = state.controls[i];
        PINYON_CUSTOM_RENDERER_SUBMIT(call, base);
      }
    }
    return true;  // the rest of the update waits for the next full frame
  }
  GetRenderProfileCounters().ui_full_calls.fetch_add(1u, std::memory_order_relaxed);
  // A full update with the summed time; it records the custom renderers.
  ctx.f1.f64 += state.carried;
  state.skipped = 0;
  state.carried = 0.0;
  state.recording_count = 0;
  state.recording_open = true;
  return false;
}

bool CustomRendererNative(PPCContext& ctx, uint8_t* /*base*/) {
  if (state.recording_open && state.recording_count < kMaxControls) {
    const uint32_t control = ctx.r3.u32;
    bool seen = false;
    for (size_t i = 0; i < state.recording_count; ++i) seen |= state.recording[i] == control;
    if (!seen) state.recording[state.recording_count++] = control;
  }
  if (pinyon_shift::native_renderer::forzatech_bridge::IsNativeFullBypassActive() &&
      !pinyon_shift::native_renderer::ui4_bridge::Ui4PassiveBridge::Instance()
           .IsNativeElideEnabled()) {
    return true;  // Stage 4 legacy minimap owns HUD; skip guest CCustomRendererCtrl submit.
  }
  return false;  // the original submits
}

Replacement ui_update_replacement = {
    .name = "ui.update_interval",
    .guest_address = kV4 ? 0x82F339E0u : 0x82E71F90u,
    .guest_code_size = 600,
    .guest_code_fnv1a = kV4 ? 0x5499AF7A40111290ull : 0xAB8CF47AA2608B06ull,
    .returns = kReturnNone,
    .enabled = Enabled,
    .native = UiUpdateNative,
    .written = nullptr,
    .verify = nullptr,
    .cpu_prof_stage = static_cast<uint8_t>(diagnostics::CpuStage::kUiUpdate) + 1u,
};

Replacement custom_renderer_replacement = {
    .name = "ui.custom_renderer_submit",
    .guest_address = kV4 ? 0x8288D9C0u : 0x827DAA40u,
    .guest_code_size = 120,
    .guest_code_fnv1a = kV4 ? 0x44E26E5ACB2F9309ull : 0xDF155EEDEFAB4D59ull,
    .returns = kReturnNone,
    .enabled = Enabled,
    .native = CustomRendererNative,
    .written = nullptr,
    .verify = nullptr,
    .cpu_prof_stage = static_cast<uint8_t>(diagnostics::CpuStage::kUiUpdate) + 1u,
};

}  // namespace
}  // namespace pinyon_shift::guest_native

PINYON_GUEST_NATIVE(82E71F90, 82F339E0, ::pinyon_shift::guest_native::ui_update_replacement)
PINYON_GUEST_NATIVE(827DAA40, 8288D9C0, ::pinyon_shift::guest_native::custom_renderer_replacement)
