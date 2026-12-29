#pragma once

namespace pinyon_shift::cheats {

// Executes queued live cheats (Fame, Wristband, Skill Chain, Vehicle Actions)
// and active continuous cheats (No Damage, Always Clean, Endless Skill Chain,
// Freeze AI Cars, Freeze Player Car) safely on the guest thread. Zero cost
// when nothing is active or queued.
void UpdateLiveActions();

}  // namespace pinyon_shift::cheats
