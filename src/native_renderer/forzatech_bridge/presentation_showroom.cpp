#include "native_renderer/forzatech_bridge/presentation_showroom.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>

namespace pinyon_shift::native_renderer::forzatech_bridge {
namespace {

uint16_t Swap16(uint16_t v) { return uint16_t((v >> 8) | (v << 8)); }

uint32_t Swap32(uint32_t v) {
  return ((v & 0x000000FFu) << 24) | ((v & 0x0000FF00u) << 8) | ((v & 0x00FF0000u) >> 8) |
         ((v & 0xFF000000u) >> 24);
}

bool ReadU8(GuestReadFn read_fn, void* user, uint32_t addr, uint8_t& out) {
  return read_fn(user, addr, &out, sizeof(out));
}

bool ReadBeU32(GuestReadFn read_fn, void* user, uint32_t addr, uint32_t& out) {
  uint32_t raw = 0u;
  if (!read_fn(user, addr, &raw, sizeof(raw))) return false;
  out = Swap32(raw);
  return true;
}

bool ReadBeF32(GuestReadFn read_fn, void* user, uint32_t addr, float& out) {
  uint32_t bits = 0u;
  if (!ReadBeU32(read_fn, user, addr, bits)) return false;
  std::memcpy(&out, &bits, sizeof(out));
  return true;
}

bool ReadBeMat44(GuestReadFn read_fn, void* user, uint32_t addr, float out[16]) {
  uint32_t raw[16]{};
  if (!read_fn(user, addr, raw, sizeof(raw))) return false;
  for (int i = 0; i < 16; ++i) {
    const uint32_t bits = Swap32(raw[i]);
    std::memcpy(&out[i], &bits, sizeof(float));
  }
  return true;
}

bool ReadMsvcString(GuestReadFn read_fn, void* user, uint32_t addr, char* out, size_t out_size) {
  if (!out || out_size == 0u) return false;
  out[0] = '\0';
  uint32_t len = 0u;
  uint32_t cap = 0u;
  if (!ReadBeU32(read_fn, user, addr + 16u, len)) return false;
  if (!ReadBeU32(read_fn, user, addr + 20u, cap)) return false;
  if (len == 0u) return true;
  if (len > 128u || cap < len || cap > 4096u) return false;
  uint32_t data_addr = addr;
  if (cap >= 16u) {
    if (!ReadBeU32(read_fn, user, addr, data_addr) || data_addr < 0x10000u) return false;
  }
  const size_t copy_len = std::min<size_t>(len, out_size - 1u);
  if (!read_fn(user, data_addr, out, copy_len)) {
    out[0] = '\0';
    return false;
  }
  out[copy_len] = '\0';
  return true;
}

bool IEqualsAscii(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    unsigned char ca = static_cast<unsigned char>(a[i]);
    unsigned char cb = static_cast<unsigned char>(b[i]);
    if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca - 'A' + 'a');
    if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb - 'A' + 'a');
    if (ca != cb) return false;
  }
  return true;
}

bool IsFiniteMat44(const float m[16]) {
  for (int i = 0; i < 16; ++i) {
    if (!std::isfinite(m[i])) return false;
  }
  return true;
}

bool IsValidBasisVector(float x, float y, float z) {
  const float len2 = x * x + y * y + z * z;
  return std::isfinite(len2) && len2 > 0.25f && len2 < 2.25f;
}

std::mutex g_showroom_mutex;
PresentationShowroomSnapshot g_observed_showroom{};
bool g_has_observed_showroom = false;

}  // namespace

uint32_t ResolveInteractiveShowroomTrackId(std::string_view track_name) {
  if (IEqualsAscii(track_name, "UIAutoshow")) return 300u;
  if (IEqualsAscii(track_name, "UIPaintshop")) return 301u;
  if (IEqualsAscii(track_name, "UIWorkshop")) return 304u;
  return 0u;
}

