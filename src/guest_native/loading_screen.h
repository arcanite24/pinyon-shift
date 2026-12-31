#pragma once

#include <cstdint>
#include <functional>

namespace pinyon_shift::guest_native {

// Tracks whether the guest's loading screen ("PLEASE WAIT" with a tip,
// base 0x825A2CB8 / v4 0x8261A100) has been shown since gameplay last resumed.
bool IsLoadingScreenActive();
uint64_t LoadingScreenShownSeq();
void ClearLoadingScreenActive();
bool IsUiMgrLoadingScreenActive();
// Tracks whether CMainTitleScreen::SignOut (TU4 sub_828538D0) is currently
// showing a mode-2 sign-out loading screen so priming hold never stalls it.
void SetTitleSignOutActive(bool active);
bool IsTitleSignOutActive();
// Invoked synchronously on the guest thread as soon as a loading screen shows,
// so presentation can lock to 16:9 letterbox/pillarbox with zero frame lag.
void SetLoadingScreenShownCallback(std::function<void()> callback);

}  // namespace pinyon_shift::guest_native
