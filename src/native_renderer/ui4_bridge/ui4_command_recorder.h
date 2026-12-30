// Clean-room passive command-stream recorder & JSON/binary serializer for
// Anark Gameface 4.0.7 (UI4) fixed-function + overlay + custom renderers.
// Models the dual immediate / 12-slot command-group ring architecture verified
// in Wave P2-0 and emits ShiftUi4FixedFuncCommandStream packets + oracle JSON.
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "native_renderer/ui4_bridge/ui4_command_stream_abi.h"
#include "native_renderer/ui4_bridge/ui4_texture_registry.h"

namespace pinyon_shift::native_renderer::ui4_bridge {

struct RecordedTexStage {
  RegisteredUi4Texture tex{};
  float uv_transform[16]{
      1, 0, 0, 0,
      0, 1, 0, 0,
      0, 0, 1, 0,
      0, 0, 0, 1,
  };
  float color_stage[4]{0.0f, 1.0f, 0.0f, 0.0f};
  float alpha_stage[4]{0.0f, 0.0f, 0.0f, 0.0f};
  float saturation = 1.0f;
  bool color_enabled = false;
  bool alpha_enabled = false;
  uint8_t addr_u = 0;
  uint8_t addr_v = 0;
  uint8_t filter_min = 1;
  uint8_t filter_mag = 1;
  uint32_t border_argb = 0;
};

struct RecordedFfMeshDraw {
  float world[16]{};
  float view[16]{};
  float proj[16]{};
  ShiftUi4FixedFuncMaterial material{};
  uint32_t light_count = 0;
  ShiftUi4FixedFuncLight light{};
  uint32_t stage_count = 0;
  std::array<RecordedTexStage, SHIFT_UI4_MAX_TEX_STAGES> stages{};
  ShiftUi4RenderState rs{};
  uint64_t vb_id = 0;
  uint64_t ib_id = 0;
  uint32_t vb_stride = 32;
  uint32_t prim_type = 4;  // D3DPT_TRIANGLELIST
  uint32_t base_vertex = 0;
  uint32_t start_index = 0;
  uint32_t prim_count = 0;
  uint32_t vertex_count = 0;
  uint32_t index_count = 0;
  bool indexed = false;
  bool index32 = false;
  std::vector<uint8_t> vertex_bytes;
  std::vector<uint8_t> index_bytes;
};

struct RecordedTextDraw {
  float world[16]{};
  float view[16]{};
  float proj[16]{};
  std::string font_name;
  std::string text_utf8;
  std::vector<uint16_t> text_utf16le;
  uint32_t font_style_id = 0;
  int32_t box_width_px = 0;
  int32_t box_height_px = 0;
  float explicit_w = 0.0f;
  float explicit_h = 0.0f;
  uint32_t box_mode = 0;
  uint32_t render_style = 0;
  uint32_t color_argb = 0xFFFFFFFFu;
  uint32_t horz_align = 0;
  uint32_t vert_align = 0;
  float size_px = 14.0f;
  float tracking = 0.0f;
  float leading = 0.0f;
  float horz_scroll = 0.0f;
  float vert_scroll = 0.0f;
  float xy_offset[2]{0.0f, 0.0f};
  uint32_t predication = 0;
  uint64_t font_handle = 0;
  ShiftUi4TextEffects effects{};
  ShiftUi4RenderState rs{};
};

struct RecordedOverlayDraw {
  std::string prim_type;  // "line", "quad", "circle", "rounded_line", "line_strip"
  float transform[16]{};
  float uv_scale[2]{1.0f, 1.0f};
  float uv_offset[2]{0.0f, 0.0f};
  float diffuse_color[4]{1, 1, 1, 1};
  float ambient_color[4]{0, 0, 0, 0};
  float texture_weight = 0.0f;
  float diffuse_weight = 0.0f;
  float override_alpha = 1.0f;
  float override_alpha_weight = 0.0f;
  float global_alpha = 1.0f;
  RegisteredUi4Texture tex{};
  uint32_t vertex_count = 0;
  std::vector<uint8_t> vertex_bytes;
  ShiftUi4RenderState rs{};
};

struct RecordedCustomDraw {
  ShiftUi4CmdOpcode opcode = SHIFT_UI4_CMD_CUSTOM_MAP;
  uint64_t handle = 0;
  uint64_t rtt_stable_id = 0;
  uint64_t mask_tex_id = 0;
  uint32_t mode_or_track = 0;
  uint32_t lighting_preset_id = 0;
  uint8_t use_material_vp = 0;
  uint8_t rotate_90 = 0;
  uint8_t movie_playing = 0;
  uint8_t dirty_side_mask = 0;
  uint32_t movie_frame_index = 0;
  float movie_pts_sec = -1.0f;
  std::string label;
  float rect[4]{0, 0, 0, 0};
  float viewport[6]{0, 0, 0, 0, 0, 1};
  float view_mat[16]{};
  float proj_mat[16]{};
  float view_proj_mat[16]{};
  float focus_xyz[3]{0, 0, 0};
  float fov = 0.0f;
  float near_z = 0.0f;
  float far_z = 0.0f;
  float color_grade[7]{1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.5f, 0.5f};
  float alpha = 1.0f;
};

struct RecordedMapPassBegin {
  uint64_t rtt_stable_id = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t clear_argb = 0;
  uint8_t use_rtt = 0;
  float viewport[6]{0, 0, 256, 256, 0, 1};
  float view_proj[16]{};
};

struct RecordedMapDraw {
  uint8_t shader_mode = 0;
  uint8_t blend_mode = 0;
  float chunk_alpha = 1.0f;
  uint32_t debug_type_id = 0;
  RegisteredUi4Texture tex{};
  std::vector<ShiftUi4MapVertex> vertices;
  std::vector<uint16_t> indices;
};

struct RecordedUi4Command {
  ShiftUi4CmdOpcode opcode = SHIFT_UI4_CMD_BEGIN_PASS;
  uint32_t pass_rt_mode = 0;
  uint32_t pass_clear_argb = 0;
  uint64_t pass_rt_target_id = 0;
  uint32_t pass_rt_width = 0;
  uint32_t pass_rt_height = 0;
  uint8_t pass_mode = 0;
  RecordedFfMeshDraw ff_mesh{};
  RecordedTextDraw text{};
  RecordedOverlayDraw overlay{};
  RecordedCustomDraw custom{};
  RecordedMapPassBegin map_begin{};
  RecordedMapDraw map_draw{};
  uint64_t map_end_rtt_id = 0;
};

struct Ui4RecorderDiagnostics {
  uint64_t immediate_draws = 0;
  uint64_t cmd_group_recorded_draws = 0;
  uint64_t cmd_group_replayed_draws = 0;
  uint64_t text_draws = 0;
  uint64_t overlay_draws = 0;
  uint64_t custom_draws = 0;
  uint64_t unresolved_textures = 0;
  uint64_t profile_xdc_unloaded = 0;
  uint64_t uploaded_raw_textures = 0;
  uint64_t carried_frames = 0;
  uint64_t torn_group_avoided = 0;
  uint64_t torn_pass_deferred = 0;
};

class Ui4CommandRecorder {
 public:
  explicit Ui4CommandRecorder(Ui4TextureRegistry* texture_registry = nullptr);

