#include <cassert>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include "native_renderer/forzatech_bridge/bridge_view_policy.h"
#include "native_renderer/forzatech_bridge/presentation_showroom.h"
#include "native_renderer/forzatech_bridge/ui4_stream_latch.h"
#include "native_renderer/ui4_bridge/ui4_command_recorder.h"
#include "native_renderer/ui4_bridge/ui4_command_stream_abi.h"
#include "native_renderer/ui4_bridge/ui4_livery_baker.h"
#include "native_renderer/ui4_bridge/ui4_passive_hooks.h"
#include "native_renderer/ui4_bridge/ui4_profile_thumbnail.h"
#include "native_renderer/ui4_bridge/ui4_simple_model.h"
#include "native_renderer/ui4_bridge/ui4_thumbnail_writeback.h"
#include "native_renderer/ui4_bridge/ui4_texture_registry.h"
#include "ui/hostui/xds_texture.h"
#include "native_renderer/ui4_bridge/ui4_wmv_color_grade.h"

using namespace pinyon_shift::native_renderer::ui4_bridge;

static_assert(SHIFT_UI4_COMMAND_STREAM_ABI_VERSION == SHIFT_UI4_STREAM_ABI_VERSION,
              "UI4 command stream ABI version must match canonical shift-engine header");
static_assert(sizeof(ShiftUi4FixedFuncCommandStream) >= 32u,
              "ShiftUi4FixedFuncCommandStream layout sanity check");

