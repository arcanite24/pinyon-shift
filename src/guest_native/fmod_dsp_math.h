#pragma once

// Host math of the native FMOD ParamEQ twin (NEAR_NATIVE_RESEARCH NN-4.3),
// kept free of guest state so tools/fmod-dsp-test can check it on its own.
//
// It comes from a published design and the contract in site/findings
// (threads.toml "FMOD ParamEQ (six-channel biquad)"), never from the
// executable: the peaking-EQ biquad of R. Bristow-Johnson's "Cookbook
// formulae for audio EQ biquad filter coefficients", in direct form I.

#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(__SSE4_1__) || defined(__AVX2__)
#include <immintrin.h>
#elif defined(__ARM_NEON) || defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace pinyon_shift::guest_native::fmod_dsp {

// ---- Peaking EQ -----------------------------------------------------------

// Direct-form coefficients before normalisation: y = (b.x - a1 y1 - a2 y2) / a0.
struct Biquad {
  float b0, b1, b2, a0, a1, a2;
};

// The same filter divided through by a0: y = b.x - a1 y1 - a2 y2.
struct BiquadNorm {
  float b0, b1, b2, a1, a2;
};

struct PeakingEq {
  Biquad raw;       // as the unit stores them
  BiquadNorm norm;  // as the twin runs them (normalised in double)
};

// The cookbook's peaking EQ for FMOD's ParamEQ parameters: the centre in Hz,
// the bandwidth used as 1/Q and the gain used as the cookbook's A (so the
// centre is boosted or cut by gain squared).
inline PeakingEq DesignPeakingEqBoth(double centre, double bandwidth, double gain, double rate) {
  constexpr double kPi = 3.14159265358979323846;
  const double w0 = 2.0 * kPi * centre / rate;
  const double alpha = std::sin(w0) * bandwidth / 2.0;  // sin(w0) / (2 Q)
  const double cos_w0 = std::cos(w0);
  const double b0 = 1.0 + alpha * gain, b1 = -2.0 * cos_w0, b2 = 1.0 - alpha * gain;
  const double a0 = 1.0 + alpha / gain, a1 = -2.0 * cos_w0, a2 = 1.0 - alpha / gain;
  return {{float(b0), float(b1), float(b2), float(a0), float(a1), float(a2)},
          {float(b0 / a0), float(b1 / a0), float(b2 / a0), float(a1 / a0), float(a2 / a0)}};
}
inline Biquad DesignPeakingEq(double centre, double bandwidth, double gain, double rate) {
  return DesignPeakingEqBoth(centre, bandwidth, gain, rate).raw;
}

struct BiquadHistory {
  float x1, x2, y1, y2;
};

// Filters `frames` samples of one channel, `stride` floats apart.
inline void RunBiquad(const Biquad& c, BiquadHistory& h, const float* in, float* out,
                      size_t frames, size_t stride) {
  const float inv_a0 = 1.0f / c.a0;
  float x1 = h.x1, x2 = h.x2, y1 = h.y1, y2 = h.y2;
  for (size_t f = 0; f < frames; ++f) {
    const float x0 = in[f * stride];
    const float y0 = (c.b0 * x0 + c.b1 * x1 + c.b2 * x2 - c.a1 * y1 - c.a2 * y2) * inv_a0;
    out[f * stride] = y0;
    x2 = x1;
    x1 = x0;
    y2 = y1;
    y1 = y0;
  }
  // Keep a decayed tail out of the subnormal range (about -400 dB).
  auto flush = [](float v) { return std::fabs(v) < 1e-20f ? 0.0f : v; };
  h = {flush(x1), flush(x2), flush(y1), flush(y2)};
}

// ---- Big-endian float buffers (guest memory) --------------------------------

inline float LoadBE(const uint8_t* p) {
  uint32_t bits;
  std::memcpy(&bits, p, 4);
  return std::bit_cast<float>(std::byteswap(bits));
}
inline void StoreBE(uint8_t* p, float value) {
  const uint32_t bits = std::byteswap(std::bit_cast<uint32_t>(value));
  std::memcpy(p, &bits, 4);
}

// Keeps a decayed filter tail out of the subnormal range (about -400 dB).
inline float FlushTiny(float v) { return std::fabs(v) < 1e-20f ? 0.0f : v; }

