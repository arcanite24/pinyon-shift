#include "native_renderer/ui4_bridge/ui4_command_recorder.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace pinyon_shift::native_renderer::ui4_bridge {

namespace {

const char* OpcodeToName(ShiftUi4CmdOpcode op) noexcept {
  switch (static_cast<uint32_t>(op)) {
    case static_cast<uint32_t>(SHIFT_UI4_CMD_BEGIN_PASS): return "BEGIN_PASS";
    case static_cast<uint32_t>(SHIFT_UI4_CMD_END_PASS): return "END_PASS";
    case static_cast<uint32_t>(SHIFT_UI4_CMD_DRAW_FF_MESH): return "DRAW_FF_MESH";
    case static_cast<uint32_t>(SHIFT_UI4_CMD_DRAW_TEXT): return "DRAW_TEXT";
    case static_cast<uint32_t>(SHIFT_UI4_CMD_DRAW_OVERLAY): return "DRAW_OVERLAY";
    case static_cast<uint32_t>(SHIFT_UI4_CMD_CUSTOM_MAP): return "CUSTOM_MAP";
    case static_cast<uint32_t>(SHIFT_UI4_CMD_CUSTOM_MOVIE): return "CUSTOM_MOVIE";
    case static_cast<uint32_t>(SHIFT_UI4_CMD_CUSTOM_PRESENT): return "CUSTOM_PRESENT";
    case static_cast<uint32_t>(SHIFT_UI4_CMD_UPLOAD_RGBA_TEX): return "UPLOAD_RGBA_TEX";
    case static_cast<uint32_t>(SHIFT_UI4_CMD_MAP_PASS_BEGIN): return "MAP_PASS_BEGIN";
    case static_cast<uint32_t>(SHIFT_UI4_CMD_MAP_DRAW): return "MAP_DRAW";
    case static_cast<uint32_t>(SHIFT_UI4_CMD_MAP_PASS_END): return "MAP_PASS_END";
    case static_cast<uint32_t>(SHIFT_UI4_CMD_OFFSCREEN_RTT): return "OFFSCREEN_RTT";
    default: return "UNKNOWN";
  }
}

void AppendJsonEscaped(std::ostringstream& os, const std::string& s) {
  os << '"';
  for (unsigned char c : s) {
    switch (c) {
      case '"': os << "\\\""; break;
      case '\\': os << "\\\\"; break;
      case '\n': os << "\\n"; break;
      case '\r': os << "\\r"; break;
      case '\t': os << "\\t"; break;
      default:
        if (c < 0x20u) {
          os << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(c)
             << std::dec;
        } else {
          os << static_cast<char>(c);
        }
        break;
    }
  }
  os << '"';
}

void AppendFloatArray(std::ostringstream& os, const float* vals, size_t n) {
  os << '[';
  for (size_t i = 0; i < n; ++i) {
    if (i > 0) os << ',';
    os << std::setprecision(6) << vals[i];
  }
  os << ']';
}

void AppendRenderStateJson(std::ostringstream& os, const ShiftUi4RenderState& rs) {
  os << "{\"alpha_blend_enable\":" << int(rs.alpha_blend_enable)
     << ",\"src_blend\":" << int(rs.src_blend)
     << ",\"dst_blend\":" << int(rs.dst_blend)
     << ",\"blend_op\":" << int(rs.blend_op)
     << ",\"alpha_test_enable\":" << int(rs.alpha_test_enable)
     << ",\"alpha_func\":" << int(rs.alpha_func)
     << ",\"alpha_ref\":" << int(rs.alpha_ref)
     << ",\"cull_mode\":" << int(rs.cull_mode)
     << ",\"z_enable\":" << int(rs.z_enable)
     << ",\"z_write_enable\":" << int(rs.z_write_enable)
     << ",\"z_func\":" << int(rs.z_func)
     << ",\"scissor_enable\":" << int(rs.scissor_enable)
     << ",\"scissor_rect\":[" << rs.scissor_rect[0] << ',' << rs.scissor_rect[1] << ','
     << rs.scissor_rect[2] << ',' << rs.scissor_rect[3] << ']'
     << ",\"stencil_enable\":" << int(rs.stencil_enable)
     << ",\"stencil_func\":" << int(rs.stencil_func)
     << ",\"stencil_ref\":" << int(rs.stencil_ref)
     << ",\"stencil_pass\":" << int(rs.stencil_pass)
     << ",\"viewport\":";
  AppendFloatArray(os, rs.viewport, 6);
  os << '}';
}

void AppendTexRefJson(std::ostringstream& os, const RegisteredUi4Texture& t) {
  os << "{\"kind\":" << int(t.kind)
     << ",\"stable_id\":" << t.guest_key
     << ",\"vfs_path\":";
  AppendJsonEscaped(os, t.vfs_path);
  os << ",\"is_srgb\":" << (t.is_srgb ? 1 : 0)
     << ",\"width\":" << t.width
     << ",\"height\":" << t.height << '}';
}

inline size_t Align4(size_t n) noexcept { return (n + 3u) & ~size_t(3u); }

// Maps 0-based Xenos CompareFunction (xenos.h:677) to 1-based D3D9 D3DCMPFUNC (1..8)
// expected by ShiftFixedFuncUiExecutor::map_d3d_cmp / alpha_test_vec.
inline uint8_t XenosCmpToD3d9(uint32_t fn) noexcept {
  return static_cast<uint8_t>((fn & 0x7u) + 1u);
}

// Maps 0-based Xenos BlendOp (xenos.h:719) to 1-based D3D9 D3DBLENDOP (1..5)
// expected by ShiftFixedFuncUiExecutor::map_d3d_blend_op.
inline uint8_t XenosBlendOpToD3d9(uint32_t op) noexcept {
  switch (op & 0x7u) {
    case 0u: return 1u;  // kAdd -> D3DBLENDOP_ADD
    case 1u: return 2u;  // kSubtract -> D3DBLENDOP_SUBTRACT
    case 2u: return 4u;  // kMin -> D3DBLENDOP_MIN
    case 3u: return 5u;  // kMax -> D3DBLENDOP_MAX
    case 4u: return 3u;  // kRevSubtract -> D3DBLENDOP_REVSUBTRACT
    default: return 1u;
  }
}

void AppendBytes(std::vector<uint8_t>& out, const void* data, size_t bytes) {
  if (bytes == 0 || data == nullptr) return;
  const auto* p = static_cast<const uint8_t*>(data);
  out.insert(out.end(), p, p + bytes);
}

void AppendZeroPadTo4(std::vector<uint8_t>& out) {
  const size_t pad = Align4(out.size()) - out.size();
  for (size_t i = 0; i < pad; ++i) out.push_back(0u);
}

uint32_t OverlayPrimTypeToWire(const std::string& prim_type) noexcept {
  if (prim_type == "line") return 0u;
  if (prim_type == "quad") return 1u;
  if (prim_type == "circle") return 2u;
  if (prim_type == "rounded_line") return 3u;
  if (prim_type == "line_strip") return 4u;
  return 1u;
}

std::vector<uint16_t> Utf8ToUtf16LeFallback(const std::string& utf8) {
  std::vector<uint16_t> out;
  out.reserve(utf8.size());
  size_t i = 0;
  while (i < utf8.size()) {
    const uint8_t c = static_cast<uint8_t>(utf8[i]);
    uint32_t cp = 0;
    if (c < 0x80u) {
      cp = c;
      i += 1;
    } else if ((c & 0xE0u) == 0xC0u && i + 1 < utf8.size()) {
      cp = ((c & 0x1Fu) << 6) | (static_cast<uint8_t>(utf8[i + 1]) & 0x3Fu);
      i += 2;
    } else if ((c & 0xF0u) == 0xE0u && i + 2 < utf8.size()) {
      cp = ((c & 0x0Fu) << 12) | ((static_cast<uint8_t>(utf8[i + 1]) & 0x3Fu) << 6) |
           (static_cast<uint8_t>(utf8[i + 2]) & 0x3Fu);
      i += 3;
    } else {
      cp = '?';
      i += 1;
    }
    out.push_back(static_cast<uint16_t>(cp <= 0xFFFFu ? cp : '?'));
  }
  return out;
}

bool ActiveCommandsReferenceMapRt(const std::vector<RecordedUi4Command>& cmds) noexcept {
  for (const auto& c : cmds) {
    if (c.opcode != SHIFT_UI4_CMD_DRAW_FF_MESH) continue;
    const uint32_t ns = std::min<uint32_t>(c.ff_mesh.stage_count, SHIFT_UI4_MAX_STAGES);
    for (uint32_t s = 0; s < ns; ++s) {
      if (c.ff_mesh.stages[s].tex.kind == SHIFT_UI4_TEX_MAP_RT) return true;
    }
  }
  return false;
}

bool ActiveCommandsReferenceInlineCustomMap(const std::vector<RecordedUi4Command>& cmds) noexcept {
  for (const auto& c : cmds) {
    if (c.opcode == SHIFT_UI4_CMD_CUSTOM_MAP && c.custom.use_material_vp == 0u) return true;
  }
  return false;
}

}  // namespace

Ui4CommandRecorder::BankState::BankState() {
  for (int i = 0; i < 4; ++i) {
    material.ambient[i] = 1.0f;
    material.diffuse[i] = 1.0f;
    material.emissive[i] = 0.0f;
    material.specular[i] = 0.0f;
  }
  material.specular_power = 1.0f;
  material.opacity = 1.0f;
  material.blur_step[0] = 0.0f;
  material.blur_step[1] = 0.0f;
  material.specular_enabled = 0;
  rs.alpha_blend_enable = 1;
  rs.src_blend = 5;  // SRCALPHA
  rs.dst_blend = 6;  // INVSRCALPHA
  rs.blend_op = 1;   // ADD
  rs.cull_mode = 1;  // NONE
  rs.z_func = 4;     // LESSEQUAL
  rs.viewport[0] = 0.0f;
  rs.viewport[1] = 0.0f;
  rs.viewport[2] = 1280.0f;
  rs.viewport[3] = 720.0f;
  rs.viewport[4] = 0.0f;
  rs.viewport[5] = 1.0f;
}

Ui4CommandRecorder::Ui4CommandRecorder(Ui4TextureRegistry* texture_registry)
    : textures_(texture_registry) {}

namespace {
bool HasVisibleUiDraws(const std::vector<RecordedUi4Command>& cmds) noexcept {
  for (const auto& cmd : cmds) {
    switch (cmd.opcode) {
      case SHIFT_UI4_CMD_DRAW_FF_MESH:
      case SHIFT_UI4_CMD_DRAW_TEXT:
      case SHIFT_UI4_CMD_DRAW_OVERLAY:
      case SHIFT_UI4_CMD_CUSTOM_MOVIE:
      case SHIFT_UI4_CMD_CUSTOM_PRESENT:
        return true;
      default:
        break;
    }
  }
  return false;
}
}  // namespace

