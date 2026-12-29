#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace pinyon_shift::native_renderer::forzatech_bridge {

// TU4 global holding the active CPresentationManager pointer.
inline constexpr uint32_t kGuestPresentationManagerPtrAddr = 0x833CAACCu;
// TU4 global holding the active CThumbnailGenerator pointer (sub_8241D948 -> sub_8254A3C0).
inline constexpr uint32_t kGuestThumbnailGeneratorPtrAddr = 0x833CFF60u;

// Verified TU4 CThumbnailGenerator offsets (sub_8254A3C0).
inline constexpr uint32_t kThumbGenPendingCountOfs = 52u;
inline constexpr uint32_t kThumbGenActiveCountOfs = 76u;
inline constexpr uint32_t kThumbGenSceneMgrOfs = 116u;

// Verified TU4 CPresentationManager / PresentationSlot / CPresentationCar offsets.
inline constexpr uint32_t kPresMgrSlotsBeginOfs = 3800u;
inline constexpr uint32_t kPresMgrSlotsEndOfs = 3804u;
inline constexpr uint32_t kPresSlotSize = 32u;
inline constexpr uint32_t kPresSlotRendererOfs = 16u;
inline constexpr uint32_t kPresSlotCarOfs = 24u;
inline constexpr uint32_t kPresSlotSceneMgrOfs = 28u;
inline constexpr uint32_t kPresSceneTrackNameOfs = 12u;
// Verified TU4 CSceneManager readiness bytes (sub_826F2DD8 / sub_826EAA50 / sub_826F9BE8).
inline constexpr uint32_t kSceneMgrLoaded48Ofs = 48u;
inline constexpr uint32_t kSceneMgrStreamed49Ofs = 49u;
inline constexpr uint32_t kSceneMgrEnvMapReady50Ofs = 50u;

inline constexpr uint32_t kPresCarMediaNameOfs = 32u;
inline constexpr uint32_t kPresCarIdOfs = 92u;
inline constexpr uint32_t kPresCarLiveryResOfs = 208u;
inline constexpr uint32_t kPresCarWorldMatOfs = 2144u;
inline constexpr uint32_t kPresCarWheelMatOfs[4] = {2208u, 2272u, 2336u, 2400u};
inline constexpr uint32_t kPresCarVisibleOfs = 2528u;
inline constexpr uint32_t kPresCarAlphaOfs = 2608u;

inline constexpr uint32_t kDrawCtxViewTransposedOfs = 0u;
inline constexpr uint32_t kDrawCtxProjTransposedOfs = 64u;
inline constexpr uint32_t kDrawCtxViewProjOfs = 128u;
inline constexpr uint32_t kDrawCtxInvViewOfs = 192u;

inline constexpr uint64_t kPresentationShowroomMaxAgeNs = 250'000'000ull;

struct PresentationBakedLivery {
  bool has_baked = false;
  uint32_t base_addr = 0u;
  uint32_t data_format = 0u;
  uint32_t width = 0u;
  uint32_t height = 0u;
  uint32_t pitch_px = 0u;
  uint32_t endian = 0u;
  bool tiled = false;
};

struct PresentationShowroomSnapshot {
  uint64_t steady_ns = 0u;
  uint32_t track_id = 0u;
  uint32_t draw_ctx_addr = 0u;
  uint32_t renderer_addr = 0u;
  uint32_t car_addr = 0u;
  uint32_t car_id = 0u;
  char media_name[64]{};
  bool car_visible = false;
  float fade_alpha = 1.0f;
  bool has_primary_paint = false;
  float paint_rgb[3]{};
  bool has_secondary_paint = false;
  float stripe_rgb[3]{};
  uint32_t paint_finish = 0u;  // 0=gloss, 1=metallic, 2=matte
  float car_world_row_major[16]{};
  bool has_wheels = false;
  float wheel_pos_local[4][3]{};  // Chassis-local, remapped to Shift order [FL, FR, RL, RR].
  PresentationBakedLivery baked_livery{};
  float dctx_view_t[16]{};
  float dctx_proj_t[16]{};
  float dctx_inv_view[16]{};
};

