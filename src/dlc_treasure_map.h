#pragma once

namespace pinyon_shift::dlc {

// The Treasure Map add-on (pinyon_shift_dlc_treasure_map). Called once per
// title frame (frame.tick, before the guest tasks run): while the setting is
// on, queues a check twice a second that runs the title's own Treasure Map
// reveal once free roam's collectibles are live and not all revealed yet.
void UpdateTreasureMap();

// Whether the world's game mode object exists: sub_828BC9D8 (collectibles
// live) reads it through sub_824878D0 without a check, and while the title
// loads or leaves free roam it is null, so a host call then reads guest 0x38
// and stops the game. True when a call is safe.
bool GameModeReady();

// Invalidates cached ownership state after a profile decrypt/load so the next
// check verifies the newly loaded profile against the activity manager.
void InvalidateTreasureMap();

// Scopes a thread-local readable-page cache across GameModeReady() and DLC
// pointer walks so repeated checks within one tick do not re-query the OS.
struct ScopedReadablePageCache {
  ScopedReadablePageCache();
  ~ScopedReadablePageCache();
  ScopedReadablePageCache(const ScopedReadablePageCache&) = delete;
  ScopedReadablePageCache& operator=(const ScopedReadablePageCache&) = delete;
};

}  // namespace pinyon_shift::dlc