void Ui4CommandRecorder::ResetFrame(uint32_t frame_index, uint32_t canvas_w, uint32_t canvas_h) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (HasVisibleUiDraws(frame_commands_)) {
    last_nonempty_commands_ = frame_commands_;
    consecutive_empty_frames_ = 0u;
  } else {
    ++consecutive_empty_frames_;
    if (consecutive_empty_frames_ > kMaxEmptyCarryFrames) {
      last_nonempty_commands_.clear();
    }
  }
  frame_index_ = frame_index;
  canvas_w_ = canvas_w;
  canvas_h_ = canvas_h;
  frame_commands_.clear();
  // Never carry uncommitted immediate-pass staging across frame boundaries (prevents
  // unbalanced BeginRender calls from stacking 2x/3x HUD draws into a later frame).
  // Double-buffered cmd_staging_ring_/cmd_committed_ring_ stays intact across frames.
  if (imm_pass_depth_ > 0u || !imm_staging_commands_.empty()) {
    ++diag_.torn_pass_deferred;
    imm_pass_depth_ = 0u;
    imm_rt_target_stack_.clear();
    imm_staging_commands_.clear();
  }
  {
    std::lock_guard<std::mutex> mlock(map_mutex_);
    map_updated_this_frame_ = false;
  }
  packed_binary_.clear();
}

void Ui4CommandRecorder::EmitCommand(bool is_cmd, RecordedUi4Command cmd) {
  if (is_cmd) {
    const uint32_t idx = record_index_ % SHIFT_UI4_CMD_GROUP_RING_SIZE;
    if (!cmd_slot_recording_[idx]) return;
    cmd_staging_ring_[idx].push_back(std::move(cmd));
  } else if (imm_pass_depth_ > 0u) {
    imm_staging_commands_.push_back(std::move(cmd));
  } else {
    frame_commands_.push_back(std::move(cmd));
  }
}

void Ui4CommandRecorder::BeginRender(bool is_cmd, uint32_t rt_mode, uint32_t clear_argb,
                                     uint64_t rt_target_id, uint32_t rt_width, uint32_t rt_height,
                                     uint8_t pass_mode) {
  std::lock_guard<std::mutex> lock(mutex_);
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_BEGIN_PASS;
  cmd.pass_rt_mode = rt_mode;
  cmd.pass_clear_argb = clear_argb;
  cmd.pass_rt_target_id = rt_target_id;
  cmd.pass_rt_width = rt_width;
  cmd.pass_rt_height = rt_height;
  cmd.pass_mode = pass_mode;
  if (!is_cmd) {
    ++imm_pass_depth_;
    imm_rt_target_stack_.push_back(rt_target_id);
    imm_staging_commands_.push_back(std::move(cmd));
  } else {
    const uint32_t idx = record_index_ % SHIFT_UI4_CMD_GROUP_RING_SIZE;
    cmd_slot_rt_target_id_[idx] = rt_target_id;
    EmitCommand(true, std::move(cmd));
  }
}

void Ui4CommandRecorder::EndRender(bool is_cmd) {
  std::lock_guard<std::mutex> lock(mutex_);
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_END_PASS;
  if (!is_cmd) {
    if (!imm_rt_target_stack_.empty()) {
      cmd.pass_rt_target_id = imm_rt_target_stack_.back();
      imm_rt_target_stack_.pop_back();
    }
    if (imm_pass_depth_ > 0u) {
      imm_staging_commands_.push_back(std::move(cmd));
      --imm_pass_depth_;
      if (imm_pass_depth_ == 0u) {
        // Backfill offscreen RTT dimensions from recorded draw viewport when caller
        // did not know texture dimensions at BeginRender time (e.g. CDigitalGauge).
        if (!imm_staging_commands_.empty() &&
            imm_staging_commands_[0].opcode == SHIFT_UI4_CMD_BEGIN_PASS &&
            imm_staging_commands_[0].pass_rt_target_id != 0u &&
            (imm_staging_commands_[0].pass_rt_width == 0u ||
             imm_staging_commands_[0].pass_rt_height == 0u)) {
          for (const auto& c : imm_staging_commands_) {
            float vw = 0.0f;
            float vh = 0.0f;
            if (c.opcode == SHIFT_UI4_CMD_DRAW_FF_MESH) {
              vw = c.ff_mesh.rs.viewport[2];
              vh = c.ff_mesh.rs.viewport[3];
            } else if (c.opcode == SHIFT_UI4_CMD_DRAW_TEXT) {
              vw = c.text.rs.viewport[2];
              vh = c.text.rs.viewport[3];
            }
            if (vw >= 16.0f && vh >= 16.0f && vw <= 4096.0f && vh <= 4096.0f) {
              imm_staging_commands_[0].pass_rt_width = static_cast<uint32_t>(vw + 0.5f);
              imm_staging_commands_[0].pass_rt_height = static_cast<uint32_t>(vh + 0.5f);
              break;
            }
          }
        }
        // Atomically commit the entire completed immediate pass into frame_commands_.
        for (auto& c : imm_staging_commands_) {
          frame_commands_.push_back(std::move(c));
        }
        imm_staging_commands_.clear();
      }
    } else {
      frame_commands_.push_back(std::move(cmd));
    }
  } else {
    const uint32_t idx = record_index_ % SHIFT_UI4_CMD_GROUP_RING_SIZE;
    cmd.pass_rt_target_id = cmd_slot_rt_target_id_[idx];
    EmitCommand(true, std::move(cmd));
  }
}

void Ui4CommandRecorder::BeginCommandGroup(uint32_t rt_mode, uint32_t slot_index,
                                           uint64_t rt_target_id, uint32_t rt_width,
                                           uint32_t rt_height, uint8_t pass_mode) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (slot_index != UINT32_MAX) {
    record_index_ = slot_index % SHIFT_UI4_CMD_GROUP_RING_SIZE;
  }
  const uint32_t idx = record_index_ % SHIFT_UI4_CMD_GROUP_RING_SIZE;
  auto& staging = cmd_staging_ring_[idx];
  staging.clear();
  cmd_slot_recording_[idx] = true;
  cmd_slot_rt_target_id_[idx] = rt_target_id;
  is_recording_cmd_group_ = true;
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_BEGIN_PASS;
  cmd.pass_rt_mode = rt_mode;
  cmd.pass_rt_target_id = rt_target_id;
  cmd.pass_rt_width = rt_width;
  cmd.pass_rt_height = rt_height;
  cmd.pass_mode = pass_mode;
  staging.push_back(std::move(cmd));
}

void Ui4CommandRecorder::EndCommandGroup(uint32_t slot_index) {
  std::lock_guard<std::mutex> lock(mutex_);
  const uint32_t idx = (slot_index != UINT32_MAX)
                           ? (slot_index % SHIFT_UI4_CMD_GROUP_RING_SIZE)
                           : (record_index_ % SHIFT_UI4_CMD_GROUP_RING_SIZE);
  if (!cmd_slot_recording_[idx]) return;
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_END_PASS;
  cmd.pass_rt_target_id = cmd_slot_rt_target_id_[idx];
  cmd_staging_ring_[idx].push_back(std::move(cmd));
  // Atomically publish the finished staging buffer as the committed slot snapshot so
  // concurrent PlayCommandGroup calls never observe a cleared or partial command group.
  cmd_committed_ring_[idx].swap(cmd_staging_ring_[idx]);
  cmd_staging_ring_[idx].clear();
  cmd_slot_recording_[idx] = false;
  is_recording_cmd_group_ = false;
  for (bool active : cmd_slot_recording_) {
    if (active) {
      is_recording_cmd_group_ = true;
      break;
    }
  }
  record_index_ = (idx + 1u) % SHIFT_UI4_CMD_GROUP_RING_SIZE;
}

void Ui4CommandRecorder::PlayCommandGroup(uint32_t slot_index, uint64_t override_rt_target_id,
                                          uint32_t override_rt_width, uint32_t override_rt_height,
                                          uint8_t override_pass_mode) {
  std::lock_guard<std::mutex> lock(mutex_);
  const uint32_t idx = (slot_index != UINT32_MAX)
                           ? (slot_index % SHIFT_UI4_CMD_GROUP_RING_SIZE)
                           : (play_index_ % SHIFT_UI4_CMD_GROUP_RING_SIZE);
  if (cmd_slot_recording_[idx]) {
    ++diag_.torn_group_avoided;
  }
  const auto& slot = cmd_committed_ring_[idx];
  uint32_t eff_w = override_rt_width;
  uint32_t eff_h = override_rt_height;
  bool slot_has_begin = false;
  bool slot_has_end = false;
  if (override_rt_target_id != 0u) {
    for (const auto& cmd : slot) {
      if (cmd.opcode == SHIFT_UI4_CMD_BEGIN_PASS) slot_has_begin = true;
      if (cmd.opcode == SHIFT_UI4_CMD_END_PASS) slot_has_end = true;
      if (eff_w == 0u || eff_h == 0u) {
        float vw = 0.0f;
        float vh = 0.0f;
        if (cmd.opcode == SHIFT_UI4_CMD_DRAW_FF_MESH) {
          vw = cmd.ff_mesh.rs.viewport[2];
          vh = cmd.ff_mesh.rs.viewport[3];
        } else if (cmd.opcode == SHIFT_UI4_CMD_DRAW_TEXT) {
          vw = cmd.text.rs.viewport[2];
          vh = cmd.text.rs.viewport[3];
        }
        if (vw >= 16.0f && vh >= 16.0f && vw <= 4096.0f && vh <= 4096.0f) {
          eff_w = static_cast<uint32_t>(vw + 0.5f);
          eff_h = static_cast<uint32_t>(vh + 0.5f);
        }
      }
    }
    if (!slot.empty() && !slot_has_begin) {
      RecordedUi4Command bp{};
      bp.opcode = SHIFT_UI4_CMD_BEGIN_PASS;
      bp.pass_rt_target_id = override_rt_target_id;
      bp.pass_rt_width = eff_w;
      bp.pass_rt_height = eff_h;
      bp.pass_mode = override_pass_mode;
      EmitCommand(false, std::move(bp));
    }
  }
  for (const auto& cmd : slot) {
    if (cmd.opcode == SHIFT_UI4_CMD_DRAW_FF_MESH || cmd.opcode == SHIFT_UI4_CMD_DRAW_TEXT) {
      ++diag_.cmd_group_replayed_draws;
    }
    if (override_rt_target_id != 0u &&
        (cmd.opcode == SHIFT_UI4_CMD_BEGIN_PASS || cmd.opcode == SHIFT_UI4_CMD_END_PASS)) {
      RecordedUi4Command rewritten = cmd;
      rewritten.pass_rt_target_id = override_rt_target_id;
      if (rewritten.opcode == SHIFT_UI4_CMD_BEGIN_PASS) {
        rewritten.pass_rt_width = eff_w;
        rewritten.pass_rt_height = eff_h;
        rewritten.pass_mode = override_pass_mode;
      }
      EmitCommand(false, std::move(rewritten));
    } else {
      EmitCommand(false, cmd);
    }
  }
  if (override_rt_target_id != 0u && !slot.empty() && !slot_has_end) {
    RecordedUi4Command ep{};
    ep.opcode = SHIFT_UI4_CMD_END_PASS;
    ep.pass_rt_target_id = override_rt_target_id;
    EmitCommand(false, std::move(ep));
  }
  // Consume the committed slot on playback so TU4's 12-slot catch-up loop never
  // replays stale command groups from earlier frames (prevents 2x/3x HUD stacking).
  cmd_committed_ring_[idx].clear();
  play_index_ = (idx + 1u) % SHIFT_UI4_CMD_GROUP_RING_SIZE;
}

