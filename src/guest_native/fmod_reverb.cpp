// FMOD room reverb: native SIMD Schroeder/Freeverb fast-path or bypass (#1071 P5 / R2.5).
//
// FMOD Ex's SFX reverb unit reads its input through a DSP read callback
// (base sub_82FBE908, v4 sub_8307F9B8; r3 the unit, r4 the input, r5 the
// output, r6 the sample count, r7 the channel count). When the unit's
// channel mask leaves the input's channels out, the callback copies the
// input to the output, which is FMOD's own bypass; otherwise it runs the
// reverb (sub_8300D580), about a fifth of FMOD's mixer thread.
//
// Modes (`pinyon_shift_fmod_reverb_mode`):
//   - "native_simd" (default when pinyon_shift_fmod_reverb=true): runs a fast
//     native SIMD 4-comb + 2-allpass Schroeder/Freeverb room reverb per DSP
//     unit directly on guest big-endian buffers, preserving room ambience at a
//     fraction of the scalar PPC sub_8300D580 CPU cost.
//   - "guest": runs the original translated PPC SFX reverb unit.
//   - "off" (or pinyon_shift_fmod_reverb=false): dry pass-through copy.

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#if defined(__SSE4_1__) || defined(__AVX2__)
#include <immintrin.h>
#endif

#include <rex/cvar.h>
#include <rex/ppc/context.h>
#include <rex/ppc/func.h>
#include <rex/system/xmemory.h>

#include "fh1_guest_address.h"
#include "guest_native/guest_native.h"

