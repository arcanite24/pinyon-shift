#include "cheats_actions.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>

#include <fmt/format.h>

#include <rex/memory.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

#include "cheats.h"
#include "dlc_treasure_map.h"
#include "fh1_guest_address.h"
#include "mod/mod_host.h"
#include "pinyon_shift_diagnostics.h"

namespace pinyon_shift::cheats {

namespace {

// Verified TU4 guest addresses and struct offsets (see site/findings/ui.toml,
// src/dlc_token_unlocks.cpp, and src/native_renderer/forzatech_bridge/forzatech_bridge.cpp).
constexpr uint32_t kGameHolder = FH1_ADDR(0x832DF024u);  // TU4: 0x833CAAE4
constexpr uint32_t kProfileHolder = 0x833F4A80u;
constexpr uint32_t kGetProfile = 0x82915BE0u;
constexpr uint32_t kProfileTreeVtableOffset = 88u;
constexpr uint32_t kMakeUInt32Value = 0x82CC7318u;
constexpr uint32_t kSetValueTreePath = 0x8255E4D0u;
constexpr uint32_t kDestroyValue = 0x82CC6A30u;

// CFameManager lookup and award path (verified from TU4 sub_826C4FA8).
constexpr uint32_t kGetPlayerSlot = 0x824AF1E8u;
constexpr uint32_t kGetPlayerFameManager = 0x824B7608u;
constexpr uint32_t kConstructReasonString = 0x82480600u;
constexpr uint32_t kFameReasonLiteral = 0x8203D878u;
constexpr uint32_t kFameAddVtableOffset = 32u;
constexpr uint32_t kReleaseResourcePtr = 0x824CEAB0u;

// CRaceFeatComponent (verified in site/findings/ui.toml).
constexpr uint32_t kRaceFeatComponentIndex = 0x833EDA4Cu;
constexpr uint32_t kFeatPendingBegin = 0x30u;
constexpr uint32_t kFeatPendingEnd = 0x34u;
constexpr uint32_t kFeatPendingStride = 16u;
constexpr uint32_t kFeatPendingTimerOffset = 8u;
constexpr uint32_t kFeatChainPointsOffset = 0x554u;
constexpr uint32_t kFeatChainMultOffset = 0x558u;

// World cars vector and vehicle physics/presentation offsets (verified in
// forzatech_bridge.cpp, car_physics.cpp, and TU4 sub_82E9C5D0/sub_82EA98C8/sub_82E98520).
constexpr uint32_t kWorldSessionOffset = 124u;
constexpr uint32_t kSessionGameModeOffset = 56u;
constexpr uint32_t kWorldCarsBegin = 128u;
constexpr uint32_t kWorldCarsEnd = 132u;
constexpr uint32_t kCarPresentationInterfaceOffset = 11668u;
constexpr uint32_t kCarPresentationWrapperVtable = 0x8225461Cu;
constexpr uint32_t kCarPresentationBaseVtable = 0x82255BFCu;
constexpr uint32_t kCarPresentationSubVtable = 0x82003A6Cu;
constexpr uint32_t kCarDriverTypeOffset = 11728u;
constexpr uint32_t kCarIdOffset = 11856u;
constexpr uint32_t kCarDynamicsOffset = 0x2D90u;
constexpr uint32_t kCarDirtOffset = 15272u;
constexpr uint32_t kDynamicsToBodyDelta = 0xAD0u;
constexpr uint32_t kBodyBasisRxOffset = 0x70u;
constexpr uint32_t kBodyBasisRyOffset = 0x80u;
constexpr uint32_t kBodyBasisRzOffset = 0x90u;
constexpr uint32_t kBodyLinearVelOffset = 0xC0u;
constexpr uint32_t kBodyCgPosOffset = 0x4EE0u;
constexpr uint32_t kBodyCheckSize = 0x4EF0u;

constexpr uint32_t kPresVoxelGridOffset = 5228u;
constexpr uint32_t kPresVoxelGridBytes = 32000u;
constexpr uint32_t kPresCarModelOffset = 5676u;
constexpr uint32_t kCarModelDirtOffset = 988u;
constexpr uint32_t kCarModelHasDamageOffset = 992u;
constexpr uint32_t kCarModelAabbMinOffset = 32672u;
constexpr uint32_t kCarModelAabbMaxOffset = 32688u;
constexpr uint32_t kCarModelPartsBeginOffset = 32844u;
constexpr uint32_t kCarModelPartsEndOffset = 32848u;
constexpr uint32_t kCarModelCarIdOffset = 32884u;
constexpr uint32_t kCarPartGlassBrokenOffset = 30u;
constexpr uint32_t kCarPartRawDamageOffset = 256u;
constexpr uint32_t kXboxPhysicalGpuBase = 0xA0000000u;

std::atomic<bool> g_task_queued{false};
uint32_t g_fame_retry_frames = 0;
uint32_t g_wristband_retry_frames = 0;

// Freeze-player-car anchor (guest thread only).
uint32_t g_frozen_car = 0;
std::array<float, 3> g_frozen_pos{};
bool g_frozen_active = false;

bool Readable(uint32_t address, uint32_t size) {
  if (address == 0 || size == 0 || address + size - 1u < address) return false;
  auto* ks = rex::system::kernel_state();
  auto* memory = ks ? ks->memory() : nullptr;
  if (!memory) return false;
  const uint32_t end = address + size - 1u;
  auto* heap = memory->LookupHeap(address);
  if (!heap || heap->QueryRangeAccess(address, end) == rex::memory::PageAccess::kNoAccess) {
    return false;
  }
  const size_t page_size = rex::memory::page_size();
  uint64_t cursor = address;
  while (cursor <= end) {
    auto* host = memory->TranslateVirtual(static_cast<uint32_t>(cursor));
    if (!rex::memory::IsHostReadable(host)) {
      return false;
    }
    const size_t page_left = page_size - (reinterpret_cast<uintptr_t>(host) % page_size);
    cursor += std::min<uint64_t>(uint64_t(end) - cursor + 1u, page_left);
  }
  return true;
}

uint32_t Load32(uint32_t address) {
  auto* base = rex::system::kernel_state()->memory()->virtual_membase();
  return static_cast<uint32_t>(*rex::memory::GuestPtr<rex::be_u32*>(base, address));
}

int32_t LoadS32(uint32_t address) { return static_cast<int32_t>(Load32(address)); }

float LoadF32(uint32_t address) { return std::bit_cast<float>(Load32(address)); }

void Store32(uint32_t address, uint32_t value) {
  auto* base = rex::system::kernel_state()->memory()->virtual_membase();
  *rex::memory::GuestPtr<rex::be_u32*>(base, address) = value;
}

void Store8(uint32_t address, uint8_t value) {
  auto* base = rex::system::kernel_state()->memory()->virtual_membase();
  *rex::memory::GuestPtr<uint8_t*>(base, address) = value;
}

void StoreF32(uint32_t address, float value) { Store32(address, std::bit_cast<uint32_t>(value)); }

uint32_t LoadPointer(uint32_t address, uint32_t size) {
  if (!Readable(address, 4)) return 0;
  const uint32_t value = Load32(address);
  return Readable(value, size) ? value : 0;
}

void ApplyPendingFame() {
  if (g_fame_retry_frames > 0) {
    --g_fame_retry_frames;
    return;
  }
  const uint32_t amount = TakePendingFame();
  if (amount == 0) return;

  if (!pinyon_shift::dlc::GameModeReady() || !Readable(kGameHolder, 4)) {
    ReturnPendingFame(amount);
    g_fame_retry_frames = 30;
    return;
  }
  const uint32_t player_mgr = Load32(kGameHolder);
  if (player_mgr == 0) {
    ReturnPendingFame(amount);
    g_fame_retry_frames = 30;
    return;
  }
  const uint32_t slot = mod::CallGuest(kGetPlayerSlot, {player_mgr, 0u});
  if (!Readable(slot, 4)) {
    ReturnPendingFame(amount);
    g_fame_retry_frames = 30;
    return;
  }
  const uint32_t player = Load32(slot);
  if (player == 0) {
    ReturnPendingFame(amount);
    g_fame_retry_frames = 30;
    return;
  }
  const uint32_t fame_mgr = mod::CallGuest(kGetPlayerFameManager, {player, 0u});
  if (!Readable(fame_mgr, 4)) {
    ReturnPendingFame(amount);
    g_fame_retry_frames = 30;
    return;
  }
  const uint32_t vtable = Load32(fame_mgr);
  if (!Readable(vtable + kFameAddVtableOffset, 4)) {
    ReturnPendingFame(amount);
    g_fame_retry_frames = 30;
    return;
  }
  const uint32_t add_fn = Load32(vtable + kFameAddVtableOffset);
  auto* memory = rex::system::kernel_state()->memory();
  const uint32_t scratch = memory->SystemHeapAlloc(128u, 16u);
  if (scratch == 0) {
    ReturnPendingFame(amount);
    g_fame_retry_frames = 30;
    return;
  }
  std::memset(memory->TranslateVirtual(scratch), 0, 128u);
  const uint32_t ret_buf = scratch;
  const uint32_t str_buf = scratch + 16u;
  const uint32_t str_ptr =
      mod::CallGuest(kConstructReasonString, {str_buf, kFameReasonLiteral});
  mod::CallGuest(add_fn, {ret_buf, fame_mgr, str_ptr, amount});
  mod::CallGuest(kReleaseResourcePtr, {ret_buf});
  memory->SystemHeapFree(scratch);
  diagnostics::RecordEvent("cheat.applied",
                           {{"name", "cheat_add_fame"},
                            {"value", fmt::format("{}", amount)},
                            {"when", "live"}});
}

void ApplyPendingWristband() {
  if (g_wristband_retry_frames > 0) {
    --g_wristband_retry_frames;
    return;
  }
  const auto level = TakePendingWristbandLevel();
  if (!level) return;

  if (!pinyon_shift::dlc::GameModeReady() || !Readable(kProfileHolder, 4)) {
    ReturnPendingWristbandLevel(*level);
    g_wristband_retry_frames = 30;
    return;
  }
  const uint32_t holder = Load32(kProfileHolder);
  if (holder == 0) {
    ReturnPendingWristbandLevel(*level);
    g_wristband_retry_frames = 30;
    return;
  }
  const uint32_t profile = mod::CallGuest(kGetProfile, {holder});
  if (!Readable(profile, 4)) {
    ReturnPendingWristbandLevel(*level);
    g_wristband_retry_frames = 30;
    return;
  }
  const uint32_t vtable = Load32(profile);
  if (!Readable(vtable + kProfileTreeVtableOffset, 4)) {
    ReturnPendingWristbandLevel(*level);
    g_wristband_retry_frames = 30;
    return;
  }
  const uint32_t tree = mod::CallGuest(Load32(vtable + kProfileTreeVtableOffset), {profile});
  if (tree == 0) {
    ReturnPendingWristbandLevel(*level);
    g_wristband_retry_frames = 30;
    return;
  }
  auto* memory = rex::system::kernel_state()->memory();
  const uint32_t scratch = memory->SystemHeapAlloc(128u, 16u);
  if (scratch == 0) {
    ReturnPendingWristbandLevel(*level);
    g_wristband_retry_frames = 30;
    return;
  }
  std::memset(memory->TranslateVirtual(scratch), 0, 128u);
  const uint32_t val_buf = scratch;
  const uint32_t path_buf = scratch + 64u;
  static constexpr char kPath[] = "Main/WristbandLevel";
  std::memcpy(memory->TranslateVirtual(path_buf), kPath, sizeof(kPath));

  mod::CallGuest(kMakeUInt32Value, {val_buf, *level});
  mod::CallGuest(kSetValueTreePath, {tree, path_buf, val_buf});
  mod::CallGuest(kDestroyValue, {val_buf});
  memory->SystemHeapFree(scratch);
  diagnostics::RecordEvent("cheat.applied",
                           {{"name", "cheat_set_wristband"},
                            {"value", fmt::format("{}", *level)},
                            {"when", "live"}});
}

uint32_t ResolveRaceFeatComponent() {
  const uint32_t holder = LoadPointer(kGameHolder, 8u);
  const uint32_t handle = holder ? LoadPointer(holder + 4u, 80u) : 0u;
  const uint32_t components = handle ? LoadPointer(handle + 76u, 4u) : 0u;
  const uint32_t array = components ? LoadPointer(components, 4u) : 0u;
  if (array == 0 || !Readable(kRaceFeatComponentIndex, 4u)) return 0u;
  const uint32_t index = Load32(kRaceFeatComponentIndex);
  if (index > 4096u) return 0u;
  return LoadPointer(array + 4u * index, kFeatChainMultOffset + 4u);
}

void ApplySkillChainCheats(bool endless) {
  const auto boost = TakePendingSkillChainBoost();
  if (!boost && !endless) return;
  if (!pinyon_shift::dlc::GameModeReady()) return;

  const uint32_t feat = ResolveRaceFeatComponent();
  if (feat == 0) return;

  if (boost) {
    const int32_t cur_pts = LoadS32(feat + kFeatChainPointsOffset);
    const float cur_mult = LoadF32(feat + kFeatChainMultOffset);
    const int32_t next_pts =
        std::clamp<int32_t>(std::max<int32_t>(cur_pts, 0) + boost->add_points, 0, 9'999'999);
    const float next_mult = std::max(std::isfinite(cur_mult) ? cur_mult : 1.0f, boost->min_multiplier);
    Store32(feat + kFeatChainPointsOffset, static_cast<uint32_t>(next_pts));
    StoreF32(feat + kFeatChainMultOffset, next_mult);
    diagnostics::RecordEvent("cheat.applied",
                             {{"name", "cheat_skill_chain_boost"},
                              {"points", fmt::format("{}", next_pts)},
                              {"mult", fmt::format("{:.1f}", next_mult)}});
  }

  if (endless) {
    const int32_t cur_pts = LoadS32(feat + kFeatChainPointsOffset);
    if (cur_pts > 0) {
      const uint32_t begin = Load32(feat + kFeatPendingBegin);
      const uint32_t end = Load32(feat + kFeatPendingEnd);
      if (end > begin && (end - begin) % kFeatPendingStride == 0 &&
          (end - begin) <= 64u * kFeatPendingStride && Readable(begin, end - begin)) {
        for (uint32_t p = begin; p < end; p += kFeatPendingStride) {
          const float remaining = LoadF32(p + kFeatPendingTimerOffset);
          if (std::isfinite(remaining) && remaining > 0.0f && remaining < 4.0f) {
            StoreF32(p + kFeatPendingTimerOffset, 4.0f);
          }
        }
      }
    }
  }
}

bool IsVerifiedCarPresentationVtable(uint32_t vtbl) {
  return vtbl == kCarPresentationBaseVtable || vtbl == kCarPresentationSubVtable;
}

uint32_t ResolveCarPresentation(uint32_t car) {
  if (!Readable(car + kCarPresentationInterfaceOffset, 4u)) return 0u;
  uint32_t iface = Load32(car + kCarPresentationInterfaceOffset);
  if (!Readable(iface, 8u)) return 0u;
  uint32_t vtbl = Load32(iface);
  if (vtbl == kCarPresentationWrapperVtable) {
    iface = Load32(iface + 4u);
    if (!Readable(iface, 8u)) return 0u;
    vtbl = Load32(iface);
  }
  if (!IsVerifiedCarPresentationVtable(vtbl)) return 0u;
  return Readable(iface, kPresCarModelOffset + 4u) ? iface : 0u;
}

uint32_t ResolveVerifiedCarModel(uint32_t car, uint32_t pres) {
  if (pres == 0 || !Readable(pres + kPresCarModelOffset, 4u) ||
      !Readable(car + kCarIdOffset, 4u)) {
    return 0u;
  }
  const uint32_t car_model = Load32(pres + kPresCarModelOffset);
  if (car_model == 0 || !Readable(car_model, 33000u)) return 0u;
  const uint32_t car_id = Load32(car + kCarIdOffset);
  if (Load32(car_model + kCarModelCarIdOffset) != car_id) return 0u;
  return car_model;
}

void WashCar(uint32_t car, uint32_t car_model) {
  if (car_model == 0) return;
  if (Readable(car + kCarDirtOffset, 4u)) {
    StoreF32(car + kCarDirtOffset, 0.0f);
  }
  if (Readable(car_model + kCarModelDirtOffset, 4u)) {
    StoreF32(car_model + kCarModelDirtOffset, 0.0f);
  }
}

void RepairCar(uint32_t pres, uint32_t car_model) {
  if (pres == 0 || car_model == 0) return;
  // Matches retail TU4 CCarModel::ResetDamage (sub_82E59620): clear glass_broken
  // (+30), raw part damage (+256), and car_model+992 flag. Never clobber +28
  // (detached physics state).
  if (Readable(car_model + kCarModelPartsBeginOffset, 8u)) {
    const uint32_t begin = Load32(car_model + kCarModelPartsBeginOffset);
    const uint32_t end = Load32(car_model + kCarModelPartsEndOffset);
    if (end > begin && (end - begin) % 8u == 0u && (end - begin) <= 256u * 8u &&
        Readable(begin, end - begin)) {
      for (uint32_t slot = begin; slot < end; slot += 8u) {
        const uint32_t part = Load32(slot);
        if (part == 0 || !Readable(part, kCarPartRawDamageOffset + 4u)) continue;
        Store8(part + kCarPartGlassBrokenOffset, 0u);
        StoreF32(part + kCarPartRawDamageOffset, 0.0f);
      }
    }
  }
  Store8(car_model + kCarModelHasDamageOffset, 0u);

  // Retail TU4 10x10x10 visual deformation voxel buffer ([pres + 5228], 32,000 B,
  // allocated via sub_82CEBA50 -> D3DVertexBuffer::Lock in Xbox 360 physical GPU
  // memory >= 0xA0000000). Verify car-space AABB and physical GPU address range
  // before zeroing any non-zero floats so heap objects can never be touched.
  const float bmin[3] = {LoadF32(car_model + kCarModelAabbMinOffset),
                         LoadF32(car_model + kCarModelAabbMinOffset + 4u),
                         LoadF32(car_model + kCarModelAabbMinOffset + 8u)};
  const float bmax[3] = {LoadF32(car_model + kCarModelAabbMaxOffset),
                         LoadF32(car_model + kCarModelAabbMaxOffset + 4u),
                         LoadF32(car_model + kCarModelAabbMaxOffset + 8u)};
  const bool valid_aabb = std::isfinite(bmin[0]) && std::isfinite(bmax[0]) &&
                          (bmax[0] - bmin[0]) > 0.2f && (bmax[0] - bmin[0]) < 12.0f &&
                          (bmax[1] - bmin[1]) > 0.2f && (bmax[1] - bmin[1]) < 12.0f &&
                          (bmax[2] - bmin[2]) > 0.2f && (bmax[2] - bmin[2]) < 16.0f;
  if (valid_aabb && Readable(pres + kPresVoxelGridOffset, 4u)) {
    const uint32_t vox = Load32(pres + kPresVoxelGridOffset);
    if (vox >= kXboxPhysicalGpuBase && Readable(vox, kPresVoxelGridBytes)) {
      auto* words = reinterpret_cast<uint32_t*>(
          rex::system::kernel_state()->memory()->TranslateVirtual(vox));
      bool any_nonzero = false;
      for (size_t i = 0; i < kPresVoxelGridBytes / sizeof(uint32_t); ++i) {
        if ((words[i] & 0xFFFF7FFFu) != 0u) {
          any_nonzero = true;
          break;
        }
      }
      if (any_nonzero) {
        std::memset(words, 0, kPresVoxelGridBytes);
      }
    }
  }
}

void ApplyVehicleCheats(const std::optional<VehicleActionRequest>& action, bool no_damage,
                        bool always_clean, bool freeze_ai, bool freeze_player) {
  if (!freeze_player) {
    g_frozen_active = false;
    g_frozen_car = 0;
  }
  if (!action && !no_damage && !always_clean && !freeze_ai && !freeze_player) {
    return;
  }
  const uint32_t holder = LoadPointer(kGameHolder, 8u);
  const uint32_t handle = holder ? LoadPointer(holder + 4u, 8u) : 0u;
  const uint32_t world = handle ? LoadPointer(handle + 4u, kWorldCarsEnd + 4u) : 0u;
  if (world == 0) return;

  const uint32_t session = LoadPointer(world + kWorldSessionOffset, kSessionGameModeOffset + 4u);
  if (session == 0) return;
  const uint32_t game_mode = Load32(session + kSessionGameModeOffset);
  if (game_mode != 3u && game_mode != 17u && game_mode != 18u && game_mode != 20u) {
    return;
  }

  const uint32_t begin = Load32(world + kWorldCarsBegin);
  const uint32_t end = Load32(world + kWorldCarsEnd);
  if (end <= begin || (end - begin) % 4u != 0u || (end - begin) > 64u * 4u ||
      !Readable(begin, end - begin)) {
    return;
  }

  for (uint32_t slot = begin; slot < end; slot += 4u) {
    const uint32_t car = Load32(slot);
    if (car == 0 || !Readable(car, 12568u)) continue;
    const uint32_t dyn = LoadPointer(car + kCarDynamicsOffset, 4096u);
    if (dyn <= kDynamicsToBodyDelta) continue;
    const uint32_t body = dyn - kDynamicsToBodyDelta;
    if (!Readable(body, kBodyCheckSize)) continue;

    const uint32_t driver_type = Load32(car + kCarDriverTypeOffset);
    const bool is_player = (driver_type == 0u);

    if (is_player) {
      const bool do_repair = no_damage ||
                             (action && action->action == VehicleAction::kRepairAndWash);
      const bool do_wash = always_clean ||
                           (action && action->action == VehicleAction::kRepairAndWash);
      if (do_repair || do_wash) {
        const uint32_t pres = ResolveCarPresentation(car);
        const uint32_t car_model = ResolveVerifiedCarModel(car, pres);
        if (car_model != 0) {
          if (do_wash) WashCar(car, car_model);
          if (do_repair) RepairCar(pres, car_model);
          if (action && action->action == VehicleAction::kRepairAndWash) {
            diagnostics::RecordEvent("cheat.applied", {{"name", "cheat_repair_and_wash"}});
          }
        }
      }

      if (action && action->action == VehicleAction::kSpeedBoost) {
        float fx = LoadF32(body + kBodyBasisRzOffset);
        float fy = LoadF32(body + kBodyBasisRzOffset + 4u);
        float fz = LoadF32(body + kBodyBasisRzOffset + 8u);
        const float flen = std::sqrt(fx * fx + fy * fy + fz * fz);
        if (std::isfinite(flen) && flen > 0.01f) {
          fx /= flen;
          fy /= flen;
          fz /= flen;
          float vx = LoadF32(body + kBodyLinearVelOffset) + fx * action->param;
          float vy = LoadF32(body + kBodyLinearVelOffset + 4u) + fy * action->param;
          float vz = LoadF32(body + kBodyLinearVelOffset + 8u) + fz * action->param;
          const float speed = std::sqrt(vx * vx + vy * vy + vz * vz);
          constexpr float kMaxSpeedMps = 135.0f;
          if (std::isfinite(speed) && speed > kMaxSpeedMps) {
            const float scale = kMaxSpeedMps / speed;
            vx *= scale;
            vy *= scale;
            vz *= scale;
          }
          StoreF32(body + kBodyLinearVelOffset, vx);
          StoreF32(body + kBodyLinearVelOffset + 4u, vy);
          StoreF32(body + kBodyLinearVelOffset + 8u, vz);
          diagnostics::RecordEvent("cheat.applied",
                                   {{"name", "cheat_speed_boost"},
                                    {"delta_mps", fmt::format("{:.1f}", action->param)}});
        }
      } else if (action && action->action == VehicleAction::kInstantStop) {
        StoreF32(body + kBodyLinearVelOffset, 0.0f);
        StoreF32(body + kBodyLinearVelOffset + 4u, 0.0f);
        StoreF32(body + kBodyLinearVelOffset + 8u, 0.0f);
        diagnostics::RecordEvent("cheat.applied", {{"name", "cheat_instant_stop"}});
      } else if (action && action->action == VehicleAction::kFlipUnstick) {
        const float py = LoadF32(body + kBodyCgPosOffset + 4u);
        if (std::isfinite(py)) {
          StoreF32(body + kBodyCgPosOffset + 4u, py + 1.8f);
        }
        StoreF32(body + kBodyLinearVelOffset, 0.0f);
        StoreF32(body + kBodyLinearVelOffset + 4u, 0.0f);
        StoreF32(body + kBodyLinearVelOffset + 8u, 0.0f);
        float fx = LoadF32(body + kBodyBasisRzOffset);
        float fz = LoadF32(body + kBodyBasisRzOffset + 8u);
        const float hlen = std::sqrt(fx * fx + fz * fz);
        if (std::isfinite(hlen) && hlen > 0.01f) {
          fx /= hlen;
          fz /= hlen;
        } else {
          fx = 0.0f;
          fz = 1.0f;
        }
        // Upright orthonormal basis: ry = (0, 1, 0), rz = (fx, 0, fz), rx = ry x rz = (fz, 0, -fx).
        StoreF32(body + kBodyBasisRxOffset, fz);
        StoreF32(body + kBodyBasisRxOffset + 4u, 0.0f);
        StoreF32(body + kBodyBasisRxOffset + 8u, -fx);
        StoreF32(body + kBodyBasisRyOffset, 0.0f);
        StoreF32(body + kBodyBasisRyOffset + 4u, 1.0f);
        StoreF32(body + kBodyBasisRyOffset + 8u, 0.0f);
        StoreF32(body + kBodyBasisRzOffset, fx);
        StoreF32(body + kBodyBasisRzOffset + 4u, 0.0f);
        StoreF32(body + kBodyBasisRzOffset + 8u, fz);
        diagnostics::RecordEvent("cheat.applied", {{"name", "cheat_flip_unstick"}});
      }

      if (freeze_player) {
        if (!g_frozen_active || g_frozen_car != car) {
          g_frozen_pos = {LoadF32(body + kBodyCgPosOffset),
                          LoadF32(body + kBodyCgPosOffset + 4u),
                          LoadF32(body + kBodyCgPosOffset + 8u)};
          g_frozen_car = car;
          g_frozen_active = true;
        }
        StoreF32(body + kBodyCgPosOffset, g_frozen_pos[0]);
        StoreF32(body + kBodyCgPosOffset + 4u, g_frozen_pos[1]);
        StoreF32(body + kBodyCgPosOffset + 8u, g_frozen_pos[2]);
        StoreF32(body + kBodyLinearVelOffset, 0.0f);
        StoreF32(body + kBodyLinearVelOffset + 4u, 0.0f);
        StoreF32(body + kBodyLinearVelOffset + 8u, 0.0f);
      }
    } else if (freeze_ai) {
      StoreF32(body + kBodyLinearVelOffset, 0.0f);
      StoreF32(body + kBodyLinearVelOffset + 4u, 0.0f);
      StoreF32(body + kBodyLinearVelOffset + 8u, 0.0f);
    }
  }
}

}  // namespace

void UpdateLiveActions() {
  if (!Enabled()) {
    g_frozen_active = false;
    g_frozen_car = 0;
    return;
  }
  const bool need_fame = FamePending();
  const bool need_wristband = WristbandPending();
  const bool need_skill = SkillChainBoostPending() || EndlessSkillChain();
  const bool need_vehicle = VehicleActionPending() || NoDamage() || AlwaysClean() ||
                            FreezeAiCars() || FreezePlayerCar();
  if (!need_fame && !need_wristband && !need_skill && !need_vehicle) {
    return;
  }
  if (g_task_queued.exchange(true, std::memory_order_acq_rel)) {
    return;
  }
  mod::EnqueueHostGuestTask([] {
    const pinyon_shift::dlc::ScopedReadablePageCache page_cache;
    if (Enabled()) {
      ApplyPendingFame();
      ApplyPendingWristband();
      ApplySkillChainCheats(EndlessSkillChain());
      const auto action = TakePendingVehicleAction();
      ApplyVehicleCheats(action, NoDamage(), AlwaysClean(), FreezeAiCars(), FreezePlayerCar());
    } else {
      g_frozen_active = false;
      g_frozen_car = 0;
    }
    g_task_queued.store(false, std::memory_order_release);
  });
}

}  // namespace pinyon_shift::cheats