uint32_t ResolveThumbnailStudioTrackId(std::string_view track_name) {
  if (IEqualsAscii(track_name, "UIThumbnail")) return 302u;
  if (IEqualsAscii(track_name, "UIThumBig")) return 303u;
  return 0u;
}

bool IsGuestThumbnailGeneratorActive(GuestReadFn read_fn, void* user, uint32_t thumb_gen_ptr_addr,
                                     uint32_t* out_active_track_id) {
  if (out_active_track_id) *out_active_track_id = 0u;
  if (!read_fn || thumb_gen_ptr_addr < 0x10000u) return false;
  uint32_t gen_ptr = 0u;
  if (!ReadBeU32(read_fn, user, thumb_gen_ptr_addr, gen_ptr) || gen_ptr < 0x10000u) return false;
  uint32_t pending_u = 0u;
  uint32_t active_u = 0u;
  if (!ReadBeU32(read_fn, user, gen_ptr + kThumbGenPendingCountOfs, pending_u) ||
      !ReadBeU32(read_fn, user, gen_ptr + kThumbGenActiveCountOfs, active_u)) {
    return false;
  }
  const int32_t pending = static_cast<int32_t>(pending_u);
  const int32_t active = static_cast<int32_t>(active_u);
  if ((pending <= 0 && active <= 0) || pending > 64 || active > 64) return false;
  if (out_active_track_id) {
    uint32_t sc_mgr = 0u;
    if (ReadBeU32(read_fn, user, gen_ptr + kThumbGenSceneMgrOfs, sc_mgr) && sc_mgr >= 0x10000u) {
      char track_name[64]{};
      if (ReadMsvcString(read_fn, user, sc_mgr + kPresSceneTrackNameOfs, track_name,
                         sizeof(track_name))) {
        *out_active_track_id = ResolveThumbnailStudioTrackId(track_name);
      }
    }
  }
  return true;
}

uint32_t AdvancePresentationShowroomEnvMapReady(GuestReadFn read_fn, GuestWriteFn write_fn,
                                                void* user, uint32_t pres_mgr_ptr_addr) {
  if (!read_fn || !write_fn || pres_mgr_ptr_addr < 0x10000u) return 0u;
  uint32_t pres_mgr = 0u;
  if (!ReadBeU32(read_fn, user, pres_mgr_ptr_addr, pres_mgr) || pres_mgr < 0x10000u) return 0u;
  uint32_t sbeg = 0u;
  uint32_t send = 0u;
  if (!ReadBeU32(read_fn, user, pres_mgr + kPresMgrSlotsBeginOfs, sbeg) ||
      !ReadBeU32(read_fn, user, pres_mgr + kPresMgrSlotsEndOfs, send)) {
    return 0u;
  }
  if (send <= sbeg || ((send - sbeg) % 4u) != 0u || (send - sbeg) > 64u * 4u) return 0u;

  uint32_t advanced = 0u;
  for (uint32_t p = sbeg; p < send; p += 4u) {
    uint32_t slot = 0u;
    if (!ReadBeU32(read_fn, user, p, slot) || slot < 0x10000u) continue;
    uint32_t sc_mgr = 0u;
    if (!ReadBeU32(read_fn, user, slot + kPresSlotSceneMgrOfs, sc_mgr) || sc_mgr < 0x10000u) {
      continue;
    }
    uint8_t ready_bytes[3]{};
    if (!read_fn(user, sc_mgr + kSceneMgrLoaded48Ofs, ready_bytes, sizeof(ready_bytes))) {
      continue;
    }
    if (ready_bytes[0] != 0u && ready_bytes[1] != 0u && ready_bytes[2] == 0u) {
      const uint8_t one = 1u;
      if (write_fn(user, sc_mgr + kSceneMgrEnvMapReady50Ofs, &one, sizeof(one))) {
        ++advanced;
      }
    }
  }
  return advanced;
}

