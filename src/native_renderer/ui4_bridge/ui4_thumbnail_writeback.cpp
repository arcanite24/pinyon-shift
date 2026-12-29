#include "native_renderer/ui4_bridge/ui4_thumbnail_writeback.h"

#include <cstring>

#include "ui/hostui/xds_texture.h"

namespace pinyon_shift::native_renderer::ui4_bridge {
namespace {

constexpr uint32_t kXenosFmt8888 = 6u;
constexpr uint32_t kXenosEndian8in32 = 2u;
constexpr uint32_t kXenosTileDim = 32u;

uint32_t AlignUp(uint32_t v, uint32_t align) noexcept {
  return (v + (align - 1u)) & ~(align - 1u);
}

}  // namespace

bool ParseGuestTiledRgba8Fetch(const uint32_t fetch_words[6], uint32_t expected_w,
                               uint32_t expected_h, GuestTiledRgba8Info& out) noexcept {
  out = {};
  if (!fetch_words || expected_w == 0u || expected_h == 0u) return false;
  const uint32_t f0 = fetch_words[0];
  const uint32_t f1 = fetch_words[1];
  const uint32_t f2 = fetch_words[2];
  const uint32_t f3 = fetch_words[3];
  const uint32_t f5 = fetch_words[5];

  const uint32_t type = f0 & 0x3u;
  const uint32_t tiled = (f0 >> 31u) & 0x1u;
  const uint32_t pitch = ((f0 >> 22u) & 0x1FFu) * kXenosTileDim;
  const uint32_t fmt = f1 & 0x3Fu;
  const uint32_t endian = (f1 >> 6u) & 0x3u;
  const uint32_t phys_addr = f1 & 0x1FFFF000u;
  const uint32_t width = (f2 & 0x1FFFu) + 1u;
  const uint32_t height = ((f2 >> 13u) & 0x1FFFu) + 1u;
  const uint32_t dim_type = (f5 >> 9u) & 0x3u;
  (void)f3;

  if (type != 2u || tiled != 1u || fmt != kXenosFmt8888 || endian != kXenosEndian8in32 ||
      dim_type != 1u) {
    return false;
  }
  if (phys_addr == 0u || width != expected_w || height != expected_h || pitch < width) {
    return false;
  }
  const uint32_t aligned_h = AlignUp(height, kXenosTileDim);
  const uint64_t bytes = uint64_t(pitch) * uint64_t(aligned_h) * 4ull;
  if (bytes == 0ull || bytes > 0x04000000ull) return false;

  out.phys_addr = phys_addr;
  out.width = width;
  out.height = height;
  out.pitch = pitch;
  out.layout_bytes = static_cast<uint32_t>(bytes);
  return true;
}

bool PackRgba8IntoGuestTiledTexture(const GuestTiledRgba8Info& info, uint8_t* phys_dst,
                                    size_t phys_cap, const uint8_t* src_rgba, uint32_t src_w,
                                    uint32_t src_h, uint32_t dst_x, uint32_t dst_y, bool rot90,
                                    bool clear_full_texture) noexcept {
  if (!phys_dst || !src_rgba || src_w == 0u || src_h == 0u || info.pitch < info.width ||
      info.layout_bytes == 0u || phys_cap < info.layout_bytes) {
    return false;
  }
  const uint32_t out_w = rot90 ? src_h : src_w;
  const uint32_t out_h = rot90 ? src_w : src_h;
  if (dst_x > info.width || dst_y > info.height || out_w > info.width - dst_x ||
      out_h > info.height - dst_y) {
    return false;
  }
  if (clear_full_texture) {
    std::memset(phys_dst, 0, info.layout_bytes);
  }
  for (uint32_t sy = 0u; sy < src_h; ++sy) {
    const uint8_t* row = src_rgba + size_t(sy) * size_t(src_w) * 4u;
    for (uint32_t sx = 0u; sx < src_w; ++sx) {
      const uint32_t tx = rot90 ? (dst_x + sy) : (dst_x + sx);
      const uint32_t ty = rot90 ? (dst_y + (src_w - 1u - sx)) : (dst_y + sy);
      const int32_t ofs = hostui::TiledOffset2D(int32_t(tx), int32_t(ty), info.pitch, 2u);
      if (ofs < 0 || size_t(ofs) + 4u > info.layout_bytes) return false;
      const uint8_t* s = row + size_t(sx) * 4u;
      uint8_t* d = phys_dst + size_t(ofs);
      // Xenos k_8_8_8_8 endian=2 (8in32) stores bytes as BE [A, R, G, B].
      d[0] = s[3];
      d[1] = s[0];
      d[2] = s[1];
      d[3] = s[2];
    }
  }
  return true;
}

}  // namespace pinyon_shift::native_renderer::ui4_bridge