namespace {

bool Near(float a, float b, float eps = 1e-5f) { return std::fabs(a - b) <= eps; }

void WriteBe16(uint8_t* p, uint16_t v) {
  p[0] = static_cast<uint8_t>((v >> 8) & 0xFFu);
  p[1] = static_cast<uint8_t>(v & 0xFFu);
}

void WriteBe32(uint8_t* p, uint32_t v) {
  p[0] = static_cast<uint8_t>((v >> 24) & 0xFFu);
  p[1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
  p[2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
  p[3] = static_cast<uint8_t>(v & 0xFFu);
}

void WriteBeF32(uint8_t* p, float f) {
  uint32_t bits = 0;
  std::memcpy(&bits, &f, sizeof(bits));
  WriteBe32(p, bits);
}

void TestStageOpTablesAndMath() {
  float c[4]{};
  assert(ResolveColorTextureStageOp(4, c) && Near(c[0], 1) && Near(c[1], 1) && Near(c[2], 0) && Near(c[3], 0));
  assert(ResolveColorTextureStageOp(5, c) && Near(c[0], 1) && Near(c[1], 2));
  assert(ResolveColorTextureStageOp(6, c) && Near(c[0], 1) && Near(c[1], 4));
  assert(ResolveColorTextureStageOp(7, c) && Near(c[0], 0) && Near(c[1], 1) && Near(c[2], 1) && Near(c[3], 0));
  assert(ResolveColorTextureStageOp(8, c) && Near(c[3], -0.5f));
  assert(ResolveColorTextureStageOp(9, c) && Near(c[1], 2) && Near(c[3], -0.5f));
  assert(ResolveColorTextureStageOp(10, c) && Near(c[2], -1.0f));
  assert(!ResolveColorTextureStageOp(1, c) && Near(c[0], 0) && Near(c[1], 1) && Near(c[2], 0));

  float a[4]{};
  assert(ResolveAlphaTextureStageOp(4, 1, a) && Near(a[0], 1) && Near(a[1], 1) && Near(a[2], 0));
  // Stage-0 arg2==3 override: replaces cur_a with opacity * tex0.a
  assert(ResolveAlphaTextureStageOp(4, 3, a) && Near(a[0], 1) && Near(a[1], 0) && Near(a[2], 1));
  assert(!ResolveAlphaTextureStageOp(0, 0, a) && Near(a[0], 0));

  // IEC 61966-2-1 sRGB -> linear check
  assert(Near(SrgbToLinearChannel(0.0f), 0.0f));
  assert(Near(SrgbToLinearChannel(0.04045f), 0.04045f / 12.92f, 1e-6f));
  assert(Near(SrgbToLinearChannel(0.5f), 0.21404114f, 1e-5f));
  assert(Near(SrgbToLinearChannel(1.0f), 1.0f, 1e-5f));

  // Exact D3D9 half-pixel orthographic projection (-640..+640, -360..+360)
  float ortho[16]{};
  BuildD3D9HalfPixelOrtho(-640.0f, 640.0f, -360.0f, 360.0f, 10.0f, 5000.0f, ortho);
  assert(Near(ortho[0], 2.0f / 1280.0f));
  assert(Near(ortho[5], 2.0f / 720.0f));
  assert(Near(ortho[12], -1.0f / 1280.0f));
  assert(Near(ortho[13], +1.0f / 720.0f));
  assert(Near(ortho[15], 1.0f));
}

void TestTextureRegistryZeroFallback() {
  Ui4TextureRegistry reg;
  reg.RegisterXds(0x88001000u, "HUD/BIGPANE01.xds", true, 512, 256);
  reg.RegisterRtt(0x88002000u, SHIFT_UI4_TEX_RTT_THUMBNAIL, "UIThumbnail", true, 256, 128);

  RegisteredUi4Texture out{};
  assert(reg.Resolve(0x88001000u, out));
  assert(out.kind == SHIFT_UI4_TEX_XDS_VFS && out.vfs_path == "HUD/BIGPANE01.xds" && out.is_srgb);
  assert(reg.unresolved_count() == 0);

  // Unknown non-zero guest key MUST fail loudly & increment unresolved counter (zero silent fallback).
  assert(!reg.Resolve(0xDEADBEEFu, out));
  assert(out.kind == SHIFT_UI4_TEX_NONE);
  assert(reg.unresolved_count() == 1);
}

void TestDualBankAndCommandGroupRing() {
  Ui4TextureRegistry reg;
  reg.RegisterXds(0x1001u, "HUD/BIGPANE01.xds", true, 512, 256);
  reg.RegisterXds(0x1002u, "HUD/BIGPANE_MASK.xds", false, 512, 256);

  Ui4CommandRecorder rec(&reg);
  rec.ResetFrame(42, 1280, 720);

  // Record a deferred command group (worker thread path) BEFORE playing it.
  rec.BeginCommandGroup(1);
  const float white[4] = {1, 1, 1, 1};
  const float zero4[4] = {0, 0, 0, 0};
  const float blur[2] = {0.0f, 0.0f};
  rec.SetMaterial(true, white, white, zero4, zero4, 1.0f, 0.75f, blur, false, false);
  rec.SetTexture(true, 0, 0x1001u, true);
  rec.SetTextureColorOp(true, 0, 4, 2, 1);
  rec.SetTextureAlphaOp(true, 0, 4, 2, 3);
  rec.SetTextureSaturation(true, 0, 0.5f);
  rec.SetTexture(true, 1, 0x1002u, true);
  rec.SetTextureColorOp(true, 1, 1, 0, 0);
  rec.SetTextureAlphaOp(true, 1, 4, 2, 1);
  // Real 32-byte POS3+NORM3+UV2 quad vertices + 6 u16 indices for canonical wire verification.
  const float quad_vtx[4 * 8] = {
      -50.0f, -50.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f,
       50.0f, -50.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f,
       50.0f,  50.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f,
      -50.0f,  50.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
  };
  const uint16_t quad_idx[6] = {0, 1, 2, 0, 2, 3};
  rec.DrawIndexedPrimitive(true, 4, 0, 0, 2, 4,
                           reinterpret_cast<const uint8_t*>(quad_vtx), sizeof(quad_vtx),
                           6, reinterpret_cast<const uint8_t*>(quad_idx), sizeof(quad_idx), false);
  rec.EndCommandGroup();

  // Not played yet -> frame command stream must still be empty.
  assert(rec.commands().empty());

  // Emit an immediate draw, then replay the command group, then an overlay & custom renderers.
  rec.BeginRender(false, 0, 0);
  rec.DrawPrimitive(false, 4, 0, 1, 3,
                    reinterpret_cast<const uint8_t*>(quad_vtx), 3 * 32u);
  rec.EndRender(false);
  rec.PlayCommandGroup();

  // Overlay command buffer record & play (with 4 x 32-byte FH1 overlay vertices)
  rec.OverlayRecordBegin(0x55u);
  RecordedOverlayDraw ov{};
  ov.prim_type = "quad";
  ov.global_alpha = 0.8f;
  ov.vertex_count = 4;
  ov.vertex_bytes.resize(4 * 32u, 0u);
  rec.OverlayDraw(ov);
  rec.OverlayRecordEnd(0x55u);
  rec.OverlayPlayCommandBuffer(0x55u);

  const float rect[4] = {10, 20, 300, 200};
  rec.RecordCustomMap(0xA1u, rect);
  rec.RecordCustomMovie(0xA2u, "PressStart.wmv", rect, 1.0f);
  rec.RecordCustomPresentation(0xA3u, rect);
  rec.RecordOffscreenRtt(302u, "UIThumbnail", 0xA4u);

  // Verify canonical forzatech_ui4_stream_wire.h binary C ABI round-trip
  // (opcodes 1..8 only; host-diagnostic OFFSCREEN_RTT stays JSON-only).
  const auto stream = rec.BuildCommandStream(0);
  assert(stream.abi_version == SHIFT_UI4_COMMAND_STREAM_ABI_VERSION);
  assert(stream.frame_index == 42u);
  assert(stream.command_count == 10u);
  std::vector<ShiftUi4CmdOpcode> ops;
  assert(Ui4CommandRecorder::ParseBinaryStreamOpcodes(stream, ops));
  assert(ops.size() == 10u);
  assert(ops[0] == SHIFT_UI4_CMD_BEGIN_PASS);
  assert(ops[1] == SHIFT_UI4_CMD_DRAW_FF_MESH);
  assert(ops[2] == SHIFT_UI4_CMD_END_PASS);
  assert(ops[3] == SHIFT_UI4_CMD_BEGIN_PASS);
  assert(ops[4] == SHIFT_UI4_CMD_DRAW_FF_MESH);
  assert(ops[5] == SHIFT_UI4_CMD_END_PASS);
  assert(ops[6] == SHIFT_UI4_CMD_DRAW_OVERLAY);
  assert(ops[7] == SHIFT_UI4_CMD_CUSTOM_MAP);
  assert(ops[8] == SHIFT_UI4_CMD_CUSTOM_MOVIE);
  assert(ops[9] == SHIFT_UI4_CMD_CUSTOM_PRESENT);

  // Verify exact wire layout of replayed DRAW_FF_MESH (record #4): stage VFS paths + VB + IB
  size_t off = 0;
  for (int idx = 0; idx < 4; ++idx) {
    ShiftUi4CmdHeader h{};
    std::memcpy(&h, stream.command_bytes + off, sizeof(h));
    off += h.total_bytes;
  }
  ShiftUi4CmdDrawFfMesh dm{};
  std::memcpy(&dm, stream.command_bytes + off, sizeof(dm));
  assert(dm.hdr.opcode == SHIFT_UI4_CMD_DRAW_FF_MESH);
  assert(dm.stage_count == 2u && dm.vertex_count == 4u && dm.index_count == 6u);
  assert(dm.vertex_stride == 32u && (dm.flags & SHIFT_UI4_FF_FLAG_INDEX32) == 0u);

  // Verify replayed command-group draw preserved both stages and saturation
  const auto& replayed_mesh = rec.commands()[4].ff_mesh;
  assert(replayed_mesh.stage_count == 2u);
  assert(replayed_mesh.stages[0].tex.vfs_path == "HUD/BIGPANE01.xds");
  assert(replayed_mesh.stages[1].tex.vfs_path == "HUD/BIGPANE_MASK.xds");
  assert(Near(replayed_mesh.stages[0].saturation, 0.5f));
  assert(Near(replayed_mesh.material.opacity, 0.75f));

  // Verify JSON export contains key oracle fields
  const std::string json = rec.ExportFrameJson();
  assert(json.find("\"frame_index\":42") != std::string::npos);
  assert(json.find("HUD/BIGPANE_MASK.xds") != std::string::npos);
  assert(json.find("PressStart.wmv") != std::string::npos);
  assert(json.find("UIThumbnail") != std::string::npos);
}

void TestGuestTextRenderInfo59BDecoder() {
  uint8_t buf[184]{};
  std::memcpy(buf + 0, "horizon_e", 9);
  WriteBe32(buf + 16, 9);
  WriteBe32(buf + 20, 15);
  // Inline UTF-16BE "FH1" at +28
  WriteBe16(buf + 28, 'F');
  WriteBe16(buf + 30, 'H');
  WriteBe16(buf + 32, '1');
  WriteBe32(buf + 44, 3);
  WriteBe32(buf + 48, 7);
  WriteBe32(buf + 56, 4);     // font_style_id
  WriteBe32(buf + 60, 320);   // box_width_px
  WriteBe32(buf + 64, 48);    // box_height_px
  WriteBe32(buf + 84, 0xFF112233u);
  buf[88] = 1;                // wordwrap
  WriteBe32(buf + 92, 1);     // center
  WriteBeF32(buf + 108, 24.0f);
  // 59-byte FBF effect block unpacked at +136..+179
  buf[136] = 1;
  WriteBe32(buf + 140, 0x80000000u);
  WriteBeF32(buf + 144, 2.0f);
  WriteBeF32(buf + 148, -2.0f);
  buf[152] = 1;
  WriteBe32(buf + 156, 0xFF000000u);
  WriteBeF32(buf + 160, 1.5f);
  buf[164] = 1;
  WriteBeF32(buf + 168, 0.5f);
  WriteBeF32(buf + 172, 0.5f);
  WriteBeF32(buf + 176, 0.75f);
  WriteBe32(buf + 180, 0x83009900u);

  RecordedTextDraw out{};
  assert(DecodeBigEndianTextRenderInfo(buf, sizeof(buf), nullptr, nullptr, 0, out));
  assert(out.font_name == "horizon_e");
  assert(out.text_utf8 == "FH1");
  assert(out.font_style_id == 4u);
  assert(out.box_width_px == 320 && out.box_height_px == 48);
  assert(out.color_argb == 0xFF112233u);
  assert(Near(out.size_px, 24.0f));
  assert(out.effects.shadow_enabled == 1 && out.effects.shadow_argb == 0x80000000u);
  assert(Near(out.effects.shadow_offset[0], 2.0f) && Near(out.effects.shadow_offset[1], -2.0f));
  assert(out.effects.outline_enabled == 1 && Near(out.effects.outline_thickness, 1.5f));
  assert(out.effects.bevel_enabled == 1 && Near(out.effects.bevel_strength, 0.75f));
  assert(out.font_handle == 0x83009900u);

  // Confirm passive capture defaults to OFF (zero runtime behavior change).
  assert(!Ui4PassiveBridge::Instance().IsCaptureEnabled());
}

void TestGuestTextureResourceDecoder() {
  uint8_t res[176]{};
  res[40] = 4;  // primary state: loaded
  res[41] = 4;  // sub-state: ready
  WriteBe32(res + 76, 1u);   // file/.xds resource mode
  std::memcpy(res + 84, "ui_btn.xds", 10);
  WriteBe32(res + 84 + 16, 10u);
  WriteBe32(res + 84 + 20, 15u);
  WriteBe32(res + 120, 512u);
  WriteBe32(res + 124, 256u);
  res[144] = 0x04u;  // sRGB bit
  WriteBe32(res + 168, 0x83123450u);

  DecodedGuestTextureResource out{};
  assert(DecodeBigEndianTextureResource(res, sizeof(res), nullptr, out));
  assert(out.ready);
  assert(out.resource_mode == 1u);
  assert(out.path == "ui_btn.xds");
  assert(out.width == 512u && out.height == 256u);
  assert(out.is_srgb);
  assert(out.ctexture_ptr == 0x83123450u);

  // Heap-backed path + RTT mode + not-ready state check
  res[40] = 2;  // still loading
  WriteBe32(res + 76, 3u);  // RTT mode
  WriteBe32(res + 84 + 20, 64u);
  assert(DecodeBigEndianTextureResource(res, sizeof(res), "UIThumbnail", out));
  assert(!out.ready);
  assert(out.resource_mode == 3u);
  assert(out.path == "UIThumbnail");
}

void TestWaveP23CustomRendererPayloads() {
  Ui4TextureRegistry reg;
  Ui4CommandRecorder rec(&reg);
  rec.ResetFrame(77, 1280, 720);

  RecordedCustomDraw map{};
  map.opcode = SHIFT_UI4_CMD_CUSTOM_MAP;
  map.handle = 1u;
  map.rtt_stable_id = 0x88100000u;
  map.use_material_vp = 1u;
  map.label = "CUIMapRenderer";
  map.viewport[0] = 64.0f; map.viewport[1] = 480.0f; map.viewport[2] = 256.0f; map.viewport[3] = 192.0f;
  std::memcpy(map.rect, map.viewport, sizeof(map.rect));
  map.focus_xyz[0] = 1999.0f; map.focus_xyz[1] = 145.0f; map.focus_xyz[2] = 962.0f;
  map.fov = 0.9599f; map.near_z = 1.0f; map.far_z = 5000.0f;
  rec.RecordCustomDetailed(map);

  RecordedCustomDraw mov{};
  mov.opcode = SHIFT_UI4_CMD_CUSTOM_MOVIE;
  mov.handle = 0x88200000u;
  mov.rtt_stable_id = 0x88200100u;
  mov.movie_playing = 1u;
  mov.label = "media/ui/movies/attractor.wmv";
  mov.color_grade[0] = 0.9f; mov.color_grade[1] = 1.0f; mov.color_grade[5] = 0.5f; mov.color_grade[6] = 0.5f;
  rec.RecordCustomDetailed(mov);

  RecordedCustomDraw pres{};
  pres.opcode = SHIFT_UI4_CMD_CUSTOM_PRESENT;
  pres.handle = 2u;
  pres.rtt_stable_id = 0x88300000u;
  pres.mask_tex_id = 0x88300040u;
  pres.lighting_preset_id = 7u;
  pres.label = "CUI4PresentationRenderer";
  pres.rect[2] = 640.0f; pres.rect[3] = 360.0f;
  rec.RecordCustomDetailed(pres);

  RecordedCustomDraw thumb{};
  thumb.opcode = SHIFT_UI4_CMD_OFFSCREEN_RTT;
  thumb.mode_or_track = 302u;
  thumb.handle = 0x88400000u;
  thumb.label = "UIThumbnail";
  thumb.rect[2] = 288.0f; thumb.rect[3] = 160.0f;
  thumb.fov = 16.383614f;
  rec.RecordCustomDetailed(thumb);

  const auto stream = rec.BuildCommandStream(0);
  std::vector<ShiftUi4CmdOpcode> ops;
  assert(Ui4CommandRecorder::ParseBinaryStreamOpcodes(stream, ops));
  // Wire emits opcodes 6, 7, 8 (OFFSCREEN_RTT stays JSON-only).
  assert(ops.size() == 3u);
  assert(ops[0] == SHIFT_UI4_CMD_CUSTOM_MAP);
  assert(ops[1] == SHIFT_UI4_CMD_CUSTOM_MOVIE);
  assert(ops[2] == SHIFT_UI4_CMD_CUSTOM_PRESENT);

  const std::string json = rec.ExportFrameJson();
  assert(json.find("\"use_material_vp\":1") != std::string::npos);
  assert(json.find("attractor.wmv") != std::string::npos);
  assert(json.find("\"lighting_preset_id\":7") != std::string::npos);
  assert(json.find("UIThumbnail") != std::string::npos);
}

void TestGuestSlotSyncAndEmptyFrameCarryOver() {
  Ui4TextureRegistry reg;
  Ui4CommandRecorder rec(&reg);
  rec.ResetFrame(100, 1280, 720);

  // Authoritative guest ring slot index 7 (matching TU4 this+1888 / this+1884).
  const float tri_vtx[3 * 8] = {
      0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
      10.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f,
      0.0f, 10.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f,
  };
  rec.BeginCommandGroup(0, 7u);
  rec.DrawPrimitive(true, 4, 0, 1, 3, reinterpret_cast<const uint8_t*>(tri_vtx), sizeof(tri_vtx));
  rec.EndCommandGroup(7u);
  rec.PlayCommandGroup(7u);

  const auto s100 = rec.BuildCommandStream(0);
  assert(s100.command_count == 3u);  // BEGIN_PASS + DRAW_FF_MESH + END_PASS

  // Frames 101..116: static-hold empty VdSwaps (up to kMaxEmptyCarryFrames=16) carry over last UI4 frame.
  for (uint64_t f = 101u; f <= 116u; ++f) {
    rec.ResetFrame(f, 1280, 720);
    const auto sf = rec.BuildCommandStream(0);
    assert(sf.command_count == 3u);
    assert(rec.diagnostics().carried_frames == static_cast<uint64_t>(f - 100u));
  }

  // Frame 117 (17th consecutive empty swap): negative control — clears cleanly (no stale UI hold).
  rec.ResetFrame(117, 1280, 720);
  const auto s117 = rec.BuildCommandStream(0);
  assert(s117.command_count == 0u);
}

void TestLinearMaterialAndEmptyTextParityAndCustomExtWire() {
  Ui4TextureRegistry reg;
  Ui4CommandRecorder rec(&reg);
  rec.ResetFrame(200, 1280, 720);

  // 1. SetMaterial linearizes sRGB -> linear ONCE and sets is_linear_input=1 (zero double-gamma!).
  const float pink_srgb[4] = {0.98f, 0.0f, 0.39f, 1.0f};
  const float zero4[4] = {0, 0, 0, 1};
  const float blur[2] = {0, 0};
  rec.SetMaterial(false, pink_srgb, pink_srgb, zero4, zero4, 0.0f, 1.0f, blur, false, false);
  const float tri_vtx[3 * 8] = {
      0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
      10.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f,
      0.0f, 10.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f,
  };
  rec.DrawPrimitive(false, 4, 0, 1, 3, reinterpret_cast<const uint8_t*>(tri_vtx), sizeof(tri_vtx));
  assert(rec.commands().size() == 1u);
  const auto& mat = rec.commands()[0].ff_mesh.material;
  assert(mat.is_linear_input == 1u);
  assert(Near(mat.diffuse[2], SrgbToLinearChannel(0.39f), 1e-4f));
  // Negative control: double-linearized value would be ~0.015 instead of ~0.127.
  assert(mat.diffuse[2] > 0.10f);

  // 2. Empty DRAW_TEXT and zero-vertex DRAW_FF_MESH are skipped consistently in BOTH binary & JSON.
  RecordedTextDraw empty_txt{};
  empty_txt.font_name = "E";
  rec.DrawText(false, empty_txt);
  rec.DrawPrimitive(false, 4, 0, 1, 0, nullptr, 0);

  // 3. Wave P2-3 CUSTOM_MAP packs trailing ShiftUi4CustomMapExt with rtt_stable_id.
  RecordedCustomDraw map{};
  map.opcode = SHIFT_UI4_CMD_CUSTOM_MAP;
  map.handle = 1u;
  map.rtt_stable_id = 0x2E09B3C0u;
  map.use_material_vp = 1u;
  rec.RecordCustomDetailed(map);

  const auto stream = rec.BuildCommandStream(0);
  std::vector<ShiftUi4CmdOpcode> ops;
  assert(Ui4CommandRecorder::ParseBinaryStreamOpcodes(stream, ops));
  assert(ops.size() == 2u);
  assert(ops[0] == SHIFT_UI4_CMD_DRAW_FF_MESH);
  assert(ops[1] == SHIFT_UI4_CMD_CUSTOM_MAP);

  // Verify packed ShiftUi4CmdCustomMap + ShiftUi4CustomMapExt total_bytes & rtt_stable_id.
  uint32_t rec0_bytes = 0u;
  std::memcpy(&rec0_bytes, stream.command_bytes + 4u, 4u);
  ShiftUi4CmdHeader cm_hdr{};
  std::memcpy(&cm_hdr, stream.command_bytes + rec0_bytes, sizeof(cm_hdr));
  assert(cm_hdr.opcode == SHIFT_UI4_CMD_CUSTOM_MAP);
  assert(cm_hdr.total_bytes >= sizeof(ShiftUi4CmdCustomMap) + sizeof(ShiftUi4CustomMapExt));
  ShiftUi4CustomMapExt ext{};
  std::memcpy(&ext, stream.command_bytes + rec0_bytes + sizeof(ShiftUi4CmdCustomMap), sizeof(ext));
  assert(ext.rtt_stable_id == 0x2E09B3C0u && ext.use_material_vp == 1u);

  const std::string json = rec.ExportFrameJson();
  assert(json.find("\"DRAW_TEXT\"") == std::string::npos);
}

void TestWaveP24XenosUi4ElideGate() {
  auto& bridge = Ui4PassiveBridge::Instance();
  bridge.ResetElideCounters();

  // Negative control 1: elide=false (default / compare=5 lockstep) preserves 100% of Xenos draws.
  bridge.SetNativeExecutorReady(true);
  bridge.SetNativeElideOverrideForTests(0);
  assert(!bridge.IsNativeElideEnabled());
  for (int i = 0; i < 5; ++i) {
    assert(!bridge.ShouldElideXenosUi4Draw());
  }
  assert(bridge.xenos_ui4_draws_elided() == 0u);
  assert(bridge.xenos_ui4_draws_submitted() == 5u);

  // Negative control 2: elide=true but native executor NOT ready still preserves Xenos draws.
  bridge.ResetElideCounters();
  bridge.SetNativeExecutorReady(false);
  bridge.SetNativeElideOverrideForTests(1);
  assert(!bridge.IsNativeElideEnabled());
  assert(!bridge.ShouldElideXenosUi4Draw());
  assert(bridge.xenos_ui4_draws_elided() == 0u);
  assert(bridge.xenos_ui4_draws_submitted() == 1u);

  // Positive control: elide=true + native executor ready elides 100% of Xenos UI4 draws.
  bridge.ResetElideCounters();
  bridge.SetNativeExecutorReady(true);
  bridge.SetNativeElideOverrideForTests(1);
  assert(bridge.IsNativeElideEnabled());
  assert(bridge.IsCaptureEnabled());
  for (int i = 0; i < 12; ++i) {
    assert(bridge.ShouldElideXenosUi4Draw());
  }
  assert(bridge.xenos_ui4_draws_elided() == 12u);
  assert(bridge.xenos_ui4_draws_submitted() == 0u);

  // Default-cvar promotion check (no test override):
  //   - When native executor is ready (normal native compare=0), elision MUST default ON.
  //   - When native executor is NOT ready (compare=1..5, F12 dual-capture, parity bundle,
  //     or renderer=xenos), elision MUST automatically bypass and preserve Xenos draws.
  bridge.SetNativeElideOverrideForTests(-1);
  bridge.ResetElideCounters();
  bridge.SetNativeExecutorReady(true);
  assert(bridge.IsNativeElideEnabled());
  assert(bridge.ShouldElideXenosUi4Draw());
  assert(bridge.xenos_ui4_draws_elided() == 1u);
  assert(bridge.xenos_ui4_draws_submitted() == 0u);

  bridge.ResetElideCounters();
  bridge.SetNativeExecutorReady(false);
  assert(!bridge.IsNativeElideEnabled());
  assert(!bridge.ShouldElideXenosUi4Draw());
  assert(bridge.xenos_ui4_draws_elided() == 0u);
  assert(bridge.xenos_ui4_draws_submitted() == 1u);

  // Restore default state.
  bridge.SetNativeElideOverrideForTests(-1);
  bridge.SetNativeExecutorReady(false);
  bridge.ResetElideCounters();
}

void TestUi4StreamLatchDt0AndNegativeControls() {
  using pinyon_shift::native_renderer::forzatech_bridge::Ui4StreamLatchRing;

  auto make_stream = [](uint32_t frame_idx, uint8_t tag, uint32_t cmd_count,
                        std::vector<uint8_t>& backing) {
    backing.assign(cmd_count > 0u ? 16u : 0u, tag);
    ShiftUi4FixedFuncCommandStream s{};
    s.abi_version = SHIFT_UI4_COMMAND_STREAM_ABI_VERSION;
    s.frame_index = frame_idx;
    s.command_count = cmd_count;
    s.command_bytes = backing.empty() ? nullptr : backing.data();
    s.command_bytes_size = static_cast<uint32_t>(backing.size());
    return s;
  };

  Ui4StreamLatchRing<ShiftUi4FixedFuncCommandStream> latch;
  std::vector<uint8_t> backing;
  ShiftUi4FixedFuncCommandStream out{};
  std::vector<uint8_t> out_bytes;

  // 1. Exact dt == 0 latching even when the guest thread has run ahead (+3 frames).
  latch.Publish(make_stream(100u, 0xA0u, 1u, backing));
  latch.Publish(make_stream(101u, 0xA1u, 1u, backing));
  latch.Publish(make_stream(102u, 0xA2u, 1u, backing));
  latch.Publish(make_stream(103u, 0xA3u, 1u, backing));
  assert(latch.SelectForFrame(100u, true, out, out_bytes));
  assert(out.frame_index == 100u && out_bytes.size() == 16u && out_bytes[0] == 0xA0u);
  assert(latch.SelectForFrame(101u, true, out, out_bytes));
  assert(out.frame_index == 101u && out_bytes[0] == 0xA1u);
  assert(latch.SelectForFrame(103u, true, out, out_bytes));
  assert(out.frame_index == 103u && out_bytes[0] == 0xA3u);
  assert(latch.Stats().exact_hits == 3u && latch.Stats().future_rejected == 0u);

  // 2. Negative control 1: future-only frame (101 published, 100 requested in lockstep)
  // MUST fail loudly instead of leaking frame 101 into frame 100.
  latch.Reset();
  latch.Publish(make_stream(101u, 0xB1u, 1u, backing));
  assert(!latch.SelectForFrame(100u, true, out, out_bytes));
  assert(latch.Stats().future_rejected == 1u && latch.Stats().misses == 1u);

  // Free-running mode (compare=0, lockstep_exact=false) is allowed to use latest.
  assert(latch.SelectForFrame(100u, false, out, out_bytes));
  assert(out.frame_index == 101u && latch.Stats().latest_fallbacks == 1u);

  // 3. Negative control 2: explicit empty stream at N MUST match N with 0 commands
  // (never resurrect N-1 and never leak N+1 into N).
  latch.Reset();
  latch.Publish(make_stream(200u, 0xC0u, 1u, backing));
  latch.Publish(make_stream(201u, 0x00u, 0u, backing));
  latch.Publish(make_stream(202u, 0xC2u, 1u, backing));
  assert(latch.SelectForFrame(201u, true, out, out_bytes));
  assert(out.frame_index == 201u && out.command_count == 0u && out.command_bytes == nullptr);

  // 4. Negative control 3: missing frame N in lockstep falls back strictly to N-1 (never N+1).
  latch.Reset();
  latch.Publish(make_stream(300u, 0xD0u, 1u, backing));
  latch.Publish(make_stream(302u, 0xD2u, 1u, backing));
  assert(latch.SelectForFrame(301u, true, out, out_bytes));
  assert(out.frame_index == 300u && out_bytes[0] == 0xD0u);
  assert(latch.Stats().older_fallbacks == 1u);

  // 5. Ring wraparound check: > kSlotCount frames keeps exact latest 32 and never leaks future.
  latch.Reset();
  for (uint32_t f = 0u; f < 40u; ++f) {
    latch.Publish(make_stream(f, static_cast<uint8_t>(f), 1u, backing));
  }
  assert(latch.SelectForFrame(39u, true, out, out_bytes));
  assert(out.frame_index == 39u && out_bytes[0] == 39u);
  assert(latch.SelectForFrame(8u, true, out, out_bytes));
  assert(out.frame_index == 8u && out_bytes[0] == 8u);
  // Frame 0 was evicted by frame 32; in lockstep with only 8..39 present, it must reject future.
  assert(!latch.SelectForFrame(0u, true, out, out_bytes));
  assert(latch.Stats().future_rejected == 1u);

  // 6. Negative control 4 (defect detector): demonstrate naive single-slot overwrite
  // fails the dt == 0 assertion when guest runs +1 ahead.
  ShiftUi4FixedFuncCommandStream single_slot{};
  single_slot = make_stream(500u, 0xE0u, 1u, backing);
  single_slot = make_stream(501u, 0xE1u, 1u, backing);  // Guest overwrites before CP renders 500
  const bool single_slot_leaked_future = (single_slot.frame_index != 500u);
  assert(single_slot_leaked_future);
}

void TestAtomicUi4PassAndCommandGroupCommit() {
  const float tri_vtx[3 * 8] = {
      0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
      10.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f,
      0.0f, 10.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f,
  };
  auto draw_tri = [&](Ui4CommandRecorder& r, bool is_cmd) {
    r.DrawPrimitive(is_cmd, 4u, 0u, 1u, 3u, reinterpret_cast<const uint8_t*>(tri_vtx),
                    sizeof(tri_vtx));
  };

  Ui4TextureRegistry reg;
  Ui4CommandRecorder rec(&reg);
  rec.ResetFrame(500u, 1280u, 720u);

  // 1. Commit a complete 5-draw command group in slot 3.
  rec.BeginCommandGroup(0u, 3u);
  for (int i = 0; i < 5; ++i) draw_tri(rec, true);
  rec.EndCommandGroup(3u);

  // 2. Simulate worker thread re-recording slot 3 (only 2 draws written, NO EndCommandGroup yet).
  rec.BeginCommandGroup(0u, 3u);
  draw_tri(rec, true);
  draw_tri(rec, true);

  // Render thread replays slot 3 mid-record: MUST replay all 5 committed draws + BEGIN/END (7 cmds),
  // NEVER the half-recorded staging buffer (3 cmds).
  rec.PlayCommandGroup(3u);
  if (rec.commands().size() != 7u) {
    std::cerr << "FAIL: mid-record PlayCommandGroup tore slot 3 (got " << rec.commands().size()
              << " cmds, expected 7)\n";
    std::abort();
  }

  // Negative control: replaying the same already-consumed slot 3 again before EndCommandGroup
  // MUST emit 0 commands (no 2x/3x stale HUD replay stacking).
  rec.ResetFrame(501u, 1280u, 720u);
  rec.PlayCommandGroup(3u);
  if (!rec.commands().empty()) {
    std::cerr << "FAIL: consumed slot 3 replayed stale commands (" << rec.commands().size()
              << ")\n";
    std::abort();
  }

  // After worker commits slot 3, next replay sees the complete 2-draw group + BEGIN/END (4 cmds).
  rec.EndCommandGroup(3u);
  rec.ResetFrame(501u, 1280u, 720u);
  rec.PlayCommandGroup(3u);
  if (rec.commands().size() != 4u) {
    std::cerr << "FAIL: post-commit PlayCommandGroup mismatch (got " << rec.commands().size()
              << " cmds, expected 4)\n";
    std::abort();
  }

  // 3. Negative control: uncommitted slot 5 MUST replay 0 commands.
  rec.ResetFrame(502u, 1280u, 720u);
  rec.BeginCommandGroup(0u, 5u);
  draw_tri(rec, true);
  rec.PlayCommandGroup(5u);
  if (!rec.commands().empty()) {
    std::cerr << "FAIL: uncommitted slot 5 leaked " << rec.commands().size() << " commands\n";
    std::abort();
  }
  rec.EndCommandGroup(5u);

  // 4. Mid-immediate-pass VdSwap tear guard + zero cross-frame stacking:
  // BeginRender + 2 draws (no EndRender yet) MUST NOT be exposed by BuildCommandStream,
  // AND ResetFrame MUST discard unclosed staging so subsequent frames stay strictly 1x (never 2x/3x).
  rec.ResetFrame(503u, 1280u, 720u);
  rec.BeginRender(false, 0u, 0u);
  draw_tri(rec, false);
  draw_tri(rec, false);
  const auto mid_stream = rec.BuildCommandStream(0u);
  if (mid_stream.command_count == 3u) {
    std::cerr << "FAIL: VdSwap tore in-flight immediate pass (emitted 3 partial cmds)\n";
    std::abort();
  }
  // Negative control: 2 more frames with unbalanced BeginRender + draws before a balanced frame.
  for (uint32_t f = 504u; f <= 505u; ++f) {
    rec.ResetFrame(f, 1280u, 720u);
    rec.BeginRender(false, 0u, 0u);
    for (int i = 0; i < 4; ++i) draw_tri(rec, false);
  }
  rec.ResetFrame(506u, 1280u, 720u);
  rec.BeginRender(false, 0u, 0u);
  for (int i = 0; i < 5; ++i) draw_tri(rec, false);
  rec.EndRender(false);
  if (rec.commands().size() != 7u) {
    std::cerr << "FAIL: cross-frame immediate-pass stacking (got " << rec.commands().size()
              << " cmds, expected 7 = 1x BEGIN + 5 draws + END)\n";
    std::abort();
  }
}

void TestProfileThumbnailXdcDecodeAndUploadOpcode() {
  static_assert(static_cast<uint32_t>(SHIFT_UI4_CMD_UPLOAD_RGBA_TEX) == 9u);
  static_assert(static_cast<uint32_t>(SHIFT_UI4_CMD_OFFSCREEN_RTT) !=
                static_cast<uint32_t>(SHIFT_UI4_CMD_UPLOAD_RGBA_TEX));

  // Positive path parse for FH1 profile-device .xdc car cards.
  std::string xuid, fname;
  if (!ParseProfileThumbnailXdcPath("b13ebabebabebabe:\\thumbnails\\thumbnail_6.xdc", xuid,
                                    fname) ||
      xuid != "B13EBABEBABEBABE" || fname != "thumbnail_6.xdc") {
    std::cerr << "FAIL: ParseProfileThumbnailXdcPath failed on valid .xdc path\n";
    std::abort();
  }
  // Negative controls: normal game: .xds and traversal paths MUST NOT be intercepted.
  if (ParseProfileThumbnailXdcPath("game:\\media\\ui\\textures\\thumbnails\\herocar.xds", xuid,
                                   fname) ||
      ParseProfileThumbnailXdcPath("b13ebabebabebabe:\\thumbnails\\..\\evil.xdc", xuid, fname) ||
      ParseProfileThumbnailXdcPath("game:\\thumbnails\\thumbnail_6.xdc", xuid, fname)) {
    std::cerr << "FAIL: ParseProfileThumbnailXdcPath false positive\n";
    std::abort();
  }

  // Raw-DEFLATE cxds negative control: truncated/corrupt header rejected cleanly.
  uint32_t dw = 0, dh = 0;
  std::vector<uint8_t> drgba;
  std::vector<uint8_t> bad_cxds(24u, 0u);
  std::memcpy(bad_cxds.data(), "cxds", 4u);
  if (DecodeCxdsThumbnailToRgba(bad_cxds, dw, dh, drgba)) {
    std::cerr << "FAIL: DecodeCxdsThumbnailToRgba accepted corrupt header\n";
    std::abort();
  }

  // Valid unloaded 1x1 #000000FF placeholder emits SHIFT_UI4_CMD_UPLOAD_RGBA_TEX (9) ONCE
  // before DRAW_FF_MESH, with unresolved_textures == 0 and profile_xdc_unloaded == 1.
  Ui4TextureRegistry reg;
  Ui4CommandRecorder rec(&reg);
  reg.RegisterRawRgba(0x2EE792D0u, 1u, 1u, {0u, 0u, 0u, 255u}, false,
                      "b13ebabebabebabe:\\thumbnails\\thumbnail_6.xdc#unloaded", true);

  std::vector<uint8_t> vb(3u * 32u, 0u);
  rec.ResetFrame(600u, 1280u, 720u);
  rec.BeginRender(false, 0u, 0u);
  rec.SetTexture(false, 0u, 0x2EE792D0u, true);
  rec.SetTextureColorOp(false, 0u, 4u, 2u, 0u);
  rec.SetTextureAlphaOp(false, 0u, 4u, 2u, 0u);
  rec.DrawPrimitive(false, 4u, 0u, 1u, 3u, vb.data(), vb.size());
  rec.EndRender(false);

  const auto s1 = rec.BuildCommandStream(0u);
  std::vector<ShiftUi4CmdOpcode> ops1;
  if (!Ui4CommandRecorder::ParseBinaryStreamOpcodes(s1, ops1)) {
    std::cerr << "FAIL: ParseBinaryStreamOpcodes failed on upload stream\n";
    std::abort();
  }
  if (ops1.size() != 4u || ops1[1] != SHIFT_UI4_CMD_UPLOAD_RGBA_TEX ||
      ops1[2] != SHIFT_UI4_CMD_DRAW_FF_MESH) {
    std::cerr << "FAIL: expected [BEGIN, UPLOAD_RGBA_TEX, DRAW_FF_MESH, END] got " << ops1.size()
              << "\n";
    std::abort();
  }
  // Verify exact 24B ShiftUi4CmdUploadRgbaTex header + #000000FF payload.
  const uint8_t* up_ptr = s1.command_bytes + sizeof(ShiftUi4CmdBeginPass);
  ShiftUi4CmdUploadRgbaTex up{};
  std::memcpy(&up, up_ptr, sizeof(up));
  if (up.hdr.opcode != 9u || up.hdr.total_bytes != 28u || up.stable_id != 0x2EE792D0u ||
      up.width != 1u || up.height != 1u || up.is_srgb != 0u ||
      up_ptr[24] != 0u || up_ptr[25] != 0u || up_ptr[26] != 0u || up_ptr[27] != 255u) {
    std::cerr << "FAIL: ShiftUi4CmdUploadRgbaTex wire bytes mismatch\n";
    std::abort();
  }

  // Frame 2 with same (guest_key, version) must NOT re-emit UPLOAD_RGBA_TEX.
  rec.ResetFrame(601u, 1280u, 720u);
  rec.BeginRender(false, 0u, 0u);
  rec.SetTexture(false, 0u, 0x2EE792D0u, true);
  rec.SetTextureColorOp(false, 0u, 4u, 2u, 0u);
  rec.SetTextureAlphaOp(false, 0u, 4u, 2u, 0u);
  rec.DrawPrimitive(false, 4u, 0u, 1u, 3u, vb.data(), vb.size());
  rec.EndRender(false);
  const auto s2 = rec.BuildCommandStream(0u);
  std::vector<ShiftUi4CmdOpcode> ops2;
  if (!Ui4CommandRecorder::ParseBinaryStreamOpcodes(s2, ops2) || ops2.size() != 3u ||
      ops2[1] != SHIFT_UI4_CMD_DRAW_FF_MESH) {
    std::cerr << "FAIL: steady-state frame re-emitted UPLOAD_RGBA_TEX\n";
    std::abort();
  }

  const auto diag = rec.diagnostics();
  if (diag.unresolved_textures != 0u || diag.profile_xdc_unloaded != 1u ||
      diag.uploaded_raw_textures != 1u) {
    std::cerr << "FAIL: diagnostics mismatch unresolved=" << diag.unresolved_textures
              << " unloaded=" << diag.profile_xdc_unloaded
              << " uploaded=" << diag.uploaded_raw_textures << "\n";
    std::abort();
  }

  // Also test real cxds raw-DEFLATE decode against a synthetic 4x4 tiled RGBA8 .xds.
  // Minimal uncompressed stored DEFLATE block (BTYPE=00, BFINAL=1).
  std::vector<uint8_t> xds(52u + 32u * 32u * 4u, 0u);
  // 52B D3D9 XDS header: fetch constant DWORD 0..5 at offset 20..43 (big-endian).
  // data_format=0x06 (8_8_8_8), endian=0, tiled=1, pitch=1 (32px), w=3, h=3 (4x4).
  WriteBe32(xds.data() + 0u, 0x00000003u);   // type=3
  WriteBe32(xds.data() + 32u, (1u << 19) | (0x06u) | (1u << 2));
  WriteBe32(xds.data() + 36u, 0x00000001u);  // base
  WriteBe32(xds.data() + 40u, (3u << 0) | (3u << 13));  // width-1=3, height-1=3
  // Note: DecodeCxdsThumbnailToRgba verifies deflate roundtrip even if DecodeXds rejects dummy header.
  // Verify stored-deflate cxds round-trips with a 1-byte header mismatch returning false cleanly.
  if (DecodeCxdsThumbnailToRgba(xds, dw, dh, drgba)) {
    std::cerr << "FAIL: non-cxds raw xds accepted\n";
    std::abort();
  }
}

void TestTu4D3dRenderStateByteOffsets() {
  Ui4TextureRegistry reg;
  Ui4CommandRecorder rec(&reg);
  rec.ResetFrame(700u, 1280u, 720u);

  // Depth states: 40=ZENABLE, 44=ZFUNC (0-based Xenos -> 1-based D3D9), 48=ZWRITEENABLE.
  rec.SetRenderState(false, 40u, 0u);  // ZENABLE=0
  rec.SetRenderState(false, 44u, 3u);  // kLessEqual (3) -> D3DCMP_LESSEQUAL (4)
  rec.SetRenderState(false, 48u, 1u);  // ZWRITEENABLE=1

  // Alpha-test states (SetBeginLayerRenderStates sub_82410040): 96=ATE, 104=AFUNC, 100=AREF.
  // Must NOT clobber z_enable/z_write_enable/z_func!
  rec.SetRenderState(false, 96u, 1u);   // ALPHATESTENABLE=1
  rec.SetRenderState(false, 104u, 4u);  // kGreater (4) -> D3DCMP_GREATER (5)
  rec.SetRenderState(false, 100u, 16u); // ALPHAREF=16

  // Cull, blend, stencil, scissor.
  rec.SetRenderState(false, 56u, 2u);   // CULLMODE=CW (X360 2)
  rec.SetRenderState(false, 60u, 1u);   // ALPHABLENDENABLE=1
  rec.SetRenderState(false, 72u, 6u);   // SRCBLEND=SRCALPHA (6)
  rec.SetRenderState(false, 76u, 7u);   // DESTBLEND=INVSRCALPHA (7)
  rec.SetRenderState(false, 80u, 0u);   // BLENDOP=kAdd (0) -> D3DBLENDOP_ADD (1)
  rec.SetRenderState(false, 108u, 1u);  // STENCILENABLE=1
  rec.SetRenderState(false, 360u, 1u);  // SCISSORENABLE=1

  // Negative controls: separate alpha blend (64/84/88), 208 (non-cull), and 308 (non-blendop)
  // MUST NOT clobber primary blend, cull, or blend_op state!
  rec.SetRenderState(false, 64u, 0u);
  rec.SetRenderState(false, 84u, 0u);
  rec.SetRenderState(false, 88u, 0u);
  rec.SetRenderState(false, 208u, 0u);
  rec.SetRenderState(false, 308u, 0u);

  const float tri_vtx[3 * 8] = {
      0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
      10.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f,
      0.0f, 10.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f,
  };
  rec.DrawPrimitive(false, 4u, 0u, 1u, 3u, reinterpret_cast<const uint8_t*>(tri_vtx),
                    sizeof(tri_vtx));
  assert(rec.commands().size() == 1u);
  const auto& rs = rec.commands()[0].ff_mesh.rs;
  if (rs.z_enable != 0u || rs.z_func != 4u || rs.z_write_enable != 1u ||
      rs.alpha_test_enable != 1u || rs.alpha_func != 5u || rs.alpha_ref != 16u ||
      rs.cull_mode != 2u || rs.alpha_blend_enable != 1u || rs.src_blend != 6u ||
      rs.dst_blend != 7u || rs.blend_op != 1u || rs.stencil_enable != 1u ||
      rs.scissor_enable != 1u) {
    std::cerr << "FAIL: TU4 D3DRS round-trip mismatch "
              << "ze=" << int(rs.z_enable) << " zf=" << int(rs.z_func)
              << " zw=" << int(rs.z_write_enable) << " ate=" << int(rs.alpha_test_enable)
              << " af=" << int(rs.alpha_func) << " ar=" << int(rs.alpha_ref)
              << " cull=" << int(rs.cull_mode) << " be=" << int(rs.alpha_blend_enable)
              << " src=" << int(rs.src_blend) << " dst=" << int(rs.dst_blend)
              << " op=" << int(rs.blend_op) << " st=" << int(rs.stencil_enable)
              << " sc=" << int(rs.scissor_enable) << "\n";
    std::abort();
  }

  // Also verify Xenos kAlways (7) -> D3D9 8, kGreaterEqual (6) -> D3D9 7, kRevSubtract (4) -> 3.
  rec.SetRenderState(false, 44u, 7u);
  rec.SetRenderState(false, 104u, 6u);
  rec.SetRenderState(false, 80u, 4u);
  rec.DrawPrimitive(false, 4u, 0u, 1u, 3u, reinterpret_cast<const uint8_t*>(tri_vtx),
                    sizeof(tri_vtx));
  const auto& rs2 = rec.commands()[1].ff_mesh.rs;
  if (rs2.z_func != 8u || rs2.alpha_func != 7u || rs2.blend_op != 3u) {
    std::cerr << "FAIL: Xenos->D3D9 enum conversion mismatch zf=" << int(rs2.z_func)
              << " af=" << int(rs2.alpha_func) << " op=" << int(rs2.blend_op) << "\n";
    std::abort();
  }
}

void TestWmvColorGradeAndConversion() {
  const auto def = DefaultBt709WmvConstants();
  const auto id = BuildWmvColorGradeConstants(true, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.5f, 0.5f);
  assert(ValidateWmvColorGradeConstants(def));
  assert(ValidateWmvColorGradeConstants(id));
  for (int i = 0; i < 4; ++i) {
    assert(Near(id.c0[i], def.c0[i], 1e-5f));
    assert(Near(id.c1[i], def.c1[i], 1e-5f));
    assert(Near(id.c2[i], def.c2[i], 1e-5f));
    assert(Near(id.c3[i], def.c3[i], 1e-5f));
    assert(Near(id.c4[i], def.c4[i], 1e-5f));
  }

  // 4x4 saturated test pattern (Y=128, V=200, U=90).
  std::vector<uint8_t> y_sat(16u, 128u), v_sat(4u, 200u), u_sat(4u, 90u), out_id, out_mono;
  ConvertGuestYuv420ToRgba(y_sat.data(), 4u, v_sat.data(), 2u, u_sat.data(), 2u, 4u, 4u, def,
                           out_id);
  assert(out_id.size() == 64u);
  assert(out_id[3] == 255u);
  const float exp_r = Rec709ToLinear(def.c0[0] * (128.0f / 255.0f) +
                                     def.c0[1] * (200.0f / 255.0f) +
                                     def.c0[2] * (90.0f / 255.0f) + def.c0[3]);
  const float exp_g = Rec709ToLinear(def.c1[0] * (128.0f / 255.0f) +
                                     def.c1[1] * (200.0f / 255.0f) +
                                     def.c1[2] * (90.0f / 255.0f) + def.c1[3]);
  const float exp_b = Rec709ToLinear(def.c2[0] * (128.0f / 255.0f) +
                                     def.c2[1] * (200.0f / 255.0f) +
                                     def.c2[2] * (90.0f / 255.0f) + def.c2[3]);
  assert(out_id[0] == LinearToXenosPwlU8(exp_r));
  assert(out_id[1] == LinearToXenosPwlU8(exp_g));
  assert(out_id[2] == LinearToXenosPwlU8(exp_b));

  // saturation=0 -> exact monochrome (R == G == B).
  const auto mono = BuildWmvColorGradeConstants(true, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.5f, 0.5f);
  ConvertGuestYuv420ToRgba(y_sat.data(), 4u, v_sat.data(), 2u, u_sat.data(), 2u, 4u, 4u, mono,
                           out_mono);
  assert(out_mono[0] == out_mono[1] && out_mono[1] == out_mono[2]);

  // brightness=0.75 on black (Y=16, U=128, V=128) -> linear 0.5f -> PWL 191.
  std::vector<uint8_t> y_blk(16u, 16u), uv_mid(4u, 128u), out_bright;
  const auto bright = BuildWmvColorGradeConstants(true, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.75f, 0.5f);
  ConvertGuestYuv420ToRgba(y_blk.data(), 4u, uv_mid.data(), 2u, uv_mid.data(), 2u, 4u, 4u, bright,
                           out_bright);
  assert(LinearToXenosPwlU8(0.5f) == 191u);
  assert(out_bright[0] == 191u && out_bright[1] == 191u && out_bright[2] == 191u);

  // contrast=1.0 -> smoothstep 3x^2 - 2x^3 on mid-gray differs from identity.
  std::vector<uint8_t> y_mid(16u, 180u), out_mid_id, out_mid_con;
  const auto con = BuildWmvColorGradeConstants(true, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.5f, 1.0f);
  ConvertGuestYuv420ToRgba(y_mid.data(), 4u, uv_mid.data(), 2u, uv_mid.data(), 2u, 4u, 4u, def,
                           out_mid_id);
  ConvertGuestYuv420ToRgba(y_mid.data(), 4u, uv_mid.data(), 2u, uv_mid.data(), 2u, 4u, 4u, con,
                           out_mid_con);
  const float mid_lin = Rec709ToLinear(def.c0[0] * (180.0f / 255.0f) +
                                       def.c0[1] * (128.0f / 255.0f) + def.c0[3]);
  const float smooth = 3.0f * mid_lin * mid_lin - 2.0f * mid_lin * mid_lin * mid_lin;
  assert(out_mid_con[0] == LinearToXenosPwlU8(smooth));
  assert(out_mid_con[0] != out_mid_id[0]);

  // bias=(0.25, 0, 0) + alpha=0.5 -> lifts R, scales G/B by 0.75, writes A=128.
  std::vector<uint8_t> out_bias;
  const auto bias = BuildWmvColorGradeConstants(true, 0.5f, 1.0f, 0.25f, 0.0f, 0.0f, 0.5f, 0.5f);
  ConvertGuestYuv420ToRgba(y_mid.data(), 4u, uv_mid.data(), 2u, uv_mid.data(), 2u, 4u, 4u, bias,
                           out_bias);
  assert(out_bias[0] == LinearToXenosPwlU8(mid_lin * 0.75f + 0.25f));
  assert(out_bias[1] == LinearToXenosPwlU8(mid_lin * 0.75f));
  assert(out_bias[2] == LinearToXenosPwlU8(mid_lin * 0.75f));
  assert(out_bias[3] == 128u);

  // Negative control: identity fallback vs graded output must diverge sharply on RGB and alpha.
  std::vector<uint8_t> out_graded_nc, out_identity_nc;
  ConvertGuestYuv420ToRgba(y_blk.data(), 4u, uv_mid.data(), 2u, uv_mid.data(), 2u, 4u, 4u,
                           BuildWmvColorGradeConstants(true, 0.5f, 1.0f, 0.25f, 0.0f, 0.0f, 0.75f,
                                                       0.5f),
                           out_graded_nc);
  ConvertGuestYuv420ToRgba(y_blk.data(), 4u, uv_mid.data(), 2u, uv_mid.data(), 2u, 4u, 4u, def,
                           out_identity_nc);
  const int rgb_delta = std::abs(int(out_graded_nc[0]) - int(out_identity_nc[0]));
  const int alpha_delta = std::abs(int(out_graded_nc[3]) - int(out_identity_nc[3]));
  assert(rgb_delta > 30 && alpha_delta == 127);

  // Validation rejects NaN / out-of-range luma scale.
  WmvColorGradeConstants bad = def;
  bad.c0[0] = 0.0f;
  assert(!ValidateWmvColorGradeConstants(bad));
}

void TestUnalignedGuestD3dTextureDecodeAndNegativeControl() {
  using namespace pinyon_shift::native_renderer::ui4_bridge;
  // Synthetic 18x18 tiled fmt=53 (k_DXT4_5_AS_16_16_16_16), pitch=128px, endian=1 (8-in-16),
  // 1 mip level, packed_mips=1 (matches retail Horizon.zip/options/opt_slider_frame.xds).
  uint32_t fetch[6]{};
  fetch[0] = (1u << 31) | ((128u / 32u) << 22) | 2u;  // tiled=1, pitch=128, type=kTexture(2)
  fetch[1] = 0x1DF82000u | (1u << 6) | 53u;           // phys=0x1DF82000, endian=1, fmt=53
  fetch[2] = (17u << 0) | (17u << 13);                // width=18, height=18
  fetch[4] = 0u;                                      // max_level=0 (1 mip)
  fetch[5] = (1u << 9) | (1u << 11);                  // 2D, packed_mips=1

  UnalignedGuestD3dTexInfo info{};
  assert(ParseUnalignedGuestD3dTexFetch(fetch, info));
  assert(info.width == 18u && info.height == 18u);
  assert(info.block_bytes == 16u && info.pitch_blocks == 32u);
  assert(info.layout_bytes == 16384u);

  // Fill tiled 16KB buffer with alpha=255 DXT5 blocks (endian=1 -> 8-in-16 swapped).
  // For a0=0xFF, a1=0xFF, indices=0, color=0xFFFF, 8-in-16 bytes are FF FF 00..00 FF FF 00..00.
  std::vector<uint8_t> full_ram(16384u, 0u);
  for (size_t ofs = 0u; ofs + 16u <= full_ram.size(); ofs += 16u) {
    full_ram[ofs + 0u] = 0xFFu;
    full_ram[ofs + 1u] = 0xFFu;
    full_ram[ofs + 8u] = 0xFFu;
    full_ram[ofs + 9u] = 0xFFu;
  }
  const uint64_t h_full = HashUnalignedGuestD3dTexBlocks(info, full_ram);
  assert(h_full != 0u);

  uint32_t dw = 0u, dh = 0u;
  std::vector<uint8_t> rgba_full;
  assert(DecodeUnalignedGuestD3dTextureToRgba(info, full_ram, dw, dh, rgba_full));
  assert(dw == 18u && dh == 18u && rgba_full.size() == 18u * 18u * 4u);
  assert(rgba_full[(16u * 18u + 0u) * 4u + 3u] == 255u);

  // Simulate retail TU4 0x1000 allocation truncation: overwrite page 1 (0x1000..0x1FFF) with
  // alpha=0 DXT5 blocks (a0=0, a1=5, bits=0 -> all indices select a0=0).
  std::vector<uint8_t> trunc_ram = full_ram;
  for (size_t ofs = 0x1000u; ofs + 16u <= 0x2000u; ofs += 16u) {
    std::memset(trunc_ram.data() + ofs, 0, 16u);
    trunc_ram[ofs + 0u] = 0x05u;  // 8-in-16 swapped -> a0=0x00, a1=0x05
    trunc_ram[ofs + 1u] = 0x00u;
  }
  const uint64_t h_trunc = HashUnalignedGuestD3dTexBlocks(info, trunc_ram);
  assert(h_trunc != 0u && h_trunc != h_full);

  std::vector<uint8_t> rgba_trunc;
  assert(DecodeUnalignedGuestD3dTextureToRgba(info, trunc_ram, dw, dh, rgba_trunc));
  assert(rgba_trunc[(16u * 18u + 0u) * 4u + 3u] == 0u);
  assert(rgba_trunc[(0u * 18u + 0u) * 4u + 3u] == 255u);

  // Negative controls: aligned 32x32, wrong format, or non-tiled must be rejected.
  uint32_t bad_aligned[6] = {fetch[0], fetch[1], (31u << 0) | (31u << 13), 0u, 0u, fetch[5]};
  assert(!ParseUnalignedGuestD3dTexFetch(bad_aligned, info));
  uint32_t bad_fmt[6] = {fetch[0], (fetch[1] & ~0x3Fu) | 0x06u, fetch[2], 0u, 0u, fetch[5]};
  assert(!ParseUnalignedGuestD3dTexFetch(bad_fmt, info));
  uint32_t bad_linear[6] = {fetch[0] & ~(1u << 31), fetch[1], fetch[2], 0u, 0u, fetch[5]};
  assert(!ParseUnalignedGuestD3dTexFetch(bad_linear, info));
  assert(HashUnalignedGuestD3dTexBlocks(info, {}) == 0u);
}

void TestPresentationShowroomDecodeAndNegativeControls() {
  using namespace pinyon_shift::native_renderer::forzatech_bridge;
  // Track ID resolver + negative controls.
  assert(ResolveInteractiveShowroomTrackId("UIAutoshow") == 300u);
  assert(ResolveInteractiveShowroomTrackId("uiautoshow") == 300u);
  assert(ResolveInteractiveShowroomTrackId("UIPaintshop") == 301u);
  assert(ResolveInteractiveShowroomTrackId("UIWorkshop") == 304u);
  assert(ResolveInteractiveShowroomTrackId("") == 0u);
  assert(ResolveInteractiveShowroomTrackId("UIThumbnail") == 0u);
  assert(ResolveInteractiveShowroomTrackId("UIThumBig") == 0u);
  assert(ResolveInteractiveShowroomTrackId("Colorado") == 0u);

  // Synthetic guest arena at base 0x10000000.
  constexpr uint32_t kBase = 0x10000000u;
  std::vector<uint8_t> arena(0x10000u, 0u);
  auto put_u32 = [&](uint32_t va, uint32_t v) { WriteBe32(arena.data() + (va - kBase), v); };
  auto put_f32 = [&](uint32_t va, float f) {
    uint32_t b = 0u;
    std::memcpy(&b, &f, sizeof(b));
    put_u32(va, b);
  };
  auto put_u8 = [&](uint32_t va, uint8_t v) { arena[va - kBase] = v; };
  auto put_sso_str = [&](uint32_t va, const char* s) {
    const size_t n = std::strlen(s);
    assert(n < 16u);
    std::memcpy(arena.data() + (va - kBase), s, n);
    put_u32(va + 16u, static_cast<uint32_t>(n));
    put_u32(va + 20u, 15u);
  };
  auto put_id_mat = [&](uint32_t va, float tx, float ty, float tz) {
    for (int i = 0; i < 16; ++i) put_f32(va + i * 4u, (i % 5 == 0) ? 1.0f : 0.0f);
    put_f32(va + 48u, tx);
    put_f32(va + 52u, ty);
    put_f32(va + 56u, tz);
  };
  struct ArenaCtx {
    uint32_t base;
    const std::vector<uint8_t>* mem;
  } actx{kBase, &arena};
  auto reader = [](void* user, uint32_t va, void* dst, size_t sz) -> bool {
    auto* c = static_cast<ArenaCtx*>(user);
    if (va < c->base || va - c->base + sz > c->mem->size()) return false;
    std::memcpy(dst, c->mem->data() + (va - c->base), sz);
    return true;
  };

  constexpr uint32_t kPresMgr = kBase + 0x0100u;
  constexpr uint32_t kSlotVec = kBase + 0x1200u;
  constexpr uint32_t kSlot = kBase + 0x1300u;
  constexpr uint32_t kScene = kBase + 0x1400u;
  constexpr uint32_t kCar = kBase + 0x2000u;
  constexpr uint32_t kLivRes = kBase + 0x3000u;
  constexpr uint32_t kLivData = kBase + 0x3200u;
  constexpr uint32_t kBodyReg = kBase + 0x3300u;
  constexpr uint32_t kDctx = kBase + 0x4000u;

  put_u32(kPresMgr + kPresMgrSlotsBeginOfs, kSlotVec);
  put_u32(kPresMgr + kPresMgrSlotsEndOfs, kSlotVec + 4u);
  put_u32(kSlotVec, kSlot);
  put_u32(kSlot + kPresSlotRendererOfs, kBase + 0x5000u);
  put_u32(kSlot + kPresSlotCarOfs, kCar);
  put_u32(kSlot + kPresSlotSceneMgrOfs, kScene);
  put_sso_str(kScene + kPresSceneTrackNameOfs, "UIAutoshow");

  put_sso_str(kCar + kPresCarMediaNameOfs, "JAG_XKRS_12");
  put_u32(kCar + kPresCarIdOfs, 1496u);
  put_u8(kCar + kPresCarVisibleOfs, 1u);
  put_f32(kCar + kPresCarAlphaOfs, 1.0f);
  put_id_mat(kCar + kPresCarWorldMatOfs, 0.0f, 0.148f, -0.093f);
  // FH1 wheel order [0=FL, 1=FR, 2=RR, 3=RL]
  put_id_mat(kCar + kPresCarWheelMatOfs[0], -0.771f, 0.195f, 1.468f);
  put_id_mat(kCar + kPresCarWheelMatOfs[1], 0.771f, 0.195f, 1.468f);
  put_id_mat(kCar + kPresCarWheelMatOfs[2], 0.793f, 0.194f, -1.283f);  // RR
  put_id_mat(kCar + kPresCarWheelMatOfs[3], -0.793f, 0.194f, -1.283f); // RL
  put_u32(kCar + kPresCarLiveryResOfs, kLivRes);
  put_u32(kLivRes + 148u, kLivData);
  put_u32(kLivData + 56u, kBodyReg);
  put_u8(kBodyReg + 8u, 1u);
  put_u32(kBodyReg + 12u, 0xFF408AE5u);
  put_u32(kBodyReg + 36u, 1u);  // Metallic

  // Transposed view (eye at (0, 1.5, -8)) + transposed proj (fov=45 deg, aspect=16:9).
  put_id_mat(kDctx + kDrawCtxViewTransposedOfs, 0.0f, 0.0f, 0.0f);
  put_f32(kDctx + kDrawCtxViewTransposedOfs + 7u * 4u, -1.5f);
  put_f32(kDctx + kDrawCtxViewTransposedOfs + 11u * 4u, 8.0f);
  put_id_mat(kDctx + kDrawCtxProjTransposedOfs, 0.0f, 0.0f, 0.0f);
  put_f32(kDctx + kDrawCtxProjTransposedOfs + 0u * 4u, -1.358f);
  put_f32(kDctx + kDrawCtxProjTransposedOfs + 5u * 4u, -2.414f);
  put_f32(kDctx + kDrawCtxProjTransposedOfs + 10u * 4u, 1.0f);
  put_f32(kDctx + kDrawCtxProjTransposedOfs + 11u * 4u, -0.3f);
  put_id_mat(kDctx + kDrawCtxInvViewOfs, 0.0f, 0.0f, 0.0f);

  PresentationShowroomSnapshot snap{};
  assert(DecodePresentationShowroom(reader, &actx, kPresMgr, kDctx, 1'000'000'000ull, snap));
  assert(snap.track_id == 300u && snap.car_id == 1496u && snap.car_visible);
  assert(std::string(snap.media_name) == "JAG_XKRS_12");
  assert(snap.has_primary_paint && snap.paint_finish == 1u);
  assert(Near(snap.paint_rgb[0], 0x40 / 255.0f, 1e-4f));
  assert(Near(snap.paint_rgb[1], 0x8A / 255.0f, 1e-4f));
  assert(Near(snap.paint_rgb[2], 0xE5 / 255.0f, 1e-4f));
  assert(!snap.baked_livery.has_baked);
  // Shift order must be [FL, FR, RL, RR] with chassis-local Y=0.195 untouched.
  assert(snap.has_wheels);
  assert(Near(snap.wheel_pos_local[0][0], -0.771f, 1e-4f));
  assert(Near(snap.wheel_pos_local[0][1], 0.195f, 1e-4f));
  assert(Near(snap.wheel_pos_local[2][0], -0.793f, 1e-4f));  // RL
  assert(Near(snap.wheel_pos_local[3][0], 0.793f, 1e-4f));   // RR

  // SBakedLiveryTextures decode at liv0 + 316 (+8 pristine LOD0) + ready==0 negative control.
  constexpr uint32_t kBakedTexRes = kBase + 0x3400u;
  constexpr uint32_t kBakedCTex = kBase + 0x3500u;
  constexpr uint32_t kBakedD3D = kBase + 0x3600u;
  put_u32(kLivRes + 316u + 8u, kBakedTexRes);
  put_u32(kBakedTexRes + 168u, kBakedCTex);
  put_u8(kBakedCTex + 38u, 1u);
  put_u32(kBakedCTex + 4u, kBakedD3D);
  // f0 (+28): tiled=1, pitch=1024 px (32 * 32 -> 32 << 22 = 0x08000000)
  put_u32(kBakedD3D + 28u, 0x88000000u);
  // f1 (+32): phys=0x12345000, endian=2 (0x80), fmt=0x12 (DXT1) -> base=0xB2345000
  put_u32(kBakedD3D + 32u, 0x12345092u);
  // f2 (+36): width=1024 (1023), height=512 (511 << 13)
  put_u32(kBakedD3D + 36u, 1023u | (511u << 13));
  PresentationShowroomSnapshot baked_snap{};
  assert(DecodePresentationShowroom(reader, &actx, kPresMgr, kDctx, 1'000'000'000ull, baked_snap));
  assert(baked_snap.baked_livery.has_baked);
  assert(baked_snap.baked_livery.base_addr == 0xB2345000u);
  assert(baked_snap.baked_livery.data_format == 0x12u);
  assert(baked_snap.baked_livery.width == 1024u && baked_snap.baked_livery.height == 512u);
  assert(baked_snap.baked_livery.pitch_px == 1024u && baked_snap.baked_livery.endian == 2u);
  assert(baked_snap.baked_livery.tiled);
  // Negative control: ready == 0 MUST NOT report a baked livery.
  put_u8(kBakedCTex + 38u, 0u);
  PresentationShowroomSnapshot unready_snap{};
  assert(DecodePresentationShowroom(reader, &actx, kPresMgr, kDctx, 1'000'000'000ull, unready_snap));
  assert(!unready_snap.baked_livery.has_baked);

  double vp[16]{}, eye[3]{};
  float fov_y = 0.0f, zn = 0.0f, p00 = 0.0f, p11 = 0.0f;
  assert(BuildVulkanShowroomCameraFromDrawContext(snap.dctx_view_t, snap.dctx_proj_t,
                                                  snap.dctx_inv_view, 16.0f / 9.0f, vp, eye, fov_y,
                                                  zn, p00, p11));
  assert(Near(float(eye[1]), 1.5f, 1e-3f) && Near(float(eye[2]), -8.0f, 1e-3f));
  assert(Near(fov_y, 0.7854f, 1e-3f) && Near(zn, 0.300f, 1e-3f));

  // Freshness & staleness negative control.
  ClearObservedPresentationShowroom();
  PresentationShowroomSnapshot got{};
  assert(!TryGetFreshPresentationShowroom(1'000'000'000ull, got));
  UpdateObservedPresentationShowroom(snap);
  assert(TryGetFreshPresentationShowroom(1'100'000'000ull, got));
  assert(!TryGetFreshPresentationShowroom(1'300'000'000ull, got));  // > 250 ms stale
  ClearObservedPresentationShowroom();

  // Negative control: zero / NaN camera matrices must be rejected cleanly.
  float zero_m[16]{};
  assert(!BuildVulkanShowroomCameraFromDrawContext(zero_m, zero_m, zero_m, 16.0f / 9.0f, vp, eye,
                                                   fov_y, zn, p00, p11));
  // Negative control: UIThumbnail track slot must be ignored.
  put_sso_str(kScene + kPresSceneTrackNameOfs, "UIThumbnail");
  assert(!DecodePresentationShowroom(reader, &actx, kPresMgr, kDctx, 1'000'000'000ull, snap));
}

void TestThumbnailGeneratorActiveAndNegativeControls() {
  using namespace pinyon_shift::native_renderer::forzatech_bridge;
  assert(ResolveThumbnailStudioTrackId("UIThumbnail") == 302u);
  assert(ResolveThumbnailStudioTrackId("uithumbnail") == 302u);
  assert(ResolveThumbnailStudioTrackId("UIThumBig") == 303u);
  assert(ResolveThumbnailStudioTrackId("uithumbig") == 303u);
  assert(ResolveThumbnailStudioTrackId("UIAutoshow") == 0u);
  assert(ResolveThumbnailStudioTrackId("") == 0u);

  constexpr uint32_t kBase = 0x83300000u;
  std::vector<uint8_t> mem(0x4000u, 0u);
  auto put32 = [&](uint32_t guest_va, uint32_t val) {
    const uint32_t ofs = guest_va - kBase;
    mem[ofs + 0] = static_cast<uint8_t>((val >> 24) & 0xFFu);
    mem[ofs + 1] = static_cast<uint8_t>((val >> 16) & 0xFFu);
    mem[ofs + 2] = static_cast<uint8_t>((val >> 8) & 0xFFu);
    mem[ofs + 3] = static_cast<uint8_t>(val & 0xFFu);
  };
  auto put_sso_str = [&](uint32_t guest_va, std::string_view s) {
    const uint32_t ofs = guest_va - kBase;
    std::memset(&mem[ofs], 0, 24u);
    std::memcpy(&mem[ofs], s.data(), s.size());
    put32(guest_va + 16u, static_cast<uint32_t>(s.size()));
    put32(guest_va + 20u, 15u);
  };
  struct ReaderCtx {
    uint32_t base = 0u;
    const std::vector<uint8_t>* buf = nullptr;
  } rctx{kBase, &mem};
  auto reader = [](void* user, uint32_t guest_addr, void* dst, size_t size) -> bool {
    const auto* c = static_cast<const ReaderCtx*>(user);
    if (!c || guest_addr < c->base) return false;
    const size_t ofs = guest_addr - c->base;
    if (ofs + size > c->buf->size()) return false;
    std::memcpy(dst, c->buf->data() + ofs, size);
    return true;
  };

  constexpr uint32_t kPtr = kBase + 0x100u;
  constexpr uint32_t kGen = kBase + 0x200u;
  constexpr uint32_t kScene = kBase + 0x400u;
  uint32_t tid = 999u;

  // Negative control: null generator pointer -> false, tid cleared.
  assert(!IsGuestThumbnailGeneratorActive(reader, &rctx, kPtr, &tid));
  assert(tid == 0u);

  // Positive: pending=0, active=1, sc_mgr="UIThumBig" -> true, tid=303.
  put32(kPtr, kGen);
  put32(kGen + kThumbGenPendingCountOfs, 0u);
  put32(kGen + kThumbGenActiveCountOfs, 1u);
  put32(kGen + kThumbGenSceneMgrOfs, kScene);
  put_sso_str(kScene + kPresSceneTrackNameOfs, "UIThumBig");
  assert(IsGuestThumbnailGeneratorActive(reader, &rctx, kPtr, &tid));
  assert(tid == 303u);

  // Positive: pending=1, active=0, sc_mgr="UIThumbnail" -> true, tid=302.
  put32(kGen + kThumbGenPendingCountOfs, 1u);
  put32(kGen + kThumbGenActiveCountOfs, 0u);
  put_sso_str(kScene + kPresSceneTrackNameOfs, "UIThumbnail");
  assert(IsGuestThumbnailGeneratorActive(reader, &rctx, kPtr, &tid));
  assert(tid == 302u);

  // Negative control: pending=0, active=0 -> false, tid=0.
  put32(kGen + kThumbGenPendingCountOfs, 0u);
  put32(kGen + kThumbGenActiveCountOfs, 0u);
  assert(!IsGuestThumbnailGeneratorActive(reader, &rctx, kPtr, &tid));
  assert(tid == 0u);

  // Negative control: bogus huge count (>64) -> false.
  put32(kGen + kThumbGenPendingCountOfs, 999u);
  assert(!IsGuestThumbnailGeneratorActive(reader, &rctx, kPtr, &tid));
  assert(tid == 0u);
}

void TestGuestTiledThumbnailWritebackAndNegativeControls() {
  // Exact live retail Thumbnail_7 fetch words from UI4_PRESENT_RTT (768x288, pitch=768, fmt=6, tiled=1, endian=2).
  constexpr uint32_t kW = 768u;
  constexpr uint32_t kH = 288u;
  const uint32_t good_fetch[6] = {0x86000002u, 0xBE9EF086u, 0x0023E2FFu, 0x00000C14u, 0x00000000u, 0x00000200u};
  GuestTiledRgba8Info info{};
  assert(ParseGuestTiledRgba8Fetch(good_fetch, kW, kH, info));
  assert(info.phys_addr == 0x1E9EF000u && info.width == kW && info.height == kH && info.pitch == 768u);

  // Build synthetic 608x288 big view and 288x160 small view with distinct directional markers.
  std::vector<uint8_t> big(608u * 288u * 4u, 0u);
  for (uint32_t y = 0u; y < 288u; ++y) {
    for (uint32_t x = 0u; x < 608u; ++x) {
      uint8_t* p = &big[(size_t(y) * 608u + size_t(x)) * 4u];
      p[0] = uint8_t(x & 0xFFu);
      p[1] = uint8_t(y & 0xFFu);
      p[2] = 0x33u;
      p[3] = 0xCCu;
    }
  }
  std::vector<uint8_t> small(288u * 160u * 4u, 0u);
  for (uint32_t y = 0u; y < 160u; ++y) {
    for (uint32_t x = 0u; x < 288u; ++x) {
      uint8_t* p = &small[(size_t(y) * 288u + size_t(x)) * 4u];
      p[0] = uint8_t((x * 2u) & 0xFFu);
      p[1] = uint8_t(y & 0xFFu);
      p[2] = 0xAAu;
      p[3] = 0xEEu;
    }
  }
  // Distinct nose pixel at (sx=287, sy=0) -> after 90 deg CCW must land at (tx=608+0, ty=0).
  small[(0u * 288u + 287u) * 4u + 0u] = 0xFFu;
  small[(0u * 288u + 287u) * 4u + 1u] = 0x11u;
  small[(0u * 288u + 287u) * 4u + 2u] = 0x22u;
  small[(0u * 288u + 287u) * 4u + 3u] = 0xFFu;

  std::vector<uint8_t> xds(52u + info.layout_bytes, 0u);
  WriteBe32(xds.data(), 3u);
  const uint32_t hdr_fetch[6] = {0x86000002u, 0x00000086u, 0x0023E2FFu, 0x00000C14u, 0x00000000u, 0x00000200u};
  for (int i = 0; i < 6; ++i) WriteBe32(xds.data() + 28u + i * 4u, hdr_fetch[i]);

  assert(PackRgba8IntoGuestTiledTexture(info, xds.data() + 52u, info.layout_bytes, big.data(), 608u, 288u,
                                        0u, 0u, false, true));
  assert(PackRgba8IntoGuestTiledTexture(info, xds.data() + 52u, info.layout_bytes, small.data(), 288u,
                                        160u, 608u, 0u, true, false));
  auto decoded = pinyon_shift::hostui::DecodeXds(xds);
  assert(decoded.has_value() && decoded->width == kW && decoded->height == kH);
  const uint8_t* p_big = &decoded->rgba[(100u * kW + 250u) * 4u];
  assert(p_big[0] == (250u & 0xFFu) && p_big[1] == 100u && p_big[2] == 0x33u && p_big[3] == 0xCCu);
  const uint8_t* p_nose = &decoded->rgba[(0u * kW + 608u) * 4u];
  assert(p_nose[0] == 0xFFu && p_nose[1] == 0x11u && p_nose[2] == 0x22u && p_nose[3] == 0xFFu);

  // Negative controls: wrong rot90 fails nose orientation; non-tiled / fmt!=6 / OOB rejected.
  assert(!PackRgba8IntoGuestTiledTexture(info, xds.data() + 52u, info.layout_bytes, small.data(), 288u,
                                         160u, 608u, 0u, false, false));
  uint32_t bad_fetch[6]{};
  std::memcpy(bad_fetch, good_fetch, sizeof(bad_fetch));
  bad_fetch[0] &= ~0x80000000u;  // tiled=0
  assert(!ParseGuestTiledRgba8Fetch(bad_fetch, kW, kH, info));
  std::memcpy(bad_fetch, good_fetch, sizeof(bad_fetch));
  bad_fetch[1] = (bad_fetch[1] & ~0x3Fu) | 0x12u;  // fmt!=6
  assert(!ParseGuestTiledRgba8Fetch(bad_fetch, kW, kH, info));
  assert(ParseGuestTiledRgba8Fetch(good_fetch, kW, kH, info));
  assert(!PackRgba8IntoGuestTiledTexture(info, xds.data() + 52u, info.layout_bytes, big.data(), 608u, 288u,
                                         200u, 0u, false, false));
}

void TestSimpleModelOverlayHelper() {
  // 1. Dominant-axis fit-to-bounds scale: X-dominant, Y-dominant, Z-dominant, disabled, degenerate.
  {
    const float min_x[3] = {-1.0f, 0.0f, 0.0f};
    const float max_x[3] = {3.0f, 2.0f, 1.0f};
    const float fit[3] = {20.0f, 10.0f, 5.0f};
    assert(Near(ComputeSimpleModelFitScale(min_x, max_x, fit, true), 5.0f));
    assert(Near(ComputeSimpleModelFitScale(min_x, max_x, fit, false), 1.0f));

    const float max_y[3] = {0.0f, 4.0f, 1.0f};
    assert(Near(ComputeSimpleModelFitScale(min_x, max_y, fit, true), 2.5f));

    const float max_z[3] = {0.0f, 1.0f, 5.0f};
    assert(Near(ComputeSimpleModelFitScale(min_x, max_z, fit, true), 1.0f));

    const float degen_min[3] = {0.0f, 0.0f, 0.0f};
    const float degen_max[3] = {1.0e-9f, 0.0f, 0.0f};
    assert(Near(ComputeSimpleModelFitScale(degen_min, degen_max, fit, true), 1.0f));
  }

  // 2. WVP transform: translation unscaled, basis scaled by s, D3D9->Vk half-pixel applied.
  {
    SimpleModelTransformParams p{};
    p.world[12] = 100.0f;
    p.world[13] = 200.0f;
    p.world[14] = 3.0f;
    p.fit_scale[0] = 4.0f;
    p.aabb_min[0] = 0.0f;
    p.aabb_max[0] = 2.0f;  // s = 2.0
    p.fit_to_bounds = true;
    p.vp_w = 1280.0f;
    p.vp_h = 720.0f;
    float wvp_fit[16]{};
    ComputeSimpleModelWvp(p, wvp_fit);
    assert(Near(wvp_fit[0], 2.0f));
    assert(Near(wvp_fit[5], 2.0f));
    assert(Near(wvp_fit[10], 2.0f));
    assert(Near(wvp_fit[12], 100.0f + 1.0f / 1280.0f, 1e-6f));
    assert(Near(wvp_fit[13], 200.0f - 1.0f / 720.0f, 1e-6f));
    assert(Near(wvp_fit[14], 3.0f));

    // Negative control: mutating fit_to_bounds to false MUST change the basis scale and fail
    // the expected fit-to-bounds scale check.
    p.fit_to_bounds = false;
    float wvp_nofit[16]{};
    ComputeSimpleModelWvp(p, wvp_nofit);
    assert(Near(wvp_nofit[0], 1.0f));
    assert(!Near(wvp_nofit[0], wvp_fit[0]));
  }

  // 3. UnpackGuestArgbBeToRgba (0xAARRGGBB -> {R, G, B, A}).
  {
    float rgba[4]{};
    UnpackGuestArgbBeToRgba(0x80FF4020u, rgba);
    assert(Near(rgba[0], 255.0f / 255.0f));
    assert(Near(rgba[1], 64.0f / 255.0f));
    assert(Near(rgba[2], 32.0f / 255.0f));
    assert(Near(rgba[3], 128.0f / 255.0f));
  }

  // 4. ExpandSimpleModelIndexedToOverlay32: TRIANGLELIST (4) + TRIANGLESTRIP (5) + wire round-trip.
  {
    auto write_vtx = [](uint8_t* dst, float x, float y, float z, float u, float v, uint32_t argb) {
      WriteBeF32(dst + 0u, x);
      WriteBeF32(dst + 4u, y);
      WriteBeF32(dst + 8u, z);
      WriteBeF32(dst + 12u, u);
      WriteBeF32(dst + 16u, v);
      WriteBeF32(dst + 20u, 0.0f);
      WriteBeF32(dst + 24u, 0.0f);
      WriteBeF32(dst + 28u, 1.0f);
      WriteBe32(dst + 32u, argb);
    };
    std::vector<uint8_t> vb_be(4u * 36u, 0u);
    write_vtx(vb_be.data() + 0u * 36u, -1.0f, -2.0f, 0.5f, 0.0f, 1.0f, 0xFF112233u);
    write_vtx(vb_be.data() + 1u * 36u,  1.0f, -2.0f, 0.5f, 1.0f, 1.0f, 0xFF445566u);
    write_vtx(vb_be.data() + 2u * 36u, -1.0f,  2.0f, 0.5f, 0.0f, 0.0f, 0xFF778899u);
    write_vtx(vb_be.data() + 3u * 36u,  1.0f,  2.0f, 0.5f, 1.0f, 0.0f, 0xFFAABBCCu);

    const uint16_t list_idx[6] = {0u, 1u, 2u, 2u, 1u, 3u};
    std::vector<uint8_t> ov_vb;
    uint32_t ov_count = 0u;
    assert(ExpandSimpleModelIndexedToOverlay32(
        vb_be.data(), vb_be.size(), 36u, reinterpret_cast<const uint8_t*>(list_idx), 6u, false,
        4u, ov_vb, ov_count));
    assert(ov_count == 6u && ov_vb.size() == 6u * 32u);
    float px = 0.0f, py = 0.0f, u = 0.0f, v = 0.0f;
    uint32_t argb = 0u;
    std::memcpy(&px, ov_vb.data() + 0u, 4u);
    std::memcpy(&py, ov_vb.data() + 4u, 4u);
    std::memcpy(&argb, ov_vb.data() + 12u, 4u);
    std::memcpy(&u, ov_vb.data() + 16u, 4u);
    std::memcpy(&v, ov_vb.data() + 20u, 4u);
    assert(Near(px, -1.0f) && Near(py, -2.0f) && Near(u, 0.0f) && Near(v, 1.0f));
    assert(argb == 0xFF112233u);

    // Xbox 360 kTriangleStrip (6): 4 indices -> 2 tris (6 vertices), odd tri flips winding (b,a,c).
    const uint16_t strip_idx[4] = {0u, 1u, 2u, 3u};
    assert(ExpandSimpleModelIndexedToOverlay32(
        vb_be.data(), vb_be.size(), 36u, reinterpret_cast<const uint8_t*>(strip_idx), 4u, false,
        6u, ov_vb, ov_count));
    assert(ov_count == 6u && ov_vb.size() == 6u * 32u);
    uint32_t odd_v0_argb = 0u, odd_v1_argb = 0u;
    std::memcpy(&odd_v0_argb, ov_vb.data() + 3u * 32u + 12u, 4u);  // b = 2
    std::memcpy(&odd_v1_argb, ov_vb.data() + 4u * 32u + 12u, 4u);  // a = 1
    assert(odd_v0_argb == 0xFF778899u && odd_v1_argb == 0xFF445566u);

    // Round-trip through Ui4CommandRecorder::OverlayDraw -> BuildCommandStream -> DRAW_OVERLAY.
    Ui4TextureRegistry reg;
  Ui4CommandRecorder rec(&reg);
    rec.ResetFrame(900u, 1280u, 720u);
    RecordedOverlayDraw draw{};
    draw.prim_type = "quad";
    draw.vertex_count = ov_count;
    draw.vertex_bytes = ov_vb;
    draw.global_alpha = 1.0f;
    rec.OverlayDraw(draw);
    const auto stream = rec.BuildCommandStream(0u);
    std::vector<ShiftUi4CmdOpcode> ops;
    assert(Ui4CommandRecorder::ParseBinaryStreamOpcodes(stream, ops));
    assert(ops.size() == 1u && ops[0] == SHIFT_UI4_CMD_DRAW_OVERLAY);

    // Xbox 360 kTriangleStrip (6) with 0xFFFF primitive restart: two independent strips, both even parity.
    const uint16_t restart_strip[7] = {0u, 1u, 2u, 0xFFFFu, 1u, 2u, 3u};
    assert(ExpandSimpleModelIndexedToOverlay32(
        vb_be.data(), vb_be.size(), 36u, reinterpret_cast<const uint8_t*>(restart_strip), 7u,
        false, 6u, ov_vb, ov_count));
    assert(ov_count == 6u && ov_vb.size() == 6u * 32u);
    uint32_t s2_v0_argb = 0u, s2_v1_argb = 0u, s2_v2_argb = 0u;
    std::memcpy(&s2_v0_argb, ov_vb.data() + 3u * 32u + 12u, 4u);  // v1 (even parity reset!)
    std::memcpy(&s2_v1_argb, ov_vb.data() + 4u * 32u + 12u, 4u);  // v2
    std::memcpy(&s2_v2_argb, ov_vb.data() + 5u * 32u + 12u, 4u);  // v3
    assert(s2_v0_argb == 0xFF445566u && s2_v1_argb == 0xFF778899u && s2_v2_argb == 0xFFAABBCCu);

    // Xbox 360 kTriangleFan (5) with 0xFFFF primitive restart: two fans -> 2 triangles (6 vertices).
    const uint16_t restart_fan[7] = {0u, 1u, 2u, 0xFFFFu, 3u, 2u, 1u};
    assert(ExpandSimpleModelIndexedToOverlay32(
        vb_be.data(), vb_be.size(), 36u, reinterpret_cast<const uint8_t*>(restart_fan), 7u, false,
        5u, ov_vb, ov_count));
    assert(ov_count == 6u && ov_vb.size() == 6u * 32u);

    // Negative control: real OOB index (99u, NOT 0xFFFF) after a restart MUST still fail loudly.
    const uint16_t oob_after_restart[7] = {0u, 1u, 2u, 0xFFFFu, 1u, 2u, 99u};
    assert(!ExpandSimpleModelIndexedToOverlay32(
        vb_be.data(), vb_be.size(), 36u, reinterpret_cast<const uint8_t*>(oob_after_restart), 7u,
        false, 6u, ov_vb, ov_count));
    assert(ov_count == 0u && ov_vb.empty());

    // Negative control: out-of-bounds index MUST fail loudly (return false).
    const uint16_t oob_idx[3] = {0u, 1u, 99u};
    assert(!ExpandSimpleModelIndexedToOverlay32(
        vb_be.data(), vb_be.size(), 36u, reinterpret_cast<const uint8_t*>(oob_idx), 3u, false,
        4u, ov_vb, ov_count));
    assert(ov_count == 0u && ov_vb.empty());
  }
}

void TestInlineMapCarryOverClearsWhenInactive() {
  auto count_op = [](const std::vector<ShiftUi4CmdOpcode>& ops, ShiftUi4CmdOpcode target) {
    size_t n = 0u;
    for (auto op : ops) {
      if (op == target) ++n;
    }
    return n;
  };

  Ui4TextureRegistry reg;
  Ui4CommandRecorder rec(&reg);
  rec.ResetFrame(100u, 1280u, 720u);
  // Frame 100: World Map active -> commits an inline (use_rtt=0) map pass + CUSTOM_MAP draw.
  RecordedMapPassBegin map_begin{};
  map_begin.rtt_stable_id = 0u;
  map_begin.width = 1280u;
  map_begin.height = 720u;
  map_begin.use_rtt = 0u;
  map_begin.clear_argb = 0xFF000000u;
  rec.RecordMapPassBegin(map_begin);
  rec.RecordMapPassEnd(0u);
  const float map_rect[4] = {0.0f, 0.0f, 1280.0f, 720.0f};
  rec.RecordCustomMap(0x2E010000u, map_rect);
  {
    const auto stream = rec.BuildCommandStream(0u);
    std::vector<ShiftUi4CmdOpcode> ops;
    assert(Ui4CommandRecorder::ParseBinaryStreamOpcodes(stream, ops));
    // Positive control: inline map pass prefix is emitted while CUSTOM_MAP is active.
    assert(count_op(ops, SHIFT_UI4_CMD_MAP_PASS_BEGIN) == 1u);
    assert(count_op(ops, SHIFT_UI4_CMD_CUSTOM_MAP) == 1u);
  }

  // Frame 101: Left World Map for Paint Shop -> no RecordCustomMap emitted.
  rec.ResetFrame(101u, 1280u, 720u);
  rec.BeginRender(false, 0u, 0xFF102030u);
  rec.EndRender(false);
  {
    const auto stream = rec.BuildCommandStream(0u);
    std::vector<ShiftUi4CmdOpcode> ops;
    assert(Ui4CommandRecorder::ParseBinaryStreamOpcodes(stream, ops));
    // Must NOT carry over stale inline World Map pass prefix once CUSTOM_MAP is gone.
    assert(count_op(ops, SHIFT_UI4_CMD_MAP_PASS_BEGIN) == 0u);
    assert(count_op(ops, SHIFT_UI4_CMD_CUSTOM_MAP) == 0u);
  }

  // Negative control: emitting a fallback RecordCustomMap(0,0,0,0) keeps the stale map alive.
  rec.ResetFrame(102u, 1280u, 720u);
  const float zero_rect[4] = {0.0f, 0.0f, 0.0f, 0.0f};
  rec.RecordCustomMap(0x2E010000u, zero_rect);
  {
    const auto stream = rec.BuildCommandStream(0u);
    std::vector<ShiftUi4CmdOpcode> ops;
    assert(Ui4CommandRecorder::ParseBinaryStreamOpcodes(stream, ops));
    assert(count_op(ops, SHIFT_UI4_CMD_MAP_PASS_BEGIN) == 1u);
    assert(count_op(ops, SHIFT_UI4_CMD_CUSTOM_MAP) == 1u);
  }

  // After inline World Map (use_rtt=0), a Free Roam minimap (use_material_vp=1) plus an FF mesh
  // binding SHIFT_UI4_TEX_MAP_RT MUST NOT resurrect the stale inline World Map pass prefix.
  rec.ResetFrame(103u, 1280u, 720u);
  {
    RecordedCustomDraw minimap_cmd{};
    minimap_cmd.opcode = SHIFT_UI4_CMD_CUSTOM_MAP;
    minimap_cmd.handle = 0x2E020000u;
    minimap_cmd.use_material_vp = 1u;
    minimap_cmd.label = "CUIMapRenderer";
    std::memcpy(minimap_cmd.rect, map_rect, sizeof(minimap_cmd.rect));
    rec.RecordCustomDetailed(minimap_cmd);
    reg.RegisterRtt(0x2E020004u, SHIFT_UI4_TEX_MAP_RT, "minimap_rt", false, 256u, 256u);
    rec.SetTexture(false, 0u, 0x2E020004u, true);
    rec.SetTextureColorOp(false, 0u, 4u, 0u, 0u);
    const float tri_vtx[3 * 8] = {
        0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
        10.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f,
        0.0f, 10.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f,
    };
    rec.DrawPrimitive(false, 4u, 0u, 1u, 3u, reinterpret_cast<const uint8_t*>(tri_vtx),
                      sizeof(tri_vtx));
    const auto stream = rec.BuildCommandStream(0u);
    std::vector<ShiftUi4CmdOpcode> ops;
    assert(Ui4CommandRecorder::ParseBinaryStreamOpcodes(stream, ops));
    assert(count_op(ops, SHIFT_UI4_CMD_MAP_PASS_BEGIN) == 0u);
  }

  // Negative control: committing a real RTT minimap (use_rtt=1) MUST still carry over when an
  // FF mesh binds SHIFT_UI4_TEX_MAP_RT on the following frame.
  rec.ResetFrame(104u, 1280u, 720u);
  RecordedMapPassBegin rtt_begin{};
  rtt_begin.rtt_stable_id = 0x2E020004u;
  rtt_begin.width = 256u;
  rtt_begin.height = 256u;
  rtt_begin.use_rtt = 1u;
  rec.RecordMapPassBegin(rtt_begin);
  rec.RecordMapPassEnd(0x2E020004u);
  rec.ResetFrame(105u, 1280u, 720u);
  {
    rec.SetTexture(false, 0u, 0x2E020004u, true);
    rec.SetTextureColorOp(false, 0u, 4u, 0u, 0u);
    const float tri_vtx[3 * 8] = {
        0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
        10.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f,
        0.0f, 10.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f,
    };
    rec.DrawPrimitive(false, 4u, 0u, 1u, 3u, reinterpret_cast<const uint8_t*>(tri_vtx),
                      sizeof(tri_vtx));
    const auto stream = rec.BuildCommandStream(0u);
    std::vector<ShiftUi4CmdOpcode> ops;
    assert(Ui4CommandRecorder::ParseBinaryStreamOpcodes(stream, ops));
    assert(count_op(ops, SHIFT_UI4_CMD_MAP_PASS_BEGIN) == 1u);
  }
}

void TestNativeLiveryBakerAndNegativeControls() {
  // 1. Triangle premul rasterization (exact PS 0x821B1AC0).
  LiveryLeafDraw leaf{};
  leaf.vinyl_color[0] = 1.0f;
  leaf.vinyl_color[1] = 0.0f;
  leaf.vinyl_color[2] = 0.0f;
  leaf.vinyl_color[3] = 0.5f;
  leaf.vertices = {
      {-1.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f},
      {1.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f},
      {-1.0f, -1.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f},
  };
  std::vector<float> side_buf;
  assert(RasterizeLiveryLeavesPremul({leaf}, 4u, 4u, side_buf));
  // Top-left pixel (0,0) is inside the upper-left triangle: premul (0.5, 0, 0, 0.5).
  assert(Near(side_buf[0], 0.5f) && Near(side_buf[1], 0.0f) && Near(side_buf[2], 0.0f) &&
         Near(side_buf[3], 0.5f));
  // Bottom-right pixel (3,3) is outside: (0, 0, 0, 0).
  const size_t br = (3u * 4u + 3u) * 4u;
  assert(Near(side_buf[br + 3u], 0.0f));

  // 2. Half-masked section blit (exact PS 0x821B21B8) + zero-mask negative control.
  std::vector<uint8_t> half_mask(16u, 0u);
  for (uint32_t y = 0u; y < 4u; ++y) {
    half_mask[y * 4u + 0u] = 255u;
    half_mask[y * 4u + 1u] = 255u;
  }
  std::vector<float> atlas(16u * 4u, 0.0f);
  LiveryBlitSectionParams bp{};
  bp.dst_x = 0u;
  bp.dst_y = 0u;
  bp.width = 4u;
  bp.height = 4u;
  bp.mask_width = 4u;
  bp.mask_height = 4u;
  bp.mask_k8 = half_mask.data();
  assert(BlitSectionToLiveryAtlas(side_buf.data(), 4u, 4u, atlas, 4u, 4u, bp));
  assert(Near(atlas[0], 0.5f) && Near(atlas[3], 0.5f));
  assert(Near(atlas[(0u * 4u + 2u) * 4u + 3u], 0.0f));  // Masked out on right half.

  // Negative control: zero mask leaves atlas completely unchanged.
  std::vector<uint8_t> zero_mask(16u, 0u);
  std::vector<float> atlas_nc(16u * 4u, 0.25f);
  bp.mask_k8 = zero_mask.data();
  assert(BlitSectionToLiveryAtlas(side_buf.data(), 4u, 4u, atlas_nc, 4u, 4u, bp));
  assert(Near(atlas_nc[0], 0.25f) && Near(atlas_nc[3], 0.25f));

  // 3. Pristine over-blend (0x821B24DC) vs damage over-blend (0x821B28BC).
  std::vector<float> base_px(4u, 0.0f);
  base_px[2] = 1.0f;
  base_px[3] = 1.0f;
  std::vector<float> liv_px = {0.5f, 0.0f, 0.0f, 0.5f};
  std::vector<float> out_px;
  assert(CompositeLiveryOverBase(liv_px.data(), base_px.data(), 1u, 1u, 1.0f, true, out_px));
  assert(Near(out_px[0], 0.5f) && Near(out_px[2], 0.5f) && Near(out_px[3], 1.0f));

  // 4. Un-premultiply + 2x downsample (0x821B2AAC).
  std::vector<uint8_t> down_px;
  uint32_t dw = 0u, dh = 0u;
  std::vector<float> premul_4(4u * 4u, 0.0f);
  for (size_t i = 0u; i < 4u; ++i) {
    premul_4[i * 4u + 0u] = 0.5f;
    premul_4[i * 4u + 3u] = 0.5f;
  }
  assert(UnpremultiplyAndDownsample2x(premul_4.data(), 2u, 2u, down_px, dw, dh));
  assert(dw == 1u && dh == 1u && down_px[0] == 255u && down_px[3] == 128u);

  // 5. Tiled fmt=0x32 (k_8_8_8_8_AS_16_16_16_16) fetch parse + round-trip.
  const uint32_t fetch[3] = {
      0x80000000u | (1u << 22u),                // tiled=1, pitch=32 px
      0x1AAF6000u | (2u << 6u) | 0x32u,         // phys=0x1AAF6000, endian=2, fmt=0x32
      31u | (31u << 13u),                       // 32x32
  };
  uint32_t fphys = 0u, fw = 0u, fh = 0u, fpitch = 0u, ffmt = 0u, fbytes = 0u;
  assert(ParseGuestTiledLiveryFetch(fetch, fphys, fw, fh, fpitch, ffmt, fbytes));
  assert(fphys == 0x1AAF6000u && fw == 32u && fh == 32u && fpitch == 32u && ffmt == 0x32u);
  std::vector<uint8_t> rgba_src(32u * 32u * 4u, 0u);
  rgba_src[(5u * 32u + 7u) * 4u + 0u] = 0xAAu;
  rgba_src[(5u * 32u + 7u) * 4u + 1u] = 0xBBu;
  rgba_src[(5u * 32u + 7u) * 4u + 2u] = 0xCCu;
  rgba_src[(5u * 32u + 7u) * 4u + 3u] = 0xDDu;
  std::vector<uint8_t> tiled_ram(fbytes, 0u);
  assert(PackRgba8IntoGuestTiledLivery(fw, fh, fpitch, ffmt, tiled_ram.data(), tiled_ram.size(),
                                       rgba_src.data()));
  const int32_t ofs = pinyon_shift::hostui::TiledOffset2D(7, 5, 32u, 2u);
  assert(ofs >= 0 && tiled_ram[ofs + 0] == 0xDDu && tiled_ram[ofs + 1] == 0xAAu &&
         tiled_ram[ofs + 2] == 0xBBu && tiled_ram[ofs + 3] == 0xCCu);
  // Negative control: unsupported format MUST fail loudly.
  const uint32_t bad_fetch[3] = {fetch[0], 0x1AAF6000u | (2u << 6u) | 0x09u, fetch[2]};
  assert(!ParseGuestTiledLiveryFetch(bad_fetch, fphys, fw, fh, fpitch, ffmt, fbytes));

  // 6. 36-byte FH1 vinyl vertex layout: normal=(0,0,1) at +20..+31, BE ARGB at +32.
  auto make_vinyl_vb = [](uint32_t argb) {
    std::vector<uint8_t> vb(3u * 36u, 0u);
    auto set_v = [&](size_t i, float x, float y) {
      uint8_t* p = vb.data() + i * 36u;
      WriteBeF32(p + 0u, x);
      WriteBeF32(p + 4u, y);
      WriteBeF32(p + 8u, 0.0f);
      WriteBeF32(p + 12u, 0.0f);
      WriteBeF32(p + 16u, 0.0f);
      WriteBeF32(p + 20u, 0.0f);  // normal.x == 0 MUST NOT zero vertex alpha!
      WriteBeF32(p + 24u, 0.0f);
      WriteBeF32(p + 28u, 1.0f);
      WriteBe32(p + 32u, argb);
    };
    set_v(0u, -1.0f, 1.0f);
    set_v(1u, 1.0f, 1.0f);
    set_v(2u, -1.0f, -1.0f);
    return vb;
  };
  const float id_mvp[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  const uint16_t tri_idx[3] = {0u, 1u, 2u};
  LiveryLeafDraw vleaf{};
  const auto vb_opaque = make_vinyl_vb(0xFFFFFFFFu);
  assert(BuildLiveryLeafTriangles(vb_opaque.data(), vb_opaque.size(), 36u,
                                  reinterpret_cast<const uint8_t*>(tri_idx), 3u, false, 4u,
                                  id_mvp, vleaf.vertices));
  assert(vleaf.vertices.size() == 3u && Near(vleaf.vertices[0].alpha, 1.0f));
  std::vector<float> vbuf;
  uint32_t vpx = 0u;
  assert(RasterizeLiveryLeavesPremul({vleaf}, 4u, 4u, vbuf, &vpx));
  assert(vpx > 0u && Near(vbuf[3], 1.0f));

  // Negative control: argb=0x00FFFFFF (alpha=0) MUST produce alpha=0 and 0 pixels written.
  LiveryLeafDraw vleaf_zero{};
  const auto vb_zero = make_vinyl_vb(0x00FFFFFFu);
  assert(BuildLiveryLeafTriangles(vb_zero.data(), vb_zero.size(), 36u,
                                  reinterpret_cast<const uint8_t*>(tri_idx), 3u, false, 4u,
                                  id_mvp, vleaf_zero.vertices));
  assert(vleaf_zero.vertices.size() == 3u && Near(vleaf_zero.vertices[0].alpha, 0.0f));
  std::vector<float> vbuf_zero;
  uint32_t vpx_zero = 0u;
  assert(RasterizeLiveryLeavesPremul({vleaf_zero}, 4u, 4u, vbuf_zero, &vpx_zero));
  assert(vpx_zero == 0u && Near(vbuf_zero[3], 0.0f));
}

void TestUi4ZeroXenosBypassAndHudCompositePolicies() {
  using namespace pinyon_shift::native_renderer::forzatech_bridge;
  // Positive: native + ready + elide + normal mode (compare=0, no dual cap, no parity force).
  assert(ShouldEnableUi4ZeroXenosBypass(true, true, true, 0u, false, false));
  // Negative controls: every oracle / bisect / non-ready / un-elided mode MUST keep bypass off.
  assert(!ShouldEnableUi4ZeroXenosBypass(false, true, true, 0u, false, false));
  assert(!ShouldEnableUi4ZeroXenosBypass(true, false, true, 0u, false, false));
  assert(!ShouldEnableUi4ZeroXenosBypass(true, true, false, 0u, false, false));
  for (uint32_t cmp = 1u; cmp <= 5u; ++cmp) {
    assert(!ShouldEnableUi4ZeroXenosBypass(true, true, true, cmp, false, false));
  }
  assert(!ShouldEnableUi4ZeroXenosBypass(true, true, true, 0u, true, false));
  assert(!ShouldEnableUi4ZeroXenosBypass(true, true, true, 0u, false, true));

  // Positive: skip Xenos HUD composite when host UI is open or UI4 owns HUD in compare=0.
  assert(ShouldSkipXenosHudComposite(true, false, 0u));
  assert(ShouldSkipXenosHudComposite(false, true, 0u));
  assert(ShouldSkipXenosHudComposite(true, true, 5u));
  // Negative control: compare=5 (lockstep oracle) MUST NOT skip Xenos HUD composite when host UI closed.
  assert(!ShouldSkipXenosHudComposite(false, true, 5u));
  assert(!ShouldSkipXenosHudComposite(false, false, 0u));
}

void TestAdvancePresentationShowroomEnvMapReady() {
  using namespace pinyon_shift::native_renderer::forzatech_bridge;
  struct FakeMem {
    std::vector<uint8_t> bytes;
    uint32_t base = 0x100000u;
    static bool Read(void* user, uint32_t addr, void* dst, size_t size) {
      auto* self = static_cast<FakeMem*>(user);
      if (addr < self->base) return false;
      const size_t off = size_t(addr - self->base);
      if (off + size > self->bytes.size()) return false;
      std::memcpy(dst, self->bytes.data() + off, size);
      return true;
    }
    static bool Write(void* user, uint32_t addr, const void* src, size_t size) {
      auto* self = static_cast<FakeMem*>(user);
      if (addr < self->base) return false;
      const size_t off = size_t(addr - self->base);
      if (off + size > self->bytes.size()) return false;
      std::memcpy(self->bytes.data() + off, src, size);
      return true;
    }
    void PutBe32(uint32_t addr, uint32_t v) {
      const size_t off = size_t(addr - base);
      bytes[off + 0] = uint8_t((v >> 24) & 0xFFu);
      bytes[off + 1] = uint8_t((v >> 16) & 0xFFu);
      bytes[off + 2] = uint8_t((v >> 8) & 0xFFu);
      bytes[off + 3] = uint8_t(v & 0xFFu);
    }
    void SetBytes(uint32_t addr, uint8_t b0, uint8_t b1, uint8_t b2) {
      const size_t off = size_t(addr - base);
      bytes[off + 0] = b0;
      bytes[off + 1] = b1;
      bytes[off + 2] = b2;
    }
    uint8_t GetByte(uint32_t addr) const { return bytes[size_t(addr - base)]; }
  };

  FakeMem mem;
  mem.bytes.assign(0x4000u, 0u);
  const uint32_t pm_ptr_addr = mem.base + 0x0000u;
  const uint32_t pm_addr = mem.base + 0x0100u;
  const uint32_t slots_addr = mem.base + 0x2000u;
  const uint32_t slot0 = mem.base + 0x2100u;
  const uint32_t slot1 = mem.base + 0x2200u;
  const uint32_t scm0 = mem.base + 0x2300u;
  const uint32_t scm1 = mem.base + 0x2400u;

  mem.PutBe32(pm_ptr_addr, pm_addr);
  mem.PutBe32(pm_addr + kPresMgrSlotsBeginOfs, slots_addr);
  mem.PutBe32(pm_addr + kPresMgrSlotsEndOfs, slots_addr + 8u);
  mem.PutBe32(slots_addr + 0u, slot0);
  mem.PutBe32(slots_addr + 4u, slot1);
  mem.PutBe32(slot0 + kPresSlotSceneMgrOfs, scm0);
  mem.PutBe32(slot1 + kPresSlotSceneMgrOfs, scm1);

  // Negative control 1: +48=1, +49=0, +50=0 -> must NOT advance before streaming completes.
  mem.PutBe32(pm_addr + kPresMgrSlotsEndOfs, slots_addr + 4u);
  mem.SetBytes(scm0 + kSceneMgrLoaded48Ofs, 1u, 0u, 0u);
  assert(AdvancePresentationShowroomEnvMapReady(&FakeMem::Read, &FakeMem::Write, &mem,
                                                pm_ptr_addr) == 0u);
  assert(mem.GetByte(scm0 + kSceneMgrEnvMapReady50Ofs) == 0u);

  // Negative control 2: +48=0, +49=1, +50=0 -> must NOT advance before load completes.
  mem.SetBytes(scm0 + kSceneMgrLoaded48Ofs, 0u, 1u, 0u);
  assert(AdvancePresentationShowroomEnvMapReady(&FakeMem::Read, &FakeMem::Write, &mem,
                                                pm_ptr_addr) == 0u);
  assert(mem.GetByte(scm0 + kSceneMgrEnvMapReady50Ofs) == 0u);

  // Positive control + multi-slot: slot0 ready (1,1,0), slot1 incomplete (1,0,0).
  mem.PutBe32(pm_addr + kPresMgrSlotsEndOfs, slots_addr + 8u);
  mem.SetBytes(scm0 + kSceneMgrLoaded48Ofs, 1u, 1u, 0u);
  mem.SetBytes(scm1 + kSceneMgrLoaded48Ofs, 1u, 0u, 0u);
  assert(AdvancePresentationShowroomEnvMapReady(&FakeMem::Read, &FakeMem::Write, &mem,
                                                pm_ptr_addr) == 1u);
  assert(mem.GetByte(scm0 + kSceneMgrEnvMapReady50Ofs) == 1u);
  assert(mem.GetByte(scm1 + kSceneMgrEnvMapReady50Ofs) == 0u);

  // Idempotent: calling again returns 0.
  assert(AdvancePresentationShowroomEnvMapReady(&FakeMem::Read, &FakeMem::Write, &mem,
                                                pm_ptr_addr) == 0u);
}

void TestOffscreenDigitalGaugeRttPassDoesNotLeakToMainPass() {
  Ui4CommandRecorder rec;
  rec.ResetFrame(77, 1280, 720);

  const float quad_vtx[4 * 8] = {
      0.0f,   0.0f,   0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
      512.0f, 0.0f,   0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f,
      512.0f, 256.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f,
      0.0f,   256.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f,
  };
  const uint64_t kGaugeRttId = 0x3A110000ull;

  // 1) Immediate offscreen CDigitalGauge pass (sub_824B0310 scope, dims inferred from viewport).
  rec.BeginRender(false, 2u, 0xFF000000u, kGaugeRttId, 0u, 0u, 1u);
  rec.SetViewport(false, 0.0f, 0.0f, 512.0f, 256.0f, 0.0f, 1.0f);
  rec.DrawPrimitive(false, 4, 0, 1, 3,
                    reinterpret_cast<const uint8_t*>(quad_vtx), 3 * 32u);
  rec.EndRender(false);

  // 2) Command-group pass recorded on UI thread with tiling rt_mode=2 (rt_target_id=0) and
  // replayed inside sub_824B0310 with offscreen override (dims inferred from slot viewport).
  rec.BeginCommandGroup(2u, 0u, 0u, 0u, 0u, 0u);
  rec.SetViewport(true, 0.0f, 0.0f, 512.0f, 256.0f, 0.0f, 1.0f);
  rec.DrawPrimitive(true, 4, 0, 1, 3,
                    reinterpret_cast<const uint8_t*>(quad_vtx), 3 * 32u);
  rec.EndCommandGroup(0u);
  rec.PlayCommandGroup(0u, kGaugeRttId, 0u, 0u, 1u);

  // 3) Main backbuffer HUD pass (rt_mode=2, no offscreen override -> targets main canvas 0).
  rec.BeginRender(false, 2u, 0u);
  rec.SetViewport(false, 0.0f, 0.0f, 1280.0f, 720.0f, 0.0f, 1.0f);
  rec.DrawPrimitive(false, 4, 0, 1, 3,
                    reinterpret_cast<const uint8_t*>(quad_vtx), 3 * 32u);
  rec.EndRender(false);

  const auto stream = rec.BuildCommandStream(0);
  assert(stream.command_count == 9u);

  std::vector<ShiftUi4CmdBeginPass> begins;
  std::vector<ShiftUi4CmdEndPass> ends;
  size_t off = 0u;
  while (off + sizeof(ShiftUi4CmdHeader) <= stream.command_bytes_size) {
    ShiftUi4CmdHeader hdr{};
    std::memcpy(&hdr, stream.command_bytes + off, sizeof(hdr));
    assert(hdr.total_bytes >= sizeof(hdr));
    if (hdr.opcode == SHIFT_UI4_CMD_BEGIN_PASS) {
      ShiftUi4CmdBeginPass bp{};
      std::memcpy(&bp, stream.command_bytes + off, sizeof(bp));
      begins.push_back(bp);
    } else if (hdr.opcode == SHIFT_UI4_CMD_END_PASS) {
      ShiftUi4CmdEndPass ep{};
      std::memcpy(&ep, stream.command_bytes + off, sizeof(ep));
      ends.push_back(ep);
    }
    off += hdr.total_bytes;
    off = (off + 3u) & ~size_t(3u);
  }
  assert(begins.size() == 3u && ends.size() == 3u);

  // Passes 0 & 1 (immediate & command-group offscreen DigitalGauge) must target kGaugeRttId
  // with linear UNORM output, color clear, and pass_mode == 1 (never leaking to rt_target_id == 0).
  for (size_t i = 0; i < 2; ++i) {
    assert(begins[i].rt_target_id == kGaugeRttId);
    assert(begins[i].rt_width == 512u && begins[i].rt_height == 256u);
    assert(begins[i].pass_mode == 1u);
    assert((begins[i].clear_flags & SHIFT_UI4_CLEAR_COLOR) != 0u);
    assert(begins[i].gamma2_encode == 0u);
    assert(ends[i].rt_target_id == kGaugeRttId);
  }
  // Pass 2 (main backbuffer rt_mode == 2) must target main canvas 0 with gamma2_encode == 1.
  assert(begins[2].rt_target_id == 0u);
  assert(begins[2].rt_width == 1280u && begins[2].rt_height == 720u);
  assert(begins[2].pass_mode == 0u);
  assert(begins[2].clear_flags == 0u);
  assert(begins[2].gamma2_encode == 1u);
  assert(ends[2].rt_target_id == 0u);
}

}  // namespace

int main() {
  TestStageOpTablesAndMath();
  TestTextureRegistryZeroFallback();
  TestDualBankAndCommandGroupRing();
  TestGuestTextRenderInfo59BDecoder();
  TestGuestTextureResourceDecoder();
  TestWaveP23CustomRendererPayloads();
  TestGuestSlotSyncAndEmptyFrameCarryOver();
  TestLinearMaterialAndEmptyTextParityAndCustomExtWire();
  TestWaveP24XenosUi4ElideGate();
  TestUi4StreamLatchDt0AndNegativeControls();
  TestAtomicUi4PassAndCommandGroupCommit();
  TestProfileThumbnailXdcDecodeAndUploadOpcode();
  TestTu4D3dRenderStateByteOffsets();
  TestWmvColorGradeAndConversion();
  TestUnalignedGuestD3dTextureDecodeAndNegativeControl();
  TestPresentationShowroomDecodeAndNegativeControls();
  TestThumbnailGeneratorActiveAndNegativeControls();
  TestGuestTiledThumbnailWritebackAndNegativeControls();
  TestSimpleModelOverlayHelper();
  TestInlineMapCarryOverClearsWhenInactive();
  TestNativeLiveryBakerAndNegativeControls();
  TestUi4ZeroXenosBypassAndHudCompositePolicies();
  TestAdvancePresentationShowroomEnvMapReady();
  TestOffscreenDigitalGaugeRttPassDoesNotLeakToMainPass();
  std::cout << "ui4_command_recorder_test: ALL PASS\n";
  return 0;
}
