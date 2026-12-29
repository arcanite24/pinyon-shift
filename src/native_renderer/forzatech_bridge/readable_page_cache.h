#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace pinyon_shift::native_renderer::forzatech_bridge {

// Per-frame linear-probe cache of verified-readable 4 KiB guest pages.
// Avoids repeated BaseHeap::QueryRangeAccess() heap_mutex_ locks on hot
// CaptureGuestScene() reads while still validating every accessed guest page
// at least once per frame (Reset() on each CaptureGuestScene() entry).
//
// Negative (unreadable) results are intentionally NOT cached so a concurrently
// committed page is never falsely rejected and invalid pointers always fail.
class ReadablePageCache {
 public:
  static constexpr uint32_t kPageShift = 12u;
  static constexpr uint32_t kPageSize = 1u << kPageShift;
  static constexpr uint32_t kPageMask = kPageSize - 1u;
  static constexpr uint32_t kMinGuestAddr = 0x10000u;
  static constexpr size_t kSlotCount = 32768u;
  static constexpr size_t kProbeLimit = 16u;
  static constexpr size_t kHeapBucketCount = 5u;

  static_assert((kSlotCount & (kSlotCount - 1u)) == 0u, "kSlotCount must be a power of two");

  // Matches Memory::access_epochs() bucketing:
  //   0: v00000000, 1: v40000000, 2: v80000000, 3: v90000000, 4: physical (vA/vC/vE).
  static constexpr size_t BucketOfPage(uint32_t page) noexcept {
    if (page < 0x40000u) return 0u;
    if (page < 0x7F000u) return 1u;
    if (page < 0x90000u) return 2u;
    if (page < 0xA0000u) return 3u;
    return 4u;
  }

  void Reset() {
    ++gen_;
    if (gen_ == 0u) {
      slots_.fill(Slot{});
      gen_ = 1u;
      heap_gen_.fill(1u);
    } else {
      for (size_t b = 0u; b < kHeapBucketCount; ++b) {
        BumpBucketGen(b);
      }
    }
    stats_ = {};
    has_epoch_ = false;
    has_heap_epochs_ = false;
  }

  // Retains cached pages across frames while (owner, epoch) matches; any change
  // invalidates the entire cache in O(1) via generation bump.
  void SyncEpoch(const void* owner, uint64_t epoch) {
    if (!has_epoch_ || has_heap_epochs_ || owner != last_owner_ || epoch != last_epoch_) {
      Reset();
      last_owner_ = owner;
      last_epoch_ = epoch;
      has_epoch_ = true;
    } else {
      stats_ = {};
    }
  }

  // Per-heap epoch sync: revoking/freeing a buffer in one heap (e.g. physical
  // GPU/XMA pages) invalidates only that heap bucket, keeping all other heaps hot.
  void SyncHeapEpochs(const void* owner, uint64_t global_epoch,
                      const std::array<uint64_t, kHeapBucketCount>& heap_epochs) {
    if (!has_heap_epochs_ || owner != last_owner_ || global_epoch != last_epoch_) {
      Reset();
      last_owner_ = owner;
      last_epoch_ = global_epoch;
      last_heap_epochs_ = heap_epochs;
      has_epoch_ = true;
      has_heap_epochs_ = true;
      return;
    }
    for (size_t b = 0u; b < kHeapBucketCount; ++b) {
      if (heap_epochs[b] != last_heap_epochs_[b]) {
        BumpBucketGen(b);
        last_heap_epochs_[b] = heap_epochs[b];
      }
    }
    stats_ = {};
  }

  uint32_t generation() const { return gen_; }

  void SetActive(bool active) { active_ = active; }
  bool IsActive() const { return active_; }

  struct Stats {
    uint64_t hits = 0u;
    uint64_t misses = 0u;
    uint64_t rejects = 0u;
    uint64_t evictions = 0u;
  };
  Stats GetStats() const { return stats_; }

  // Returns true iff [addr, addr + size - 1] is readable according to query_fn(low, high).
  // When active, every 4 KiB guest page confirmed readable is cached until Reset().
  template <typename QueryFn>
  bool CheckReadable(uint32_t addr, uint32_t size, QueryFn&& query_fn) {
    if (addr < kMinGuestAddr || size == 0u || (size - 1u) > (std::numeric_limits<uint32_t>::max() - addr)) {
      ++stats_.rejects;
      return false;
    }
    const uint32_t end = addr + (size - 1u);
    if (!active_) {
      ++stats_.misses;
      const bool ok = query_fn(addr, end);
      if (!ok) ++stats_.rejects;
      return ok;
    }

    const uint32_t low_page = addr >> kPageShift;
    const uint32_t high_page = end >> kPageShift;

    // Fast path: single-page query (covers >99% of scalar/struct reads).
    if (low_page == high_page) {
      if (Contains(low_page)) {
        ++stats_.hits;
        return true;
      }
      ++stats_.misses;
      if (!query_fn(addr, end)) {
        ++stats_.rejects;
        return false;
      }
      Insert(low_page);
      return true;
    }

    // Multi-page range: skip already-verified prefix/suffix pages and issue at
    // most one query_fn() call covering the remaining uncached span.
    uint32_t first_miss = low_page;
    while (first_miss <= high_page && Contains(first_miss)) {
      ++first_miss;
    }
    if (first_miss > high_page) {
      ++stats_.hits;
      return true;
    }
    uint32_t last_miss = high_page;
    while (last_miss > first_miss && Contains(last_miss)) {
      --last_miss;
    }
    const uint32_t q_low = std::max(addr, first_miss << kPageShift);
    const uint32_t q_high = std::min(end, (last_miss << kPageShift) | kPageMask);
    ++stats_.misses;
    if (!query_fn(q_low, q_high)) {
      ++stats_.rejects;
      return false;
    }
    for (uint32_t p = first_miss; ; ++p) {
      Insert(p);
      if (p == last_miss) break;
    }
    return true;
  }