  void SetTextureRegistry(Ui4TextureRegistry* registry) noexcept { textures_ = registry; }
  void ResetUploadedTextureCache();
  void ResetFrame(uint32_t frame_index, uint32_t canvas_w = 1280, uint32_t canvas_h = 720);

  // Fixed-function pass & command-group ring lifecycle
  void BeginRender(bool is_cmd, uint32_t rt_mode = 0, uint32_t clear_argb = 0,
                   uint64_t rt_target_id = 0, uint32_t rt_width = 0, uint32_t rt_height = 0,
                   uint8_t pass_mode = 0);
  void EndRender(bool is_cmd);
  void BeginCommandGroup(uint32_t rt_mode = 0, uint32_t slot_index = UINT32_MAX,
                         uint64_t rt_target_id = 0, uint32_t rt_width = 0, uint32_t rt_height = 0,
                         uint8_t pass_mode = 0);
  void EndCommandGroup(uint32_t slot_index = UINT32_MAX);
  void PlayCommandGroup(uint32_t slot_index = UINT32_MAX, uint64_t override_rt_target_id = 0,
                        uint32_t override_rt_width = 0, uint32_t override_rt_height = 0,
                        uint8_t override_pass_mode = 0);

  // State setters (bank selected by is_cmd)
  void SetViewport(bool is_cmd, float x, float y, float w, float h, float min_z, float max_z);
  void SetScissor(bool is_cmd, bool enable, int32_t x, int32_t y, int32_t w, int32_t h);
  void SetRenderState(bool is_cmd, uint32_t d3d_state, uint32_t value);
  void SetSamplerState(bool is_cmd, uint32_t stage, uint32_t sampler_state, uint32_t value);
  void SetTextureAlphaBlendData(bool is_cmd, uint32_t blend_en, uint32_t src_b, uint32_t dst_b,
                                uint32_t blend_op);
  void SetWorldTransform(bool is_cmd, const float m[16]);
  void SetViewTransform(bool is_cmd, const float m[16]);
  void SetProjTransform(bool is_cmd, const float m[16]);
  void SetMaterial(bool is_cmd, const float ambient[4], const float diffuse[4],
                   const float emissive[4], const float specular[4], float spec_power,
                   float opacity, const float blur_step[2], bool spec_enabled,
                   bool bypass_srgb_decode = false);
  void ResetLights(bool is_cmd);
  void AddLight(bool is_cmd, uint32_t light_type, const float diffuse[4], const float specular[4],
                const float ambient[4], const float pos[3], const float dir[3], float falloff,
                const float atten[3], float theta, float phi, bool bypass_srgb_decode = false);
  void SetTexture(bool is_cmd, uint32_t stage, uint64_t guest_tex_key, bool resource_ready);
  void ClearTexture(bool is_cmd, uint32_t stage);
  void ClearTextures(bool is_cmd);
  void SetTextureColorOp(bool is_cmd, uint32_t stage, uint32_t op, uint32_t arg1, uint32_t arg2);
  void SetTextureAlphaOp(bool is_cmd, uint32_t stage, uint32_t op, uint32_t arg1, uint32_t arg2);
  void SetTextureSaturation(bool is_cmd, uint32_t stage, float sat);
  void SetTextureTransform(bool is_cmd, uint32_t stage, const float m[16]);
  void SetStreamSource(bool is_cmd, uint64_t vb_id, uint32_t stride = 32);
  void SetIndices(bool is_cmd, uint64_t ib_id);