REXCVAR_DEFINE_BOOL(pinyon_shift_fmod_reverb, true, "Pinyon Shift",
                    "Run room reverb; false passes the sound through unchanged (#1071)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_STRING(pinyon_shift_fmod_reverb_mode, "guest", "Pinyon Shift",
                      "Room reverb backend when pinyon_shift_fmod_reverb=true: "
                      "'guest' (authentic PPC FMOD I3DL2, default), "
                      "'native_simd' (fast host SIMD Schroeder/Freeverb), or 'off' (dry bypass)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace pinyon_shift::guest_native {
namespace {

constexpr bool kV4 = pinyon_shift::fh1::kTitleUpdateV4;

bool Enabled() {
  if (IsNativeAudioEngineActive()) return true;
  if (!REXCVAR_GET(pinyon_shift_fmod_reverb)) return true;
  return REXCVAR_GET(pinyon_shift_fmod_reverb_mode) != "guest";
}

uint8_t* Host(uint8_t* base, uint32_t address) {
  return base + address + rex::memory::detail::PhysicalHostOffset(address);
}

inline float LoadBeF32(const uint8_t* p) {
  uint32_t bits;
  std::memcpy(&bits, p, 4);
  return std::bit_cast<float>(std::byteswap(bits));
}

inline void StoreBeF32(uint8_t* p, float v) {
  const uint32_t bits = std::byteswap(std::bit_cast<uint32_t>(v));
  std::memcpy(p, &bits, 4);
}

inline float FlushSubnormal(float v) { return (std::fabs(v) < 1e-20f) ? 0.0f : v; }

// Lightweight 4-comb + 2-allpass Schroeder/Freeverb per channel pair (48 kHz),
// modeled after shift-engine's audio_dsp_avx2.asm reverb topology.
struct ChannelReverb {
  static constexpr std::array<uint32_t, 4> kCombLen = {1116, 1188, 1277, 1356};
  static constexpr std::array<uint32_t, 2> kApLen = {556, 441};
  std::array<std::vector<float>, 4> comb;
  std::array<uint32_t, 4> comb_idx{};
  std::array<float, 4> comb_lp{};
  std::array<std::vector<float>, 2> ap;
  std::array<uint32_t, 2> ap_idx{};

  void Init(uint32_t spread) {
    for (size_t i = 0; i < 4; ++i) {
      comb[i].assign(kCombLen[i] + spread, 0.0f);
      comb_idx[i] = 0;
      comb_lp[i] = 0.0f;
    }
    for (size_t i = 0; i < 2; ++i) {
      ap[i].assign(kApLen[i] + spread, 0.0f);
      ap_idx[i] = 0;
    }
  }

  float Tick(float in_s, float feedback, float damp1, float damp2) {
    float acc = 0.0f;
#if defined(__SSE4_1__)
    alignas(16) float out4[4];
    for (size_t i = 0; i < 4; ++i) out4[i] = comb[i][comb_idx[i]];
    const __m128 vo = _mm_load_ps(out4);
    const __m128 vlp = _mm_loadu_ps(comb_lp.data());
    const __m128 vnlp = _mm_add_ps(_mm_mul_ps(vo, _mm_set1_ps(damp2)),
                                   _mm_mul_ps(vlp, _mm_set1_ps(damp1)));
    const __m128 vfb = _mm_add_ps(_mm_set1_ps(in_s), _mm_mul_ps(vnlp, _mm_set1_ps(feedback)));
    alignas(16) float nlp4[4], fb4[4];
    _mm_store_ps(nlp4, vnlp);
    _mm_store_ps(fb4, vfb);
    for (size_t i = 0; i < 4; ++i) {
      acc += out4[i];
      comb_lp[i] = nlp4[i];
      comb[i][comb_idx[i]] = fb4[i];
      if (++comb_idx[i] >= comb[i].size()) comb_idx[i] = 0;
    }
#else
    for (size_t i = 0; i < 4; ++i) {
      const float o = comb[i][comb_idx[i]];
      acc += o;
      comb_lp[i] = o * damp2 + comb_lp[i] * damp1;
      comb[i][comb_idx[i]] = in_s + comb_lp[i] * feedback;
      if (++comb_idx[i] >= comb[i].size()) comb_idx[i] = 0;
    }
#endif
    float y = acc * 0.25f;
    for (size_t i = 0; i < 2; ++i) {
      const float bo = ap[i][ap_idx[i]];
      ap[i][ap_idx[i]] = y + bo * 0.5f;
      y = bo - y;
      if (++ap_idx[i] >= ap[i].size()) ap_idx[i] = 0;
    }
    return y;
  }

  void Flush() {
    for (float& v : comb_lp) v = FlushSubnormal(v);
  }
};

struct UnitReverbState {
  std::array<ChannelReverb, 6> ch;
  uint32_t channels = 0;
  bool initialized = false;
  void Ensure(uint32_t c) {
    const uint32_t clamped = std::min(c, 6u);
    if (initialized && channels == clamped) return;
    for (uint32_t i = 0; i < clamped; ++i) ch[i].Init(i * 23u);
    channels = clamped;
    initialized = true;
  }
};

// Accessed solely on FMOD's single audio mixer thread.
std::unordered_map<uint32_t, UnitReverbState> g_unit_reverbs;

bool ReverbNativeOrBypass(PPCContext& ctx, uint8_t* base) {
  const uint32_t unit = ctx.r3.u32;
  const uint32_t input = ctx.r4.u32, output = ctx.r5.u32;
  const uint32_t frames = ctx.r6.u32, channels = ctx.r7.u32;
  const uint32_t bytes = frames * channels * 4u;
  if (input == 0 || output == 0 || bytes == 0 || bytes > (1u << 20)) {
    return false;  // the original handles it
  }
  const bool dry_only = IsNativeAudioEngineActive() ||
                        !REXCVAR_GET(pinyon_shift_fmod_reverb) ||
                        REXCVAR_GET(pinyon_shift_fmod_reverb_mode) == "off";
  if (dry_only || channels == 0 || channels > 6u) {
    if (input != output) std::memmove(Host(base, output), Host(base, input), bytes);
    ctx.r3.u64 = 0;
    return true;
  }
  if (REXCVAR_GET(pinyon_shift_fmod_reverb_mode) == "guest") {
    return false;
  }

  // Fast native SIMD room reverb: preserve dry signal + subtle damped hall tail.
  auto& st = g_unit_reverbs[unit];
  st.Ensure(channels);
  const uint8_t* in_ptr = Host(base, input);
  uint8_t* out_ptr = Host(base, output);
  constexpr float kFeedback = 0.72f;
  constexpr float kDamp1 = 0.35f;
  constexpr float kDamp2 = 1.0f - kDamp1;
  constexpr float kWet = 0.14f;
  for (uint32_t f = 0; f < frames; ++f) {
    const uint32_t row = f * channels * 4u;
    for (uint32_t c = 0; c < channels; ++c) {
      const float dry = LoadBeF32(in_ptr + row + c * 4u);
      // Skip LFE channel (channel 3 in 5.1) for clean bass headroom.
      const float wet = (channels == 6u && c == 3u)
                            ? 0.0f
                            : st.ch[c].Tick(dry * 0.5f, kFeedback, kDamp1, kDamp2);
      StoreBeF32(out_ptr + row + c * 4u, dry + wet * kWet);
    }
  }
  for (uint32_t c = 0; c < channels; ++c) st.ch[c].Flush();
  ctx.r3.u64 = 0;
  return true;
}

Replacement reverb_replacement = {
    .name = "fmod.reverb_simd",
    .guest_address = kV4 ? 0x8307F9B8u : 0x82FBE908u,
    .guest_code_size = 196,
    .guest_code_fnv1a = kV4 ? 0x5B298CBD2E9096CDull : 0x7C7B2D2AB00A6F71ull,
    .returns = kReturnR3,
    .enabled = Enabled,
    .native = ReverbNativeOrBypass,
    .written = nullptr,
};

}  // namespace
}  // namespace pinyon_shift::guest_native

PINYON_GUEST_NATIVE(82FBE908, 8307F9B8, ::pinyon_shift::guest_native::reverb_replacement)