// Maps interactive showroom track names to FH1 Tracks.id:
//   "UIAutoshow" -> 300, "UIPaintshop" -> 301, "UIWorkshop" -> 304.
// Strictly returns 0 for "", "UIThumbnail", "UIThumBig", "Colorado", etc.
uint32_t ResolveInteractiveShowroomTrackId(std::string_view track_name);

// Maps thumbnail studio track names to FH1 Tracks.id:
//   "UIThumbnail" -> 302, "UIThumBig" -> 303, else 0.
uint32_t ResolveThumbnailStudioTrackId(std::string_view track_name);

using GuestReadFn = bool (*)(void* user, uint32_t guest_addr, void* dst, size_t size);
using GuestWriteFn = bool (*)(void* user, uint32_t guest_addr, const void* src, size_t size);

// Zero-Xenos helper: iterates active g_presentation_manager slots ([pm+3800..pm+3804))
// and advances CSceneManager+50 (the sole effect of TU4 sub_826F9BE8 event 0x00010005)
// from 0 to 1 once +48 and +49 are both nonzero. Returns count of slots advanced.
uint32_t AdvancePresentationShowroomEnvMapReady(
    GuestReadFn read_fn, GuestWriteFn write_fn, void* user,
    uint32_t pres_mgr_ptr_addr = kGuestPresentationManagerPtrAddr);

// Returns true when TU4 CThumbnailGenerator has pending (+52) or active (+76) jobs.
// Optionally resolves the active studio scene manager (+116 -> +12) track id (302/303).
bool IsGuestThumbnailGeneratorActive(
    GuestReadFn read_fn, void* user,
    uint32_t thumb_gen_ptr_addr = kGuestThumbnailGeneratorPtrAddr,
    uint32_t* out_active_track_id = nullptr);

// Decodes an active interactive showroom slot (if any) and its CDrawContext camera
// matrices from big-endian guest memory via `read_fn`.
// Returns false if no interactive showroom slot is active or required reads fail.
bool DecodePresentationShowroom(GuestReadFn read_fn, void* user, uint32_t pres_mgr_addr,
                                uint32_t draw_ctx_addr, uint64_t steady_ns,
                                PresentationShowroomSnapshot& out);

// Converts TU4 CDrawContext camera matrices (+0 view_t, +64 proj_t, +192 inv_view)
// into a guest row-vector world-to-camera matrix, vertical FOV (radians), near plane,
// and eye position matching BuildVulkanVpFromGuestView conventions.
// Rejects zero, non-finite, or degenerate matrices.
bool ExtractShowroomGuestViewFromDrawContext(const float dctx_view_t[16],
                                             const float dctx_proj_t[16],
                                             const float dctx_inv_view[16],
                                             float out_v_guest[16], double out_eye[3],
                                             float& out_fov_y, float& out_near,
                                             float& out_aspect);

// Builds Shift Engine column-major reverse-Z Vulkan view-projection matrix from
// CDrawContext camera matrices. Uses `fallback_aspect` if extracted aspect is invalid.
bool BuildVulkanShowroomCameraFromDrawContext(const float dctx_view_t[16],
                                              const float dctx_proj_t[16],
                                              const float dctx_inv_view[16],
                                              float fallback_aspect, double out_vp[16],
                                              double out_eye[3], float& out_fov_y,
                                              float& out_near, float& out_proj00,
                                              float& out_proj11);

// Thread-safe observed showroom snapshot storage updated from ObserveWorldDrawContext
// and consumed by CaptureSceneSnapshot.
void UpdateObservedPresentationShowroom(const PresentationShowroomSnapshot& snap);
void ClearObservedPresentationShowroom();
bool TryGetFreshPresentationShowroom(uint64_t now_ns, PresentationShowroomSnapshot& out,
                                     uint64_t max_age_ns = kPresentationShowroomMaxAgeNs);

}  // namespace pinyon_shift::native_renderer::forzatech_bridge