// All C channels of an interleaved big-endian block through one filter, frame
// by frame so the channels' recursions overlap. `in` may equal `out`.
template <int C>
inline void RunBiquadsBE(const BiquadNorm& c, BiquadHistory* h, const uint8_t* in, uint8_t* out,
                         size_t frames) {
#if defined(__AVX2__) && defined(__FMA__)
  if constexpr (C == 6 || C == 8) {
    const __m256i bswap = _mm256_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12, 3,
                                           2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    const __m256 vb0 = _mm256_set1_ps(c.b0);
    const __m256 vb1 = _mm256_set1_ps(c.b1);
    const __m256 vb2 = _mm256_set1_ps(c.b2);
    const __m256 va1 = _mm256_set1_ps(c.a1);
    const __m256 va2 = _mm256_set1_ps(c.a2);
    alignas(32) float sx1[8]{}, sx2[8]{}, sy1[8]{}, sy2[8]{};
    for (int ch = 0; ch < C; ++ch) {
      sx1[ch] = h[ch].x1, sx2[ch] = h[ch].x2, sy1[ch] = h[ch].y1, sy2[ch] = h[ch].y2;
    }
    __m256 x1 = _mm256_load_ps(sx1), x2 = _mm256_load_ps(sx2);
    __m256 y1 = _mm256_load_ps(sy1), y2 = _mm256_load_ps(sy2);
    for (size_t f = 0; f < frames; ++f) {
      __m256i raw;
      if constexpr (C == 8) {
        raw = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(in + f * 32));
      } else {
        const __m128i lo = _mm_loadu_si128(reinterpret_cast<const __m128i*>(in + f * 24));
        const __m128i hi = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(in + f * 24 + 16));
        raw = _mm256_set_m128i(hi, lo);
      }
      const __m256 x0 = _mm256_castsi256_ps(_mm256_shuffle_epi8(raw, bswap));
      __m256 acc = _mm256_add_ps(_mm256_mul_ps(vb0, x0), _mm256_mul_ps(vb1, x1));
      acc = _mm256_add_ps(acc, _mm256_mul_ps(vb2, x2));
      acc = _mm256_sub_ps(acc, _mm256_mul_ps(va2, y2));
      const __m256 y0 = _mm256_sub_ps(acc, _mm256_mul_ps(va1, y1));
      x2 = x1, x1 = x0, y2 = y1, y1 = y0;
      const __m256i swapped = _mm256_shuffle_epi8(_mm256_castps_si256(y0), bswap);
      if constexpr (C == 8) {
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(out + f * 32), swapped);
      } else {
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out + f * 24), _mm256_castsi256_si128(swapped));
        _mm_storel_epi64(reinterpret_cast<__m128i*>(out + f * 24 + 16),
                         _mm256_extracti128_si256(swapped, 1));
      }
    }
    _mm256_store_ps(sx1, x1), _mm256_store_ps(sx2, x2);
    _mm256_store_ps(sy1, y1), _mm256_store_ps(sy2, y2);
    for (int ch = 0; ch < C; ++ch) {
      h[ch] = {FlushTiny(sx1[ch]), FlushTiny(sx2[ch]), FlushTiny(sy1[ch]), FlushTiny(sy2[ch])};
    }
    return;
  }