  // Draw submission
  void DrawIndexedPrimitive(bool is_cmd, uint32_t prim_type, uint32_t base_vtx,
                            uint32_t start_idx, uint32_t prim_count, uint32_t vertex_count = 0,
                            const uint8_t* vb_bytes = nullptr, size_t vb_size = 0,
                            uint32_t index_count = 0, const uint8_t* ib_bytes = nullptr,
                            size_t ib_size = 0, bool index32 = false);
  void DrawPrimitive(bool is_cmd, uint32_t prim_type, uint32_t start_vtx, uint32_t prim_count,
                     uint32_t vertex_count = 0, const uint8_t* vb_bytes = nullptr,
                     size_t vb_size = 0);
  void DrawMesh(bool is_cmd, uint64_t mesh_id, uint32_t subset_index, uint32_t vertex_count = 0,
                const uint8_t* vb_bytes = nullptr, size_t vb_size = 0, uint32_t index_count = 0,
                const uint8_t* ib_bytes = nullptr, size_t ib_size = 0, bool index32 = false);
  void DrawText(bool is_cmd, const RecordedTextDraw& info);
  void DrawTextComplete(bool is_cmd, uint32_t predication, const float world[16],
                        const RecordedTextDraw& info);

  // COverlayRenderer recording & playback
  void OverlayRecordBegin(uint64_t cmdbuf_id);
  void OverlayRecordEnd(uint64_t cmdbuf_id);
  void OverlayPlayCommandBuffer(uint64_t cmdbuf_id);
  void OverlayDraw(const RecordedOverlayDraw& draw);

  // Bounded custom renderers & offscreen RTT requests
  void RecordCustomMap(uint64_t map_handle, const float rect[4]);
  void RecordCustomMovie(uint64_t movie_handle, const std::string& movie_name, const float rect[4],
                         float alpha);
  void RecordCustomPresentation(uint64_t view_handle, const float rect[4]);
  void RecordOffscreenRtt(uint32_t track_or_kind, const std::string& rtt_name, uint64_t handle);
  void RecordCustomDetailed(const RecordedCustomDraw& custom);
  void RecordMapPassBegin(const RecordedMapPassBegin& begin);
  void RecordMapDraw(const RecordedMapDraw& draw);
  void RecordMapDraws(std::vector<RecordedMapDraw>&& draws);
  void RecordMapPassEnd(uint64_t rtt_stable_id);

