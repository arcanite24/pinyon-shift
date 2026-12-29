// Thread-safe registry mapping guest CTexture* / D3D texture handles to
// clean-room ShiftUi4TextureRef tokens (zero silent fallbacks).
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "native_renderer/ui4_bridge/ui4_command_stream_abi.h"

namespace pinyon_shift::native_renderer::ui4_bridge {

struct RegisteredUi4Texture {
  uint64_t guest_key = 0;
  ShiftUi4TextureKind kind = SHIFT_UI4_TEX_NONE;
  bool is_srgb = false;
  uint16_t width = 0;
  uint16_t height = 0;
  uint32_t raw_version = 0;
  std::string vfs_path;
};

struct RawRgbaTexturePayload {
  uint64_t guest_key = 0;
  uint16_t width = 0;
  uint16_t height = 0;
  bool is_srgb = false;
  uint32_t version = 0;
  std::vector<uint8_t> rgba;
};

class Ui4TextureRegistry {
 public:
  void RegisterXds(uint64_t guest_key, std::string vfs_path, bool is_srgb,
                   uint16_t width = 0, uint16_t height = 0);
  void RegisterRtt(uint64_t guest_key, ShiftUi4TextureKind kind, std::string debug_label,
                   bool is_srgb, uint16_t width, uint16_t height);
  // Registers tightly packed RGBA8 pixels for SHIFT_UI4_TEX_RAW_RGBA (kind=7).
  // Increments profile_xdc_unloaded_count() when unloaded_placeholder is true.
  void RegisterRawRgba(uint64_t guest_key, uint16_t width, uint16_t height,
                       std::vector<uint8_t> rgba, bool is_srgb,
                       std::string debug_label = {}, bool unloaded_placeholder = false);
  void Unregister(uint64_t guest_key);
  void Clear();

  // Resolves a guest CTexture* / IDirect3DBaseTexture9* handle.
  // Returns false and increments unresolved_count() when guest_key != 0 is unknown
  // (zero silent fallback).
  bool Resolve(uint64_t guest_key, RegisteredUi4Texture& out) const;
  bool GetRawRgba(uint64_t guest_key, RawRgbaTexturePayload& out) const;

  uint64_t unresolved_count() const noexcept {
    return unresolved_lookups_.load(std::memory_order_relaxed);
  }
  uint64_t profile_xdc_unloaded_count() const noexcept {
    return profile_xdc_unloaded_.load(std::memory_order_relaxed);
  }
  void ResetDiagnostics() noexcept {
    unresolved_lookups_.store(0, std::memory_order_relaxed);
    profile_xdc_unloaded_.store(0, std::memory_order_relaxed);
  }
  size_t size() const;

 private:
  mutable std::mutex mutex_;
  std::unordered_map<uint64_t, RegisteredUi4Texture> entries_;
  std::unordered_map<uint64_t, RawRgbaTexturePayload> raw_payloads_;
  uint32_t next_raw_version_ = 1u;
  mutable std::atomic<uint64_t> unresolved_lookups_{0};
  mutable std::atomic<uint64_t> profile_xdc_unloaded_{0};
};

}  // namespace pinyon_shift::native_renderer::ui4_bridge
