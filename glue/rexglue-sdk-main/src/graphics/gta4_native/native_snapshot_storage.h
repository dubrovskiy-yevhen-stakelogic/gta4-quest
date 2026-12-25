#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

namespace rex::graphics::gta4_native {

// CPU storage only. Return memory when the last reader of the immutable
// snapshot drops it, including any block worker that locked a weak hint.
// Never share bytes or wait on the other thread. An empty vector with
// the exact capacity follows the same Append, padding and hash path.
class SnapshotStorage {
  using Bytes = std::vector<uint8_t>;
  struct Bin {
    size_t count = 0, shortage = 0;
    std::array<Bytes, 128> stack;
  };
  static constexpr size_t kUnit = 4096;
  using Bins = std::array<Bin, 16>;
  Bins bins_{};
  size_t held_ = 0;
  std::mutex mutex_;
  bool disabled_ = false;

 public:
  static constexpr size_t kLimit = 6u << 20;
  static bool Eligible(size_t cap) {
    return cap && cap <= 16*kUnit && !(cap%kUnit);
  }
  std::atomic<uint32_t> taken{0}, returned{0}, kib{0}, warmed{0}, requested{0};
  // The block worker has just seen a real capture of this size.
  // Keep a small supply even while old resources are still referenced.
  // Allocate and touch outside the mutex. Return rechecks after a drain.
  bool Warm(size_t cap) {
    if (!Eligible(cap)) return false;
    {
      std::unique_lock lock(mutex_, std::try_to_lock);
      if (!lock || disabled_ || held_ + cap > kLimit ||
          bins_[cap/kUnit-1].count >= 16) return false;
    }
    Bytes tmp(cap, 0);
    if (!Return(tmp)) return false;
    warmed.fetch_add(1, std::memory_order_relaxed);
    return true;
  }
  // A block job for one size can run after another bin has been
  // exhausted. Prepare at most one extra small buffer per successful
  // job, only for a bin which actually missed. No in-use storage or
  // Vulkan state crosses this path. Return rechecks the shared caps.
  std::atomic<uint32_t> refilled{0};
  bool Refill() {
    size_t cap = 0, high = 0;
    {
      std::unique_lock lock(mutex_, std::try_to_lock);
      if (!lock || disabled_) return false;
      for (size_t i=0; i<8; ++i) {
        auto& b=bins_[i];
        if (b.count >= 64) { b.shortage=0; continue; }
        if (b.shortage>high && held_+(i+1)*kUnit<=kLimit) {
          high=b.shortage;
          cap=(i+1)*kUnit;
        }
      }
      if (!cap) return false;
      --bins_[cap/kUnit-1].shortage;
    }
    Bytes tmp(cap,0);
    if (!Return(tmp)) return false;
    refilled.fetch_add(1,std::memory_order_relaxed);
    return true;
  }
  bool Take(size_t cap, Bytes& dst, bool scene=false) {
    if (!Eligible(cap) || dst.capacity()) return false;
    requested.fetch_add(1, std::memory_order_relaxed);
    std::unique_lock lock(mutex_, std::try_to_lock);
    if (!lock || disabled_) return false;
    auto& bin = bins_[cap/kUnit-1];
    if (!bin.count) {
      if (scene && cap<=8*kUnit && bin.shortage<64) ++bin.shortage;
      return false;
    }
    dst.swap(bin.stack[--bin.count]);
    held_ -= cap;
    taken.fetch_add(1, std::memory_order_relaxed);
    kib.fetch_add(uint32_t(cap/1024), std::memory_order_relaxed);
    return true;
  }
  bool Return(Bytes& src) {
    const size_t cap = src.capacity();
    if (!Eligible(cap)) return false;
    std::unique_lock lock(mutex_, std::try_to_lock);
    if (!lock || disabled_ || held_ + cap > kLimit) return false;
    auto& bin = bins_[cap/kUnit-1];
    // Bound each size separately so a loading screen cannot monopolise it.
    if (bin.count == bin.stack.size() || (bin.count + 1)*cap > (2u<<20)) return false;
    src.clear();
    src.swap(bin.stack[bin.count++]);
    held_ += cap;
    returned.fetch_add(1, std::memory_order_relaxed);
    return true;
  }
  // Exceptional allocation recovery only. Release outside the lock and
  // prevent late readers from repopulating the cache during the drain.
  void Disable() {
    std::unique_lock lock(mutex_);
    if (disabled_) return;
    disabled_ = true;
    lock.unlock();
    for (auto& bin : bins_) {
      while (bin.count) Bytes{}.swap(bin.stack[--bin.count]);
    }
  }
};
}  // namespace rex::graphics::gta4_native
