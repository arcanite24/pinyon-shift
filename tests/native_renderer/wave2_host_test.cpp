// Unit tests & negative controls for Wave 2 host fixes:
// - Item #1: ToD midnight wrap & dynamic auth-lighting tolerance
// - Item #5: Race minimap opponent Horizon Hot Pink tint (0xFF6400F9)
// - Item #7: Cutscene animated-scene probe throttle bypass
// - Item #11: Symmetric stick negation & outer-deadzone saturation
// - Item #12: Non-16:9 native full-screen aspect sizing & 16:9 override
// - Item #14: Title Screen B sign-out disables loading-screen priming hold
// - Item #15: TouchPad physical-gamepad auto-hide & intentional re-show gestures

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>

#include "config/host_config.h"
#include "native_renderer/forzatech_bridge/bridge_probe_throttle.h"
#include "native_renderer/forzatech_bridge/bridge_view_policy.h"
#include "platform/hardware_profile.h"
#include "ui/touch_pad.h"

namespace {

int g_failures = 0;

void Expect(bool cond, const char* msg) {
  if (!cond) {
    std::cerr << "FAIL: " << msg << "\n";
    ++g_failures;
  }
}

// Mirrors NormalizeStickAxis in thirdparty/shiftglue-sdk/src/input/sdl/sdl_input_driver.cpp.
int16_t NormalizeStickAxisContract(int16_t raw, bool invert_y, double outer_dz) {
  int32_t v = invert_y ? -int32_t(raw) : int32_t(raw);
  v = std::clamp(v, -32767, 32767);
  const double odz = std::clamp(outer_dz, 0.0, 0.25);
  if (odz > 0.0) {
    const double norm = double(v) / 32767.0;
    const double scaled = std::clamp(norm / (1.0 - odz), -1.0, 1.0);
    v = int32_t(std::lround(scaled * 32767.0));
    v = std::clamp(v, -32767, 32767);
  }
  return int16_t(v);
}

void TestTodWrapAndTolerance() {
  using namespace pinyon_shift::native_renderer::forzatech_bridge;
  Expect(std::fabs(WrapTimeOfDaySeconds(86450.0f, 45000.0f) - 50.0f) < 1e-3f,
         "ToD wrap >86400 wraps cleanly past midnight");
  Expect(std::fabs(WrapTimeOfDaySeconds(-10.0f, 45000.0f) - 86390.0f) < 1e-3f,
         "ToD wrap negative wraps cleanly into [0, 86400)");
  Expect(std::fabs(WrapTimeOfDaySeconds(86400.0f, 45000.0f) - 0.0f) < 1e-3f,
         "ToD wrap exact 86400 maps to 0");
  Expect(std::fabs(WrapTimeOfDaySeconds(std::numeric_limits<float>::quiet_NaN(), 43200.0f) -
                   43200.0f) < 1e-3f,
         "ToD wrap NaN falls back to last valid ToD");
  Expect(std::fabs(AuthLightingTodToleranceSec(false, 2000.0f) - 300.0f) < 1e-3f,
         "Non-transition auth lighting tolerance stays 300s");
  Expect(std::fabs(AuthLightingTodToleranceSec(true, 1800.0f) - 2700.0f) < 1e-3f,
         "Active ToD transition scales tolerance with |rate| * 1.5");
  Expect(std::fabs(AuthLightingTodToleranceSec(true, 50000.0f) - 18000.0f) < 1e-3f,
         "Active ToD transition tolerance clamps at 18000s");
}

void TestMinimapOpponentColor() {
  using namespace pinyon_shift::native_renderer::forzatech_bridge;
  const uint32_t col = ResolveMinimapCarBlipColorRgba(/*is_traffic=*/false, /*in_race=*/true);
  Expect(col == 0xFF6400F9u, "Race opponent minimap blip must be Horizon Hot Pink 0xFF6400F9");
  Expect(col != 0xFF4AD258u, "Negative control: opponent blip must not be legacy green");
  Expect(ResolveMinimapCarBlipColorRgba(/*is_traffic=*/true, /*in_race=*/true) == 0xE8D8D8D8u,
         "Traffic blip stays neutral grey/white");
  Expect(ResolveMinimapCarBlipColorRgba(/*is_traffic=*/false, /*in_race=*/false) == 0xE8D8D8D8u,
         "Free-roam AI blip stays neutral grey/white");
}

void TestCutsceneAnimProbeBypass() {
  using namespace pinyon_shift::native_renderer::forzatech_bridge;
  const uint64_t t0 = 1'000'000'000ull;
  const uint64_t t_5ms = t0 + 5'000'000ull;
  Expect(!ShouldRefreshAnimSceneProbe(true, t_5ms, t0, 100.0, 200.0, 100.0, 200.0, 317u, 317u,
                                      17u, 17u, 0u, 0u, false, false),
         "Non-cutscene anim probe throttles within 14 ms");
  Expect(ShouldRefreshAnimSceneProbe(true, t_5ms, t0, 100.0, 200.0, 100.0, 200.0, 317u, 317u,
                                     17u, 17u, 0u, 0u, false, true),
         "Cutscene anim probe bypasses 14 ms throttle every frame");
}

void TestStickNegationAndOuterDeadzone() {
  Expect(NormalizeStickAxisContract(0, true, 0.05) == 0,
         "Inverted Y center 0 must stay 0 without -1 drift");
  Expect(NormalizeStickAxisContract(-32768, true, 0.0) == 32767,
         "Inverted Y -32768 clamps symmetrically to +32767");
  Expect(NormalizeStickAxisContract(32767, true, 0.0) == -32767,
         "Inverted Y +32767 maps symmetrically to -32767");
  // Handheld circular gate reaching ~0.92 down (raw = +30145) saturates cleanly past 0.90f (29491).
  const int16_t down_val = NormalizeStickAxisContract(30145, true, 0.05);
  Expect(down_val <= -31700, "5% outer deadzone boosts 0.92 handheld down stick past 0.97");
  // 0.87 physical deflection (raw = +28507) misses TU4's 0.90 threshold without outer_dz,
  // and crosses >0.90 (|val| > 29491) with 5% Android outer_dz.
  Expect(std::abs(NormalizeStickAxisContract(28507, true, 0.0)) < 29491,
         "Negative control: 0.87 stick without outer deadzone stays below 0.90 TU4 threshold");
  Expect(std::abs(NormalizeStickAxisContract(28507, true, 0.05)) > 29491,
         "0.87 stick with 5% Android outer deadzone crosses 0.90 TU4 menu threshold");
}

void TestNon16x9AspectSizing() {
  using namespace pinyon_shift::native_renderer::forzatech_bridge;
  // Astra 16:10 panel (2400x1504) with 0x0 Native Panel + auto -> exact 2400x1504 fill.
  uint32_t w = 0u, h = 0u;
  ResolveNativeOutputAspectSizing(w, h, 2400u, 1504u, "auto");
  Expect(w == 2400u && h == 1504u, "Astra 2400x1504 auto with 0x0 fills full 16:10 panel");

  // Astra 16:10 panel with 1920x1080 target + auto -> expands height to match 16:10 fill.
  w = 1920u;
  h = 1080u;
  ResolveNativeOutputAspectSizing(w, h, 2400u, 1504u, "auto");
  const double astra_ratio = double(w) / double(h);
  Expect(std::fabs(astra_ratio - (2400.0 / 1504.0)) < 0.02,
         "1920x1080 target on 2400x1504 panel in auto mode adapts to 16:10 panel aspect");

  // 20:9 phone (2400x1080) with 1920x1080 target + auto -> widens to 2400x1080.
  w = 1920u;
  h = 1080u;
  ResolveNativeOutputAspectSizing(w, h, 2400u, 1080u, "auto");
  Expect(w == 2400u && h == 1080u,
         "20:9 phone in auto mode expands 1920x1080 target to 2400x1080");

  // Explicit 16:9 letterbox override on 2400x1504 -> 2400x1350.
  w = 0u;
  h = 0u;
  ResolveNativeOutputAspectSizing(w, h, 2400u, 1504u, "16:9");
  Expect(w == 2400u && h == 1350u,
         "Explicit 16:9 aspect override constrains 2400x1504 to 2400x1350");

  // Negative control: 0x0 with no surface falls back to safe even bounds.
  w = 0u;
  h = 0u;
  ResolveNativeOutputAspectSizing(w, h, 0u, 0u, "auto");
  Expect(w >= 640u && h >= 360u && (w % 2u == 0u) && (h % 2u == 0u),
         "Zero-size fallback yields valid even dimensions");
}

void TestTitleScreenSignOutPrimingHold() {
  using namespace pinyon_shift::native_renderer::forzatech_bridge;
  Expect(ShouldHoldLoadingScreenForPriming(true, 0u, true, false),
         "Normal post-decrypt world load holds loading screen for Native priming");
  Expect(!ShouldHoldLoadingScreenForPriming(true, 0u, true, true),
         "Title Screen B sign-out (mode 2) must NOT hold loading screen for priming");
}

void TestTouchPadGamepadAutoHideAndReshow() {
  using pinyon_shift::ui::TouchPad;
  using Action = rex::ui::TouchEvent::Action;
  using Clock = std::chrono::steady_clock;

  auto& pad = TouchPad::Get();
  pad.ResetForTesting();
  int changed_calls = 0;
  pad.SetChangedCallback([&] { ++changed_calls; });

  const auto t0 = Clock::now();
  Expect(!pad.VisibleAt(t0), "TouchPad starts hidden before any touch");

  // First touch shows overlay and presses throttle/A button.
  pad.ProcessTouch(Action::kDown, 1u, 1920.0f * 0.83f, 1080.0f * 0.52f, 1920.0f, 1080.0f, t0);
  Expect(pad.VisibleAt(t0), "TouchPad becomes visible on touch in AUTO mode");
  Expect((pad.State().buttons & rex::input::X_INPUT_GAMEPAD_A) != 0u,
         "TouchPad reports A button while touched");

  // Physical gamepad input immediately hides overlay and clears synthetic input.
  const int before_hide = changed_calls;
  pad.OnGamepadInput();
  Expect(!pad.VisibleAt(t0), "TouchPad hides immediately on physical gamepad input");
  Expect(pad.State().buttons == 0u, "TouchPad clears held buttons on gamepad hide");
  Expect(changed_calls > before_hide, "OnGamepadInput notifies HUD overlay redraw");

  // Negative control: stray single-finger tap does NOT re-show touch controls.
  const auto t1 = t0 + std::chrono::milliseconds(600);
  pad.ProcessTouch(Action::kDown, 2u, 1920.0f * 0.83f, 1080.0f * 0.52f, 1920.0f, 1080.0f, t1);
  pad.ProcessTouch(Action::kUp, 2u, 1920.0f * 0.83f, 1080.0f * 0.52f, 1920.0f, 1080.0f,
                   t1 + std::chrono::milliseconds(40));
  Expect(!pad.VisibleAt(t1 + std::chrono::milliseconds(50)),
         "Negative control: stray single tap must not re-show touch controls after gamepad input");
  Expect(pad.State().buttons == 0u,
         "Negative control: stray single tap must not inject synthetic buttons");

  // Intentional double-tap within 400 ms re-shows touch controls.
  const auto t2 = t1 + std::chrono::milliseconds(1000);
  pad.ProcessTouch(Action::kDown, 3u, 500.0f, 500.0f, 1920.0f, 1080.0f, t2);
  pad.ProcessTouch(Action::kUp, 3u, 500.0f, 500.0f, 1920.0f, 1080.0f,
                   t2 + std::chrono::milliseconds(30));
  pad.ProcessTouch(Action::kDown, 4u, 500.0f, 500.0f, 1920.0f, 1080.0f,
                   t2 + std::chrono::milliseconds(200));
  Expect(pad.VisibleAt(t2 + std::chrono::milliseconds(200)),
         "Double-tap within 400 ms re-shows touch controls");

  // Hide again, then verify two-finger touch re-shows.
  pad.OnGamepadInput();
  Expect(!pad.VisibleAt(t2 + std::chrono::milliseconds(300)), "Gamepad hides again");
  const auto t3 = t2 + std::chrono::milliseconds(1000);
  pad.ProcessTouch(Action::kDown, 5u, 400.0f, 400.0f, 1920.0f, 1080.0f, t3);
  Expect(!pad.VisibleAt(t3), "First finger alone does not re-show");
  pad.ProcessTouch(Action::kDown, 6u, 800.0f, 400.0f, 1920.0f, 1080.0f,
                   t3 + std::chrono::milliseconds(20));
  Expect(pad.VisibleAt(t3 + std::chrono::milliseconds(20)),
         "Two-finger touch re-shows touch controls");

  // Hide again, then verify >= 250 ms hold re-shows.
  pad.OnGamepadInput();
  const auto t4 = t3 + std::chrono::milliseconds(1000);
  pad.ProcessTouch(Action::kDown, 7u, 400.0f, 400.0f, 1920.0f, 1080.0f, t4);
  pad.ProcessTouch(Action::kMove, 7u, 402.0f, 400.0f, 1920.0f, 1080.0f,
                   t4 + std::chrono::milliseconds(100));
  Expect(!pad.VisibleAt(t4 + std::chrono::milliseconds(100)), "100 ms hold does not re-show");
  pad.ProcessTouch(Action::kMove, 7u, 402.0f, 400.0f, 1920.0f, 1080.0f,
                   t4 + std::chrono::milliseconds(260));
  Expect(pad.VisibleAt(t4 + std::chrono::milliseconds(260)), ">=250 ms hold re-shows");

  // Mode::kOn ignores OnGamepadInput; Mode::kOff stays hidden.
  pad.SetMode(TouchPad::Mode::kOn);
  pad.OnGamepadInput();
  Expect(pad.VisibleAt(t4 + std::chrono::milliseconds(300)), "Mode::kOn ignores gamepad auto-hide");
  pad.SetMode(TouchPad::Mode::kOff);
  pad.ProcessTouch(Action::kDown, 8u, 500.0f, 500.0f, 1920.0f, 1080.0f,
                   t4 + std::chrono::milliseconds(400));
  Expect(!pad.VisibleAt(t4 + std::chrono::milliseconds(400)), "Mode::kOff stays hidden on touch");
  pad.SetChangedCallback(nullptr);
  pad.ResetForTesting();
}

void TestAndroid8EliteHardwareDefaults() {
  using pinyon_shift::config::HostConfig;
  using pinyon_shift::platform::ApplyRecommendedDefaultsIfUnset;
  using pinyon_shift::platform::HardwareGpuInfo;
  using pinyon_shift::platform::HardwareTier;
  using pinyon_shift::platform::RecommendHardwarePreset;

  HardwareGpuInfo stock{};
  stock.is_android = true;
  stock.device_name = "Adreno (TM) 830";
  const auto preset = RecommendHardwarePreset(stock);
  Expect(preset.tier == HardwareTier::kAndroidFlagship8Elite,
         "Adreno (TM) 830 classifies as kAndroidFlagship8Elite");
  Expect(preset.tier_id == "android_8elite", "8 Elite tier_id is android_8elite");

  HardwareGpuInfo turnip{};
  turnip.is_android = true;
  turnip.device_name = "Turnip Adreno (TM) 830";
  Expect(RecommendHardwarePreset(turnip).tier == HardwareTier::kAndroidFlagship8Elite,
         "Turnip Adreno (TM) 830 classifies as kAndroidFlagship8Elite");

  auto find_val = [&](std::string_view key) -> std::string {
    for (const auto& [k, v] : preset.settings) {
      if (k == key) return v;
    }
    return {};
  };
  Expect(find_val("pinyon_shift_native_target_width") == "0",
         "8 Elite uses native panel target width (0)");
  Expect(find_val("pinyon_shift_native_target_height") == "0",
         "8 Elite uses native panel target height (0)");
  Expect(find_val("pinyon_shift_native_aspect") == "\"auto\"",
         "8 Elite defaults to full-screen auto aspect");
  Expect(find_val("present_effect") == "\"sgsr2\"", "8 Elite defaults to SGSR 2");
  Expect(find_val("present_fsr_quality_mode") == "\"auto\"",
         "8 Elite sets present_fsr_quality_mode=auto so 80% scale is honored");
  Expect(find_val("pinyon_shift_native_render_scale_pct") == "80",
         "8 Elite defaults to 80% internal scale for high-DPI 60fps headroom");
  Expect(find_val("pinyon_shift_native_renderer_quality") == "3",
         "8 Elite defaults to Ultra quality (3)");
  Expect(find_val("pinyon_shift_native_vrs") == "false", "8 Elite disables VRS");

  // Fresh install (config_created=true): overrides legacy DefaultConfigText() bilinear -> sgsr2.
  const auto tmp_dir =
      std::filesystem::temp_directory_path() / "pinyon_shift_wave2_8elite_profile_test";
  std::error_code ec;
  std::filesystem::remove_all(tmp_dir, ec);
  std::filesystem::create_directories(tmp_dir, ec);
  {
    const auto cfg_path = tmp_dir / "fresh.toml";
    {
      std::ofstream out(cfg_path, std::ios::binary | std::ios::trunc);
      out << "pinyon_shift_config_schema = 31\n"
             "present_effect = \"bilinear\"\n"
             "swap_post_effect = \"none\"\n"
             "pinyon_shift_fh1_render_fps_limit = 60\n";
    }
    HostConfig cfg(cfg_path);
    const size_t applied = ApplyRecommendedDefaultsIfUnset(preset, cfg, /*config_created=*/true);
    Expect(applied == preset.settings.size(),
           "Fresh 8 Elite install applies all recommended preset defaults");
    HostConfig reloaded(cfg_path);
    Expect(reloaded.Load(), "Fresh 8 Elite config reloads cleanly");
    Expect(reloaded.Get("present_effect").value_or("") == "sgsr2",
           "Fresh 8 Elite config writes present_effect=sgsr2");
    Expect(reloaded.Get("present_fsr_quality_mode").value_or("") == "auto",
           "Fresh 8 Elite config writes present_fsr_quality_mode=auto");
    Expect(reloaded.Get("pinyon_shift_native_render_scale_pct").value_or("") == "80",
           "Fresh 8 Elite config writes render_scale_pct=80");
  }

  // Upgrade from 0.5.1 (config_created=false, legacy present_effect="bilinear", no native key):
  // upgrades legacy bilinear -> sgsr2, while preserving explicit user choices like "taa".
  {
    const auto upgrade_path = tmp_dir / "upgrade_051.toml";
    {
      std::ofstream out(upgrade_path, std::ios::binary | std::ios::trunc);
      out << "pinyon_shift_config_schema = 31\n"
             "present_effect = \"bilinear\"\n"
             "swap_post_effect = \"none\"\n";
    }
    HostConfig cfg(upgrade_path);
    const size_t applied = ApplyRecommendedDefaultsIfUnset(preset, cfg, /*config_created=*/false);
    Expect(applied > 0, "0.5.1 upgrade applies missing Native 8 Elite defaults");
    HostConfig reloaded(upgrade_path);
    Expect(reloaded.Load(), "0.5.1 upgraded config reloads cleanly");
    Expect(reloaded.Get("present_effect").value_or("") == "sgsr2",
           "0.5.1 upgrade promotes legacy bilinear default to sgsr2");
    Expect(reloaded.Get("pinyon_shift_native_render_scale_pct").value_or("") == "80",
           "0.5.1 upgrade writes render_scale_pct=80");
  }
  {
    const auto user_path = tmp_dir / "user_custom.toml";
    {
      std::ofstream out(user_path, std::ios::binary | std::ios::trunc);
      out << "pinyon_shift_config_schema = 31\n"
             "pinyon_shift_native_renderer = \"native\"\n"
             "present_effect = \"taa\"\n"
             "pinyon_shift_native_render_scale_pct = 100\n";
    }
    HostConfig cfg(user_path);
    (void)ApplyRecommendedDefaultsIfUnset(preset, cfg, /*config_created=*/false);
    HostConfig reloaded(user_path);
    Expect(reloaded.Load(), "User-custom config reloads cleanly");
    Expect(reloaded.Get("present_effect").value_or("") == "taa",
           "Negative control: existing user present_effect=taa is never overwritten");
    Expect(reloaded.Get("pinyon_shift_native_render_scale_pct").value_or("") == "100",
           "Negative control: existing user render_scale_pct=100 is never overwritten");
  }
  std::filesystem::remove_all(tmp_dir, ec);
}

}  // namespace

int main() {
  TestTodWrapAndTolerance();
  TestMinimapOpponentColor();
  TestCutsceneAnimProbeBypass();
  TestStickNegationAndOuterDeadzone();
  TestNon16x9AspectSizing();
  TestTitleScreenSignOutPrimingHold();
  TestTouchPadGamepadAutoHideAndReshow();
  TestAndroid8EliteHardwareDefaults();

  if (g_failures != 0) {
    std::cerr << g_failures << " Wave 2 host check(s) failed\n";
    return 1;
  }
  std::cout << "All Wave 2 host tests passed.\n";
  return 0;
}
