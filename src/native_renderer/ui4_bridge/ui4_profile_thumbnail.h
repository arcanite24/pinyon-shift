// Read-only decoder & resolver for FH1 profile-device car-card thumbnails
// (`<16-hex-xuid>:\thumbnails\thumbnail_N.xdc`).
// Format verified in docs/HIDDEN_CARS.md and site/findings/saves.toml:
// 20-byte big-endian "cxds" header (magic, version=2, uncomp_size, comp_size,
// repeated uncomp_size) followed by raw DEFLATE (windowBits=-15) inflating to
// a 768x288 tiled RGBA8888 `.xds` texture decoded by hostui::DecodeXds.
#pragma once

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pinyon_shift::native_renderer::ui4_bridge {

// Matches `<16-hex-xuid>:\thumbnails\<filename>.xdc` (case-insensitive, `/` or `\`).
// Rejects normal `game:\...xds` paths and any path-traversal segments.
bool ParseProfileThumbnailXdcPath(std::string_view guest_path, std::string& out_xuid,
                                  std::string& out_filename);

// Decompresses a `cxds` `.xdc` buffer (20B BE header + raw DEFLATE) and decodes
// the resulting `.xds` texture into tightly packed RGBA8 pixels.
bool DecodeCxdsThumbnailToRgba(std::span<const uint8_t> cxds_bytes, uint32_t& out_w,
                               uint32_t& out_h, std::vector<uint8_t>& out_rgba);

// Strictly read-only lookup under
// `<user_data_root>/<xuid>/4D5309C9/00000001/ForzaProfile/Thumbnails/<filename>`
// (case-insensitive filename match). Returns false when missing or corrupt.
bool LoadProfileThumbnailRgba(const std::filesystem::path& user_data_root, std::string_view xuid,
                              std::string_view filename, uint32_t& out_w, uint32_t& out_h,
                              std::vector<uint8_t>& out_rgba);

// Layout metadata for a small block-unaligned tiled 2D Xenos D3DTexture whose
// live guest physical RAM may differ from the on-disk `.xds` padding pages.
struct UnalignedGuestD3dTexInfo {
  uint32_t phys_addr = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t pitch_blocks = 0;
  uint32_t block_bytes = 0;
  uint32_t offset_x = 0;
  uint32_t offset_y = 0;
  uint32_t layout_bytes = 0;
  bool is_srgb = false;
  uint32_t fetch[6]{};
};

// Returns true iff the 6 big-endian-decoded GPUTEXTURE_FETCH_CONSTANT words
// describe a single-level tiled 2D block-compressed texture <= 256x256 with
// non-multiple-of-4 dimensions (the subset decoded via CPU RGBA8 in UI4).
bool ParseUnalignedGuestD3dTexFetch(const uint32_t fetch_words[6],
                                    UnalignedGuestD3dTexInfo& out) noexcept;

// Computes an FNV-1a 64-bit hash over only the tiled blocks sampled by the
// base level (`ceil(w/4) x ceil(h/4)`), or 0 if `phys_data` is too short.
uint64_t HashUnalignedGuestD3dTexBlocks(const UnalignedGuestD3dTexInfo& info,
                                        std::span<const uint8_t> phys_data) noexcept;

// Wraps live guest physical RAM bytes in a synthetic 52-byte `.xds` header
// and decodes the base level via hostui::DecodeXds into tightly packed RGBA8.
bool DecodeUnalignedGuestD3dTextureToRgba(const UnalignedGuestD3dTexInfo& info,
                                          std::span<const uint8_t> phys_data,
                                          uint32_t& out_w, uint32_t& out_h,
                                          std::vector<uint8_t>& out_rgba);

}  // namespace pinyon_shift::native_renderer::ui4_bridge