void Ui4CommandRecorder::SetViewport(bool is_cmd, float x, float y, float w, float h,
                                     float min_z, float max_z) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto& rs = Bank(is_cmd).rs;
  rs.viewport[0] = x; rs.viewport[1] = y;
  rs.viewport[2] = w; rs.viewport[3] = h;
  rs.viewport[4] = min_z; rs.viewport[5] = max_z;
}

void Ui4CommandRecorder::SetScissor(bool is_cmd, bool enable, int32_t x, int32_t y,
                                    int32_t w, int32_t h) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto& rs = Bank(is_cmd).rs;
  rs.scissor_enable = enable ? 1u : 0u;
  rs.scissor_rect[0] = x; rs.scissor_rect[1] = y;
  rs.scissor_rect[2] = w; rs.scissor_rect[3] = h;
}

void Ui4CommandRecorder::SetRenderState(bool is_cmd, uint32_t d3d_state, uint32_t value) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto& rs = Bank(is_cmd).rs;
  // Xbox 360 D3DRS byte-offset mapping verified against TU4 PPC callers
  // (sub_82410040, sub_82410198, sub_82D11CD0, sub_82ED2C38, sub_82E4F450,
  // sub_82E53E30, sub_82423808, sub_82DBF5F0) and shiftglue xenos.h enums.
  // Offsets 64/84/88 (separate alpha blend), 208 (non-cull), and 308 (non-blendop)
  // are intentionally excluded so they do not clobber primary blend/cull state.
  switch (d3d_state) {
    case 40u:  rs.z_enable = static_cast<uint8_t>(value != 0); break;
    case 44u:  rs.z_func = XenosCmpToD3d9(value); break;
    case 48u:  rs.z_write_enable = static_cast<uint8_t>(value != 0); break;
    case 56u:  rs.cull_mode = static_cast<uint8_t>(value & 0xFFu); break;
    case 60u:  rs.alpha_blend_enable = static_cast<uint8_t>(value != 0); break;
    case 72u:  rs.src_blend = static_cast<uint8_t>(value & 0xFFu); break;
    case 76u:  rs.dst_blend = static_cast<uint8_t>(value & 0xFFu); break;
    case 80u:  rs.blend_op = XenosBlendOpToD3d9(value); break;
    case 96u:  rs.alpha_test_enable = static_cast<uint8_t>(value != 0); break;
    case 100u: rs.alpha_ref = static_cast<uint8_t>(value & 0xFFu); break;
    case 104u: rs.alpha_func = XenosCmpToD3d9(value); break;
    case 108u: rs.stencil_enable = static_cast<uint8_t>(value != 0); break;
    case 360u: rs.scissor_enable = static_cast<uint8_t>(value != 0); break;
    default: break;
  }
}

void Ui4CommandRecorder::SetSamplerState(bool is_cmd, uint32_t stage, uint32_t sampler_state,
                                         uint32_t value) {
  if (stage >= SHIFT_UI4_MAX_TEX_STAGES) return;
  std::lock_guard<std::mutex> lock(mutex_);
  auto& st = Bank(is_cmd).stages[stage];
  switch (sampler_state) {
    case 0u:  st.addr_u = static_cast<uint8_t>(value & 0xFFu); break;
    case 4u:  st.addr_v = static_cast<uint8_t>(value & 0xFFu); break;
    case 12u: st.border_argb = value; break;
    case 16u: st.filter_mag = static_cast<uint8_t>(value & 0xFFu); break;
    case 20u: st.filter_min = static_cast<uint8_t>(value & 0xFFu); break;
    default: break;
  }
}

void Ui4CommandRecorder::SetTextureAlphaBlendData(bool is_cmd, uint32_t blend_en, uint32_t src_b,
                                                  uint32_t dst_b, uint32_t blend_op) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto& rs = Bank(is_cmd).rs;
  rs.alpha_blend_enable = static_cast<uint8_t>(blend_en != 0);
  rs.src_blend = static_cast<uint8_t>(src_b & 0xFFu);
  rs.dst_blend = static_cast<uint8_t>(dst_b & 0xFFu);
  rs.blend_op = static_cast<uint8_t>(blend_op & 0xFFu);
}

void Ui4CommandRecorder::SetWorldTransform(bool is_cmd, const float m[16]) {
  std::lock_guard<std::mutex> lock(mutex_);
  std::memcpy(Bank(is_cmd).world, m, sizeof(float) * 16);
}

void Ui4CommandRecorder::SetViewTransform(bool is_cmd, const float m[16]) {
  std::lock_guard<std::mutex> lock(mutex_);
  std::memcpy(Bank(is_cmd).view, m, sizeof(float) * 16);
}

void Ui4CommandRecorder::SetProjTransform(bool is_cmd, const float m[16]) {
  std::lock_guard<std::mutex> lock(mutex_);
  std::memcpy(Bank(is_cmd).proj, m, sizeof(float) * 16);
}

void Ui4CommandRecorder::SetMaterial(bool is_cmd, const float ambient[4], const float diffuse[4],
                                     const float emissive[4], const float specular[4],
                                     float spec_power, float opacity, const float blur_step[2],
                                     bool spec_enabled, bool bypass_srgb_decode) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto& mat = Bank(is_cmd).material;
  SrgbToLinearRgba(ambient, mat.ambient, bypass_srgb_decode);
  SrgbToLinearRgba(diffuse, mat.diffuse, bypass_srgb_decode);
  SrgbToLinearRgba(emissive, mat.emissive, bypass_srgb_decode);
  SrgbToLinearRgba(specular, mat.specular, bypass_srgb_decode);
  mat.specular_power = spec_power;
  mat.opacity = opacity;
  mat.blur_step[0] = blur_step[0];
  mat.blur_step[1] = blur_step[1];
  mat.specular_enabled = spec_enabled ? 1u : 0u;
  // SetMaterial and AddLight already linearized colors via SrgbToLinearRgba matching TU4;
  // mark is_linear_input=1 so ShiftFixedFuncUiExecutor never double-linearizes them.
  mat.is_linear_input = 1u;
}

void Ui4CommandRecorder::ResetLights(bool is_cmd) {
  std::lock_guard<std::mutex> lock(mutex_);
  Bank(is_cmd).light_count = 0;
}

void Ui4CommandRecorder::AddLight(bool is_cmd, uint32_t light_type, const float diffuse[4],
                                  const float specular[4], const float ambient[4],
                                  const float pos[3], const float dir[3], float falloff,
                                  const float atten[3], float theta, float phi,
                                  bool bypass_srgb_decode) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto& bank = Bank(is_cmd);
  if (bank.light_count >= 1u) return;
  auto& l = bank.light;
  l.position[0] = pos[0]; l.position[1] = pos[1]; l.position[2] = pos[2]; l.position[3] = 1.0f;
  const float nx = -dir[0], ny = -dir[1], nz = -dir[2];
  const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
  const float inv = (len > 1e-8f) ? (1.0f / len) : 0.0f;
  l.neg_dir_is_dir[0] = nx * inv;
  l.neg_dir_is_dir[1] = ny * inv;
  l.neg_dir_is_dir[2] = nz * inv;
  l.neg_dir_is_dir[3] = (light_type == 3u) ? 1.0f : 0.0f;
  SrgbToLinearRgba(ambient, l.ambient, bypass_srgb_decode);
  SrgbToLinearRgba(diffuse, l.diffuse, bypass_srgb_decode);
  SrgbToLinearRgba(specular, l.specular, bypass_srgb_decode);
  l.attenuation[0] = atten[0]; l.attenuation[1] = atten[1];
  l.attenuation[2] = atten[2]; l.attenuation[3] = 1.0f;
  const float c_phi = std::cos(phi * 0.5f);
  const float c_theta = std::cos(theta * 0.5f);
  const float denom = c_theta - c_phi;
  l.spot_flags[0] = (denom != 0.0f) ? (c_phi / denom) : 1.0f;
  l.spot_flags[1] = falloff;
  l.spot_flags[2] = (light_type == 1u) ? 1.0f : 0.0f;
  l.spot_flags[3] = (light_type == 2u) ? 1.0f : 0.0f;
  bank.light_count = 1u;
}

void Ui4CommandRecorder::SetTexture(bool is_cmd, uint32_t stage, uint64_t guest_tex_key,
                                    bool resource_ready) {
  if (stage >= SHIFT_UI4_MAX_TEX_STAGES) return;
  std::lock_guard<std::mutex> lock(mutex_);
  auto& st = Bank(is_cmd).stages[stage];
  if (!resource_ready || guest_tex_key == 0) {
    // Matches retail CFixedFunctionRendererX360::SetTexture: disables color & alpha ops.
    st.tex = RegisteredUi4Texture{};
    st.color_enabled = ResolveColorTextureStageOp(0u, st.color_stage);
    st.alpha_enabled = ResolveAlphaTextureStageOp(0u, 0u, st.alpha_stage);
    return;
  }
  RegisteredUi4Texture resolved{};
  if (textures_ != nullptr && textures_->Resolve(guest_tex_key, resolved)) {
    st.tex = std::move(resolved);
  } else {
    // Explicit unresolved tracking — zero silent texture substitution.
    ++diag_.unresolved_textures;
    st.tex = RegisteredUi4Texture{};
    st.tex.guest_key = guest_tex_key;
    st.tex.kind = SHIFT_UI4_TEX_NONE;
  }
}

void Ui4CommandRecorder::ClearTexture(bool is_cmd, uint32_t stage) {
  SetTexture(is_cmd, stage, 0, false);
}

void Ui4CommandRecorder::ClearTextures(bool is_cmd) {
  for (uint32_t s = 0; s < SHIFT_UI4_MAX_TEX_STAGES; ++s) {
    ClearTexture(is_cmd, s);
  }
}

void Ui4CommandRecorder::SetTextureColorOp(bool is_cmd, uint32_t stage, uint32_t op,
                                           uint32_t /*arg1*/, uint32_t /*arg2*/) {
  if (stage >= SHIFT_UI4_MAX_TEX_STAGES) return;
  std::lock_guard<std::mutex> lock(mutex_);
  auto& st = Bank(is_cmd).stages[stage];
  st.color_enabled = ResolveColorTextureStageOp(op, st.color_stage);
}

void Ui4CommandRecorder::SetTextureAlphaOp(bool is_cmd, uint32_t stage, uint32_t op,
                                           uint32_t /*arg1*/, uint32_t arg2) {
  if (stage >= SHIFT_UI4_MAX_TEX_STAGES) return;
  std::lock_guard<std::mutex> lock(mutex_);
  auto& st = Bank(is_cmd).stages[stage];
  st.alpha_enabled = ResolveAlphaTextureStageOp(op, arg2, st.alpha_stage);
}

void Ui4CommandRecorder::SetTextureSaturation(bool is_cmd, uint32_t stage, float sat) {
  if (stage >= SHIFT_UI4_MAX_TEX_STAGES) return;
  std::lock_guard<std::mutex> lock(mutex_);
  Bank(is_cmd).stages[stage].saturation = sat;
}

