#pragma once
#include <algorithm>
#include <atomic>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <list>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace rex::graphics::gta4_native {
struct NativeImageAllocationKey {
  // flags, type, format, width/height/depth, mip levels, layers, samples,
  // tiling and usage. Only exclusive, unextended creation infos are pooled.
  std::array<uint32_t, 11> fields{};
  bool operator==(const NativeImageAllocationKey&) const = default;
};
struct NativeImageAllocationKeyHash {
  size_t operator()(const NativeImageAllocationKey& key) const {
    uint64_t h = 1469598103934665603ull;  // FNV-1a over the 11 fields
    for (uint32_t f : key.fields) {
      h ^= f;
      h *= 1099511628211ull;
    }
    return size_t(h ^ (h >> 32));
  }
};
// TEXB:
// - Take: keyed (a per-key FIFO index, gta4_quest_texb_pool_keyed) or the old linear search. Both return the same
//   entry - the oldest retained one with the key (insertion order is kept in one list; the index lists each key's
//   entries in that order).
// - TrimAged: an entry ages out only when it is `age` frames old AND (with min_age_us) min_age_us of wall time old,
//   so a loading screen that presents ~1000 times a second no longer drains the pool in half a second
//   (gta4_quest_texb_pool_age_ms). Trim(frame, age, ...) is the old frame-only rule.
// - SetLimits / TrimOver: runtime caps (gta4_quest_texb_pool_mb / _entries) and the release down to a smaller cap
//   (the old 32 MB / 64 under texture budget pressure).
template <typename Allocation>
class NativeImageReusePool {
 public:
  struct Entry {
    NativeImageAllocationKey key{};
    Allocation allocation{};
    uint64_t bytes = 0;
    uint32_t frame = 0;
    uint64_t time_us = 0;  // wall clock at Retain (0 = unknown: only the frame rule applies)
  };
  NativeImageReusePool(uint64_t bytes, size_t entries)
      : byte_limit_(bytes), entry_limit_(entries) {}
  void SetLimits(uint64_t bytes, size_t entries) {
    byte_limit_ = bytes;
    entry_limit_ = entries;
  }
  void SetKeyed(bool keyed) { keyed_ = keyed; }
  bool keyed() const { return keyed_; }
  uint64_t byte_limit() const { return byte_limit_; }
  size_t entry_limit() const { return entry_limit_; }
  // The recorder alone owns the pool. Publish only approximate quantities to
  // producers. A collision or a stale count can cost a missed hint, never an
  // incorrect image: only Take() can transfer an entry and it checks the full key.
  bool LikelyAvailable(uint32_t format, uint32_t width, uint32_t height, uint32_t levels,
                       uint32_t frame) const {
    const size_t i = Bucket(format, width, height, levels);
    struct Forecast { uint32_t frame, left; };
    static thread_local std::array<Forecast, 1024> forecast{};
    auto& f = forecast[i];
    if (f.frame != frame) f = {frame, stock_[i].load(std::memory_order_relaxed)};
    if (!f.left) return false;
    --f.left;
    return true;
  }
  bool CanRetain(uint64_t bytes, uint64_t last_submission, uint64_t completed_submission) const {
    return bytes && last_submission <= completed_submission && entries_.size() < entry_limit_ &&
           bytes <= byte_limit_ && bytes_ <= byte_limit_ - bytes;
  }
  bool Retain(const NativeImageAllocationKey& key, Allocation allocation, uint64_t bytes,
              uint64_t last_submission, uint64_t completed_submission, uint32_t frame,
              uint64_t time_us = 0) {
    if (!CanRetain(bytes, last_submission, completed_submission))
      return false;
    entries_.push_back({key, std::move(allocation), bytes, frame, time_us});
    index_[key].push_back(std::prev(entries_.end()));
    stock_[Bucket(key)].fetch_add(1, std::memory_order_relaxed);
    bytes_ += bytes;
    return true;
  }
  std::optional<Entry> Take(const NativeImageAllocationKey& key) {
    Iterator it = entries_.end();
    if (keyed_) {
      const auto slot = index_.find(key);
      if (slot == index_.end() || slot->second.empty())
        return std::nullopt;
      it = slot->second.front();
    } else {
      it = std::find_if(entries_.begin(), entries_.end(), [&](const auto& e) { return e.key == key; });
      if (it == entries_.end())
        return std::nullopt;
    }
    Entry entry = std::move(*it);
    Erase(it);
    return entry;
  }
  template <typename Release>
  void Trim(uint32_t frame, uint32_t age, size_t maximum, Release release) {
    TrimAged(frame, age, 0, 0, maximum, release);
  }
  template <typename Release>
  void TrimAged(uint32_t frame, uint32_t age, uint64_t now_us, uint64_t min_age_us, size_t maximum,
                Release release) {
    for (auto it = entries_.begin(); it != entries_.end() && maximum;) {
      if (age && (frame < it->frame || frame - it->frame < age)) {
        ++it;
        continue;
      }
      if (age && min_age_us && (now_us < it->time_us || now_us - it->time_us < min_age_us)) {
        ++it;
        continue;
      }
      release(it->allocation);
      it = Erase(it);
      --maximum;
    }
  }
  // Oldest first while over `bytes` / `entries` (at most `maximum` releases). Returns the releases.
  template <typename Release>
  size_t TrimOver(uint64_t bytes, size_t entries, size_t maximum, Release release) {
    size_t released = 0;
    for (auto it = entries_.begin();
         it != entries_.end() && released < maximum && (bytes_ > bytes || entries_.size() > entries);) {
      release(it->allocation);
      it = Erase(it);
      ++released;
    }
    return released;
  }
  uint64_t bytes() const { return bytes_; }
  size_t size() const { return entries_.size(); }
  const auto& entries() const { return entries_; }

