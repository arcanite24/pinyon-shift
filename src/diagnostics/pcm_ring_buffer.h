#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace pinyon_shift::diagnostics {

// Wait-free SPSC stereo float32 ring buffer (default 10 s @ 48 kHz = 480,000 frames).
// Audio producer thread never blocks or locks.
class LockFreePcmRing {
 public:
  explicit LockFreePcmRing(uint32_t capacity_frames = 480000u, uint32_t sample_rate = 48000u)
      : capacity_(std::max<uint32_t>(1u, capacity_frames)),
        sample_rate_(sample_rate > 0u ? sample_rate : 48000u),
        buffer_(size_t(std::max<uint32_t>(1u, capacity_frames)) * 2u, 0.0f) {}

  void Reset() noexcept {
    write_frames_.store(0u, std::memory_order_release);
    std::fill(buffer_.begin(), buffer_.end(), 0.0f);
  }

  uint32_t capacity_frames() const noexcept { return capacity_; }
  uint32_t sample_rate() const noexcept { return sample_rate_; }
  uint64_t total_frames_written() const noexcept {
    return write_frames_.load(std::memory_order_acquire);
  }

  // Producer (audio worker thread): interleaved stereo float32 [L, R, ...].
  void PushInterleaved(const float* lr, uint32_t frames) noexcept {
    if (!lr || frames == 0u) return;
    uint64_t wp = write_frames_.load(std::memory_order_relaxed);
    for (uint32_t i = 0u; i < frames; ++i) {
      const size_t idx = size_t((wp + i) % capacity_) * 2u;
      buffer_[idx] = lr[size_t(i) * 2u];
      buffer_[idx + 1u] = lr[size_t(i) * 2u + 1u];
    }
    write_frames_.store(wp + frames, std::memory_order_release);
  }

  // Producer helper for planar big-endian stereo float32 blocks (FMOD ring format).
  void PushPlanarBe(const uint32_t* left_be, const uint32_t* right_be, uint32_t frames) noexcept {
    if (!left_be || !right_be || frames == 0u) return;
    uint64_t wp = write_frames_.load(std::memory_order_relaxed);
    for (uint32_t i = 0u; i < frames; ++i) {
      uint32_t l_bits = left_be[i];
      uint32_t r_bits = right_be[i];
#if defined(_MSC_VER)
      l_bits = _byteswap_ulong(l_bits);
      r_bits = _byteswap_ulong(r_bits);
#else
      l_bits = __builtin_bswap32(l_bits);
      r_bits = __builtin_bswap32(r_bits);
#endif
      float fl = 0.0f;
      float fr = 0.0f;
      std::memcpy(&fl, &l_bits, sizeof(float));
      std::memcpy(&fr, &r_bits, sizeof(float));
      const size_t idx = size_t((wp + i) % capacity_) * 2u;
      buffer_[idx] = std::isfinite(fl) ? std::clamp(fl, -1.0f, 1.0f) : 0.0f;
      buffer_[idx + 1u] = std::isfinite(fr) ? std::clamp(fr, -1.0f, 1.0f) : 0.0f;
    }
    write_frames_.store(wp + frames, std::memory_order_release);
  }

  // Consumer (bookmark/session worker thread): copies up to max_frames newest
  // samples chronologically (oldest -> newest).
  uint32_t CopyRecent(float* out_lr, uint32_t max_frames, uint32_t* out_sample_rate) const noexcept {
    if (out_sample_rate) *out_sample_rate = sample_rate_;
    if (!out_lr || max_frames == 0u) return 0u;
    const uint64_t wp = write_frames_.load(std::memory_order_acquire);
    const uint64_t avail = std::min<uint64_t>(wp, capacity_);
    const uint32_t count = static_cast<uint32_t>(std::min<uint64_t>(avail, max_frames));
    if (count == 0u) return 0u;
    const uint64_t start = wp - count;
    for (uint32_t i = 0u; i < count; ++i) {
      const size_t idx = size_t((start + i) % capacity_) * 2u;
      out_lr[size_t(i) * 2u] = buffer_[idx];
      out_lr[size_t(i) * 2u + 1u] = buffer_[idx + 1u];
    }
    return count;
  }

 private:
  uint32_t capacity_;
  uint32_t sample_rate_;
  std::vector<float> buffer_;
  std::atomic<uint64_t> write_frames_{0u};
};

// Writes interleaved stereo float32 [-1, 1] as standard 16-bit PCM RIFF/WAVE.
inline bool WriteWav16Stereo(const std::filesystem::path& path, const float* interleaved_lr,
                             uint32_t frames, uint32_t sample_rate = 48000u) {
  if (!interleaved_lr || frames == 0u || sample_rate == 0u) return false;
  std::error_code ec;
  if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
  std::ofstream f(path, std::ios::binary);
  if (!f) return false;

  constexpr uint16_t kChannels = 2u;
  constexpr uint16_t kBitsPerSample = 16u;
  const uint32_t data_bytes = frames * kChannels * (kBitsPerSample / 8u);
  const uint32_t riff_size = 36u + data_bytes;
  const uint32_t byte_rate = sample_rate * kChannels * (kBitsPerSample / 8u);
  const uint16_t block_align = kChannels * (kBitsPerSample / 8u);
  const uint16_t audio_fmt = 1u;  // PCM
  const uint32_t fmt_size = 16u;

  f.write("RIFF", 4);
  f.write(reinterpret_cast<const char*>(&riff_size), 4);
  f.write("WAVEfmt ", 8);
  f.write(reinterpret_cast<const char*>(&fmt_size), 4);
  f.write(reinterpret_cast<const char*>(&audio_fmt), 2);
  f.write(reinterpret_cast<const char*>(&kChannels), 2);
  f.write(reinterpret_cast<const char*>(&sample_rate), 4);
  f.write(reinterpret_cast<const char*>(&byte_rate), 4);
  f.write(reinterpret_cast<const char*>(&block_align), 2);
  f.write(reinterpret_cast<const char*>(&kBitsPerSample), 2);
  f.write("data", 4);
  f.write(reinterpret_cast<const char*>(&data_bytes), 4);

  std::vector<int16_t> pcm(size_t(frames) * 2u);
  for (size_t i = 0u; i < pcm.size(); ++i) {
    const float v = std::isfinite(interleaved_lr[i]) ? std::clamp(interleaved_lr[i], -1.0f, 1.0f) : 0.0f;
    pcm[i] = static_cast<int16_t>(std::lround(v * 32767.0f));
  }
  f.write(reinterpret_cast<const char*>(pcm.data()), std::streamsize(data_bytes));
  return bool(f);
}

}  // namespace pinyon_shift::diagnostics
