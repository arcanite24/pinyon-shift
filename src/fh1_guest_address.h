#pragma once

#include <cstdint>

// FH1 TU4 (0.0.4.10) is the single required target executable.
// Legacy base-disc addresses passed to FH1_ADDR(base) are translated at compile
// time to their verified TU4 virtual addresses via fh1_v4_addresses.inc; any
// unmapped address fails to compile. New TU4 code should use verified TU4
// virtual addresses directly.

namespace pinyon_shift::fh1 {

struct GuestAddressPair {
  uint32_t base;
  uint32_t v4;
};

inline constexpr GuestAddressPair kV4GuestAddresses[] = {
#include "fh1_v4_addresses.inc"
};

consteval uint32_t GuestAddress(uint32_t base) {
  for (const auto& pair : kV4GuestAddresses) {
    if (pair.base == base) return pair.v4;
  }
  throw "guest address has no verified TU4 mapping";
}

inline constexpr bool kTitleUpdateV4 = true;

// Native TU4 input actions that resume from the pause menu.
inline constexpr uint32_t kResumeActionBack = 96;
inline constexpr uint32_t kResumeActionStart = 104;

}  // namespace pinyon_shift::fh1

#define FH1_ADDR(base) (::pinyon_shift::fh1::GuestAddress(base))
