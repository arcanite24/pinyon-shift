#pragma once

#include <cstddef>
#include <cstdint>

#include <shift/forzatech_render_api.h>

namespace pinyon_shift::native_renderer::forzatech_bridge {

// ABI v30 Next-Gen extensions (matching shift-engine forzatech_render_extras.h).
inline constexpr uint8_t kShiftQualityRetailNextGen = 7u;
inline constexpr uint8_t kShiftXb1AssetSkyLuts = 1u << 0;
inline constexpr uint8_t kShiftXb1AssetCarPbrVfx = 1u << 1;
inline constexpr uint8_t kShiftXb1AssetWorldTex = 1u << 2;
inline constexpr uint8_t kShiftXb1AssetCarModels = 1u << 3;
inline constexpr uint8_t kShiftXb1AssetAudio = 1u << 4;
inline constexpr uint8_t kShiftXb1AssetAll = 0x1Fu;
inline constexpr uint8_t kShiftXb1AssetsCustomMask = 1u << 7;

static_assert(sizeof(ShiftNativeGraphicsDesc) == 56u,
              "ABI v30 ShiftNativeGraphicsDesc size must remain 56 bytes");

template <typename T>
inline void SetShiftXb1AssetMask(T& desc, uint8_t mask) noexcept {
  if constexpr (requires { desc.xb1_asset_mask; }) {
    static_assert(offsetof(T, xb1_asset_mask) == 50u,
                  "ShiftNativeGraphicsDesc::xb1_asset_mask must reside at offset 50");
    desc.xb1_asset_mask = mask;
  } else {
    static_assert(offsetof(T, nextgen_pad) == 50u,
                  "ShiftNativeGraphicsDesc::nextgen_pad[0] must alias xb1_asset_mask at offset 50");
    desc.nextgen_pad[0] = mask;
  }
}

template <typename T>
inline uint8_t GetShiftXb1AssetMask(const T& desc) noexcept {
  if constexpr (requires { desc.xb1_asset_mask; }) {
    return desc.xb1_asset_mask;
  } else {
    return desc.nextgen_pad[0];
  }
}

}  // namespace pinyon_shift::native_renderer::forzatech_bridge