void Ui4CommandRecorder::SetTextureTransform(bool is_cmd, uint32_t stage, const float m[16]) {
  if (stage >= SHIFT_UI4_MAX_TEX_STAGES) return;
  std::lock_guard<std::mutex> lock(mutex_);
  std::memcpy(Bank(is_cmd).stages[stage].uv_transform, m, sizeof(float) * 16);
}

void Ui4CommandRecorder::SetStreamSource(bool is_cmd, uint64_t vb_id, uint32_t stride) {
  std::lock_guard<std::mutex> lock(mutex_);
  Bank(is_cmd).vb_id = vb_id;
  Bank(is_cmd).vb_stride = stride;
}

void Ui4CommandRecorder::SetIndices(bool is_cmd, uint64_t ib_id) {
  std::lock_guard<std::mutex> lock(mutex_);
  Bank(is_cmd).ib_id = ib_id;
}

uint32_t Ui4CommandRecorder::ActiveStageCount(const BankState& b) const noexcept {
  for (int s = static_cast<int>(SHIFT_UI4_MAX_TEX_STAGES) - 1; s >= 0; --s) {
    if (b.stages[s].color_enabled || b.stages[s].alpha_enabled) {
      return static_cast<uint32_t>(s + 1);
    }
  }
  return 0u;
}

void Ui4CommandRecorder::EmitFfMeshLocked(bool is_cmd, bool indexed, uint32_t prim_type,
                                          uint32_t base_vtx, uint32_t start_idx,
                                          uint32_t prim_count, uint32_t vertex_count,
                                          const uint8_t* vb_bytes, size_t vb_size,
                                          uint32_t index_count, const uint8_t* ib_bytes,
                                          size_t ib_size, bool index32, bool override_ids,
                                          uint64_t vb_id_override, uint64_t ib_id_override) {
  const auto& b = Bank(is_cmd);
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_DRAW_FF_MESH;
  auto& d = cmd.ff_mesh;
  std::memcpy(d.world, b.world, sizeof(d.world));
  std::memcpy(d.view, b.view, sizeof(d.view));
  std::memcpy(d.proj, b.proj, sizeof(d.proj));
  d.material = b.material;
  d.light_count = b.light_count;
  d.light = b.light;
  d.stage_count = ActiveStageCount(b);
  d.stages = b.stages;
  d.rs = b.rs;
  d.vb_id = override_ids ? vb_id_override : b.vb_id;
  d.ib_id = override_ids ? ib_id_override : (indexed ? b.ib_id : 0u);
  d.vb_stride = b.vb_stride;
  d.prim_type = prim_type;
  d.base_vertex = base_vtx;
  d.start_index = start_idx;
  d.prim_count = prim_count;
  d.vertex_count = vertex_count;
  d.index_count = indexed ? index_count : 0u;
  d.indexed = indexed;
  d.index32 = indexed && index32;
  if (vb_bytes != nullptr && vb_size > 0u) {
    d.vertex_bytes.assign(vb_bytes, vb_bytes + vb_size);
  }
  if (indexed && ib_bytes != nullptr && ib_size > 0u) {
    d.index_bytes.assign(ib_bytes, ib_bytes + ib_size);
  }
  if (is_cmd) ++diag_.cmd_group_recorded_draws; else ++diag_.immediate_draws;
  EmitCommand(is_cmd, std::move(cmd));
}

void Ui4CommandRecorder::DrawIndexedPrimitive(bool is_cmd, uint32_t prim_type, uint32_t base_vtx,
                                              uint32_t start_idx, uint32_t prim_count,
                                              uint32_t vertex_count, const uint8_t* vb_bytes,
                                              size_t vb_size, uint32_t index_count,
                                              const uint8_t* ib_bytes, size_t ib_size,
                                              bool index32) {
  std::lock_guard<std::mutex> lock(mutex_);
  EmitFfMeshLocked(is_cmd, true, prim_type, base_vtx, start_idx, prim_count, vertex_count,
                   vb_bytes, vb_size, index_count, ib_bytes, ib_size, index32, false, 0u, 0u);
}

void Ui4CommandRecorder::DrawPrimitive(bool is_cmd, uint32_t prim_type, uint32_t start_vtx,
                                       uint32_t prim_count, uint32_t vertex_count,
                                       const uint8_t* vb_bytes, size_t vb_size) {
  std::lock_guard<std::mutex> lock(mutex_);
  EmitFfMeshLocked(is_cmd, false, prim_type, start_vtx, 0u, prim_count, vertex_count, vb_bytes,
                   vb_size, 0u, nullptr, 0u, false, false, 0u, 0u);
}

void Ui4CommandRecorder::DrawMesh(bool is_cmd, uint64_t mesh_id, uint32_t subset_index,
                                  uint32_t vertex_count, const uint8_t* vb_bytes, size_t vb_size,
                                  uint32_t index_count, const uint8_t* ib_bytes, size_t ib_size,
                                  bool index32) {
  std::lock_guard<std::mutex> lock(mutex_);
  const uint32_t prim_count = (index_count > 0u) ? (index_count / 3u) : (vertex_count / 3u);
  const bool indexed = (index_count > 0u && ib_bytes != nullptr && ib_size > 0u);
  EmitFfMeshLocked(is_cmd, indexed, 4u, 0u, 0u, prim_count, vertex_count, vb_bytes, vb_size,
                   indexed ? index_count : 0u, indexed ? ib_bytes : nullptr, indexed ? ib_size : 0u,
                   indexed && index32, true, mesh_id, subset_index);
}

void Ui4CommandRecorder::DrawText(bool is_cmd, const RecordedTextDraw& info) {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto& b = Bank(is_cmd);
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_DRAW_TEXT;
  cmd.text = info;
  std::memcpy(cmd.text.world, b.world, sizeof(b.world));
  std::memcpy(cmd.text.view, b.view, sizeof(b.view));
  std::memcpy(cmd.text.proj, b.proj, sizeof(b.proj));
  cmd.text.rs = b.rs;
  ++diag_.text_draws;
  if (is_cmd) ++diag_.cmd_group_recorded_draws; else ++diag_.immediate_draws;
  EmitCommand(is_cmd, std::move(cmd));
}

void Ui4CommandRecorder::DrawTextComplete(bool is_cmd, uint32_t predication, const float world[16],
                                          const RecordedTextDraw& info) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto& b = Bank(is_cmd);
  std::memcpy(b.world, world, sizeof(float) * 16);
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_DRAW_TEXT;
  cmd.text = info;
  cmd.text.predication = predication;
  std::memcpy(cmd.text.world, b.world, sizeof(b.world));
  std::memcpy(cmd.text.view, b.view, sizeof(b.view));
  std::memcpy(cmd.text.proj, b.proj, sizeof(b.proj));
  cmd.text.rs = b.rs;
  ++diag_.text_draws;
  if (is_cmd) ++diag_.cmd_group_recorded_draws; else ++diag_.immediate_draws;
  EmitCommand(is_cmd, std::move(cmd));
}

void Ui4CommandRecorder::OverlayRecordBegin(uint64_t cmdbuf_id) {
  std::lock_guard<std::mutex> lock(mutex_);
  active_overlay_cmdbuf_ = cmdbuf_id;
  overlay_cmdbufs_[cmdbuf_id].clear();
}

void Ui4CommandRecorder::OverlayRecordEnd(uint64_t cmdbuf_id) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (cmdbuf_id == 0u || active_overlay_cmdbuf_ == cmdbuf_id) active_overlay_cmdbuf_ = 0;
}

void Ui4CommandRecorder::OverlayPlayCommandBuffer(uint64_t cmdbuf_id) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = overlay_cmdbufs_.find(cmdbuf_id);
  if (it == overlay_cmdbufs_.end()) return;
  for (const auto& cmd : it->second) {
    EmitCommand(false, cmd);
    ++diag_.overlay_draws;
  }
}

void Ui4CommandRecorder::OverlayDraw(const RecordedOverlayDraw& draw) {
  std::lock_guard<std::mutex> lock(mutex_);
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_DRAW_OVERLAY;
  cmd.overlay = draw;
  if (active_overlay_cmdbuf_ != 0) {
    overlay_cmdbufs_[active_overlay_cmdbuf_].push_back(std::move(cmd));
  } else {
    EmitCommand(false, std::move(cmd));
    ++diag_.overlay_draws;
  }
}

void Ui4CommandRecorder::RecordCustomMap(uint64_t map_handle, const float rect[4]) {
  std::lock_guard<std::mutex> lock(mutex_);
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_CUSTOM_MAP;
  cmd.custom.opcode = SHIFT_UI4_CMD_CUSTOM_MAP;
  cmd.custom.handle = map_handle;
  cmd.custom.label = "CUIMapRenderer";
  std::memcpy(cmd.custom.rect, rect, sizeof(float) * 4);
  EmitCommand(false, std::move(cmd));
  ++diag_.custom_draws;
}

void Ui4CommandRecorder::RecordCustomMovie(uint64_t movie_handle, const std::string& movie_name,
                                           const float rect[4], float alpha) {
  std::lock_guard<std::mutex> lock(mutex_);
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_CUSTOM_MOVIE;
  cmd.custom.opcode = SHIFT_UI4_CMD_CUSTOM_MOVIE;
  cmd.custom.handle = movie_handle;
  cmd.custom.label = movie_name;
  std::memcpy(cmd.custom.rect, rect, sizeof(float) * 4);
  cmd.custom.alpha = alpha;
  EmitCommand(false, std::move(cmd));
  ++diag_.custom_draws;
}

void Ui4CommandRecorder::RecordCustomPresentation(uint64_t view_handle, const float rect[4]) {
  std::lock_guard<std::mutex> lock(mutex_);
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_CUSTOM_PRESENT;
  cmd.custom.opcode = SHIFT_UI4_CMD_CUSTOM_PRESENT;
  cmd.custom.handle = view_handle;
  cmd.custom.label = "CUI4PresentationRenderer";
  std::memcpy(cmd.custom.rect, rect, sizeof(float) * 4);
  EmitCommand(false, std::move(cmd));
  ++diag_.custom_draws;
}

void Ui4CommandRecorder::RecordOffscreenRtt(uint32_t track_or_kind, const std::string& rtt_name,
                                            uint64_t handle) {
  std::lock_guard<std::mutex> lock(mutex_);
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_OFFSCREEN_RTT;
  cmd.custom.opcode = SHIFT_UI4_CMD_OFFSCREEN_RTT;
  cmd.custom.handle = handle;
  cmd.custom.mode_or_track = track_or_kind;
  cmd.custom.label = rtt_name;
  EmitCommand(false, std::move(cmd));
  ++diag_.custom_draws;
}

void Ui4CommandRecorder::RecordCustomDetailed(const RecordedCustomDraw& custom) {
  std::lock_guard<std::mutex> lock(mutex_);
  RecordedUi4Command cmd{};
  cmd.opcode = custom.opcode;
  cmd.custom = custom;
  EmitCommand(false, std::move(cmd));
  ++diag_.custom_draws;
}

void Ui4CommandRecorder::RecordMapPassBegin(const RecordedMapPassBegin& begin) {
  std::lock_guard<std::mutex> mlock(map_mutex_);
  map_staging_pass_.clear();
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_MAP_PASS_BEGIN;
  cmd.map_begin = begin;
  map_staging_pass_.push_back(std::move(cmd));
}

