#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace pinyon_shift::cheats {

// Unified cheats system. Enabled by default and hot-reloadable without
// restarting or redirecting to a separate profile (automatic Save Backups
// protect the player's save before mutations).
bool Enabled();

// Whether the player has cheats enabled (config file or command line).
bool Requested();
// This exact one-shot recovery selects the isolated profile without enabling cheats.
inline constexpr std::string_view kCarRecoveryFields = "Main/CareerCar=0";
bool CarRecoveryRequested();
// Called when the title is running on an isolated profile (for mods or explicit
// one-shot car recovery while cheats are disabled).
void SetProfileIsolated();

// The factor applied to the title's gameplay delta, 1 when cheats are off.
double TimeScale();

// The time of day the trainer holds, in seconds since midnight, or a negative
// value when it leaves the title's clock alone (cheat_time_of_day).
double TimeOfDaySeconds();

// How long a day lasts (cheat_day_length_minutes, #483): minutes per
// 24 game hours, kLocalClock to follow this PC's clock, or 0 to leave the
// title's own rate. A held time of day wins over it.
constexpr double kLocalClock = -1.0;
double DayLengthMinutes();

// Whether the cameras should be the title's free camera (cheat_free_camera).
bool FreeCamera();

// Whether events ignore their car restrictions (cheat_any_car_events): each
// event loads without its make, year and other EventRestrictions limits, and
// without the limit its class (Events.TargetClass) adds to them.
bool AnyCarInEvents();
bool FastTravelAnywhere();

// Continuous live vehicle, skill, and AI toggles (all zero-cost when off).
bool NoDamage();
bool AlwaysClean();
bool EndlessSkillChain();
bool FreezeAiCars();
bool FreezePlayerCar();

// Live one-shot vehicle actions executed safely on the guest thread.
enum class VehicleAction {
  kRepairAndWash,
  kSpeedBoost,   // param = forward impulse in m/s (clamped to [5, 80])
  kInstantStop,
  kFlipUnstick,
};

struct VehicleActionRequest {
  VehicleAction action = VehicleAction::kRepairAndWash;
  float param = 0.0f;
};

bool RequestVehicleAction(VehicleAction action, float param = 0.0f);
std::optional<VehicleActionRequest> TakePendingVehicleAction();
bool VehicleActionPending();

// Live Popularity / Fame addition via CFameManager (clamped to [1, 10,000,000]).
bool RequestAddFame(uint32_t amount);
uint32_t TakePendingFame();
void ReturnPendingFame(uint32_t amount);
bool FamePending();

// Live Wristband Level update via profile CValueTree (clamped to [1, 8]).
bool RequestSetWristbandLevel(uint32_t level);
std::optional<uint32_t> TakePendingWristbandLevel();
void ReturnPendingWristbandLevel(uint32_t level);
bool WristbandPending();

// Live Skill Chain boost via CRaceFeatComponent.
struct SkillChainBoostRequest {
  int32_t add_points = 0;
  float min_multiplier = 1.0f;
};

bool RequestSkillChainBoost(int32_t add_points, float min_multiplier);
std::optional<SkillChainBoostRequest> TakePendingSkillChainBoost();
bool SkillChainBoostPending();

// Steps cheat_time_of_day by delta_hours (wrapping 0..24; seeds at 12:00 if running).
// Returns the new held hour, or -1.0 if cheats are disabled.
double StepTimeOfDay(double delta_hours);

// Resets all active cheat toggles, overrides, and pending queues back to stock
// defaults while keeping pinyon_shift_cheats enabled.
void ResetAllCheats();

// The cheats currently changing the game, as "name=value" pairs separated by
// commas ("" when none), for diagnostics and save metadata.
std::string Active();

// The save editor (NP-8.3): when the title has just decrypted a profile,
// sets its credits to cheat_set_credits (once; -1 leaves them), for a value
// chosen before the profile loaded. The title's own saves then keep it.
// The exact car-recovery edit is also allowed with cheats off, after isolation.
void EditLoadedProfile(uint8_t* body, size_t size);

// Live credits: cheat_set_credits changed while the game runs, and the
// cheats menu's additions, wait here until the running title's profile takes
// them through its own setter (the runtime hooks' frame task).
struct CreditsChange {
  int64_t set = -1;  // the balance to set first, or -1
  int64_t add = 0;   // then added to the balance
};
// Adds `amount` credits to the balance (with cheats on), at once when the
// profile is loaded, else as soon as it is.
void AddCredits(int32_t amount);
// Whether a change waits; cheap, for every frame.
bool CreditsPending();
// Takes the waiting change; ReturnCredits puts it back, ahead of any change
// made since, when the profile cannot take it yet.
CreditsChange TakeCredits();
void ReturnCredits(const CreditsChange& change);
// Called on the title's main thread once its setter took `change`, with the
// balance before and after: logs it and clears a live cheat_set_credits.
void CreditsApplied(const CreditsChange& change, uint32_t previous, uint32_t value);
// Called (on a guest thread) after a one-shot edit or a live credits set was
// applied, with the setting to clear so it does not apply again at the next
// start.
void SetAppliedCallback(std::function<void(std::string_view setting)> callback);

// Logs cheat.changed events for the settings the cheats menu changes; call once
// at startup.
void InstallChangeLog();

}  // namespace pinyon_shift::cheats
