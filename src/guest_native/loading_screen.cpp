// The loading screen's minimum time on screen (docs/CONSOLE_ERA_RESEARCH.md,
// "Loading screen minimum time").
//
// When the title shows its tip loading screen ("PLEASE WAIT" with a tip), the
// renderer's show method (base sub_825A2CB8, v4 sub_8261A100) sets a deadline
// at renderer +2088: the render stopwatch plus a minimum time on screen
// (float +2072; 1 s from the title screen to free roam, 3 s into an event).
// The main thread's load step yields until the render frame clears that
// deadline (-1.0), so a load that finishes early still waits it out. On a disc
// the load took longer than the minimum anyway; from a modern drive it is
// pure waiting: 1.0 s of the 1.56 s title-to-free-roam load and 2.9 s of the
// 4.6 s car-select-to-race load on multivac.
//
// With pinyon_shift_loading_screen_minimum off (the default), this wrapper
// runs the title's show method and then clears the deadline, as the render
// frame would once it passed. The loading screen still appears and fades as
// before; it leaves when loading is done.

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <utility>

#include <rex/cvar.h>
#include <rex/memory.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>

#include "fh1_guest_address.h"
#include "guest_native/guest_native.h"
#include "guest_native/loading_screen.h"
#include "native_renderer/forzatech_bridge/forzatech_bridge.h"