bool DecodePresentationShowroom(GuestReadFn read_fn, void* user, uint32_t pres_mgr_addr,
                                uint32_t draw_ctx_addr, uint64_t steady_ns,
                                PresentationShowroomSnapshot& out) {
  out = {};
  if (!read_fn || pres_mgr_addr < 0x10000u || draw_ctx_addr < 0x10000u) return false;

  uint32_t sbeg = 0u;
  uint32_t send = 0u;
  if (!ReadBeU32(read_fn, user, pres_mgr_addr + kPresMgrSlotsBeginOfs, sbeg) ||
      !ReadBeU32(read_fn, user, pres_mgr_addr + kPresMgrSlotsEndOfs, send)) {
    return false;
  }
  if (send <= sbeg || ((send - sbeg) % 4u) != 0u || (send - sbeg) > 64u * 4u) return false;

  for (uint32_t p = sbeg; p < send; p += 4u) {
    uint32_t slot = 0u;
    if (!ReadBeU32(read_fn, user, p, slot) || slot < 0x10000u) continue;
    uint32_t sc_mgr = 0u;
    if (!ReadBeU32(read_fn, user, slot + kPresSlotSceneMgrOfs, sc_mgr) || sc_mgr < 0x10000u) {
      continue;
    }
    char track_name[64]{};
    if (!ReadMsvcString(read_fn, user, sc_mgr + kPresSceneTrackNameOfs, track_name,
                        sizeof(track_name))) {
      continue;
    }
    const uint32_t track_id = ResolveInteractiveShowroomTrackId(track_name);
    if (track_id == 0u) continue;

    out.steady_ns = steady_ns;
    out.track_id = track_id;
    out.draw_ctx_addr = draw_ctx_addr;
    (void)ReadBeU32(read_fn, user, slot + kPresSlotRendererOfs, out.renderer_addr);

    if (!ReadBeMat44(read_fn, user, draw_ctx_addr + kDrawCtxViewTransposedOfs, out.dctx_view_t) ||
        !ReadBeMat44(read_fn, user, draw_ctx_addr + kDrawCtxProjTransposedOfs, out.dctx_proj_t) ||
        !ReadBeMat44(read_fn, user, draw_ctx_addr + kDrawCtxInvViewOfs, out.dctx_inv_view)) {
      out = {};
      return false;
    }

    uint32_t car = 0u;
    if (ReadBeU32(read_fn, user, slot + kPresSlotCarOfs, car) && car >= 0x10000u) {
      out.car_addr = car;
      (void)ReadBeU32(read_fn, user, car + kPresCarIdOfs, out.car_id);
      (void)ReadMsvcString(read_fn, user, car + kPresCarMediaNameOfs, out.media_name,
                           sizeof(out.media_name));
      uint8_t vis = 0u;
      if (ReadU8(read_fn, user, car + kPresCarVisibleOfs, vis)) {
        out.car_visible = (vis != 0u);
      }
      float alpha = 1.0f;
      if (ReadBeF32(read_fn, user, car + kPresCarAlphaOfs, alpha) && std::isfinite(alpha)) {
        out.fade_alpha = std::clamp(alpha, 0.0f, 1.0f);
      }
      if (ReadBeMat44(read_fn, user, car + kPresCarWorldMatOfs, out.car_world_row_major) &&
          IsFiniteMat44(out.car_world_row_major)) {
        // CPresentationCar + 2208..2400 are chassis-local wheel hub matrices in FH1 order
        // [0=FL, 1=FR, 2=RR, 3=RL] -> remap to Shift order [0=FL, 1=FR, 2=RL, 3=RR].
        static constexpr uint32_t kGuestWheelForShift[4] = {0u, 1u, 3u, 2u};
        uint32_t valid_wheels = 0u;
        for (uint32_t w = 0u; w < 4u; ++w) {
          float wm[16]{};
          const uint32_t gw = kGuestWheelForShift[w];
          if (ReadBeMat44(read_fn, user, car + kPresCarWheelMatOfs[gw], wm) && IsFiniteMat44(wm)) {
            const float lx = wm[12];
            const float ly = wm[13];
            const float lz = wm[14];
            if (lx * lx + ly * ly + lz * lz < 16.0f) {
              out.wheel_pos_local[w][0] = lx;
              out.wheel_pos_local[w][1] = ly;
              out.wheel_pos_local[w][2] = lz;
              ++valid_wheels;
            }
          }
        }
        out.has_wheels = (valid_wheels == 4u);
      }
      uint32_t liv0 = 0u;
      if (ReadBeU32(read_fn, user, car + kPresCarLiveryResOfs, liv0) && liv0 >= 0x10000u) {
        uint32_t ld = 0u;
        uint32_t br = 0u;
        if (ReadBeU32(read_fn, user, liv0 + 148u, ld) && ld >= 0x10000u &&
            ReadBeU32(read_fn, user, ld + 56u, br) && br >= 0x10000u) {
          uint8_t hp = 0u;
          uint8_t hs = 0u;
          if (ReadU8(read_fn, user, br + 8u, hp) && hp != 0u) {
            uint32_t argb = 0u;
            if (ReadBeU32(read_fn, user, br + 12u, argb)) {
              out.has_primary_paint = true;
              out.paint_rgb[0] = float((argb >> 16) & 0xFFu) / 255.0f;
              out.paint_rgb[1] = float((argb >> 8) & 0xFFu) / 255.0f;
              out.paint_rgb[2] = float(argb & 0xFFu) / 255.0f;
            }
          }
          if (ReadU8(read_fn, user, br + 9u, hs) && hs != 0u) {
            uint32_t sargb = 0u;
            if (ReadBeU32(read_fn, user, br + 16u, sargb)) {
              out.has_secondary_paint = true;
              out.stripe_rgb[0] = float((sargb >> 16) & 0xFFu) / 255.0f;
              out.stripe_rgb[1] = float((sargb >> 8) & 0xFFu) / 255.0f;
              out.stripe_rgb[2] = float(sargb & 0xFFu) / 255.0f;
            }
          }
          uint32_t fin = 0u;
          if (ReadBeU32(read_fn, user, br + 36u, fin)) {
            out.paint_finish = (fin == 1u) ? 1u : ((fin == 3u) ? 2u : 0u);
          }
        }
        // SBakedLiveryTextures at livery_res + 316: +4 pristine LOD1-5, +8 pristine LOD0.
        uint32_t tex_res = 0u;
        if (!ReadBeU32(read_fn, user, liv0 + 316u + 8u, tex_res) || tex_res < 0x10000u) {
          (void)ReadBeU32(read_fn, user, liv0 + 316u + 4u, tex_res);
        }
        if (tex_res >= 0x10000u) {
          uint32_t ctex = 0u;
          uint8_t ready = 0u;
          uint32_t d3dtex = 0u;
          if (ReadBeU32(read_fn, user, tex_res + 168u, ctex) && ctex >= 0x10000u &&
              ReadU8(read_fn, user, ctex + 38u, ready) && ready != 0u &&
              ReadBeU32(read_fn, user, ctex + 4u, d3dtex) && d3dtex >= 0x10000u) {
            uint32_t f0 = 0u;
            uint32_t f1 = 0u;
            uint32_t f2 = 0u;
            if (ReadBeU32(read_fn, user, d3dtex + 28u, f0) &&
                ReadBeU32(read_fn, user, d3dtex + 32u, f1) &&
                ReadBeU32(read_fn, user, d3dtex + 36u, f2)) {
              const uint32_t phys = f1 & 0x1FFFF000u;
              const uint32_t base_addr =
                  (f1 & 0xE0000000u) ? (f1 & ~0xFFFu) : (0xA0000000u | phys);
              const uint32_t fmt = f1 & 0x3Fu;
              const uint32_t w = (f2 & 0x1FFFu) + 1u;
              const uint32_t h = ((f2 >> 13u) & 0x1FFFu) + 1u;
              const bool fmt_ok = (fmt == 0x06u || fmt == 0x32u || fmt == 0x12u || fmt == 0x33u ||
                                   fmt == 0x14u || fmt == 0x35u);
              if (phys != 0u && fmt_ok && w >= 32u && h >= 32u && w <= 2048u && h <= 2048u) {
                out.baked_livery.has_baked = true;
                out.baked_livery.base_addr = base_addr;
                out.baked_livery.data_format = fmt;
                out.baked_livery.width = w;
                out.baked_livery.height = h;
                out.baked_livery.pitch_px = ((f0 >> 22u) & 0x1FFu) * 32u;
                out.baked_livery.endian = (f1 >> 6u) & 3u;
                out.baked_livery.tiled = (f0 >> 31u) != 0u;
              }
            }
          }
        }
      }
    }
    return true;
  }
  return false;
}

