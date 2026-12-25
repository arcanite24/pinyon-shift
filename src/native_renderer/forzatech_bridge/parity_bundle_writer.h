#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER
#include <shift/forzatech_render_api.h>
#endif

namespace pinyon_shift::native_renderer::forzatech_bridge {

#if defined(PINYON_SHIFT_HAS_FORZATECH_RENDER) && PINYON_SHIFT_HAS_FORZATECH_RENDER

struct GuestParityBundleInput {
  uint64_t frame_seq = 0u;
  uint32_t track_id = 0u;
  uint32_t game_mode = 0u;
  uint32_t camera_mode = 0u;
  uint32_t frame_flags = 0u;
  uint32_t compare_mode = 0u;
  uint32_t render_w = 0u;
  uint32_t render_h = 0u;
  bool valid_3d = false;
  bool is_paused = false;
  bool is_rewinding = false;
  bool is_showroom = false;
  bool race_started = false;
  bool pure_driving_stage4 = false;
  float time_of_day_sec = 0.0f;
  float real_time_sec = 0.0f;
  float tunnel_blend = 0.0f;
  float near_plane = 0.25f;
  float far_plane = 20000.0f;
  float fov_y = 1.0f;
  float proj00 = 1.0f;
  float proj11 = -1.0f;
  double view_proj_d[16]{};
  double eye_d[3]{};
  uint32_t car_count = 0u;
  const ShiftCarState* cars = nullptr;
  uint32_t animated_object_count = 0u;
  const ShiftAnimatedObjectState* animated_objects = nullptr;
  uint32_t crowd_spectator_count = 0u;
  uint64_t crowd_layout_hash = 0u;
  uint32_t skid_quad_count = 0u;
  uint32_t particle_emitter_count = 0u;
  uint32_t particle_count = 0u;
  uint32_t smashable_body_count = 0u;
  uint32_t hidden_world_object_count = 0u;
  uint32_t hidden_world_oid_count = 0u;
  uint64_t hidden_world_oids_hash = 0u;
  const uint32_t* hidden_world_oids = nullptr;
  ShiftAuthLightingState auth_lighting{};
  ShiftDrivingHudState hud{};
  uint8_t wristband_tier = 0u;
};

void ApplyStrictRetailGraphics(ShiftNativeGraphicsDesc& desc);
bool WriteGuestParityBundleFiles(const std::filesystem::path& bundle_dir,
                                 const std::string& label,
                                 const GuestParityBundleInput& in,
                                 bool native_manifest_ok,
                                 const std::string& native_err);
void AppendTemporalTraceRow(const GuestParityBundleInput& in,
                            const ShiftParityManifestSummary& summary);

#endif  // PINYON_SHIFT_HAS_FORZATECH_RENDER

bool IsParityStrictRetailEnabled();
bool IsParityBundleConfigured();
bool IsParityTraceEnabled();
void RequestNamedParityBundle(std::string name);
bool ShouldForceLockstepForParity(uint64_t seq);
void OnVdSwapParity(uint64_t seq, bool valid_3d, bool already_lockstep);
bool ConsumePendingBundleDir(uint64_t seq, std::filesystem::path& out_dir, std::string& out_label);

}  // namespace pinyon_shift::native_renderer::forzatech_bridge