REXCVAR_DEFINE_BOOL(pinyon_shift_loading_screen_minimum, false, "Pinyon Shift",
                    "Keep the console's minimum time on screen for loading screens (1 s from "
                    "the title, 3 s into events) even when loading finished sooner")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(pinyon_shift_skip_copyright_screen, true, "Pinyon Shift",
                    "Skip the boot copyright and legal disclaimer screen (P_STA_Disclaimer.xds)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

extern "C" REX_FUNC(PINYON_GUEST_NATIVE_JOIN(__imp__sub_, PINYON_GUEST_NATIVE_PICK(825A2CB8,
                                                                                  8261A100)));
extern "C" REX_FUNC(PINYON_GUEST_NATIVE_JOIN(__imp__sub_, PINYON_GUEST_NATIVE_PICK(82593488,
                                                                                  8260A010)));

namespace pinyon_shift::guest_native {
namespace {

constexpr uint32_t kMinTimeOffset = 2072;
constexpr uint32_t kDeadlineOffset = 2088;
// -1.0 as a double: the render frame's "no deadline" value.
constexpr uint64_t kNoDeadline = 0xBFF0000000000000ull;
// CLoadingScreen::m_bShowBootDisclaimer (read by sub_82614678, cleared by
// sub_8260A010 when the disclaimer path at 0x8330C7E4 is empty).
constexpr uint32_t kDisclaimerActiveOffset = 3292;
// TU4 sub_82703B10 return address into CLoadingScreen::Show (sub_8261A100).
constexpr uint32_t kTu4UiMgrShowCallerLr = 0x82703E08u;

std::atomic<bool> g_loading_screen_active{false};
std::atomic<bool> g_loading_from_ui_mgr{false};
std::atomic<bool> g_title_signout_active{false};
std::atomic<uint64_t> g_loading_screen_seq{0};
std::mutex g_loading_cb_mutex;
std::function<void()> g_loading_shown_callback;

void NotifyLoadingScreenShown() {
  g_loading_screen_seq.fetch_add(1, std::memory_order_acq_rel);
  g_loading_screen_active.store(true, std::memory_order_release);
  std::function<void()> cb;
  {
    std::lock_guard lock(g_loading_cb_mutex);
    cb = g_loading_shown_callback;
  }
  if (cb) cb();
}

bool SkipMinimum() { return !REXCVAR_GET(pinyon_shift_loading_screen_minimum); }

bool ShowWithoutMinimum(PPCContext& ctx, uint8_t* base) {
  const uint32_t renderer = ctx.r3.u32;
  const uint32_t caller_lr = uint32_t(ctx.lr);
  PINYON_GUEST_NATIVE_JOIN(__imp__sub_, PINYON_GUEST_NATIVE_PICK(825A2CB8, 8261A100))(ctx, base);
  const bool from_ui_mgr =
      pinyon_shift::fh1::kTitleUpdateV4 && (caller_lr == kTu4UiMgrShowCallerLr);
  float min_time_sec = 0.0f;
  if (renderer != 0u) {
    const uint32_t raw_min = *rex::memory::GuestPtr<rex::be_u32*>(base, renderer + kMinTimeOffset);
    std::memcpy(&min_time_sec, &raw_min, sizeof(min_time_sec));
  }
  // TU4 sub_82703B10 mode 2 (called from CMainTitleScreen::SignOut sub_828538D0 ->
  // sub_8274B6B0(this, 2)) sets min_time_sec = 3.0f for the "Signing out / Please Wait"
  // modal overlay while no world is loading. Never extend its deadline for Native priming,
  // and clear save_decrypted_ so the next sign-in re-primes cleanly.
  const bool is_ui_signout =
      from_ui_mgr && std::isfinite(min_time_sec) && (min_time_sec > 2.5f);
  g_loading_from_ui_mgr.store(from_ui_mgr, std::memory_order_release);
  g_title_signout_active.store(is_ui_signout, std::memory_order_release);
  if (is_ui_signout) {
    pinyon_shift::native_renderer::forzatech_bridge::NotifySignOut();
  }
  NotifyLoadingScreenShown();
  if (!is_ui_signout && !g_title_signout_active.load(std::memory_order_acquire) &&
      pinyon_shift::native_renderer::forzatech_bridge::ShouldHoldLoadingScreenForPriming()) {
    // Extend the title->freeroam deadline by +14.0 s (15.0 s total, matching outer_cap) so
    // cold ForzaTech init + world priming (including Android/handhelds and save-spawn teleports)
    // finishes completely behind the retail loading screen; MaybeReleaseHeldLoadingScreen clears
    // kDeadlineOffset to -1.0 immediately on the frame scene_primed_ is confirmed.
    auto* deadline_ptr = rex::memory::GuestPtr<rex::be_u64*>(base, renderer + kDeadlineOffset);
    const uint64_t raw = *deadline_ptr;
    double d = 0.0;
    std::memcpy(&d, &raw, sizeof(d));
    if (d > 0.0 && d < 1e9) {
      d += 14.0;
      uint64_t ext = 0;
      std::memcpy(&ext, &d, sizeof(ext));
      *deadline_ptr = ext;
    }
    pinyon_shift::native_renderer::forzatech_bridge::RegisterLoadingScreenDeadline(renderer);
    return true;
  }
  *rex::memory::GuestPtr<rex::be_u64*>(base, renderer + kDeadlineOffset) = kNoDeadline;
  return true;
}

Replacement show_replacement = {
    .name = "render.loading_screen_minimum",
    .guest_address = pinyon_shift::fh1::kTitleUpdateV4 ? 0x8261A100u : 0x825A2CB8u,
    .guest_code_size = 132,
    .guest_code_fnv1a =
        pinyon_shift::fh1::kTitleUpdateV4 ? 0x7C862F9DA1C4E754ull : 0x5A8E7E38487214B2ull,
    .returns = kReturnNone,
    .enabled = SkipMinimum,
    .native = ShowWithoutMinimum,
    .written = nullptr,
};

bool SkipCopyrightScreenEnabled() {
  return REXCVAR_GET(pinyon_shift_skip_copyright_screen);
}

// Mirrors sub_8260A010's own empty-path early-out: clear the disclaimer active
// flag at renderer +3292 without loading P_STA_Disclaimer.xds.
bool SkipBootDisclaimer(PPCContext& ctx, uint8_t* base) {
  if (ctx.r3.u32 != 0u) {
    *rex::memory::GuestPtr<uint8_t*>(base, ctx.r3.u32 + kDisclaimerActiveOffset) = 0u;
  }
  return true;
}

Replacement boot_disclaimer_replacement = {
    .name = "render.boot_disclaimer",
    .guest_address = pinyon_shift::fh1::kTitleUpdateV4 ? 0x8260A010u : 0x82593488u,
    .guest_code_size = 44,
    .guest_code_fnv1a = 0xAC5A2BCF85AFFAD2ull,
    .returns = kReturnNone,
    .enabled = SkipCopyrightScreenEnabled,
    .native = SkipBootDisclaimer,
    .written = nullptr,
};

}  // namespace

bool IsLoadingScreenActive() {
  return g_loading_screen_active.load(std::memory_order_acquire);
}

uint64_t LoadingScreenShownSeq() {
  return g_loading_screen_seq.load(std::memory_order_acquire);
}

void ClearLoadingScreenActive() {
  g_loading_screen_active.store(false, std::memory_order_release);
  g_loading_from_ui_mgr.store(false, std::memory_order_release);
  g_title_signout_active.store(false, std::memory_order_release);
}

bool IsUiMgrLoadingScreenActive() {
  return g_loading_from_ui_mgr.load(std::memory_order_acquire);
}

void SetTitleSignOutActive(bool active) {
  g_title_signout_active.store(active, std::memory_order_release);
}

bool IsTitleSignOutActive() {
  return g_title_signout_active.load(std::memory_order_acquire);
}

void SetLoadingScreenShownCallback(std::function<void()> callback) {
  std::lock_guard lock(g_loading_cb_mutex);
  g_loading_shown_callback = std::move(callback);
}

}  // namespace pinyon_shift::guest_native

PINYON_GUEST_NATIVE(825A2CB8, 8261A100, ::pinyon_shift::guest_native::show_replacement)
PINYON_GUEST_NATIVE(82593488, 8260A010, ::pinyon_shift::guest_native::boot_disclaimer_replacement)