#endif
#if defined(__SSE4_1__)
  if constexpr (C == 2 || C == 6 || C == 8) {
    const __m128i bswap = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    const __m128 vb0 = _mm_set1_ps(c.b0);
    const __m128 vb1 = _mm_set1_ps(c.b1);
    const __m128 vb2 = _mm_set1_ps(c.b2);
    const __m128 va1 = _mm_set1_ps(c.a1);
    const __m128 va2 = _mm_set1_ps(c.a2);
    auto step4 = [&](__m128 x0, __m128& x1, __m128& x2, __m128& y1, __m128& y2) -> __m128 {
      __m128 acc = _mm_add_ps(_mm_mul_ps(vb0, x0), _mm_mul_ps(vb1, x1));
      acc = _mm_add_ps(acc, _mm_mul_ps(vb2, x2));
      acc = _mm_sub_ps(acc, _mm_mul_ps(va2, y2));
      const __m128 y0 = _mm_sub_ps(acc, _mm_mul_ps(va1, y1));
      x2 = x1, x1 = x0, y2 = y1, y1 = y0;
      return y0;
    };
    alignas(16) float sx1[8]{}, sx2[8]{}, sy1[8]{}, sy2[8]{};
    for (int ch = 0; ch < C; ++ch) {
      sx1[ch] = h[ch].x1, sx2[ch] = h[ch].x2, sy1[ch] = h[ch].y1, sy2[ch] = h[ch].y2;
    }
    __m128 x1_0 = _mm_load_ps(sx1), x2_0 = _mm_load_ps(sx2);
    __m128 y1_0 = _mm_load_ps(sy1), y2_0 = _mm_load_ps(sy2);
    if constexpr (C == 2) {
      for (size_t f = 0; f < frames; ++f) {
        const __m128i raw = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(in + f * 8));
        const __m128 x0 = _mm_castsi128_ps(_mm_shuffle_epi8(raw, bswap));
        const __m128 y0 = step4(x0, x1_0, x2_0, y1_0, y2_0);
        _mm_storel_epi64(reinterpret_cast<__m128i*>(out + f * 8),
                         _mm_shuffle_epi8(_mm_castps_si128(y0), bswap));
      }
      _mm_store_ps(sx1, x1_0), _mm_store_ps(sx2, x2_0);
      _mm_store_ps(sy1, y1_0), _mm_store_ps(sy2, y2_0);
    } else {
      __m128 x1_1 = _mm_load_ps(sx1 + 4), x2_1 = _mm_load_ps(sx2 + 4);
      __m128 y1_1 = _mm_load_ps(sy1 + 4), y2_1 = _mm_load_ps(sy2 + 4);
      constexpr size_t kBytes = size_t(C) * 4u;
      for (size_t f = 0; f < frames; ++f) {
        const __m128i r0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(in + f * kBytes));
        const __m128i r1 =
            (C == 8) ? _mm_loadu_si128(reinterpret_cast<const __m128i*>(in + f * kBytes + 16))
                     : _mm_loadl_epi64(reinterpret_cast<const __m128i*>(in + f * kBytes + 16));
        const __m128 y0_0 =
            step4(_mm_castsi128_ps(_mm_shuffle_epi8(r0, bswap)), x1_0, x2_0, y1_0, y2_0);
        const __m128 y0_1 =
            step4(_mm_castsi128_ps(_mm_shuffle_epi8(r1, bswap)), x1_1, x2_1, y1_1, y2_1);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out + f * kBytes),
                         _mm_shuffle_epi8(_mm_castps_si128(y0_0), bswap));
        if constexpr (C == 8) {
          _mm_storeu_si128(reinterpret_cast<__m128i*>(out + f * kBytes + 16),
                           _mm_shuffle_epi8(_mm_castps_si128(y0_1), bswap));
        } else {
          _mm_storel_epi64(reinterpret_cast<__m128i*>(out + f * kBytes + 16),
                           _mm_shuffle_epi8(_mm_castps_si128(y0_1), bswap));
        }
      }
      _mm_store_ps(sx1, x1_0), _mm_store_ps(sx2, x2_0);
      _mm_store_ps(sy1, y1_0), _mm_store_ps(sy2, y2_0);
      _mm_store_ps(sx1 + 4, x1_1), _mm_store_ps(sx2 + 4, x2_1);
      _mm_store_ps(sy1 + 4, y1_1), _mm_store_ps(sy2 + 4, y2_1);
    }
    for (int ch = 0; ch < C; ++ch) {
      h[ch] = {FlushTiny(sx1[ch]), FlushTiny(sx2[ch]), FlushTiny(sy1[ch]), FlushTiny(sy2[ch])};
    }
    return;
  }
#elif defined(__ARM_NEON) || defined(__aarch64__)
  if constexpr (C == 6 || C == 8) {
    const float32x4_t vb0 = vdupq_n_f32(c.b0), vb1 = vdupq_n_f32(c.b1), vb2 = vdupq_n_f32(c.b2);
    const float32x4_t va1 = vdupq_n_f32(c.a1), va2 = vdupq_n_f32(c.a2);
    auto step4 = [&](float32x4_t x0, float32x4_t& x1, float32x4_t& x2, float32x4_t& y1,
                     float32x4_t& y2) -> float32x4_t {
      float32x4_t acc = vaddq_f32(vmulq_f32(vb0, x0), vmulq_f32(vb1, x1));
      acc = vaddq_f32(acc, vmulq_f32(vb2, x2));
      acc = vsubq_f32(acc, vmulq_f32(va2, y2));
      const float32x4_t y0 = vsubq_f32(acc, vmulq_f32(va1, y1));
      x2 = x1, x1 = x0, y2 = y1, y1 = y0;
      return y0;
    };
    float sx1[8]{}, sx2[8]{}, sy1[8]{}, sy2[8]{};
    for (int ch = 0; ch < C; ++ch) {
      sx1[ch] = h[ch].x1, sx2[ch] = h[ch].x2, sy1[ch] = h[ch].y1, sy2[ch] = h[ch].y2;
    }
    float32x4_t x1_0 = vld1q_f32(sx1), x2_0 = vld1q_f32(sx2);
    float32x4_t y1_0 = vld1q_f32(sy1), y2_0 = vld1q_f32(sy2);
    float32x4_t x1_1 = vld1q_f32(sx1 + 4), x2_1 = vld1q_f32(sx2 + 4);
    float32x4_t y1_1 = vld1q_f32(sy1 + 4), y2_1 = vld1q_f32(sy2 + 4);
    constexpr size_t kBytes = size_t(C) * 4u;
    for (size_t f = 0; f < frames; ++f) {
      const uint8x16_t r0 = vrev32q_u8(vld1q_u8(in + f * kBytes));
      uint8x16_t r1 = vdupq_n_u8(0);
      if constexpr (C == 8) {
        r1 = vrev32q_u8(vld1q_u8(in + f * kBytes + 16));
      } else {
        r1 = vcombine_u8(vrev32_u8(vld1_u8(in + f * kBytes + 16)), vdup_n_u8(0));
      }
      const float32x4_t y0_0 = step4(vreinterpretq_f32_u8(r0), x1_0, x2_0, y1_0, y2_0);
      const float32x4_t y0_1 = step4(vreinterpretq_f32_u8(r1), x1_1, x2_1, y1_1, y2_1);
      vst1q_u8(out + f * kBytes, vrev32q_u8(vreinterpretq_u8_f32(y0_0)));
      if constexpr (C == 8) {
        vst1q_u8(out + f * kBytes + 16, vrev32q_u8(vreinterpretq_u8_f32(y0_1)));
      } else {
        vst1_u8(out + f * kBytes + 16, vget_low_u8(vrev32q_u8(vreinterpretq_u8_f32(y0_1))));
      }
    }
    vst1q_f32(sx1, x1_0), vst1q_f32(sx2, x2_0), vst1q_f32(sy1, y1_0), vst1q_f32(sy2, y2_0);
    vst1q_f32(sx1 + 4, x1_1), vst1q_f32(sx2 + 4, x2_1), vst1q_f32(sy1 + 4, y1_1),
        vst1q_f32(sy2 + 4, y2_1);
    for (int ch = 0; ch < C; ++ch) {
      h[ch] = {FlushTiny(sx1[ch]), FlushTiny(sx2[ch]), FlushTiny(sy1[ch]), FlushTiny(sy2[ch])};
    }
    return;
  }