bool ExtractShowroomGuestViewFromDrawContext(const float dctx_view_t[16],
                                             const float dctx_proj_t[16],
                                             const float dctx_inv_view[16],
                                             float out_v_guest[16], double out_eye[3],
                                             float& out_fov_y, float& out_near,
                                             float& out_aspect) {
  (void)dctx_inv_view;
  if (!dctx_view_t || !dctx_proj_t || !IsFiniteMat44(dctx_view_t) || !IsFiniteMat44(dctx_proj_t)) {
    return false;
  }
  // sub_82469B18 transposes the row-vector world-to-camera matrix before storing at dctx + 0.
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) {
      out_v_guest[r * 4 + c] = dctx_view_t[c * 4 + r];
    }
  }
  if (!IsValidBasisVector(out_v_guest[0], out_v_guest[4], out_v_guest[8]) ||
      !IsValidBasisVector(out_v_guest[1], out_v_guest[5], out_v_guest[9]) ||
      !IsValidBasisVector(out_v_guest[2], out_v_guest[6], out_v_guest[10])) {
    return false;
  }
  const double rx = out_v_guest[0], ry = out_v_guest[4], rz = out_v_guest[8], rt = out_v_guest[12];
  const double ux = out_v_guest[1], uy = out_v_guest[5], uz = out_v_guest[9], ut = out_v_guest[13];
  const double fx = out_v_guest[2], fy = out_v_guest[6], fz = out_v_guest[10], ft = out_v_guest[14];
  out_eye[0] = -(rt * rx + ut * ux + ft * fx);
  out_eye[1] = -(rt * ry + ut * uy + ft * fy);
  out_eye[2] = -(rt * rz + ut * uz + ft * fz);
  const double eye2 = out_eye[0] * out_eye[0] + out_eye[1] * out_eye[1] + out_eye[2] * out_eye[2];
  if (!std::isfinite(eye2) || eye2 < 0.01 || eye2 > 1.0e11) return false;

  // sub_82469B18 transposes the projection matrix into dctx + 64, so diagonal scale elements
  // remain at [0] (x scale) and [5] (y scale).
  const float p00 = std::fabs(dctx_proj_t[0]);
  const float p11 = std::fabs(dctx_proj_t[5]);
  if (!(p00 > 0.05f && p00 < 50.0f && p11 > 0.05f && p11 < 50.0f)) return false;
  out_fov_y = 2.0f * std::atan(1.0f / p11);
  if (!std::isfinite(out_fov_y) || out_fov_y < 0.05f || out_fov_y > 3.05f) return false;
  out_aspect = p11 / p00;
  // Recover near plane from D3D row-vector projection (m[2][2] = zf/(zf-zn), m[3][2] = -zn*zf/(zf-zn)).
  // After transpose, m[2][2] is at [10] and m[3][2] is at [11].
  const float p22 = dctx_proj_t[10];
  const float p32 = dctx_proj_t[11];
  float near_est = 0.25f;
  if (std::fabs(p22) > 0.01f && std::isfinite(p32)) {
    const float cand = std::fabs(p32 / p22);
    if (cand >= 0.01f && cand <= 5.0f) near_est = cand;
  }
  out_near = near_est;
  return true;
}

