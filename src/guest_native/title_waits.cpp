// Title waits that spin (#431).
//
// The render thread's frame function (sub_8259F3E8, v4 sub_826164D0) returns
// early when the simulation has no new frame for it, after rebuilding the
// gamma ramp, reading the time and calling SleepEx(0, TRUE) (the wrapper
// sub_82A6D7D8, v4 sub_82B2A848). The host returns from a zero alertable sleep
// at once, so while the render thread waits for the simulation it runs that
// path back to back: on the Odin it then retired six times the instructions
// of a run without the wait, mostly clock reads, guest memcpy and the gamma
// path. With pinyon_shift_render_idle_sleep_us above zero (200 by default), a
// sleep from that call site first waits that long on a host timer (Windows'
// own alertable SleepEx cannot sleep under a millisecond), then runs the
// original, which delivers any APC that arrived meanwhile, so the title's
// view of the call is unchanged. In-run A/B on the Odin (fh1-race-sustained, 30 fps limit):
// the render thread's CPU fell from 477-839 to 242-253 ms a second, other
// threads unchanged, and frames over 40 ms from 8-13 to 3-4 a run.
//
// The replacement never handles a call itself: it always returns false, so
// guest_native.summary counts every call of the wrapper as declined.

#include <atomic>
#include <bit>
#include <chrono>
#include <cstdint>
#if defined(_M_X64) || defined(__x86_64__)
#include <immintrin.h>
#endif

#include <rex/cs_scheduler.h>
#include <rex/cvar.h>
#include <rex/ppc/context.h>
#include <rex/system/xmemory.h>
#include <rex/thread.h>

#include "fh1_guest_address.h"
#include "guest_native/guest_native.h"
#include "guest_native/render_profile.h"

