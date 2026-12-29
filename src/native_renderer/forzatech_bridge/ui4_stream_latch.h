#pragma once

#include <array>
#include <cstdint>
#include <mutex>
#include <vector>

namespace pinyon_shift::native_renderer::forzatech_bridge {

struct Ui4LatchStats {
  uint64_t published = 0u;
  uint64_t exact_hits = 0u;
  uint64_t older_fallbacks = 0u;
  uint64_t future_rejected = 0u;
  uint64_t misses = 0u;
  uint64_t latest_fallbacks = 0u;
};

// Frame-indexed ring buffer latching guest ShiftUi4FixedFuncCommandStream submissions
// by exact source-frame ordinal (stream.frame_index) so lockstep compare=4/5 and dual
// captures always bind the UI4 command stream matching Xenos LEFT (dt == 0) instead of
// whatever newer frame (N+1) the guest thread has already finished producing.
template <typename StreamHeaderT>
class Ui4StreamLatchRing {
 public:
  static constexpr uint32_t kSlotCount = 32u;
  static constexpr uint32_t kSlotMask = kSlotCount - 1u;

  struct LatchedStream {
    bool valid = false;
    uint64_t frame_index = 0u;
    StreamHeaderT header{};
    std::vector<uint8_t> bytes;
  };

  void Reset() {
    std::lock_guard<std::mutex> lk(mutex_);
    for (auto& slot : slots_) {
      slot.valid = false;
      slot.frame_index = 0u;
      slot.header = {};
      slot.bytes.clear();
    }
    stats_ = {};
  }

  // Stores a deep copy of stream keyed by stream.frame_index.
  // Explicitly records empty streams (command_count == 0) so an empty frame at N
  // cannot resurrect N-1 or leak N+1 into N.
  void Publish(const StreamHeaderT& stream) {
    std::lock_guard<std::mutex> lk(mutex_);
    const uint64_t idx = stream.frame_index;
    LatchedStream& slot = slots_[idx & kSlotMask];
    slot.valid = true;
    slot.frame_index = idx;
    slot.header = stream;
    if (stream.command_count > 0u && stream.command_bytes != nullptr &&
        stream.command_bytes_size > 0u) {
      slot.bytes.assign(stream.command_bytes, stream.command_bytes + stream.command_bytes_size);
      slot.header.command_bytes = nullptr;
      slot.header.command_bytes_size = static_cast<uint32_t>(slot.bytes.size());
    } else {
      slot.header.command_count = 0u;
      slot.header.command_bytes = nullptr;
      slot.header.command_bytes_size = 0u;
      slot.bytes.clear();
    }
    ++stats_.published;
  }

  // Selects the latched stream for target_frame_seq:
  // 1. Exact frame_index == target_frame_seq (dt == 0).
  //    In free-running mode (lockstep_exact == false), if the exact slot is empty
  //    (command_count == 0) between 60 Hz UI4 ticks, retain the newest non-empty
  //    slot within kMaxFreeRunEmptyCarryFrames so the per-car UI4 HUD never blinks
  //    out or falls back to a generic dial.
  // 2. Otherwise newest slot with frame_index <= target_frame_seq (never future!).
  // 3. If lockstep_exact == true and only future frames exist (frame_index > target_frame_seq),
  //    rejects them and returns false (zero future-frame leak).
  // 4. If lockstep_exact == false (free-running compare=0), falls back to the newest valid slot
  //    to survive frame-counter wraps or long stalls.
  static constexpr uint64_t kMaxFreeRunEmptyCarryFrames = 8u;
  static constexpr uint64_t kMaxLoadingEmptyCarryFrames = 300u;

  bool SelectForFrame(uint64_t target_frame_seq, bool lockstep_exact,
                      StreamHeaderT& out_header, std::vector<uint8_t>& out_bytes,
                      uint64_t max_empty_carry_frames = kMaxFreeRunEmptyCarryFrames) {
    std::lock_guard<std::mutex> lk(mutex_);
    const LatchedStream* exact = nullptr;
    const LatchedStream* best_le = nullptr;
    const LatchedStream* best_le_nonempty = nullptr;
    const LatchedStream* best_any = nullptr;
    const LatchedStream* best_any_nonempty = nullptr;
    bool saw_future = false;

    for (const auto& slot : slots_) {
      if (!slot.valid) continue;
      const bool nonempty = (slot.header.command_count > 0u && !slot.bytes.empty());
      if (!best_any || slot.frame_index > best_any->frame_index) {
        best_any = &slot;
      }
      if (nonempty && (!best_any_nonempty || slot.frame_index > best_any_nonempty->frame_index)) {
        best_any_nonempty = &slot;
      }
      if (slot.frame_index == target_frame_seq) {
        exact = &slot;
      } else if (slot.frame_index < target_frame_seq) {
        if (!best_le || slot.frame_index > best_le->frame_index) {
          best_le = &slot;
        }
        if (nonempty && (!best_le_nonempty || slot.frame_index > best_le_nonempty->frame_index)) {
          best_le_nonempty = &slot;
        }
      } else {
        saw_future = true;
      }
    }

    const LatchedStream* chosen = nullptr;
    if (exact) {
      if (!lockstep_exact && (exact->header.command_count == 0u || exact->bytes.empty()) &&
          best_le_nonempty &&
          (exact->frame_index - best_le_nonempty->frame_index) <= max_empty_carry_frames) {
        chosen = best_le_nonempty;
        ++stats_.older_fallbacks;
      } else {
        chosen = exact;
        ++stats_.exact_hits;
      }
    } else if (best_le) {
      if (!lockstep_exact && (best_le->header.command_count == 0u || best_le->bytes.empty()) &&
          best_le_nonempty &&
          (target_frame_seq - best_le_nonempty->frame_index) <= max_empty_carry_frames) {
        chosen = best_le_nonempty;
      } else {
        chosen = best_le;
      }
      ++stats_.older_fallbacks;
    } else if (!lockstep_exact && best_any) {
      chosen = best_any_nonempty ? best_any_nonempty : best_any;
      ++stats_.latest_fallbacks;
    } else {
      if (saw_future) ++stats_.future_rejected;
      ++stats_.misses;
      return false;
    }

    out_header = chosen->header;
    out_bytes = chosen->bytes;
    if (!out_bytes.empty() && out_header.command_count > 0u) {
      out_header.command_bytes = out_bytes.data();
      out_header.command_bytes_size = static_cast<uint32_t>(out_bytes.size());
    } else {
      out_header.command_count = 0u;
      out_header.command_bytes = nullptr;
      out_header.command_bytes_size = 0u;
    }
    return true;
  }

  bool HasFrame(uint64_t target_frame_seq, bool lockstep_exact) const {
    std::lock_guard<std::mutex> lk(mutex_);
    for (const auto& slot : slots_) {
      if (!slot.valid) continue;
      if (slot.frame_index == target_frame_seq) return true;
      if (!lockstep_exact && slot.frame_index <= target_frame_seq) return true;
    }
    return false;
  }

  Ui4LatchStats Stats() const {
    std::lock_guard<std::mutex> lk(mutex_);
    return stats_;
  }

 private:
  mutable std::mutex mutex_;
  std::array<LatchedStream, kSlotCount> slots_{};
  Ui4LatchStats stats_{};
};

}  // namespace pinyon_shift::native_renderer::forzatech_bridge