bool BuildVulkanShowroomCameraFromDrawContext(const float dctx_view_t[16],
                                              const float dctx_proj_t[16],
                                              const float dctx_inv_view[16],
                                              float fallback_aspect, double out_vp[16],
                                              double out_eye[3], float& out_fov_y,
                                              float& out_near, float& out_proj00,
                                              float& out_proj11) {
  float v_guest[16]{};
  float extracted_aspect = 0.0f;
  if (!ExtractShowroomGuestViewFromDrawContext(dctx_view_t, dctx_proj_t, dctx_inv_view, v_guest,
                                               out_eye, out_fov_y, out_near, extracted_aspect)) {
    return false;
  }
  const float safe_aspect =
      (fallback_aspect > 0.25f && fallback_aspect < 10.0f) ? fallback_aspect : extracted_aspect;
  if (!(safe_aspect > 0.25f && safe_aspect < 10.0f)) return false;

  const double rx = v_guest[0], ry = v_guest[4], rz = v_guest[8], rt = v_guest[12];
  const double ux = v_guest[1], uy = v_guest[5], uz = v_guest[9], ut = v_guest[13];
  const double fx = v_guest[2], fy = v_guest[6], fz = v_guest[10], ft = v_guest[14];
  double view[16]{};
  view[0] = rx;
  view[4] = ry;
  view[8] = rz;
  view[12] = rt;
  view[1] = ux;
  view[5] = uy;
  view[9] = uz;
  view[13] = ut;
  view[2] = -fx;
  view[6] = -fy;
  view[10] = -fz;
  view[14] = -ft;
  view[15] = 1.0;

  const double f = 1.0 / std::tan(double(out_fov_y) * 0.5);
  const double zn = double(out_near);
  const double zf = 20000.0;
  double proj[16]{};
  proj[0] = f / double(safe_aspect);
  proj[5] = -f;
  proj[10] = zn / (zf - zn);
  proj[11] = -1.0;
  proj[14] = (zf * zn) / (zf - zn);
  out_proj00 = float(proj[0]);
  out_proj11 = float(proj[5]);

  for (int c = 0; c < 4; ++c) {
    for (int r = 0; r < 4; ++r) {
      out_vp[c * 4 + r] = proj[0 * 4 + r] * view[c * 4 + 0] + proj[1 * 4 + r] * view[c * 4 + 1] +
                          proj[2 * 4 + r] * view[c * 4 + 2] + proj[3 * 4 + r] * view[c * 4 + 3];
    }
  }
  return true;
}

void UpdateObservedPresentationShowroom(const PresentationShowroomSnapshot& snap) {
  std::lock_guard<std::mutex> lock(g_showroom_mutex);
  g_observed_showroom = snap;
  g_has_observed_showroom = true;
}

void ClearObservedPresentationShowroom() {
  std::lock_guard<std::mutex> lock(g_showroom_mutex);
  g_observed_showroom = {};
  g_has_observed_showroom = false;
}

bool TryGetFreshPresentationShowroom(uint64_t now_ns, PresentationShowroomSnapshot& out,
                                     uint64_t max_age_ns) {
  std::lock_guard<std::mutex> lock(g_showroom_mutex);
  if (!g_has_observed_showroom || g_observed_showroom.track_id == 0u) return false;
  if (now_ns < g_observed_showroom.steady_ns ||
      (now_ns - g_observed_showroom.steady_ns) > max_age_ns) {
    return false;
  }
  out = g_observed_showroom;
  return true;
}

}  // namespace pinyon_shift::native_renderer::forzatech_bridge
