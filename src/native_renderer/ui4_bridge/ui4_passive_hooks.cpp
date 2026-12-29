#include "native_renderer/ui4_bridge/ui4_passive_hooks.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>

#include <rex/cvar.h>

REXCVAR_DEFINE_BOOL(
    pinyon_shift_ui4_passive_capture, false, "Diagnostics",
    "Opt-in Wave P2-2 passive capture of CFixedFunctionRendererX360 + COverlayRenderer "
    "UI4 command streams (100% disabled by default)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_BOOL(
    pinyon_shift_ui4_native_elide, true, "Pinyon Shift",
    "Wave P2-4: Elide guest Xenos D3D9 UI4 draw calls after recording into "
    "ShiftFixedFuncUiExecutor and lift the 60 Hz UI update cap for 120/144 Hz UI "
    "(default: true; automatically bypassed for compare=1..5, F12 dual-capture, "
    "parity bundles, or --pinyon_shift_native_renderer=xenos)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_STRING(
    pinyon_shift_ui4_dump_dir, "", "Diagnostics",
    "Optional output directory for passive UI4 command-stream JSON/binary dumps "
    "(frame_XXXX/xenos_ui4_stream.json + ui4_stream.bin + ui4_frames.jsonl)")
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace pinyon_shift::native_renderer::ui4_bridge {

namespace {

inline uint16_t ReadBe16(const uint8_t* p) noexcept {
  return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

inline uint32_t ReadBe32(const uint8_t* p) noexcept {
  return (static_cast<uint32_t>(p[0]) << 24) |
         (static_cast<uint32_t>(p[1]) << 16) |
         (static_cast<uint32_t>(p[2]) << 8) |
         static_cast<uint32_t>(p[3]);
}

inline float ReadBeF32(const uint8_t* p) noexcept {
  const uint32_t bits = ReadBe32(p);
  float val = 0.0f;
  std::memcpy(&val, &bits, sizeof(val));
  return val;
}

std::string Utf16BeToUtf8(const uint16_t* units, size_t count) {
  std::string out;
  out.reserve(count);
  for (size_t i = 0; i < count; ++i) {
    const auto* raw = reinterpret_cast<const uint8_t*>(&units[i]);
    const uint16_t cp = ReadBe16(raw);
    if (cp == 0) break;
    if (cp < 0x80u) {
      out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800u) {
      out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
      out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
      out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
      out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
      out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
  }
  return out;
}

}  // namespace

bool DecodeBigEndianMat44(const uint8_t* guest_bytes, size_t available_bytes,
                          float out_mat[16]) noexcept {
  if (guest_bytes == nullptr || available_bytes < 64u || out_mat == nullptr) return false;
  for (int i = 0; i < 16; ++i) {
    out_mat[i] = ReadBeF32(guest_bytes + i * 4);
  }
  return true;
}

bool DecodeBigEndianLight9(const uint8_t* guest_bytes, size_t available_bytes,
                           DecodedGuestLight9& out) noexcept {
  if (guest_bytes == nullptr || available_bytes < 104u) return false;
  out.light_type = ReadBe32(guest_bytes + 0);
  for (int i = 0; i < 4; ++i) out.diffuse[i] = ReadBeF32(guest_bytes + 4 + i * 4);
  for (int i = 0; i < 4; ++i) out.specular[i] = ReadBeF32(guest_bytes + 20 + i * 4);
  for (int i = 0; i < 4; ++i) out.ambient[i] = ReadBeF32(guest_bytes + 36 + i * 4);
  for (int i = 0; i < 3; ++i) out.pos[i] = ReadBeF32(guest_bytes + 52 + i * 4);
  for (int i = 0; i < 3; ++i) out.dir[i] = ReadBeF32(guest_bytes + 64 + i * 4);
  out.falloff = ReadBeF32(guest_bytes + 80);
  for (int i = 0; i < 3; ++i) out.atten[i] = ReadBeF32(guest_bytes + 84 + i * 4);
  out.theta = ReadBeF32(guest_bytes + 96);
  out.phi = ReadBeF32(guest_bytes + 100);
  return true;
}

bool DecodeBigEndianTextRenderInfo(const uint8_t* guest_bytes, size_t available_bytes,
                                   const char* resolved_font_name,
                                   const uint16_t* resolved_utf16be_text,
                                   size_t utf16_code_units,
                                   RecordedTextDraw& out) noexcept {
  if (guest_bytes == nullptr || available_bytes < 184u) return false;

  if (resolved_font_name != nullptr) {
    out.font_name = resolved_font_name;
  } else {
    const uint32_t len = ReadBe32(guest_bytes + 16);
    const uint32_t cap = ReadBe32(guest_bytes + 20);
    if (cap < 16u && len < 16u) {
      out.font_name.assign(reinterpret_cast<const char*>(guest_bytes), len);
    } else {
      out.font_name.clear();
    }
  }

  out.text_utf16le.clear();
  if (resolved_utf16be_text != nullptr && utf16_code_units > 0) {
    out.text_utf8 = Utf16BeToUtf8(resolved_utf16be_text, utf16_code_units);
    out.text_utf16le.reserve(utf16_code_units);
    for (size_t i = 0; i < utf16_code_units; ++i) {
      const auto* bp = reinterpret_cast<const uint8_t*>(&resolved_utf16be_text[i]);
      out.text_utf16le.push_back(static_cast<uint16_t>((uint16_t(bp[0]) << 8) | bp[1]));
    }
  } else {
    const uint32_t wlen = ReadBe32(guest_bytes + 44);
    const uint32_t wcap = ReadBe32(guest_bytes + 48);
    if (wcap < 8u && wlen < 8u) {
      out.text_utf8 = Utf16BeToUtf8(reinterpret_cast<const uint16_t*>(guest_bytes + 28), wlen);
      out.text_utf16le.reserve(wlen);
      for (uint32_t i = 0; i < wlen; ++i) {
        const uint8_t hi = guest_bytes[28u + i * 2u];
        const uint8_t lo = guest_bytes[28u + i * 2u + 1u];
        out.text_utf16le.push_back(static_cast<uint16_t>((uint16_t(hi) << 8) | lo));
      }
    } else {
      out.text_utf8.clear();
    }
  }

  out.font_style_id = ReadBe32(guest_bytes + 56);
  out.box_width_px = static_cast<int32_t>(ReadBe32(guest_bytes + 60));
  out.box_height_px = static_cast<int32_t>(ReadBe32(guest_bytes + 64));
  out.explicit_w = ReadBeF32(guest_bytes + 68);
  out.explicit_h = ReadBeF32(guest_bytes + 72);
  out.render_style = ReadBe32(guest_bytes + 76);
  out.box_mode = ReadBe32(guest_bytes + 80);
  out.color_argb = ReadBe32(guest_bytes + 84);
  out.effects.wordwrap = guest_bytes[88];
  out.horz_align = ReadBe32(guest_bytes + 92);
  out.vert_align = ReadBe32(guest_bytes + 96);
  out.tracking = ReadBeF32(guest_bytes + 100);
  out.leading = ReadBeF32(guest_bytes + 104);
  out.size_px = ReadBeF32(guest_bytes + 108);
  out.horz_scroll = ReadBeF32(guest_bytes + 112);
  out.vert_scroll = ReadBeF32(guest_bytes + 116);

  // Unpacked 59-byte FBF shadow/outline/bevel effect block (+136..+179)
  out.effects.shadow_enabled = guest_bytes[136];
  out.effects.shadow_argb = ReadBe32(guest_bytes + 140);
  out.effects.shadow_offset[0] = ReadBeF32(guest_bytes + 144);
  out.effects.shadow_offset[1] = ReadBeF32(guest_bytes + 148);
  out.effects.outline_enabled = guest_bytes[152];
  out.effects.outline_argb = ReadBe32(guest_bytes + 156);
  out.effects.outline_thickness = ReadBeF32(guest_bytes + 160);
  out.effects.bevel_enabled = guest_bytes[164];
  out.effects.bevel_offset[0] = ReadBeF32(guest_bytes + 168);
  out.effects.bevel_offset[1] = ReadBeF32(guest_bytes + 172);
  out.effects.bevel_strength = ReadBeF32(guest_bytes + 176);
  out.font_handle = ReadBe32(guest_bytes + 180);
  return true;
}

bool DecodeBigEndianTextureResource(const uint8_t* guest_bytes, size_t available_bytes,
                                    const char* resolved_heap_path,
                                    DecodedGuestTextureResource& out) noexcept {
  if (guest_bytes == nullptr || available_bytes < 172u) return false;
  const uint8_t state_primary = guest_bytes[40];
  const uint8_t state_sub = guest_bytes[41];
  out.ready = (state_primary == 4u && state_sub == 4u);
  out.resource_mode = ReadBe32(guest_bytes + 76);
  const uint32_t w = ReadBe32(guest_bytes + 120);
  const uint32_t h = ReadBe32(guest_bytes + 124);
  out.width = w <= 0xFFFFu ? static_cast<uint16_t>(w) : 0u;
  out.height = h <= 0xFFFFu ? static_cast<uint16_t>(h) : 0u;
  out.is_srgb = ((guest_bytes[144] & 0x04u) != 0u);
  out.ctexture_ptr = ReadBe32(guest_bytes + 168);

  if (resolved_heap_path != nullptr && resolved_heap_path[0] != '\0') {
    out.path = resolved_heap_path;
  } else {
    const uint32_t len = ReadBe32(guest_bytes + 84 + 16);
    const uint32_t cap = ReadBe32(guest_bytes + 84 + 20);
    if (cap < 16u && len < 16u) {
      out.path.assign(reinterpret_cast<const char*>(guest_bytes + 84), len);
    } else {
      out.path.clear();
    }
  }
  return true;
}

Ui4PassiveBridge::Ui4PassiveBridge() : recorder_(&textures_) {}

Ui4PassiveBridge& Ui4PassiveBridge::Instance() {
  static Ui4PassiveBridge instance;
  return instance;
}

bool Ui4PassiveBridge::IsNativeElideEnabled() const noexcept {
  if (!native_executor_ready_.load(std::memory_order_acquire)) return false;
  const int ov = elide_override_for_tests_.load(std::memory_order_acquire);
  if (ov >= 0) return ov != 0;
  return REXCVAR_GET(pinyon_shift_ui4_native_elide);
}

bool Ui4PassiveBridge::IsCaptureEnabled() const noexcept {
  return REXCVAR_GET(pinyon_shift_ui4_passive_capture) || IsNativeElideEnabled();
}

bool Ui4PassiveBridge::ShouldElideXenosUi4Draw() noexcept {
  if (IsNativeElideEnabled()) {
    xenos_ui4_draws_elided_.fetch_add(1u, std::memory_order_relaxed);
    return true;
  }
  xenos_ui4_draws_submitted_.fetch_add(1u, std::memory_order_relaxed);
  return false;
}

std::filesystem::path Ui4PassiveBridge::DumpDirectory() const {
  return std::filesystem::path(REXCVAR_GET(pinyon_shift_ui4_dump_dir));
}

bool Ui4PassiveBridge::FlushFrameDump(uint32_t frame_index, uint8_t projection_mode) {
  if (!IsCaptureEnabled()) return false;
  const auto root = DumpDirectory();
  if (root.empty()) return false;

  char fname[32];
  std::snprintf(fname, sizeof(fname), "frame_%04u", frame_index);
  const auto frame_dir = root / fname;

  const auto stream = recorder_.BuildCommandStream(projection_mode);
  if (!recorder_.WriteFrameDump(frame_dir, "xenos_ui4_stream.json")) return false;
  if (stream.command_bytes != nullptr && stream.command_bytes_size > 0) {
    std::ofstream bf(frame_dir / "ui4_stream.bin", std::ios::binary | std::ios::trunc);
    if (!bf) return false;
    bf.write(reinterpret_cast<const char*>(stream.command_bytes),
             static_cast<std::streamsize>(stream.command_bytes_size));
    if (!bf) return false;
  }
  return recorder_.AppendFrameJsonl(root / "ui4_frames.jsonl");
}

}  // namespace pinyon_shift::native_renderer::ui4_bridge