  // Packed binary C ABI stream + oracle JSON export
  ShiftUi4FixedFuncCommandStream BuildCommandStream(uint8_t projection_mode = 0);
  std::string ExportFrameJson() const;
  bool WriteFrameDump(const std::filesystem::path& frame_dir,
                      const std::string& json_filename = "xenos_ui4_stream.json") const;
  bool AppendFrameJsonl(const std::filesystem::path& jsonl_path) const;

  const std::vector<RecordedUi4Command>& commands() const noexcept { return frame_commands_; }
  Ui4RecorderDiagnostics diagnostics() const;

  // Parses packed binary command stream headers for verification/round-trip tests.
  static bool ParseBinaryStreamOpcodes(const ShiftUi4FixedFuncCommandStream& stream,
                                       std::vector<ShiftUi4CmdOpcode>& out_opcodes);

 private:
  struct BankState {
    float world[16]{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    float view[16]{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    float proj[16]{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    ShiftUi4FixedFuncMaterial material{};
    uint32_t light_count = 0;
    ShiftUi4FixedFuncLight light{};
    std::array<RecordedTexStage, SHIFT_UI4_MAX_TEX_STAGES> stages{};
    ShiftUi4RenderState rs{};
    uint64_t vb_id = 0;
    uint64_t ib_id = 0;
    uint32_t vb_stride = 32;
    BankState();
  };

  BankState& Bank(bool is_cmd) noexcept { return is_cmd ? cmd_group_bank_ : immediate_bank_; }
  void EmitCommand(bool is_cmd, RecordedUi4Command cmd);
  void EmitFfMeshLocked(bool is_cmd, bool indexed, uint32_t prim_type, uint32_t base_vtx,
                        uint32_t start_idx, uint32_t prim_count, uint32_t vertex_count,
                        const uint8_t* vb_bytes, size_t vb_size, uint32_t index_count,
                        const uint8_t* ib_bytes, size_t ib_size, bool index32,
                        bool override_ids, uint64_t vb_id_override, uint64_t ib_id_override);
  uint32_t ActiveStageCount(const BankState& b) const noexcept;

  mutable std::mutex mutex_;
  Ui4TextureRegistry* textures_ = nullptr;
  uint32_t frame_index_ = 0;
  uint32_t canvas_w_ = 1280;
  uint32_t canvas_h_ = 720;

  BankState immediate_bank_{};
  BankState cmd_group_bank_{};
  bool is_recording_cmd_group_ = false;
  uint32_t record_index_ = 0;
  uint32_t play_index_ = 0;
  std::array<std::vector<RecordedUi4Command>, SHIFT_UI4_CMD_GROUP_RING_SIZE> cmd_staging_ring_{};
  std::array<std::vector<RecordedUi4Command>, SHIFT_UI4_CMD_GROUP_RING_SIZE> cmd_committed_ring_{};
  std::array<bool, SHIFT_UI4_CMD_GROUP_RING_SIZE> cmd_slot_recording_{};
  std::array<uint64_t, SHIFT_UI4_CMD_GROUP_RING_SIZE> cmd_slot_rt_target_id_{};
  uint32_t imm_pass_depth_ = 0;
  std::vector<uint64_t> imm_rt_target_stack_;
  std::vector<RecordedUi4Command> imm_staging_commands_;

  uint64_t active_overlay_cmdbuf_ = 0;
  std::unordered_map<uint64_t, std::vector<RecordedUi4Command>> overlay_cmdbufs_;

  std::vector<RecordedUi4Command> frame_commands_;
  std::vector<RecordedUi4Command> last_nonempty_commands_;
  uint32_t consecutive_empty_frames_ = 0;
  // TU4 static-hold World Map frames emit 4-6 Xenos draws while keeping the prior framebuffer intact.
  static constexpr uint32_t kMaxEmptyCarryFrames = 16u;
  mutable std::mutex map_mutex_;
  std::vector<RecordedUi4Command> map_staging_pass_;
  std::vector<RecordedUi4Command> map_committed_pass_;
  bool map_updated_this_frame_ = false;
  std::vector<uint8_t> packed_binary_;
  std::unordered_map<uint64_t, uint32_t> uploaded_raw_versions_;
  Ui4RecorderDiagnostics diag_{};
};

}  // namespace pinyon_shift::native_renderer::ui4_bridge