 private:
  using List = std::list<Entry>;
  using Iterator = typename List::iterator;
  static size_t Bucket(uint32_t fmt, uint32_t w, uint32_t h, uint32_t levels) {
    return ((fmt * 0x9e3779b9u ^ w * 0x85ebca6bu ^ h * 0xc2b2ae35u ^ levels * 0x27d4eb2fu) >> 22);
  }
  static size_t Bucket(const NativeImageAllocationKey& k) {
    return Bucket(k.fields[2], k.fields[3], k.fields[4], k.fields[6]);
  }
  std::array<std::atomic<uint32_t>, 1024> stock_{};
  Iterator Erase(Iterator it) {
    stock_[Bucket(it->key)].fetch_sub(1, std::memory_order_relaxed);
    const auto slot = index_.find(it->key);
    if (slot != index_.end()) {
      auto& order = slot->second;
      const auto at = std::find(order.begin(), order.end(), it);
      if (at != order.end()) order.erase(at);
      if (order.empty()) index_.erase(slot);
    }
    bytes_ -= it->bytes;
    return entries_.erase(it);
  }
  uint64_t byte_limit_ = 0, bytes_ = 0;
  size_t entry_limit_ = 0;
  bool keyed_ = true;
  List entries_;
  std::unordered_map<NativeImageAllocationKey, std::vector<Iterator>, NativeImageAllocationKeyHash> index_;
};

// TEXB: vkGetPhysicalDeviceImageFormatProperties results per (physical device, format, type, tiling, usage, flags).
// The Vulkan spec makes them invariant for a physical device, so a cached VK_SUCCESS / VK_ERROR_FORMAT_NOT_SUPPORTED
// answer equals a new query; any other result (out of memory) is returned uncached.
enum class NativeFormatQueryResult : uint8_t { kSupported, kUnsupported, kTransientError };
template <typename Properties>
class NativeImageFormatQueryCache {
 public:
  struct Key {
    uint64_t device = 0;
    std::array<uint32_t, 5> fields{};  // format, type, tiling, usage, flags
    bool operator==(const Key&) const = default;
  };
  struct KeyHash {
    size_t operator()(const Key& key) const {
      uint64_t h = (1469598103934665603ull ^ key.device) * 1099511628211ull;
      for (uint32_t f : key.fields) {
        h ^= f;
        h *= 1099511628211ull;
      }
      return size_t(h ^ (h >> 32));
    }
  };
  // query(Properties&) -> NativeFormatQueryResult. Returns the result; fills `out` when supported.
  template <typename Query>
  NativeFormatQueryResult Lookup(const Key& key, Properties& out, Query query) {
    const auto it = cache_.find(key);
    if (it != cache_.end()) {
      ++hits_;
      if (it->second.supported) out = it->second.properties;
      return it->second.supported ? NativeFormatQueryResult::kSupported : NativeFormatQueryResult::kUnsupported;
    }
    ++queries_;
    Properties properties{};
    const NativeFormatQueryResult result = query(properties);
    if (result == NativeFormatQueryResult::kTransientError) return result;
    if (cache_.size() < kMaxEntries)
      cache_.emplace(key, Slot{result == NativeFormatQueryResult::kSupported, properties});
    if (result == NativeFormatQueryResult::kSupported) out = properties;
    return result;
  }
  void Clear() { cache_.clear(); }
  size_t size() const { return cache_.size(); }
  uint64_t hits() const { return hits_; }
  uint64_t queries() const { return queries_; }
  static constexpr size_t kMaxEntries = 4096;  // distinct tuples are a few dozen; a bound for a pathological title

 private:
  struct Slot {
    bool supported = false;
    Properties properties{};
  };
  std::unordered_map<Key, Slot, KeyHash> cache_;
  uint64_t hits_ = 0, queries_ = 0;
};
}  // namespace rex::graphics::gta4_native
