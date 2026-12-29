// Clean-room packer from straight-alpha RGBA8 thumbnails into live Xbox 360
// tiled k_8_8_8_8 (fmt=6, endian=2 8in32) guest CTexture physical RAM.
#pragma once

#include <cstddef>
#include <cstdint>

namespace pinyon_shift::native_renderer::ui4_bridge {

struct GuestTiledRgba8Info {
  uint32_t phys_addr = 0u;
  uint32_t width = 0u;
  uint32_t height = 0u;
  uint32_t pitch = 0u;         // In texels (already aligned to 32 texels on Xenos).
  uint32_t layout_bytes = 0u;  // Exact tiled base-level byte span.
};

// Validates the 6 big-endian-decoded GPUTEXTURE_FETCH_CONSTANT words for a
// single-level 2D tiled k_8_8_8_8 (fmt=6, endian=2) surface matching expected_w x expected_h.
bool ParseGuestTiledRgba8Fetch(const uint32_t fetch_words[6], uint32_t expected_w,
                               uint32_t expected_h, GuestTiledRgba8Info& out) noexcept;

// Packs straight-alpha RGBA8 pixels into Xbox 360 tiled k_8_8_8_8 BE [A, R, G, B].
// When rot90 is true, maps (sx, sy) -> (dst_x + sy, dst_y + (src_w - 1 - sx)) (90 deg CCW),
// matching retail FH1 Thumbnail_7.xdc UIThumbnail (288x160 -> 160x288 at x=608..767).
bool PackRgba8IntoGuestTiledTexture(const GuestTiledRgba8Info& info, uint8_t* phys_dst,
                                    size_t phys_cap, const uint8_t* src_rgba, uint32_t src_w,
                                    uint32_t src_h, uint32_t dst_x, uint32_t dst_y, bool rot90,
                                    bool clear_full_texture) noexcept;

}  // namespace pinyon_shift::native_renderer::ui4_bridge