void Ui4CommandRecorder::RecordMapDraw(const RecordedMapDraw& draw) {
  if (draw.vertices.empty() || draw.indices.empty()) return;
  std::lock_guard<std::mutex> mlock(map_mutex_);
  if (map_staging_pass_.empty()) return;
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_MAP_DRAW;
  cmd.map_draw = draw;
  map_staging_pass_.push_back(std::move(cmd));
}

void Ui4CommandRecorder::RecordMapDraws(std::vector<RecordedMapDraw>&& draws) {
  if (draws.empty()) return;
  std::lock_guard<std::mutex> mlock(map_mutex_);
  if (map_staging_pass_.empty()) return;
  map_staging_pass_.reserve(map_staging_pass_.size() + draws.size());
  for (auto& d : draws) {
    if (d.vertices.empty() || d.indices.empty()) continue;
    RecordedUi4Command cmd{};
    cmd.opcode = SHIFT_UI4_CMD_MAP_DRAW;
    cmd.map_draw = std::move(d);
    map_staging_pass_.push_back(std::move(cmd));
  }
}

void Ui4CommandRecorder::RecordMapPassEnd(uint64_t rtt_stable_id) {
  std::lock_guard<std::mutex> mlock(map_mutex_);
  if (map_staging_pass_.empty()) return;
  RecordedUi4Command cmd{};
  cmd.opcode = SHIFT_UI4_CMD_MAP_PASS_END;
  cmd.map_end_rtt_id = rtt_stable_id;
  map_staging_pass_.push_back(std::move(cmd));
  map_committed_pass_.swap(map_staging_pass_);
  map_staging_pass_.clear();
  map_updated_this_frame_ = true;
}