REXCVAR_DEFINE_UINT32(pinyon_shift_render_idle_sleep_us, 25, "Pinyon Shift",
                      "Microseconds the render thread sleeps when it has no new frame to "
                      "draw, instead of yielding and polling again (#431; 0 = the title's own "
                      "spin; <500 = sub-quantum wait with instant guest frame-ready wake on desktop)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace pinyon_shift::guest_native {
namespace {

// Return address of the render frame's idle SleepEx(0, TRUE).
constexpr uint32_t kRenderIdleReturn =
    pinyon_shift::fh1::kTitleUpdateV4 ? 0x82616CD4u : 0x8259FBECu;

inline uint32_t LoadGuestBe32Acquire(const uint8_t* base, uint32_t address) {
  const uint8_t* ptr = base + address + rex::memory::detail::PhysicalHostOffset(address);
  const auto* a = reinterpret_cast<const std::atomic<uint32_t>*>(ptr);
  return std::byteswap(a->load(std::memory_order_acquire));
}

inline uint32_t GuestQueueDepth(const uint8_t* base, uint32_t queue_addr) {
  // TU4 sub_82424B38(r24): *(r24 + 60) != 0 ? 1 : *(r24 + 128).
  if (LoadGuestBe32Acquire(base, queue_addr + 60u) != 0u) return 1u;
  return LoadGuestBe32Acquire(base, queue_addr + 128u);
}

inline bool GuestQueueReady(const uint8_t* base, uint32_t queue_addr, uint32_t last_rendered,
                            uint32_t mode_flag) {
  // TU4 sub_82CC9430(r24): *(r24 + 120) is the published sim frame counter.
  if (LoadGuestBe32Acquire(base, queue_addr + 120u) <= last_rendered) return false;
  if (mode_flag == 2u) {
    return GuestQueueDepth(base, queue_addr) != 0u;
  }
  return true;
}

bool SleepIdle(PPCContext& ctx, uint8_t* base) {
  const uint32_t sleep_us = REXCVAR_GET(pinyon_shift_render_idle_sleep_us);
  if (sleep_us && ctx.r3.u32 == 0 && static_cast<uint32_t>(ctx.lr) == kRenderIdleReturn) {
    const auto t0 = std::chrono::steady_clock::now();
    auto& prof = GetRenderProfileCounters();
    bool woke_early = false;
    const uint32_t r31 = ctx.r31.u32;
    const uint32_t r24 = ctx.r24.u32;
    const bool can_poll = pinyon_shift::fh1::kTitleUpdateV4 && base && r31 >= 0x10000u &&
                          r24 == r31 + 2520u && r31 < 0xDFFFE000u && ((r31 & 3u) == 0u);
    const uint32_t last_rendered = can_poll ? LoadGuestBe32Acquire(base, r31 + 2380u) : 0u;
    const uint32_t mode_flag = can_poll ? LoadGuestBe32Acquire(base, r31 + 3248u) : 0u;
    bool b38_empty = false;
    if (can_poll) {
      if (prof.tu4_render_queue_addr.load(std::memory_order_relaxed) != r24) {
        prof.tu4_render_queue_addr.store(r24, std::memory_order_relaxed);
      }
      if (prof.tu4_render_queue_mode.load(std::memory_order_relaxed) != mode_flag) {
        prof.tu4_render_queue_mode.store(mode_flag, std::memory_order_relaxed);
      }
      const uint32_t qd = GuestQueueDepth(base, r24);
      prof.queue_depth_sum.fetch_add(qd, std::memory_order_relaxed);
      prof.queue_depth_samples.fetch_add(1u, std::memory_order_relaxed);
      if (ctx.r22.u32 <= last_rendered) {
        prof.sleep_r22_misses.fetch_add(1u, std::memory_order_relaxed);
      } else {
        prof.sleep_b38_misses.fetch_add(1u, std::memory_order_relaxed);
        b38_empty = (mode_flag == 2u && qd == 0u);
      }
    }
    if (b38_empty) {
      OnRenderQueueEmpty();
    }
    if (rex::cs_scheduler::InActor()) {
      rex::cs_scheduler::Sleep(uint64_t(sleep_us) * 1000);
    } else if (sleep_us >= 500u) {
      rex::thread::WaitUntil(t0 + std::chrono::microseconds(sleep_us));
    } else {
#if defined(__ANDROID__) || defined(__aarch64__)
      // Android/Linux clock_nanosleep has ~50 us resolution (unlike Windows
      // SetWaitableTimer's 542 us floor). Never busy-spin a prime ARM64 core for
      // 500 us per call (which burns ~14.8 ms/frame and preempts CaptureGuestScene
      // + main sim threads); do a brief yield poll then real timed WaitUntil.
      constexpr uint32_t kShortSpinChecks = 16u;
      for (uint32_t i = 0u; i < kShortSpinChecks; ++i) {
        if (can_poll && GuestQueueReady(base, r24, last_rendered, mode_flag)) {
          woke_early = true;
          break;
        }
#if defined(__aarch64__)
        asm volatile("yield" ::: "memory");
#endif
      }
      if (!woke_early) {
        const uint32_t wait_us = std::clamp(sleep_us, 100u, 500u);
        rex::thread::WaitUntil(t0 + std::chrono::microseconds(wait_us));
        if (can_poll && GuestQueueReady(base, r24, last_rendered, mode_flag)) {
          woke_early = true;
        }
      }
#else
      // Windows SetWaitableTimer floors to ~542 us even for 25 us requests.
      // Poll the exact TU4 published-frame counter with _mm_pause() up to 500 us
      // (then return to SleepEx(0, TRUE) for APC delivery) so render wakes in <1 us.
      constexpr uint32_t kCapUs = 500u;
      const auto deadline = t0 + std::chrono::microseconds(kCapUs);
      uint32_t spins = 0u;
      while (true) {
        if (can_poll && GuestQueueReady(base, r24, last_rendered, mode_flag)) {
          woke_early = true;
          break;
        }
        if (((++spins) & 63u) == 0u && std::chrono::steady_clock::now() >= deadline) {
          break;
        }
#if defined(_M_X64) || defined(__x86_64__)
        _mm_pause();
#endif
      }
#endif
      if (woke_early) prof.sleep_wakes.fetch_add(1u, std::memory_order_relaxed);
    }
    prof.sleep_calls.fetch_add(1u, std::memory_order_relaxed);
    prof.sleep_ns.fetch_add(
        uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                     std::chrono::steady_clock::now() - t0)
                     .count()),
        std::memory_order_relaxed);
  }
  return false;
}

bool SleepEnabled() { return REXCVAR_GET(pinyon_shift_render_idle_sleep_us) != 0; }

Replacement sleep_replacement = {
    .name = "title.sleep_ex",
    .guest_address = pinyon_shift::fh1::kTitleUpdateV4 ? 0x82B2A848u : 0x82A6D7D8u,
    .guest_code_size = 56,
    .guest_code_fnv1a = 0x55426CA58921F8BEull,
    .returns = kReturnR3,
    .enabled = SleepEnabled,
    .native = SleepIdle,
    .written = nullptr,
};

}  // namespace
}  // namespace pinyon_shift::guest_native

PINYON_GUEST_NATIVE(82A6D7D8, 82B2A848, ::pinyon_shift::guest_native::sleep_replacement)