#endif
  float x1[C], x2[C], y1[C], y2[C];
  for (int ch = 0; ch < C; ++ch) x1[ch] = h[ch].x1, x2[ch] = h[ch].x2, y1[ch] = h[ch].y1,
                                 y2[ch] = h[ch].y2;
  for (size_t f = 0; f < frames; ++f) {
    float x0[C];
    for (int ch = 0; ch < C; ++ch) x0[ch] = LoadBE(in + 4 * (f * C + ch));
    for (int ch = 0; ch < C; ++ch) {
      const float feed = c.b0 * x0[ch] + c.b1 * x1[ch] + c.b2 * x2[ch] - c.a2 * y2[ch];
      const float y0 = feed - c.a1 * y1[ch];
      x2[ch] = x1[ch], x1[ch] = x0[ch], y2[ch] = y1[ch], y1[ch] = y0;
    }
    for (int ch = 0; ch < C; ++ch) StoreBE(out + 4 * (f * C + ch), y1[ch]);
  }
  for (int ch = 0; ch < C; ++ch) {
    h[ch] = {FlushTiny(x1[ch]), FlushTiny(x2[ch]), FlushTiny(y1[ch]), FlushTiny(y2[ch])};
  }
}

// One channel, `stride` channels apart (a partly active mask).
inline void RunBiquadBE(const BiquadNorm& c, BiquadHistory& h, const uint8_t* in, uint8_t* out,
                        size_t frames, size_t stride) {
  float x1 = h.x1, x2 = h.x2, y1 = h.y1, y2 = h.y2;
  for (size_t f = 0; f < frames; ++f) {
    const float x0 = LoadBE(in + 4 * f * stride);
    const float y0 = c.b0 * x0 + c.b1 * x1 + c.b2 * x2 - c.a2 * y2 - c.a1 * y1;
    StoreBE(out + 4 * f * stride, y0);
    x2 = x1, x1 = x0, y2 = y1, y1 = y0;
  }
  h = {FlushTiny(x1), FlushTiny(x2), FlushTiny(y1), FlushTiny(y2)};
}

// ---- Verification ---------------------------------------------------------

// Signal-to-error ratio of `test` against `reference` in dB (infinite when equal).
inline double SnrDb(const float* reference, const float* test, size_t count) {
  double signal = 0.0, error = 0.0;
  for (size_t i = 0; i < count; ++i) {
    const double r = reference[i], d = double(test[i]) - r;
    signal += r * r;
    error += d * d;
  }
  if (error == 0.0) return INFINITY;
  if (signal == 0.0) return -INFINITY;
  return 10.0 * std::log10(signal / error);
}

// Root-mean-square of `test - reference`.
inline double ErrorRms(const float* reference, const float* test, size_t count) {
  if (count == 0) return 0.0;
  double error = 0.0;
  for (size_t i = 0; i < count; ++i) {
    const double d = double(test[i]) - double(reference[i]);
    error += d * d;
  }
  return std::sqrt(error / double(count));
}

}  // namespace pinyon_shift::guest_native::fmod_dsp