ShiftUi4FixedFuncCommandStream Ui4CommandRecorder::BuildCommandStream(uint8_t projection_mode) {
  std::lock_guard<std::mutex> lock(mutex_);
  packed_binary_.clear();
  uint32_t emitted_count = 0;

  const auto* active_cmds = &frame_commands_;
  // Helper: emit SHIFT_UI4_CMD_UPLOAD_RGBA_TEX (opcode 9) once per (guest_key, version)
  // before any draw referencing SHIFT_UI4_TEX_RAW_RGBA (kind=7), including movie textures
  // upgraded live on the render thread from SHIFT_UI4_TEX_MOVIE_YUV.
#if defined(__ANDROID__)
  static const bool kBypassRawUploadBudget = []() {
    const char* v = std::getenv("SHIFT_UI4_ORACLE_DUMP_DIR");
    return v && v[0] != '\0';
  }();
  constexpr size_t kMaxRawUploadBytesPerFrame = 1024u * 1024u;
  size_t raw_upload_bytes_this_frame = 0u;
  uint32_t raw_uploads_this_frame = 0u;
#endif
  auto emit_pending_raw_upload = [&](const RegisteredUi4Texture& tex) {
    if (tex.guest_key == 0u || textures_ == nullptr) return;
    RegisteredUi4Texture latest{};
    const bool has_latest = textures_->Resolve(tex.guest_key, latest);
    const bool is_raw =
        (tex.kind == SHIFT_UI4_TEX_RAW_RGBA) ||
        (tex.kind == SHIFT_UI4_TEX_MOVIE_YUV && has_latest &&
         latest.kind == SHIFT_UI4_TEX_RAW_RGBA);
    if (!is_raw) return;
    const uint32_t live_ver =
        (has_latest && latest.kind == SHIFT_UI4_TEX_RAW_RGBA) ? latest.raw_version
                                                              : tex.raw_version;
    auto vit = uploaded_raw_versions_.find(tex.guest_key);
    if (vit != uploaded_raw_versions_.end() && vit->second == live_ver && live_ver != 0u) {
      return;
    }
    RawRgbaTexturePayload payload{};
    if (!textures_->GetRawRgba(tex.guest_key, payload) || payload.width == 0u ||
        payload.height == 0u || payload.width > 2048u || payload.height > 2048u) {
      return;
    }
    const size_t px_bytes = size_t(payload.width) * size_t(payload.height) * 4u;
    if (payload.rgba.size() < px_bytes) return;
#if defined(__ANDROID__)
    if (!kBypassRawUploadBudget && raw_uploads_this_frame > 0u &&
        raw_upload_bytes_this_frame + px_bytes > kMaxRawUploadBytesPerFrame) {
      return;
    }
    raw_upload_bytes_this_frame += px_bytes;
    ++raw_uploads_this_frame;
#endif
    ShiftUi4CmdUploadRgbaTex up{};
    up.hdr.opcode = static_cast<uint32_t>(SHIFT_UI4_CMD_UPLOAD_RGBA_TEX);
    up.hdr.total_bytes = static_cast<uint32_t>((sizeof(up) + px_bytes + 3u) & ~3u);
    up.stable_id = payload.guest_key;
    up.width = payload.width;
    up.height = payload.height;
    up.is_srgb = payload.is_srgb ? 1u : 0u;
    AppendBytes(packed_binary_, &up, sizeof(up));
    AppendBytes(packed_binary_, payload.rgba.data(), px_bytes);
    AppendZeroPadTo4(packed_binary_);
    uploaded_raw_versions_[payload.guest_key] = payload.version;
    ++diag_.uploaded_raw_textures;
    ++emitted_count;
  };
  if (imm_pass_depth_ > 0u) {
    ++diag_.torn_pass_deferred;
  }
  if (!HasVisibleUiDraws(frame_commands_) && !last_nonempty_commands_.empty() &&
      consecutive_empty_frames_ < kMaxEmptyCarryFrames) {
    active_cmds = &last_nonempty_commands_;
    ++diag_.carried_frames;
  }

  std::vector<RecordedUi4Command> map_prefix;
  {
    std::lock_guard<std::mutex> mlock(map_mutex_);
    const bool has_begin = !map_committed_pass_.empty() &&
                           map_committed_pass_[0].opcode == SHIFT_UI4_CMD_MAP_PASS_BEGIN;
    const bool committed_is_inline = has_begin && map_committed_pass_[0].map_begin.use_rtt == 0u;
    const bool committed_is_rtt = has_begin && map_committed_pass_[0].map_begin.use_rtt != 0u;
    // When sub_826E22A8 elides CMapRenderDevice on the driving minimap and emits
    // CUSTOM_MAP without a fresh RTT MAP_PASS_BEGIN in the same frame, clear stale
    // RTT map_committed_pass_ so it cannot hijack the stream and suppress handle_map.
    // Preserve inline World Map static-hold carry-over (committed_is_inline).
    bool active_has_custom_map = false;
    for (const auto& ac : *active_cmds) {
      if (ac.opcode == SHIFT_UI4_CMD_CUSTOM_MAP) {
        active_has_custom_map = true;
        break;
      }
    }
    if (!map_updated_this_frame_ && committed_is_rtt && active_has_custom_map) {
      map_committed_pass_.clear();
    }
    const bool rtt_map_alive = committed_is_rtt && ActiveCommandsReferenceMapRt(*active_cmds);
    const bool inline_map_alive =
        committed_is_inline && ActiveCommandsReferenceInlineCustomMap(*active_cmds);
    if (!map_committed_pass_.empty() &&
        (map_updated_this_frame_ || rtt_map_alive || inline_map_alive)) {
      map_prefix = map_committed_pass_;
    }
  }
  std::vector<const RecordedUi4Command*> combined_cmds;
  combined_cmds.reserve(map_prefix.size() + active_cmds->size());
  for (const auto& mc : map_prefix) combined_cmds.push_back(&mc);
  for (const auto& uc : *active_cmds) combined_cmds.push_back(&uc);

  for (const auto* cmd_ptr : combined_cmds) {
    const auto& cmd = *cmd_ptr;
    if (cmd.opcode == SHIFT_UI4_CMD_DRAW_FF_MESH) {
      const auto& m_pre = cmd.ff_mesh;
      const uint32_t stride_pre = (m_pre.vb_stride >= 32u) ? m_pre.vb_stride : 32u;
      if (m_pre.vertex_count == 0u ||
          m_pre.vertex_bytes.size() < static_cast<size_t>(m_pre.vertex_count) * stride_pre) {
        continue;  // Skip draws without captured GPU vertices so executor sees 0 invalid_records.
      }
      const uint32_t ns_pre = std::min<uint32_t>(m_pre.stage_count, SHIFT_UI4_MAX_STAGES);
      for (uint32_t s = 0; s < ns_pre; ++s) {
        emit_pending_raw_upload(m_pre.stages[s].tex);
      }
    }
    const size_t rec_start = packed_binary_.size();
    if (cmd.opcode == SHIFT_UI4_CMD_BEGIN_PASS) {
      ShiftUi4CmdBeginPass bp{};
      bp.hdr.opcode = static_cast<uint32_t>(SHIFT_UI4_CMD_BEGIN_PASS);
      bp.hdr.total_bytes = static_cast<uint32_t>(sizeof(bp));
      const bool is_offscreen = (cmd.pass_rt_target_id != 0u);
      bp.rt_target_id = cmd.pass_rt_target_id;
      bp.rt_width = (is_offscreen && cmd.pass_rt_width > 0u) ? cmd.pass_rt_width : canvas_w_;
      bp.rt_height = (is_offscreen && cmd.pass_rt_height > 0u) ? cmd.pass_rt_height : canvas_h_;
      bp.clear_flags = is_offscreen ? SHIFT_UI4_CLEAR_COLOR : 0u;
      bp.clear_argb = cmd.pass_clear_argb;
      bp.ortho_half_pixel_mode = projection_mode;
      bp.gamma2_encode = is_offscreen ? 0u : 1u;  // Main FH1 uses sqrt gamma-2.0; offscreen DigitalGauge RTT is linear UNORM.
      bp.fm3_pixel_snap = 0u;
      bp.pass_mode = is_offscreen ? cmd.pass_mode : 0u;
      AppendBytes(packed_binary_, &bp, sizeof(bp));
      AppendZeroPadTo4(packed_binary_);
      ++emitted_count;
    } else if (cmd.opcode == SHIFT_UI4_CMD_END_PASS) {
      ShiftUi4CmdEndPass ep{};
      ep.hdr.opcode = static_cast<uint32_t>(SHIFT_UI4_CMD_END_PASS);
      ep.hdr.total_bytes = static_cast<uint32_t>(sizeof(ep));
      ep.rt_target_id = cmd.pass_rt_target_id;
      AppendBytes(packed_binary_, &ep, sizeof(ep));
      AppendZeroPadTo4(packed_binary_);
      ++emitted_count;
    } else if (cmd.opcode == SHIFT_UI4_CMD_DRAW_FF_MESH) {
      const auto& m = cmd.ff_mesh;
      const uint32_t stride = (m.vb_stride >= 32u) ? m.vb_stride : 32u;
      const size_t expected_vb = static_cast<size_t>(m.vertex_count) * stride;
      if (m.vertex_count == 0u || m.vertex_bytes.size() < expected_vb) {
        continue;  // Skip draws without captured GPU vertices so executor sees 0 invalid_records.
      }
      const size_t idx_elem = m.index32 ? 4u : 2u;
      const size_t expected_ib = static_cast<size_t>(m.index_count) * idx_elem;
      const uint32_t idx_cnt = (m.index_count > 0u && m.index_bytes.size() >= expected_ib)
                                   ? m.index_count
                                   : 0u;
      const uint32_t nl = std::min<uint32_t>(m.light_count, 1u);
      const uint32_t ns = std::min<uint32_t>(m.stage_count, SHIFT_UI4_MAX_STAGES);

      ShiftUi4CmdDrawFfMesh dm{};
      dm.hdr.opcode = static_cast<uint32_t>(SHIFT_UI4_CMD_DRAW_FF_MESH);
      std::memcpy(dm.world, m.world, sizeof(dm.world));
      std::memcpy(dm.view, m.view, sizeof(dm.view));
      std::memcpy(dm.proj, m.proj, sizeof(dm.proj));
      dm.material = m.material;
      dm.rs = m.rs;
      dm.light_count = nl;
      dm.stage_count = ns;
      dm.prim_type = m.prim_type ? m.prim_type : 4u;
      dm.base_vertex = static_cast<int32_t>(m.base_vertex);
      dm.start_index = m.start_index;
      dm.prim_count = m.prim_count;
      dm.vertex_count = m.vertex_count;
      dm.index_count = idx_cnt;
      dm.vertex_stride = stride;
      dm.flags = m.index32 ? SHIFT_UI4_FF_FLAG_INDEX32 : 0u;
      dm.big_pane_u0 = 0.0f;

      AppendBytes(packed_binary_, &dm, sizeof(dm));
      if (nl > 0u) {
        AppendBytes(packed_binary_, &m.light, sizeof(ShiftUi4FixedFuncLight));
      }
      for (uint32_t s = 0; s < ns; ++s) {
        ShiftUi4TexStageState st{};
        const auto& src_tex = m.stages[s].tex;
        st.tex.stable_id = src_tex.guest_key;
        st.tex.kind = static_cast<uint8_t>(src_tex.kind);
        st.tex.is_srgb = src_tex.is_srgb ? 1u : 0u;
        st.tex.width = src_tex.width;
        st.tex.height = src_tex.height;
        if (src_tex.kind == SHIFT_UI4_TEX_MOVIE_YUV && src_tex.guest_key != 0u &&
            textures_ != nullptr) {
          RegisteredUi4Texture latest{};
          if (textures_->Resolve(src_tex.guest_key, latest) &&
              latest.kind == SHIFT_UI4_TEX_RAW_RGBA) {
            st.tex.kind = static_cast<uint8_t>(SHIFT_UI4_TEX_RAW_RGBA);
            st.tex.is_srgb = latest.is_srgb ? 1u : 0u;
            st.tex.width = latest.width;
            st.tex.height = latest.height;
          }
        }
        st.tex.vfs_path = nullptr;  // Packed inline right after stages[]
        std::memcpy(st.uv_transform, m.stages[s].uv_transform, sizeof(st.uv_transform));
        std::memcpy(st.color_stage, m.stages[s].color_stage, sizeof(st.color_stage));
        std::memcpy(st.alpha_stage, m.stages[s].alpha_stage, sizeof(st.alpha_stage));
        st.saturation = m.stages[s].saturation;
        st.addr_u = m.stages[s].addr_u;
        st.addr_v = m.stages[s].addr_v;
        st.filter_min = m.stages[s].filter_min;
        st.filter_mag = m.stages[s].filter_mag;
        st.border_argb = m.stages[s].border_argb;
        AppendBytes(packed_binary_, &st, sizeof(st));
      }
      for (uint32_t s = 0; s < ns; ++s) {
        const uint32_t plen = static_cast<uint32_t>(m.stages[s].tex.vfs_path.size());
        AppendBytes(packed_binary_, &plen, sizeof(plen));
      }
      for (uint32_t s = 0; s < ns; ++s) {
        if (!m.stages[s].tex.vfs_path.empty()) {
          AppendBytes(packed_binary_, m.stages[s].tex.vfs_path.data(),
                      m.stages[s].tex.vfs_path.size());
        }
      }
      AppendZeroPadTo4(packed_binary_);
      AppendBytes(packed_binary_, m.vertex_bytes.data(), expected_vb);
      if (idx_cnt > 0u) {
        AppendBytes(packed_binary_, m.index_bytes.data(), static_cast<size_t>(idx_cnt) * idx_elem);
      }
      AppendZeroPadTo4(packed_binary_);
      const uint32_t total = static_cast<uint32_t>(packed_binary_.size() - rec_start);
      std::memcpy(packed_binary_.data() + rec_start + offsetof(ShiftUi4CmdHeader, total_bytes),
                  &total, sizeof(total));
      ++emitted_count;
    } else if (cmd.opcode == SHIFT_UI4_CMD_DRAW_TEXT) {
      const auto& t = cmd.text;
      std::vector<uint16_t> utf16_tmp;
      const uint16_t* utf16_ptr = nullptr;
      uint32_t utf16_len = 0u;
      if (!t.text_utf16le.empty()) {
        utf16_ptr = t.text_utf16le.data();
        utf16_len = static_cast<uint32_t>(t.text_utf16le.size());
      } else if (!t.text_utf8.empty()) {
        utf16_tmp = Utf8ToUtf16LeFallback(t.text_utf8);
        utf16_ptr = utf16_tmp.data();
        utf16_len = static_cast<uint32_t>(utf16_tmp.size());
      }
      if (utf16_len == 0u) {
        continue;  // Matches TU4 sub_8242FA08 early-out (0 glyphs) and native text_draws count.
      }

      ShiftUi4CmdDrawText dt{};
      dt.hdr.opcode = static_cast<uint32_t>(SHIFT_UI4_CMD_DRAW_TEXT);
      std::memcpy(dt.world, t.world, sizeof(dt.world));
      std::memcpy(dt.view, t.view, sizeof(dt.view));
      std::memcpy(dt.proj, t.proj, sizeof(dt.proj));
      dt.rs = t.rs;
      dt.effects = t.effects;
      dt.font_style_id = t.font_style_id;
      dt.box_w = t.box_width_px;
      dt.box_h = t.box_height_px;
      dt.explicit_w = t.explicit_w;
      dt.explicit_h = t.explicit_h;
      dt.box_mode = t.box_mode;
      dt.horz_align = t.horz_align;
      dt.vert_align = t.vert_align;
      dt.size_px = t.size_px;
      dt.tracking = t.tracking;
      dt.leading = t.leading;
      dt.scroll_h = t.horz_scroll;
      dt.scroll_v = t.vert_scroll;
      dt.color_argb = t.color_argb;
      dt.xy_offset[0] = static_cast<int32_t>(std::lround(t.xy_offset[0]));
      dt.xy_offset[1] = static_cast<int32_t>(std::lround(t.xy_offset[1]));
      dt.font_name_bytes = static_cast<uint32_t>(t.font_name.size());
      dt.utf16_chars = utf16_len;

      AppendBytes(packed_binary_, &dt, sizeof(dt));
      if (!t.font_name.empty()) {
        AppendBytes(packed_binary_, t.font_name.data(), t.font_name.size());
      }
      AppendZeroPadTo4(packed_binary_);
      if (utf16_len > 0u && utf16_ptr != nullptr) {
        AppendBytes(packed_binary_, utf16_ptr, static_cast<size_t>(utf16_len) * sizeof(uint16_t));
      }
      AppendZeroPadTo4(packed_binary_);
      const uint32_t total = static_cast<uint32_t>(packed_binary_.size() - rec_start);
      std::memcpy(packed_binary_.data() + rec_start + offsetof(ShiftUi4CmdHeader, total_bytes),
                  &total, sizeof(total));
      ++emitted_count;
    } else if (cmd.opcode == SHIFT_UI4_CMD_DRAW_OVERLAY) {
      const auto& ov = cmd.overlay;
      const uint32_t stride = 32u;
      if (ov.vertex_count == 0u ||
          ov.vertex_bytes.size() < static_cast<size_t>(ov.vertex_count) * stride) {
        continue;
      }
      ShiftUi4CmdDrawOverlay dov{};
      dov.hdr.opcode = static_cast<uint32_t>(SHIFT_UI4_CMD_DRAW_OVERLAY);
      dov.prim_type = OverlayPrimTypeToWire(ov.prim_type);
      dov.vertex_count = ov.vertex_count;
      dov.vertex_stride = stride;
      dov.tex_path_bytes = static_cast<uint32_t>(ov.tex.vfs_path.size());
      std::memcpy(dov.transform, ov.transform, sizeof(dov.transform));
      dov.uv_scale[0] = ov.uv_scale[0]; dov.uv_scale[1] = ov.uv_scale[1];
      dov.uv_offset[0] = ov.uv_offset[0]; dov.uv_offset[1] = ov.uv_offset[1];
      std::memcpy(dov.diffuse_color, ov.diffuse_color, sizeof(dov.diffuse_color));
      dov.diffuse_color_weight = ov.diffuse_weight;
      dov.texture_weight = ov.texture_weight;
      dov.override_tex_alpha = ov.override_alpha;
      dov.override_tex_alpha_weight = ov.override_alpha_weight;
      std::memcpy(dov.ambient_color, ov.ambient_color, sizeof(dov.ambient_color));
      dov.global_alpha = ov.global_alpha;
      dov.tex.stable_id = ov.tex.guest_key;
      dov.tex.kind = static_cast<uint8_t>(ov.tex.kind);
      dov.tex.is_srgb = ov.tex.is_srgb ? 1u : 0u;
      dov.tex.width = ov.tex.width;
      dov.tex.height = ov.tex.height;
      dov.rs = ov.rs;

      AppendBytes(packed_binary_, &dov, sizeof(dov));
      if (!ov.tex.vfs_path.empty()) {
        AppendBytes(packed_binary_, ov.tex.vfs_path.data(), ov.tex.vfs_path.size());
      }
      AppendZeroPadTo4(packed_binary_);
      AppendBytes(packed_binary_, ov.vertex_bytes.data(),
                  static_cast<size_t>(ov.vertex_count) * stride);
      AppendZeroPadTo4(packed_binary_);
      const uint32_t total = static_cast<uint32_t>(packed_binary_.size() - rec_start);
      std::memcpy(packed_binary_.data() + rec_start + offsetof(ShiftUi4CmdHeader, total_bytes),
                  &total, sizeof(total));
      ++emitted_count;
    } else if (cmd.opcode == SHIFT_UI4_CMD_CUSTOM_MAP) {
      ShiftUi4CmdCustomMap cm{};
      cm.hdr.opcode = static_cast<uint32_t>(SHIFT_UI4_CMD_CUSTOM_MAP);
      std::memcpy(cm.viewport, cmd.custom.rect, sizeof(cm.viewport));
      cm.map_id = static_cast<uint32_t>(cmd.custom.handle);
      cm.profile_id = cmd.custom.mode_or_track;
      cm.alpha = cmd.custom.alpha;
      ShiftUi4CustomMapExt ext{};
      ext.rtt_stable_id = cmd.custom.rtt_stable_id;
      ext.use_material_vp = cmd.custom.use_material_vp;
      std::memcpy(ext.viewport, cmd.custom.viewport, sizeof(ext.viewport));
      std::memcpy(ext.view, cmd.custom.view_mat, sizeof(ext.view));
      std::memcpy(ext.proj, cmd.custom.proj_mat, sizeof(ext.proj));
      std::memcpy(ext.view_proj, cmd.custom.view_proj_mat, sizeof(ext.view_proj));
      std::memcpy(ext.focus_xyz, cmd.custom.focus_xyz, sizeof(ext.focus_xyz));
      ext.heading_rad = 0.0f;
      cm.hdr.total_bytes = static_cast<uint32_t>((sizeof(cm) + sizeof(ext) + 3u) & ~3u);
      AppendBytes(packed_binary_, &cm, sizeof(cm));
      AppendBytes(packed_binary_, &ext, sizeof(ext));
      AppendZeroPadTo4(packed_binary_);
      ++emitted_count;
    } else if (cmd.opcode == SHIFT_UI4_CMD_CUSTOM_MOVIE) {
      ShiftUi4CmdCustomMovie cm{};
      cm.hdr.opcode = static_cast<uint32_t>(SHIFT_UI4_CMD_CUSTOM_MOVIE);
      cm.movie_id = cmd.custom.handle;
      std::memcpy(cm.rect, cmd.custom.rect, sizeof(cm.rect));
      cm.alpha = cmd.custom.alpha;
      ShiftUi4CustomMovieExt ext{};
      ext.tex_stable_id = cmd.custom.rtt_stable_id;
      if (!cmd.custom.label.empty()) {
        const size_t n = std::min(cmd.custom.label.size(), sizeof(ext.vfs_path) - 1u);
        std::memcpy(ext.vfs_path, cmd.custom.label.data(), n);
      }
      std::memcpy(ext.grade, cmd.custom.color_grade, sizeof(ext.grade));
      ext.loop = 1u;
      ext.autoplay = 1u;
      ext.playing = cmd.custom.movie_playing;
      ShiftUi4CustomMovieSyncExt sync_ext{};
      sync_ext.guest_frame_index = cmd.custom.movie_frame_index;
      sync_ext.guest_pts_sec = cmd.custom.movie_pts_sec;
      const bool emit_sync = (sync_ext.guest_frame_index > 0u || sync_ext.guest_pts_sec >= 0.0f);
      cm.hdr.total_bytes = static_cast<uint32_t>(
          (sizeof(cm) + sizeof(ext) + (emit_sync ? sizeof(sync_ext) : 0u) + 3u) & ~3u);
      AppendBytes(packed_binary_, &cm, sizeof(cm));
      AppendBytes(packed_binary_, &ext, sizeof(ext));
      if (emit_sync) AppendBytes(packed_binary_, &sync_ext, sizeof(sync_ext));
      AppendZeroPadTo4(packed_binary_);
      ++emitted_count;
    } else if (cmd.opcode == SHIFT_UI4_CMD_CUSTOM_PRESENT) {
      ShiftUi4CmdCustomPresent cp{};
      cp.hdr.opcode = static_cast<uint32_t>(SHIFT_UI4_CMD_CUSTOM_PRESENT);
      cp.view_id = cmd.custom.handle;
      std::memcpy(cp.rect, cmd.custom.rect, sizeof(cp.rect));
      cp.alpha = cmd.custom.alpha;
      ShiftUi4CustomPresentExt ext{};
      ext.target_rtt_id = cmd.custom.rtt_stable_id;
      ext.mask_tex_id = cmd.custom.mask_tex_id;
      ext.lighting_preset_id = cmd.custom.lighting_preset_id;
      ext.target_w = static_cast<uint32_t>(std::max(0.0f, cmd.custom.rect[2]));
      ext.target_h = static_cast<uint32_t>(std::max(0.0f, cmd.custom.rect[3]));
      ext.rotate_90 = cmd.custom.rotate_90;
      ext.is_rtt = (cmd.custom.rtt_stable_id != 0u) ? 1u : 0u;
      std::memcpy(ext.camera_mat, cmd.custom.view_mat, sizeof(ext.camera_mat));
      ext.fov = cmd.custom.fov;
      ext.near_z = cmd.custom.near_z;
      ext.far_z = cmd.custom.far_z;
      std::memcpy(ext.viewport, cmd.custom.viewport, sizeof(ext.viewport));
      cp.hdr.total_bytes = static_cast<uint32_t>((sizeof(cp) + sizeof(ext) + 3u) & ~3u);
      AppendBytes(packed_binary_, &cp, sizeof(cp));
      AppendBytes(packed_binary_, &ext, sizeof(ext));
      AppendZeroPadTo4(packed_binary_);
      ++emitted_count;
    } else if (cmd.opcode == SHIFT_UI4_CMD_MAP_PASS_BEGIN) {
      ShiftUi4CmdMapPassBegin mp{};
      mp.hdr.opcode = static_cast<uint32_t>(SHIFT_UI4_CMD_MAP_PASS_BEGIN);
      mp.hdr.total_bytes = static_cast<uint32_t>(sizeof(mp));
      mp.rtt_stable_id = cmd.map_begin.rtt_stable_id;
      mp.width = cmd.map_begin.width;
      mp.height = cmd.map_begin.height;
      mp.clear_argb = cmd.map_begin.clear_argb;
      mp.use_rtt = cmd.map_begin.use_rtt;
      std::memcpy(mp.viewport, cmd.map_begin.viewport, sizeof(mp.viewport));
      std::memcpy(mp.view_proj, cmd.map_begin.view_proj, sizeof(mp.view_proj));
      AppendBytes(packed_binary_, &mp, sizeof(mp));
      AppendZeroPadTo4(packed_binary_);
      ++emitted_count;
    } else if (cmd.opcode == SHIFT_UI4_CMD_MAP_DRAW) {
      const auto& md_in = cmd.map_draw;
      if (md_in.vertices.empty() || md_in.indices.empty()) continue;
      ShiftUi4CmdMapDraw md{};
      md.hdr.opcode = static_cast<uint32_t>(SHIFT_UI4_CMD_MAP_DRAW);
      md.shader_mode = md_in.shader_mode;
      md.blend_mode = md_in.blend_mode;
      md.chunk_alpha = md_in.chunk_alpha;
      md.vertex_count = static_cast<uint32_t>(md_in.vertices.size());
      md.index_count = static_cast<uint32_t>(md_in.indices.size());
      md.tex_path_bytes = static_cast<uint32_t>(md_in.tex.vfs_path.size());
      md.tex.stable_id = md_in.tex.guest_key;
      md.tex.kind = static_cast<uint8_t>(md_in.tex.kind);
      md.tex.is_srgb = md_in.tex.is_srgb ? 1u : 0u;
      md.tex.width = md_in.tex.width;
      md.tex.height = md_in.tex.height;
      AppendBytes(packed_binary_, &md, sizeof(md));
      if (!md_in.tex.vfs_path.empty()) {
        AppendBytes(packed_binary_, md_in.tex.vfs_path.data(), md_in.tex.vfs_path.size());
      }
      AppendZeroPadTo4(packed_binary_);
      AppendBytes(packed_binary_, md_in.vertices.data(),
                  md_in.vertices.size() * sizeof(ShiftUi4MapVertex));
      AppendBytes(packed_binary_, md_in.indices.data(),
                  md_in.indices.size() * sizeof(uint16_t));
      AppendZeroPadTo4(packed_binary_);
      const uint32_t total = static_cast<uint32_t>(packed_binary_.size() - rec_start);
      std::memcpy(packed_binary_.data() + rec_start + offsetof(ShiftUi4CmdHeader, total_bytes),
                  &total, sizeof(total));
      ++emitted_count;
    } else if (cmd.opcode == SHIFT_UI4_CMD_MAP_PASS_END) {
      ShiftUi4CmdMapPassEnd me{};
      me.hdr.opcode = static_cast<uint32_t>(SHIFT_UI4_CMD_MAP_PASS_END);
      me.hdr.total_bytes = static_cast<uint32_t>(sizeof(me));
      me.rtt_stable_id = cmd.map_end_rtt_id;
      AppendBytes(packed_binary_, &me, sizeof(me));
      AppendZeroPadTo4(packed_binary_);
      ++emitted_count;
    }
    // Note: host-diagnostic SHIFT_UI4_CMD_OFFSCREEN_RTT (14) stays in JSON oracle export only.
  }

  ShiftUi4FixedFuncCommandStream stream{};
  stream.abi_version = SHIFT_UI4_COMMAND_STREAM_ABI_VERSION;
  stream.frame_index = frame_index_;
  stream.canvas_width = canvas_w_;
  stream.canvas_height = canvas_h_;
  stream.projection_mode = projection_mode;
  stream.command_count = emitted_count;
  stream.command_bytes = packed_binary_.empty() ? nullptr : packed_binary_.data();
  stream.command_bytes_size = static_cast<uint32_t>(packed_binary_.size());
  return stream;
}

