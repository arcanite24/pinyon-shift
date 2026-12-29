#include "native_renderer/ui4_bridge/ui4_profile_thumbnail.h"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cstring>
#include <fstream>
#include <system_error>

#include "ui/hostui/xds_texture.h"

// Raw DEFLATE decoder built into ShiftGlue's UI library (stb_image), matching
// src/ui/hostui/bitmap_font.cpp.
extern "C" int stbi_zlib_decode_noheader_buffer(char* obuffer, int olen, const char* ibuffer,
                                                int ilen);

namespace pinyon_shift::native_renderer::ui4_bridge {
namespace {

constexpr size_t kCxdsHeaderBytes = 20u;
constexpr uint32_t kCxdsVersion = 2u;
constexpr uint32_t kMaxCxdsUncompressedBytes = 16u * 1024u * 1024u;
constexpr uint32_t kMaxUi4UploadDim = 2048u;

uint32_t ReadBe32(const uint8_t* p) noexcept {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

bool IsHexChar(char c) noexcept {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

std::string LowerAscii(std::string_view s) {
  std::string out(s);
  for (char& c : out) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return out;
}

std::string UpperAscii(std::string_view s) {
  std::string out(s);
  for (char& c : out) {
    c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  }
  return out;
}

bool FindCaseInsensitiveChild(const std::filesystem::path& dir, std::string_view lower_name,
                              std::filesystem::path& out_path) {
  std::error_code ec;
  if (!std::filesystem::exists(dir, ec) || !std::filesystem::is_directory(dir, ec)) {
    return false;
  }
  for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
    if (ec) break;
    std::error_code fec;
    if (!entry.is_regular_file(fec) || fec) continue;
    if (LowerAscii(entry.path().filename().string()) == lower_name) {
      out_path = entry.path();
      return true;
    }
  }
  return false;
}

}  // namespace

bool ParseProfileThumbnailXdcPath(std::string_view guest_path, std::string& out_xuid,
                                  std::string& out_filename) {
  out_xuid.clear();
  out_filename.clear();
  if (guest_path.size() < 28u) return false;
  const size_t colon = guest_path.find(':');
  if (colon != 16u) return false;
  for (size_t i = 0; i < 16u; ++i) {
    if (!IsHexChar(guest_path[i])) return false;
  }
  std::string rest = LowerAscii(guest_path.substr(colon + 1u));
  std::replace(rest.begin(), rest.end(), '\\', '/');
  constexpr std::string_view kPrefix = "/thumbnails/";
  if (rest.rfind(kPrefix, 0) != 0) return false;
  const std::string_view fname = std::string_view(rest).substr(kPrefix.size());
  if (fname.size() <= 4u || fname.find('/') != std::string_view::npos ||
      fname.find("..") != std::string_view::npos) {
    return false;
  }
  if (fname.compare(fname.size() - 4u, 4u, ".xdc") != 0) return false;
  out_xuid = UpperAscii(guest_path.substr(0, 16u));
  out_filename.assign(fname);
  return true;
}

bool DecodeCxdsThumbnailToRgba(std::span<const uint8_t> cxds_bytes, uint32_t& out_w,
                               uint32_t& out_h, std::vector<uint8_t>& out_rgba) {
  out_w = 0u;
  out_h = 0u;
  out_rgba.clear();
  if (cxds_bytes.size() <= kCxdsHeaderBytes) return false;
  if (std::memcmp(cxds_bytes.data(), "cxds", 4u) != 0) return false;
  const uint32_t version = ReadBe32(cxds_bytes.data() + 4u);
  const uint32_t uncomp_size = ReadBe32(cxds_bytes.data() + 8u);
  const uint32_t comp_size = ReadBe32(cxds_bytes.data() + 12u);
  const uint32_t uncomp_repeat = ReadBe32(cxds_bytes.data() + 16u);
  if (version != kCxdsVersion || uncomp_size == 0u || uncomp_size > kMaxCxdsUncompressedBytes ||
      uncomp_repeat != uncomp_size) {
    return false;
  }
  const size_t payload_avail = cxds_bytes.size() - kCxdsHeaderBytes;
  if (comp_size == 0u || size_t(comp_size) > payload_avail) return false;

  std::vector<uint8_t> xds_bytes(uncomp_size);
  const int decoded_len = stbi_zlib_decode_noheader_buffer(
      reinterpret_cast<char*>(xds_bytes.data()), static_cast<int>(xds_bytes.size()),
      reinterpret_cast<const char*>(cxds_bytes.data() + kCxdsHeaderBytes),
      static_cast<int>(comp_size));
  if (decoded_len != static_cast<int>(uncomp_size)) return false;

  auto img = pinyon_shift::hostui::DecodeXds(xds_bytes);
  if (!img || img->width == 0u || img->height == 0u || img->width > kMaxUi4UploadDim ||
      img->height > kMaxUi4UploadDim ||
      img->rgba.size() < size_t(img->width) * size_t(img->height) * 4u) {
    return false;
  }
  out_w = img->width;
  out_h = img->height;
  out_rgba = std::move(img->rgba);
  return true;
}

bool LoadProfileThumbnailRgba(const std::filesystem::path& user_data_root, std::string_view xuid,
                              std::string_view filename, uint32_t& out_w, uint32_t& out_h,
                              std::vector<uint8_t>& out_rgba) {
  out_w = 0u;
  out_h = 0u;
  out_rgba.clear();
  if (user_data_root.empty() || xuid.size() != 16u || filename.empty()) return false;
  const std::filesystem::path thumb_dir = user_data_root / std::filesystem::path(xuid) / "4D5309C9" /
                                          "00000001" / "ForzaProfile" / "Thumbnails";
  std::filesystem::path file_path;
  if (!FindCaseInsensitiveChild(thumb_dir, LowerAscii(filename), file_path)) {
    return false;
  }
  std::ifstream f(file_path, std::ios::binary | std::ios::ate);
  if (!f) return false;
  const std::streamoff sz = f.tellg();
  if (sz <= static_cast<std::streamoff>(kCxdsHeaderBytes) ||
      sz > static_cast<std::streamoff>(kMaxCxdsUncompressedBytes)) {
    return false;
  }
  std::vector<uint8_t> bytes(static_cast<size_t>(sz));
  f.seekg(0, std::ios::beg);
  if (!f.read(reinterpret_cast<char*>(bytes.data()), sz)) return false;
  return DecodeCxdsThumbnailToRgba(bytes, out_w, out_h, out_rgba);
}

namespace {

uint32_t Log2CeilU32(uint32_t v) noexcept {
  return v <= 1u ? 0u : static_cast<uint32_t>(std::bit_width(v - 1u));
}

uint32_t AlignUpU32(uint32_t v, uint32_t a) noexcept { return (v + a - 1u) / a * a; }

void WriteBe32(uint8_t* p, uint32_t v) noexcept {
  p[0] = static_cast<uint8_t>((v >> 24) & 0xFFu);
  p[1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
  p[2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
  p[3] = static_cast<uint8_t>(v & 0xFFu);
}

uint32_t BlockBytesForDxtFormat(uint32_t fmt) noexcept {
  switch (fmt) {
    case 18u:  // k_DXT1
    case 51u:  // k_DXT1_AS_16_16_16_16
    case 58u:  // k_DXT3A
    case 59u:  // k_DXT5A
      return 8u;
    case 19u:  // k_DXT2_3
    case 20u:  // k_DXT4_5
    case 52u:  // k_DXT2_3_AS_16_16_16_16
    case 53u:  // k_DXT4_5_AS_16_16_16_16
      return 16u;
    default:
      return 0u;
  }
}

}  // namespace

bool ParseUnalignedGuestD3dTexFetch(const uint32_t fetch_words[6],
                                    UnalignedGuestD3dTexInfo& out) noexcept {
  out = {};
  if (fetch_words == nullptr) return false;
  const uint32_t f0 = fetch_words[0];
  const uint32_t f1 = fetch_words[1];
  const uint32_t f2 = fetch_words[2];
  const uint32_t f4 = fetch_words[4];
  const uint32_t f5 = fetch_words[5];
  if ((f0 & 3u) != 2u) return false;
  if (((f5 >> 9) & 3u) != 1u) return false;       // 2D only
  if ((f0 >> 31) == 0u) return false;             // tiled only
  if ((((f4 >> 6) & 0xFu) + 1u) != 1u) return false;  // single mip level
  const uint32_t block_bytes = BlockBytesForDxtFormat(f1 & 0x3Fu);
  if (block_bytes == 0u) return false;

  const uint32_t w = (f2 & 0x1FFFu) + 1u;
  const uint32_t h = ((f2 >> 13) & 0x1FFFu) + 1u;
  if (w == 0u || h == 0u || w > 256u || h > 256u) return false;
  if ((w & 3u) == 0u && (h & 3u) == 0u) return false;

  const uint32_t phys_addr = f1 & 0x1FFFF000u;
  if (phys_addr == 0u) return false;

  const bool packed_mips = ((f5 >> 11) & 1u) != 0u;
  const uint32_t lw = Log2CeilU32(w);
  const uint32_t lh = Log2CeilU32(h);
  const bool all_tail = packed_mips && (std::min(lw, lh) <= 4u);
  const uint32_t pitch_tex = ((f0 >> 22) & 0x1FFu) * 32u;
  const uint32_t pitch_blocks =
      all_tail ? AlignUpU32(std::max((1u << lw) / 4u, 1u), 32u)
               : AlignUpU32(std::max(std::max(pitch_tex, w) / 4u, 1u), 32u);
  const uint32_t rows_blocks =
      all_tail ? AlignUpU32(std::max((1u << lh) / 4u, 1u), 32u)
               : AlignUpU32((h + 3u) / 4u, 32u);
  const uint64_t layout64 =
      static_cast<uint64_t>(pitch_blocks) * static_cast<uint64_t>(rows_blocks) * block_bytes;
  if (layout64 == 0u || layout64 > 256u * 1024u) return false;
  const uint32_t layout_bytes = AlignUpU32(static_cast<uint32_t>(layout64), 4096u);

  uint32_t off_x = 0u;
  uint32_t off_y = 0u;
  if (all_tail) {
    (lw > lh ? off_y : off_x) = 4u;  // 16 texels / 4-texel block
  }

  out.phys_addr = phys_addr;
  out.width = w;
  out.height = h;
  out.pitch_blocks = pitch_blocks;
  out.block_bytes = block_bytes;
  out.offset_x = off_x;
  out.offset_y = off_y;
  out.layout_bytes = layout_bytes;
  out.is_srgb = (((f0 >> 2) & 3u) == 3u) && (((f0 >> 4) & 3u) == 3u) && (((f0 >> 6) & 3u) == 3u);
  std::memcpy(out.fetch, fetch_words, sizeof(out.fetch));
  return true;
}

uint64_t HashUnalignedGuestD3dTexBlocks(const UnalignedGuestD3dTexInfo& info,
                                        std::span<const uint8_t> phys_data) noexcept {
  if (info.block_bytes == 0u || info.layout_bytes == 0u || phys_data.size() < info.layout_bytes) {
    return 0u;
  }
  const uint32_t cols = (info.width + 3u) / 4u;
  const uint32_t rows = (info.height + 3u) / 4u;
  const uint32_t log2_bb = static_cast<uint32_t>(std::bit_width(info.block_bytes) - 1u);
  uint64_t h = 14695981039346656037ull;
  for (uint32_t by = 0; by < rows; ++by) {
    for (uint32_t bx = 0; bx < cols; ++bx) {
      const int32_t off = pinyon_shift::hostui::TiledOffset2D(
          static_cast<int32_t>(bx + info.offset_x), static_cast<int32_t>(by + info.offset_y),
          info.pitch_blocks, log2_bb);
      if (off < 0 || static_cast<size_t>(off) + info.block_bytes > phys_data.size()) return 0u;
      for (uint32_t i = 0; i < info.block_bytes; ++i) {
        h ^= static_cast<uint64_t>(phys_data[static_cast<size_t>(off) + i]);
        h *= 1099511628211ull;
      }
    }
  }
  return h == 0u ? 1u : h;
}

bool DecodeUnalignedGuestD3dTextureToRgba(const UnalignedGuestD3dTexInfo& info,
                                          std::span<const uint8_t> phys_data,
                                          uint32_t& out_w, uint32_t& out_h,
                                          std::vector<uint8_t>& out_rgba) {
  out_w = 0u;
  out_h = 0u;
  out_rgba.clear();
  if (info.layout_bytes == 0u || phys_data.size() < info.layout_bytes) return false;
  constexpr size_t kXdsHdr = 0x34u;
  std::vector<uint8_t> synth(kXdsHdr + info.layout_bytes, 0u);
  WriteBe32(synth.data() + 0u, 3u);
  WriteBe32(synth.data() + 4u, 1u);
  WriteBe32(synth.data() + 20u, 0xFFFF0000u);
  WriteBe32(synth.data() + 24u, 0xFFFF0000u);
  WriteBe32(synth.data() + 28u, info.fetch[0]);
  WriteBe32(synth.data() + 32u, info.fetch[1] & 0xFFFu);
  WriteBe32(synth.data() + 36u, info.fetch[2]);
  WriteBe32(synth.data() + 40u, info.fetch[3]);
  WriteBe32(synth.data() + 44u, info.fetch[4] & 0xFFFu);
  WriteBe32(synth.data() + 48u, info.fetch[5]);
  std::memcpy(synth.data() + kXdsHdr, phys_data.data(), info.layout_bytes);

  auto img = pinyon_shift::hostui::DecodeXds(synth);
  if (!img || img->width == 0u || img->height == 0u ||
      img->rgba.size() < static_cast<size_t>(img->width) * img->height * 4u) {
    return false;
  }
  out_w = img->width;
  out_h = img->height;
  out_rgba = std::move(img->rgba);
  return true;
}

}  // namespace pinyon_shift::native_renderer::ui4_bridge
