#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>

namespace pinyon_shift::native_renderer::forzatech_bridge {

// Wait-free snapshot of TU4 main/sim-thread camera + vehicle poses captured
// at loop boundary (loc_8241DAD0 via PinyonShiftTraceFrameTelemetry) so
// CaptureGuestScene reads a single coherent simulation step instead of tearing
// across concurrent sim writes.
struct CoherentWheelPose {
  float omega_rad_s = 0.0f;
  float spin_rad = 0.0f;
  float steer_rad = 0.0f;
  float radius = 0.33f;
  float local_centre[3]{};
  float contact_pos[3]{};
  uint8_t contact = 0u;
  uint8_t has_contact_pos = 0u;
  uint8_t valid_vis_hub = 0u;
  uint8_t pad = 0u;
};

struct CoherentCarPose {
  uint32_t stable_id = 0u;
  uint8_t exact_chassis_transform = 0u;
  uint8_t valid_vis_hubs = 0u;
  uint8_t has_front_steer = 0u;
  uint8_t pad = 0u;
  double position[3]{};
  float rx[3]{1.0f, 0.0f, 0.0f};
  float ry[3]{0.0f, 1.0f, 0.0f};
  float rz[3]{0.0f, 0.0f, 1.0f};
  float velocity[3]{};
  float front_steer_rad = 0.0f;
  CoherentWheelPose wheels[4]{};
};

struct CoherentSimPoseSnapshot {
  static constexpr uint32_t kMaxCars = 32u;
  uint64_t sim_step_seq = 0u;
  uint64_t steady_ns = 0u;
  uint32_t world_addr = 0u;
  uint32_t track_id = 0u;
  uint32_t game_mode = 0u;
  uint32_t camera_mode = 0u;
  uint32_t player_stable_id = 0u;
  uint32_t car_count = 0u;
  float fov_rad = 1.0472f;
  uint8_t camera_valid = 0u;
  uint8_t valid = 0u;
  uint8_t pad[2]{};
  float v_guest[16]{};
  CoherentCarPose cars[kMaxCars]{};
};

inline const CoherentCarPose* FindCoherentCarPose(const CoherentSimPoseSnapshot& snap,
                                                  uint32_t stable_id) {
  const uint32_t n =
      (snap.car_count <= CoherentSimPoseSnapshot::kMaxCars) ? snap.car_count : CoherentSimPoseSnapshot::kMaxCars;
  for (uint32_t i = 0u; i < n; ++i) {
    if (snap.cars[i].stable_id == stable_id) return &snap.cars[i];
  }
  return nullptr;
}

template <typename SnapshotT = CoherentSimPoseSnapshot>
class CoherentPoseRing {
 public:
  static constexpr uint32_t kSlotCount = 4u;
  static constexpr uint32_t kSlotMask = kSlotCount - 1u;

  void Reset() {
    publish_count_.store(0u, std::memory_order_release);
    published_index_.store(0u, std::memory_order_release);
    for (auto& slot : slots_) {
      slot.seq.store(0u, std::memory_order_release);
      slot.data = {};
    }
    writer_busy_.store(false, std::memory_order_release);
  }

  // Publishes a snapshot into the next ring slot without blocking readers.
  // Returns false if another writer is unexpectedly active concurrently.
  bool Publish(const SnapshotT& src) {
    if (writer_busy_.exchange(true, std::memory_order_acquire)) {
      return false;
    }
    const uint32_t next_idx = (published_index_.load(std::memory_order_relaxed) + 1u) & kSlotMask;
    Slot& slot = slots_[next_idx];
    const uint64_t seq = slot.seq.load(std::memory_order_relaxed);
    slot.seq.store(seq + 1u, std::memory_order_release);  // Odd: write in progress.
    std::atomic_thread_fence(std::memory_order_release);
    std::memcpy(&slot.data, &src, sizeof(SnapshotT));
    slot.seq.store(seq + 2u, std::memory_order_release);  // Even: write complete.
    published_index_.store(next_idx, std::memory_order_release);
    publish_count_.fetch_add(1u, std::memory_order_release);
    writer_busy_.store(false, std::memory_order_release);
    return true;
  }

  // Reads the newest coherent snapshot matching (expected_world, expected_track_id)
  // within max_age_ns. If the newest slot is currently mid-write (odd seq or torn
  // copy), falls back to the immediately preceding committed slot; if the latest
  // committed slot is valid but stale or for another world/track, returns false
  // immediately instead of resurrecting an older world's snapshot.
  bool ReadLatest(SnapshotT& out, uint32_t expected_world, uint32_t expected_track_id,
                  uint64_t now_ns, uint64_t max_age_ns) const {
    if (publish_count_.load(std::memory_order_acquire) == 0u) return false;
    const uint32_t head = published_index_.load(std::memory_order_acquire);
    for (uint32_t back = 0u; back < kSlotCount; ++back) {
      const Slot& slot = slots_[(head - back) & kSlotMask];
      const uint64_t seq1 = slot.seq.load(std::memory_order_acquire);
      if (seq1 == 0u || (seq1 & 1u) != 0u) continue;
      SnapshotT tmp{};
      std::memcpy(&tmp, &slot.data, sizeof(SnapshotT));
      std::atomic_thread_fence(std::memory_order_acquire);
      const uint64_t seq2 = slot.seq.load(std::memory_order_acquire);
      if (seq1 != seq2) continue;
      if (tmp.valid == 0u) return false;
      if (tmp.world_addr != expected_world || tmp.track_id != expected_track_id) return false;
      if (max_age_ns != 0u) {
        if (now_ns < tmp.steady_ns || (now_ns - tmp.steady_ns) > max_age_ns) return false;
      }
      std::memcpy(&out, &tmp, sizeof(SnapshotT));
      return true;
    }
    return false;
  }

  uint64_t PublishCount() const { return publish_count_.load(std::memory_order_acquire); }

  // Exposed for deterministic torn-read unit tests (negative control).
  void DebugSetSlotSeq(uint32_t idx, uint64_t seq) {
    slots_[idx & kSlotMask].seq.store(seq, std::memory_order_release);
  }
  void DebugSetPublishedIndex(uint32_t idx) {
    published_index_.store(idx & kSlotMask, std::memory_order_release);
  }

 private:
  struct Slot {
    std::atomic<uint64_t> seq{0u};
    SnapshotT data{};
  };

  std::array<Slot, kSlotCount> slots_{};
  std::atomic<uint32_t> published_index_{0u};
  std::atomic<uint64_t> publish_count_{0u};
  std::atomic<bool> writer_busy_{false};
};

}  // namespace pinyon_shift::native_renderer::forzatech_bridge