std::string Ui4CommandRecorder::ExportFrameJson() const {
  std::lock_guard<std::mutex> lock(mutex_);
  std::ostringstream os;
  os << "{\"abi_version\":" << SHIFT_UI4_COMMAND_STREAM_ABI_VERSION
     << ",\"frame_index\":" << frame_index_
     << ",\"canvas\":[" << canvas_w_ << ',' << canvas_h_ << ']'
     << ",\"unresolved_textures\":" << diag_.unresolved_textures
     << ",\"profile_xdc_unloaded\":" << diag_.profile_xdc_unloaded
     << ",\"draws\":[";
  const auto* active_cmds = &frame_commands_;
  if (!HasVisibleUiDraws(frame_commands_) && !last_nonempty_commands_.empty() &&
      consecutive_empty_frames_ < kMaxEmptyCarryFrames) {
    active_cmds = &last_nonempty_commands_;
  }
  std::vector<RecordedUi4Command> map_prefix;
  {
    std::lock_guard<std::mutex> mlock(map_mutex_);
    const bool has_begin = !map_committed_pass_.empty() &&
                           map_committed_pass_[0].opcode == SHIFT_UI4_CMD_MAP_PASS_BEGIN;
    const bool committed_is_inline = has_begin && map_committed_pass_[0].map_begin.use_rtt == 0u;
    const bool committed_is_rtt = has_begin && map_committed_pass_[0].map_begin.use_rtt != 0u;
    bool active_has_custom_map = false;
    for (const auto& ac : *active_cmds) {
      if (ac.opcode == SHIFT_UI4_CMD_CUSTOM_MAP) {
        active_has_custom_map = true;
        break;
      }
    }
    const bool stale_rtt_map = !map_updated_this_frame_ && committed_is_rtt && active_has_custom_map;
    const bool rtt_map_alive =
        !stale_rtt_map && committed_is_rtt && ActiveCommandsReferenceMapRt(*active_cmds);
    const bool inline_map_alive =
        committed_is_inline && ActiveCommandsReferenceInlineCustomMap(*active_cmds);
    if (!map_committed_pass_.empty() &&
        (map_updated_this_frame_ || rtt_map_alive || inline_map_alive)) {
      map_prefix = map_committed_pass_;
    }
  }
  std::vector<const RecordedUi4Command*> combined_cmds;
  combined_cmds.reserve(map_prefix.size() + active_cmds->size());
  for (const auto& mc : map_prefix) combined_cmds.push_back(&mc);
  for (const auto& uc : *active_cmds) combined_cmds.push_back(&uc);
  size_t emitted_json = 0;
  for (size_t i = 0; i < combined_cmds.size(); ++i) {
    const auto& cmd = *combined_cmds[i];
    if (cmd.opcode == SHIFT_UI4_CMD_DRAW_FF_MESH) {
      const auto& m = cmd.ff_mesh;
      const uint32_t stride = (m.vb_stride >= 32u) ? m.vb_stride : 32u;
      if (m.vertex_count == 0u ||
          m.vertex_bytes.size() < static_cast<size_t>(m.vertex_count) * stride) {
        continue;
      }
    } else if (cmd.opcode == SHIFT_UI4_CMD_DRAW_TEXT) {
      if (cmd.text.text_utf16le.empty() && cmd.text.text_utf8.empty()) {
        continue;
      }
    }
    if (emitted_json++ > 0) os << ',';
    os << "{\"opcode\":";
    AppendJsonEscaped(os, OpcodeToName(cmd.opcode));
    if (cmd.opcode == SHIFT_UI4_CMD_BEGIN_PASS) {
      os << ",\"rt_mode\":" << cmd.pass_rt_mode
         << ",\"clear_argb\":" << cmd.pass_clear_argb;
    } else if (cmd.opcode == SHIFT_UI4_CMD_DRAW_FF_MESH) {
      const auto& m = cmd.ff_mesh;
      os << ",\"world\":"; AppendFloatArray(os, m.world, 16);
      os << ",\"view\":"; AppendFloatArray(os, m.view, 16);
      os << ",\"proj\":"; AppendFloatArray(os, m.proj, 16);
      os << ",\"material\":{\"ambient\":"; AppendFloatArray(os, m.material.ambient, 4);
      os << ",\"diffuse\":"; AppendFloatArray(os, m.material.diffuse, 4);
      os << ",\"emissive\":"; AppendFloatArray(os, m.material.emissive, 4);
      os << ",\"specular\":"; AppendFloatArray(os, m.material.specular, 4);
      os << ",\"specular_power\":" << m.material.specular_power
         << ",\"opacity\":" << m.material.opacity
         << ",\"blur_step\":"; AppendFloatArray(os, m.material.blur_step, 2);
      os << ",\"specular_enabled\":" << int(m.material.specular_enabled) << '}';
      os << ",\"light_count\":" << m.light_count;
      os << ",\"stages\":[";
      for (uint32_t s = 0; s < m.stage_count; ++s) {
        if (s > 0) os << ',';
        const auto& st = m.stages[s];
        os << "{\"tex\":"; AppendTexRefJson(os, st.tex);
        os << ",\"uv_transform\":"; AppendFloatArray(os, st.uv_transform, 16);
        os << ",\"color_stage\":"; AppendFloatArray(os, st.color_stage, 4);
        os << ",\"alpha_stage\":"; AppendFloatArray(os, st.alpha_stage, 4);
        os << ",\"saturation\":" << st.saturation
           << ",\"addr_u\":" << int(st.addr_u)
           << ",\"addr_v\":" << int(st.addr_v)
           << ",\"border_argb\":" << st.border_argb << '}';
      }
      os << "],\"render_state\":"; AppendRenderStateJson(os, m.rs);
    } else if (cmd.opcode == SHIFT_UI4_CMD_DRAW_TEXT) {
      const auto& t = cmd.text;
      os << ",\"world\":"; AppendFloatArray(os, t.world, 16);
      os << ",\"font_name\":"; AppendJsonEscaped(os, t.font_name);
      os << ",\"font_style_id\":" << t.font_style_id
         << ",\"text\":"; AppendJsonEscaped(os, t.text_utf8);
      os << ",\"color_argb\":" << t.color_argb
         << ",\"size_px\":" << t.size_px
         << ",\"horz_align\":" << t.horz_align
         << ",\"vert_align\":" << t.vert_align
         << ",\"xy_offset\":"; AppendFloatArray(os, t.xy_offset, 2);
      os << ",\"effects\":{\"shadow_enabled\":" << int(t.effects.shadow_enabled)
         << ",\"shadow_argb\":" << t.effects.shadow_argb
         << ",\"shadow_offset\":"; AppendFloatArray(os, t.effects.shadow_offset, 2);
      os << ",\"outline_enabled\":" << int(t.effects.outline_enabled)
         << ",\"outline_argb\":" << t.effects.outline_argb
         << ",\"outline_thickness\":" << t.effects.outline_thickness
         << ",\"bevel_enabled\":" << int(t.effects.bevel_enabled)
         << ",\"bevel_offset\":"; AppendFloatArray(os, t.effects.bevel_offset, 2);
      os << ",\"bevel_strength\":" << t.effects.bevel_strength << '}';
      os << ",\"render_state\":"; AppendRenderStateJson(os, t.rs);
    } else if (cmd.opcode == SHIFT_UI4_CMD_DRAW_OVERLAY) {
      const auto& ov = cmd.overlay;
      os << ",\"prim_type\":"; AppendJsonEscaped(os, ov.prim_type);
      os << ",\"tex\":"; AppendTexRefJson(os, ov.tex);
      os << ",\"global_alpha\":" << ov.global_alpha
         << ",\"vertex_count\":" << ov.vertex_count
         << ",\"render_state\":"; AppendRenderStateJson(os, ov.rs);
    } else if (cmd.opcode == SHIFT_UI4_CMD_MAP_PASS_BEGIN) {
      const auto& mp = cmd.map_begin;
      os << ",\"rtt_stable_id\":" << mp.rtt_stable_id
         << ",\"width\":" << mp.width
         << ",\"height\":" << mp.height
         << ",\"use_rtt\":" << int(mp.use_rtt)
         << ",\"viewport\":";
      AppendFloatArray(os, mp.viewport, 6);
    } else if (cmd.opcode == SHIFT_UI4_CMD_MAP_DRAW) {
      const auto& md = cmd.map_draw;
      os << ",\"shader_mode\":" << int(md.shader_mode)
         << ",\"blend_mode\":" << int(md.blend_mode)
         << ",\"type_id\":" << md.debug_type_id
         << ",\"chunk_alpha\":" << md.chunk_alpha
         << ",\"vertex_count\":" << md.vertices.size()
         << ",\"index_count\":" << md.indices.size()
         << ",\"tex\":";
      AppendTexRefJson(os, md.tex);
    } else if (cmd.opcode == SHIFT_UI4_CMD_MAP_PASS_END) {
      os << ",\"rtt_stable_id\":" << cmd.map_end_rtt_id;
    } else {
      const auto& c = cmd.custom;
      os << ",\"handle\":" << c.handle
         << ",\"rtt_stable_id\":" << c.rtt_stable_id
         << ",\"mask_tex_id\":" << c.mask_tex_id
         << ",\"mode_or_track\":" << c.mode_or_track
         << ",\"lighting_preset_id\":" << c.lighting_preset_id
         << ",\"use_material_vp\":" << int(c.use_material_vp)
         << ",\"rotate_90\":" << int(c.rotate_90)
         << ",\"movie_playing\":" << int(c.movie_playing)
         << ",\"movie_frame_index\":" << c.movie_frame_index
         << ",\"movie_pts_sec\":" << c.movie_pts_sec
         << ",\"dirty_side_mask\":" << int(c.dirty_side_mask)
         << ",\"label\":"; AppendJsonEscaped(os, c.label);
      os << ",\"rect\":"; AppendFloatArray(os, c.rect, 4);
      os << ",\"viewport\":"; AppendFloatArray(os, c.viewport, 6);
      os << ",\"focus_xyz\":"; AppendFloatArray(os, c.focus_xyz, 3);
      os << ",\"fov\":" << c.fov
         << ",\"near_z\":" << c.near_z
         << ",\"far_z\":" << c.far_z
         << ",\"color_grade\":"; AppendFloatArray(os, c.color_grade, 7);
      os << ",\"alpha\":" << c.alpha;
    }
    os << '}';
  }
  os << "]}";
  return os.str();
}

