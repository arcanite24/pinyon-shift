#include <cassert>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>

#include <rex/cvar.h>

#include "cheats.h"
#include "cheats_locations.h"
#include "pinyon_shift_diagnostics.h"

namespace pinyon_shift::diagnostics {
void RecordEvent(std::string_view, std::initializer_list<Field>) {}
}  // namespace pinyon_shift::diagnostics

namespace {

void Set(std::string_view name, std::string_view value) {
  assert(rex::cvar::SetFlagByName(name, value));
}

std::string ReadSourceFile(const char* relative_path) {
  std::ifstream in(relative_path);
  if (!in.is_open()) {
    // Support running from build/bin directory.
    std::string up = std::string("../../../") + relative_path;
    in.open(up);
  }
  assert(in.is_open());
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

}  // namespace

int main() {
  using namespace pinyon_shift::cheats;

  // 1. Default-on & hot-reload contract (NO profile isolation, NO restart).
  const auto* cheats_flag = rex::cvar::GetFlagInfo("pinyon_shift_cheats");
  assert(cheats_flag != nullptr);
  assert(cheats_flag->lifecycle == rex::cvar::Lifecycle::kHotReload);
  assert(Requested());
  assert(Enabled());  // Must be enabled WITHOUT calling SetProfileIsolated().

  // 2. Verify all new hot-reload toggles are hot-reloadable and default off.
  for (const char* name : {"cheat_no_damage", "cheat_always_clean", "cheat_endless_skill_chain",
                           "cheat_freeze_ai_cars", "cheat_freeze_player_car"}) {
    const auto* info = rex::cvar::GetFlagInfo(name);
    assert(info != nullptr);
    assert(info->lifecycle == rex::cvar::Lifecycle::kHotReload);
  }
  assert(!NoDamage() && !AlwaysClean() && !EndlessSkillChain() && !FreezeAiCars() &&
         !FreezePlayerCar());

  // 3. Toggle cheats on and verify Active() + clamping.
  Set("cheat_time_scale", "1.5");
  Set("cheat_no_damage", "true");
  Set("cheat_always_clean", "true");
  Set("cheat_endless_skill_chain", "true");
  Set("cheat_freeze_ai_cars", "true");
  Set("cheat_freeze_player_car", "true");
  assert(std::fabs(TimeScale() - 1.5) < 1e-6);
  assert(NoDamage() && AlwaysClean() && EndlessSkillChain() && FreezeAiCars() &&
         FreezePlayerCar());
  const std::string active = Active();
  assert(active.find("time_scale=1.50") != std::string::npos);
  assert(active.find("no_damage") != std::string::npos);
  assert(active.find("always_clean") != std::string::npos);
  assert(active.find("endless_skill_chain") != std::string::npos);
  assert(active.find("freeze_ai_cars") != std::string::npos);
  assert(active.find("freeze_player_car") != std::string::npos);

  // 4. Value clamps & safety on live action queues.
  assert(RequestAddFame(50'000'000u));
  assert(FamePending());
  assert(TakePendingFame() == 10'000'000u);  // Clamped to safe ceiling.
  assert(!FamePending());
  assert(!RequestAddFame(0u));  // Zero rejected.

  assert(RequestSetWristbandLevel(99u));
  assert(WristbandPending());
  const auto wb_high = TakePendingWristbandLevel();
  assert(wb_high && *wb_high == 8u);
  assert(RequestSetWristbandLevel(0u));
  const auto wb_low = TakePendingWristbandLevel();
  assert(wb_low && *wb_low == 1u);

  assert(RequestSkillChainBoost(5'000'000, 99.0f));
  assert(SkillChainBoostPending());
  const auto sk = TakePendingSkillChainBoost();
  assert(sk && sk->add_points == 1'000'000 && std::fabs(sk->min_multiplier - 10.0f) < 1e-5f);
  assert(!RequestSkillChainBoost(100, std::numeric_limits<float>::quiet_NaN()));

  assert(RequestVehicleAction(VehicleAction::kSpeedBoost, 999.0f));
  assert(VehicleActionPending());
  const auto va_hi = TakePendingVehicleAction();
  assert(va_hi && va_hi->action == VehicleAction::kSpeedBoost &&
         std::fabs(va_hi->param - 80.0f) < 1e-5f);
  assert(!RequestVehicleAction(VehicleAction::kSpeedBoost, std::numeric_limits<float>::infinity()));

  // 5. Time of day stepping wraps cleanly [0, 24).
  Set("cheat_time_of_day", "-1.0");
  assert(std::fabs(StepTimeOfDay(1.0) - 13.0) < 1e-5);
  assert(std::fabs(StepTimeOfDay(12.0) - 1.0) < 1e-5);
  assert(std::fabs(StepTimeOfDay(-2.0) - 23.0) < 1e-5);

  // 6. ResetAllCheats returns every toggle/queue to stock while leaving cheats enabled.
  assert(RequestAddFame(5000u));
  assert(RequestSetWristbandLevel(4u));
  ResetAllCheats();
  assert(Enabled());
  assert(std::fabs(TimeScale() - 1.0) < 1e-6);
  assert(TimeOfDaySeconds() < 0.0);
  assert(DayLengthMinutes() == 0.0);
  assert(!FreeCamera() && !AnyCarInEvents() && !FastTravelAnywhere());
  assert(!NoDamage() && !AlwaysClean() && !EndlessSkillChain() && !FreezeAiCars() &&
         !FreezePlayerCar());
  assert(!FamePending() && !WristbandPending() && !SkillChainBoostPending() &&
         !VehicleActionPending());
  assert(Active().empty());

  // 7. NEGATIVE CONTROL: Turning pinyon_shift_cheats=false disables everything live.
  Set("cheat_time_scale", "2.0");
  Set("cheat_no_damage", "true");
  Set("cheat_freeze_ai_cars", "true");
  Set("pinyon_shift_cheats", "false");
  assert(!Enabled());
  assert(std::fabs(TimeScale() - 1.0) < 1e-6);
  assert(!NoDamage() && !FreezeAiCars());
  assert(!RequestAddFame(5000u));
  assert(!RequestSetWristbandLevel(5u));
  assert(!RequestSkillChainBoost(10000, 3.0f));
  assert(!RequestVehicleAction(VehicleAction::kRepairAndWash));
  assert(StepTimeOfDay(1.0) < 0.0);
  // Re-enable cleanly.
  Set("pinyon_shift_cheats", "true");
  assert(Enabled());
  ResetAllCheats();

  // 8. Retail Colorado landmark & Barn Find coordinate tables sanity checks.
  assert(kColoradoLandmarks.size() == 10u);
  for (const auto& lm : kColoradoLandmarks) {
    assert(!lm.label.empty());
    assert(ValidDestination(lm.point));
    assert(std::fabs(lm.point[0]) < 12000.0f && std::fabs(lm.point[2]) < 12000.0f);
    assert(lm.point[1] >= -50.0f && lm.point[1] <= 1000.0f);
  }
  assert(kBarnFindLocations.size() == 9u);
  for (const auto& barn : kBarnFindLocations) {
    assert(!barn.label.empty());
    assert(ValidDestination(barn.point));
    assert(std::fabs(barn.point[0]) < 12000.0f && std::fabs(barn.point[2]) < 12000.0f);
    assert(barn.point[1] >= -50.0f && barn.point[1] <= 1000.0f);
  }

  // 9. Source regression guards: no dual-profile redirection for cheats, no
  // restart-required flag for cheats, no separate TRAINER root row, no duplicate
  // bind_achievements cvar override, and strict CCarPresentation vtable + physical
  // GPU voxel guard in RepairCar.
  const std::string app_src = ReadSourceFile("src/pinyon_shift_app.cpp");
  assert(app_src.find("bool isolated_profile = pinyon_shift::cheats::Requested()") ==
         std::string::npos);
  assert(app_src.find("host_config_->Get(\"pinyon_shift_cheats\")") == std::string::npos);
  assert(app_src.find("RegisterBind(\"bind_cheats\"") != std::string::npos);
  assert(app_src.find("RegisterBind(\"bind_achievements\",") == std::string::npos);
  assert(app_src.find("RegisterBind(\"bind_achievements_menu\", \"Shift+F7\"") !=
         std::string::npos);

  const std::string actions_src = ReadSourceFile("src/cheats_actions.cpp");
  assert(actions_src.find("kCarPresentationBaseVtable = 0x82255BFCu") != std::string::npos);
  assert(actions_src.find("kCarPresentationSubVtable = 0x82003A6Cu") != std::string::npos);
  assert(actions_src.find("kXboxPhysicalGpuBase = 0xA0000000u") != std::string::npos);
  assert(actions_src.find("IsVerifiedCarPresentationVtable") != std::string::npos);
  assert(actions_src.find("ResolveVerifiedCarModel") != std::string::npos);

  const std::string menu_src = ReadSourceFile("src/ui/settings_menu.cpp");
  const size_t needs_restart_pos = menu_src.find("bool NeedsRestart(");
  assert(needs_restart_pos != std::string::npos);
  const size_t needs_restart_end = menu_src.find("}\n", needs_restart_pos);
  assert(needs_restart_end != std::string::npos);
  const std::string needs_restart_fn =
      menu_src.substr(needs_restart_pos, needs_restart_end - needs_restart_pos);
  assert(needs_restart_fn.find("pinyon_shift_cheats") == std::string::npos);
  assert(menu_src.find("row.label = \"TRAINER\";") == std::string::npos);
  assert(menu_src.find("MODDED PROFILE") == std::string::npos);
  assert(menu_src.find("SEPARATE MODDED PROFILE") == std::string::npos);

  std::puts("cheats rework tests passed");
  return 0;
}