 private:
  static size_t HashPage(uint32_t key) {
    // Multiplicative Fibonacci mix spreads contiguous page spans evenly across slots.
    return size_t((key * 2654435761u) >> 17u) & (kSlotCount - 1u);
  }

  struct Slot {
    uint32_t key = 0u;  // page + 1 (0 never matches any valid page).
    uint32_t gen = 0u;
  };

  void BumpBucketGen(size_t bucket) {
    uint32_t& bg = heap_gen_[bucket];
    ++bg;
    if (bg == 0u) {
      for (Slot& s : slots_) {
        if (s.key != 0u && BucketOfPage(s.key - 1u) == bucket) {
          s = Slot{};
        }
      }
      bg = 1u;
    }
  }

  bool Contains(uint32_t page) const {
    const uint32_t key = page + 1u;
    const uint32_t want_gen = heap_gen_[BucketOfPage(page)];
    const size_t start = HashPage(key);
    for (size_t probe = 0u; probe < kProbeLimit; ++probe) {
      const Slot& s = slots_[(start + probe) & (kSlotCount - 1u)];
      if (s.key == key && s.gen == want_gen) return true;
      if (s.gen == 0u) return false;
    }
    return false;
  }

  void Insert(uint32_t page) {
    const uint32_t key = page + 1u;
    const uint32_t want_gen = heap_gen_[BucketOfPage(page)];
    const size_t start = HashPage(key);
    for (size_t probe = 0u; probe < kProbeLimit; ++probe) {
      Slot& s = slots_[(start + probe) & (kSlotCount - 1u)];
      if (s.key == key || s.gen == 0u || s.gen != heap_gen_[BucketOfPage(s.key - 1u)]) {
        s.key = key;
        s.gen = want_gen;
        return;
      }
    }
    // Probe window saturated: replace start slot so newly hot pages remain cached.
    // Safety is preserved because eviction only forces a fresh query_fn() on next access.
    slots_[start] = Slot{key, want_gen};
    ++stats_.evictions;
  }

  std::array<Slot, kSlotCount> slots_{};
  std::array<uint32_t, kHeapBucketCount> heap_gen_{1u, 1u, 1u, 1u, 1u};
  std::array<uint64_t, kHeapBucketCount> last_heap_epochs_{};
  uint32_t gen_ = 1u;
  const void* last_owner_ = nullptr;
  uint64_t last_epoch_ = 0u;
  bool has_epoch_ = false;
  bool has_heap_epochs_ = false;
  Stats stats_{};
  bool active_ = false;
};

// RAII scope that validates/enables a ReadablePageCache on entry and disables
// it on exit. The 1-arg constructor always resets (per-frame mode); the 3-arg
// and 4-arg constructors keep cached entries hot while epochs are unchanged.
class ScopedReadablePageCache {
 public:
  explicit ScopedReadablePageCache(ReadablePageCache& cache) : cache_(cache), prev_active_(cache.IsActive()) {
    if (!prev_active_) {
      cache_.Reset();
      cache_.SetActive(true);
    }
  }
  ScopedReadablePageCache(ReadablePageCache& cache, const void* owner, uint64_t epoch)
      : cache_(cache), prev_active_(cache.IsActive()) {
    if (!prev_active_) {
      cache_.SyncEpoch(owner, epoch);
      cache_.SetActive(true);
    }
  }
  ScopedReadablePageCache(ReadablePageCache& cache, const void* owner, uint64_t global_epoch,
                          const std::array<uint64_t, ReadablePageCache::kHeapBucketCount>& heap_epochs)
      : cache_(cache), prev_active_(cache.IsActive()) {
    if (!prev_active_) {
      cache_.SyncHeapEpochs(owner, global_epoch, heap_epochs);
      cache_.SetActive(true);
    }
  }
  ~ScopedReadablePageCache() {
    if (!prev_active_) {
      cache_.SetActive(false);
    }
  }
  ScopedReadablePageCache(const ScopedReadablePageCache&) = delete;
  ScopedReadablePageCache& operator=(const ScopedReadablePageCache&) = delete;

 private:
  ReadablePageCache& cache_;
  bool prev_active_;
};

}  // namespace pinyon_shift::native_renderer::forzatech_bridge