bool Ui4CommandRecorder::WriteFrameDump(const std::filesystem::path& frame_dir,
                                        const std::string& json_filename) const {
  std::error_code ec;
  std::filesystem::create_directories(frame_dir, ec);
  if (ec) return false;
  const std::string json = ExportFrameJson();
  std::ofstream jf(frame_dir / json_filename, std::ios::binary | std::ios::trunc);
  if (!jf) return false;
  jf.write(json.data(), static_cast<std::streamsize>(json.size()));
  jf.close();
  return static_cast<bool>(jf);
}

bool Ui4CommandRecorder::AppendFrameJsonl(const std::filesystem::path& jsonl_path) const {
  std::error_code ec;
  if (jsonl_path.has_parent_path()) {
    std::filesystem::create_directories(jsonl_path.parent_path(), ec);
    if (ec) return false;
  }
  const std::string json = ExportFrameJson();
  std::ofstream jf(jsonl_path, std::ios::binary | std::ios::app);
  if (!jf) return false;
  jf.write(json.data(), static_cast<std::streamsize>(json.size()));
  jf.put('\n');
  jf.close();
  return static_cast<bool>(jf);
}

Ui4RecorderDiagnostics Ui4CommandRecorder::diagnostics() const {
  std::lock_guard<std::mutex> lock(mutex_);
  auto d = diag_;
  if (textures_ != nullptr) {
    d.unresolved_textures = std::max(d.unresolved_textures, textures_->unresolved_count());
    d.profile_xdc_unloaded = std::max(d.profile_xdc_unloaded, textures_->profile_xdc_unloaded_count());
  }
  return d;
}

void Ui4CommandRecorder::ResetUploadedTextureCache() {
  std::lock_guard<std::mutex> lock(mutex_);
  uploaded_raw_versions_.clear();
}

bool Ui4CommandRecorder::ParseBinaryStreamOpcodes(const ShiftUi4FixedFuncCommandStream& stream,
                                                  std::vector<ShiftUi4CmdOpcode>& out_opcodes) {
  out_opcodes.clear();
  if (stream.abi_version != SHIFT_UI4_COMMAND_STREAM_ABI_VERSION) return false;
  if (stream.command_count == 0) return stream.command_bytes_size == 0;
  if (stream.command_bytes == nullptr) return false;
  uint32_t off = 0;
  while (off < stream.command_bytes_size) {
    if (off + sizeof(ShiftUi4CmdHeader) > stream.command_bytes_size) return false;
    ShiftUi4CmdHeader hdr{};
    std::memcpy(&hdr, stream.command_bytes + off, sizeof(hdr));
    if (hdr.total_bytes < sizeof(ShiftUi4CmdHeader) || (hdr.total_bytes & 3u) != 0u ||
        off + hdr.total_bytes > stream.command_bytes_size) {
      return false;
    }
    out_opcodes.push_back(static_cast<ShiftUi4CmdOpcode>(hdr.opcode));
    off += hdr.total_bytes;
  }
  return out_opcodes.size() == stream.command_count;
}

}  // namespace pinyon_shift::native_renderer::ui4_bridge
