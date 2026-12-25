#pragma once
#include <algorithm>
#include <atomic>
#include <cassert>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <iterator>
#include <memory>
#include <memory_resource>
#include <mutex>
#include <new>
#include <thread>
#if defined(__ANDROID__)
#include <pthread.h>
#endif
#include <type_traits>
#include <utility>
#include <vector>

#include "cpu/ret_cuts.h"  // Retirer cuts (gta4_quest_ret, std-only; quest/ is on the include path)

namespace quest_xr { void ThreadRole(const char* role); }  // quest/xr/quest_xr.h

namespace rex::graphics::gta4_native {
// Commands keep stable addresses, with only owning handles crossing queues.
// A fixed-size slab free list avoids libc++'s ad-hoc allocation list: small
// largest_required_pool_block settings on affected runtimes route command-sized
// allocations through that list, making FIFO retirement quadratic.
// The resource must outlive every Owner. Constructors and destructors execute
// outside its mutex; only free-list operations and occasional slab growth lock.
template <typename T>
class NativeCommandPool {
 public:
  static constexpr size_t kSlotsPerSlab = 64;
  struct Statistics {
    size_t slabs = 0;
    size_t live = 0;
    size_t free = 0;
    size_t reserved_bytes = 0;
  };
  struct Deleter {
    std::pmr::memory_resource* resource = nullptr;
    void operator()(T* value) const noexcept {
      if (!value) return;
      std::destroy_at(value);
      resource->deallocate(value, sizeof(T), alignof(T));
    }
  };
  using Owner = std::unique_ptr<T, Deleter>;

  // Recycling: retirement re-initializes a command in place (T::RecycleInPlace)
  // instead of destroying it, and Make() hands that object out as is. The
  // producer then neither constructs ~3 KB per command nor allocates buffers
  // the previous occupant already had.
  static constexpr bool kRecyclable = requires(T& value) { value.RecycleInPlace(); };
  void SetRecycling(bool enabled) { recycling_.store(enabled, std::memory_order_relaxed); }
  // gta4_quest_r113 bit 1: the allocator's prefetch of the next free slot. 0: every line from the
  // slot's start (the header line with `constructed` last); 1: the header line first, then every line;
  // 2: the header line first, then only the lines of [0, T::kQuestPoolHotBytes) (a pool whose producer
  // writes no cold field). Prefetch only (PRFM never faults, no state changes); any thread may set it
  // (relaxed).
  void SetQuestPrefetch(uint8_t mode) { resource_.SetQuestPrefetch(mode); }

  template <typename... Args>
  Owner Make(Args&&... args) {
    void* storage = resource_.allocate(sizeof(T), alignof(T));
    auto* slot = static_cast<Slot*>(storage);
    if (slot->constructed) {
      // Ordered after the retiring thread's writes by the free-list mutex.
      slot->constructed = false;
      T* recycled = std::launder(reinterpret_cast<T*>(slot->storage));
      if constexpr (sizeof...(Args) == 0) return Owner(recycled, Deleter{&resource_});
      std::destroy_at(recycled);
    }
    try {
      T* value = std::construct_at(static_cast<T*>(storage), std::forward<Args>(args)...);
      return Owner(value, Deleter{&resource_});
    } catch (...) {
      resource_.deallocate(storage, sizeof(T), alignof(T));
      throw;
    }
  }
  Statistics GetStatistics() const { return resource_.GetStatistics(); }

  // Retire one completed batch without taking the shared free-list mutex for
  // each command. Destructors keep their original order and run outside the
  // pool mutex; GPU ownership/retirement remains with the caller.
  template <typename Owners>
  void RetireBatch(Owners& owners) noexcept {
    Slot* first = nullptr;
    Slot* last = nullptr;
    size_t count = 0;
    // Commands of another pool of the same type (the render worker's lean
    // expansions) are recycled into their own pool, one list per run of that
    // pool (a mixed batch never holds a foreign type).
    FixedResource* foreign = nullptr;
    Slot* foreign_first = nullptr;
    Slot* foreign_last = nullptr;
    size_t foreign_count = 0;
    const auto flush_foreign = [&]() {
      if (foreign_first) foreign->ReturnList(foreign_first, foreign_last, foreign_count);
      foreign_first = foreign_last = nullptr;
      foreign_count = 0;
    };
    for (auto& owner : owners) {
      if (!owner) continue;
      if (owner.get_deleter().resource != &resource_) {
        if constexpr (kRecyclable) {
          if (recycling_.load(std::memory_order_relaxed) && owner.get_deleter().resource) {
            auto* resource = static_cast<FixedResource*>(owner.get_deleter().resource);
            if (resource != foreign) {
              flush_foreign();
              foreign = resource;
            }
            T* object = owner.release();
            object->RecycleInPlace();
            auto* slot = reinterpret_cast<Slot*>(object);
            slot->constructed = true;
            slot->next = foreign_first;
            foreign_first = slot;
            if (!foreign_last) foreign_last = slot;
            ++foreign_count;
            continue;
          }
        }
        owner.reset();  // Preserve ownership even in a mixed-pool batch.
        continue;
      }
      T* object = owner.release();
      auto* slot = reinterpret_cast<Slot*>(object);
      if constexpr (kRecyclable) {
        if (recycling_.load(std::memory_order_relaxed)) {
          object->RecycleInPlace();
          slot->constructed = true;
        } else {
          std::destroy_at(object);
        }
      } else {
        std::destroy_at(object);
      }
      slot->next = first;
      first = slot;
      if (!last) last = slot;
      ++count;
    }
    if (first) resource_.ReturnList(first, last, count);
    flush_foreign();
    owners.clear();
  }

  // gta4_quest_ret, quest/cpu/ret_cuts.h; the retirer thread only, RunQuest: RetireBatch with P1 (kPrefetch): every
  //   line of the slot `latch.distance` commands ahead is prefetched for write before the
  //      current command is recycled (its destructor's reads and construct_at's stores were serial cold misses on
  //      the little cores). Prefetch only.
  //   P3 (kFreeArray): the slots go into arrays instead of the intrusive slot->next lists, one array per pool; each
  //      run is reversed exactly as the list built it, so every pool's free_ receives the same slots in the same
  //      order, with one ReturnArray (one lock, a dense array) per pool per batch instead of ReturnList's chase
  //      through N cold slot headers (and one call per lean run). Check (every N-th batch, and the negative
  //      control): today's lists are built as well and walked; each pool's sequence must equal its array.
  // The recycle / destroy / reset of every owner is today's, in today's order.
  template <typename Owners>
  void RetireBatchQuest(Owners& owners, quest_ret::State& state, const quest_ret::Latch& latch) noexcept {
    const bool prefetch = (latch.bits & quest_ret::kPrefetch) != 0;
    const bool array = (latch.bits & quest_ret::kFreeArray) != 0;
    const size_t n = owners.size();
    const size_t distance = latch.distance ? latch.distance : quest_ret::kDefaultDistance;
    bool check = false, inject = false;
    if (array) {
      check = state.BatchCheckDue();
      if (state.nc_free_left) inject = check = true;  // consumed below only if the batch has >= 2 own slots
    }
    QuestRetScratch& s = quest_ret_scratch_;
    const bool lists = !array || check;  // today's lists: the path itself without P3, the reference with it
    Slot* first = nullptr;
    Slot* last = nullptr;
    size_t count = 0;
    FixedResource* foreign = nullptr;
    Slot* foreign_first = nullptr;
    Slot* foreign_last = nullptr;
    size_t foreign_count = 0;
    QuestRetBin* bin = nullptr;
    size_t run_start = 0;
    if (array) {
      s.own.clear();
      for (QuestRetBin& b : s.bins) b.slots.clear();
      s.runs.clear();
    }
    const auto close_run = [&]() {
      if (!foreign || !foreign_count) return;
      ++state.local[quest_ret::kRuns];
      if (array) {
        std::reverse(bin->slots.begin() + std::ptrdiff_t(run_start), bin->slots.end());
        if (check) s.runs.push_back({foreign, foreign_first});
      } else {
        foreign->ReturnList(foreign_first, foreign_last, foreign_count);
        ++state.local[quest_ret::kRlCalls];
        state.local[quest_ret::kRlSlots] += foreign_count;
      }
      foreign_first = foreign_last = nullptr;
      foreign_count = 0;
    };
    const auto prefetch_owner = [&](size_t j) {
      if (j >= n) return;
      if (T* object = owners[j].get()) {
        ++state.local[quest_ret::kPfCmds];
        state.local[quest_ret::kPfLines] += quest_ret::PrefetchLinesW(object, sizeof(Slot));
      }
    };
    if (prefetch)
      for (size_t j = 0; j < distance; ++j) prefetch_owner(j);
    for (size_t i = 0; i < n; ++i) {
      if (prefetch) prefetch_owner(i + distance);
      auto& owner = owners[i];
      if (!owner) continue;
      if (owner.get_deleter().resource != &resource_) {
        if constexpr (kRecyclable) {
          if (recycling_.load(std::memory_order_relaxed) && owner.get_deleter().resource) {
            auto* resource = static_cast<FixedResource*>(owner.get_deleter().resource);
            if (resource != foreign) {
              close_run();
              foreign = resource;
              if (array) {
                bin = nullptr;
                for (QuestRetBin& b : s.bins)
                  if (b.resource == resource) bin = &b;
                if (!bin) bin = &s.bins.emplace_back(QuestRetBin{resource, {}});
                run_start = bin->slots.size();
              }
            }
            T* object = owner.release();
            object->RecycleInPlace();
            auto* slot = reinterpret_cast<Slot*>(object);
            slot->constructed = true;
            if (array) bin->slots.push_back(slot);
            if (lists) {
              slot->next = foreign_first;
              foreign_first = slot;
              if (!foreign_last) foreign_last = slot;
            }
            ++foreign_count;
            ++state.local[quest_ret::kForeign];
            continue;
          }
        }
        owner.reset();  // Preserve ownership even in a mixed-pool batch.
        continue;
      }
      T* object = owner.release();
      auto* slot = reinterpret_cast<Slot*>(object);
      if constexpr (kRecyclable) {
        if (recycling_.load(std::memory_order_relaxed)) {
          object->RecycleInPlace();
          slot->constructed = true;
        } else {
          std::destroy_at(object);
        }
      } else {
        std::destroy_at(object);
      }
      if (array) s.own.push_back(slot);
      if (lists) {
        slot->next = first;
        first = slot;
        if (!last) last = slot;
      }
      ++count;
    }
    if (count) ++state.local[quest_ret::kRuns];
    if (!array) {
      // Today's order: the own list first, then the last foreign run.
      if (first) {
        resource_.ReturnList(first, last, count);
        ++state.local[quest_ret::kRlCalls];
        state.local[quest_ret::kRlSlots] += count;
      }
      close_run();
      owners.clear();
      return;
    }
    close_run();
    // P3: the own batch is one run (today's list holds the whole batch, newest first).
    const bool injected = inject && s.own.size() >= 2;
    if (!injected) std::reverse(s.own.begin(), s.own.end());
    if (injected) {
      state.nc_free_left = false;
      ++state.local[quest_ret::kNcR3Inj];
    }
    if (check && (!inject || injected)) [[unlikely]] {
      ++state.local[quest_ret::kR3Checks];
      s.walk.clear();
      for (Slot* slot = first; slot; slot = slot->next) s.walk.push_back(slot);
      const bool own_ok = s.walk == s.own;
      bool bins_ok = true;
      for (const QuestRetBin& b : s.bins) {
        s.walk.clear();
        for (const auto& [resource, head] : s.runs)
          if (resource == b.resource)
            for (Slot* slot = head; slot; slot = slot->next) s.walk.push_back(slot);
        bins_ok &= s.walk == b.slots;
      }
      // The negative control breaks only the own array: a foreign-bin mismatch is a real defect even in that batch.
      if (!own_ok) ++state.local[injected ? quest_ret::kNcR3Caught : quest_ret::kR3Bad];
      if (!bins_ok) ++state.local[quest_ret::kR3Bad];
    }
    if (!s.own.empty()) {
      resource_.ReturnArray(s.own.data(), s.own.size());
      ++state.local[quest_ret::kRlCalls];
      state.local[quest_ret::kRlSlots] += s.own.size();
    }
    for (const QuestRetBin& b : s.bins) {
      if (b.slots.empty()) continue;
      b.resource->ReturnArray(b.slots.data(), b.slots.size());
      ++state.local[quest_ret::kRlCalls];
      state.local[quest_ret::kRlSlots] += b.slots.size();
    }
    owners.clear();
  }

 private:
  struct Slot {
    alignas(T) std::byte storage[sizeof(T)];
    Slot* next = nullptr;
    bool constructed = false;  // storage holds a recycled, default-state T.
  };
  static_assert(std::is_standard_layout_v<Slot> && offsetof(Slot, storage) == 0);
  struct Slab {
    Slab* next = nullptr;
    Slot slots[kSlotsPerSlab];
  };
  class FixedResource final : public std::pmr::memory_resource {
   public:
    ~FixedResource() override {
      // Recycled objects still own (empty but allocated) buffers.
      for (Slot* slot : local_)
        if (slot->constructed) std::destroy_at(std::launder(reinterpret_cast<T*>(slot->storage)));
      for (Slot* slot : free_)
        if (slot->constructed) std::destroy_at(std::launder(reinterpret_cast<T*>(slot->storage)));
      live_ -= local_.size();  // Taken by the allocator cache, never handed out.
      // Destruction occurs after the render worker has joined and owners drain.
      assert(live_ == 0);
      for (Slab* slab = slabs_; slab;) {
        Slab* next = slab->next;
        delete slab;
        slab = next;
      }
    }
    // The retiring thread just wrote these links, so walking them here is
    // cache-hot; the allocator then never reads cold slot memory.
    void ReturnList(Slot* first, Slot* last, size_t count) {
      (void)last;
      std::lock_guard lock(mutex_);
      assert(count <= live_);
      for (Slot* slot = first; slot; slot = slot->next) free_.push_back(slot);
      live_ -= count;
    }
    // The same hand-back from an array already in ReturnList's order.
    void ReturnArray(Slot* const* slots, size_t count) {
      std::lock_guard lock(mutex_);
      assert(count <= live_);
      free_.insert(free_.end(), slots, slots + count);
      live_ -= count;
    }
    Statistics GetStatistics() const {
      std::lock_guard lock(mutex_);
      return {slab_count_, live_, slab_count_ * kSlotsPerSlab - live_,
              slab_count_ * sizeof(Slab)};
    }
   private:
    void* do_allocate(size_t bytes, size_t alignment) override {
      if (bytes != sizeof(T) || alignment != alignof(T)) throw std::bad_alloc();
      // Allocation is single-threaded (the producer holds its capture mutex),
      // while slots return from the retirement thread. The allocator swaps out
      // the whole shared free array under one lock and pops from a private
      // one. Free slots are tracked as a pointer array, not an intrusive list:
      // reading a link from a command freed on another core was a cache miss
      // on every allocation.
      if (local_.empty()) {
        std::lock_guard lock(mutex_);
        if (free_.empty()) {
          // Nothing changes until allocation succeeds. Empty storage is not a T.
          Slab* slab = new Slab;
          slab->next = slabs_;
          slabs_ = slab;
          ++slab_count_;
          free_.reserve(free_.size() + kSlotsPerSlab);
          for (Slot& slot : slab->slots) free_.push_back(&slot);
        }
        local_.swap(free_);
        live_ += local_.size();  // Counted as live while cached; never returned uncached.
      }
      Slot* slot = local_.back();
      local_.pop_back();
      // Construction zero-fills the whole command, so start owning the next
      // free slot's lines now; the following allocation is microseconds away.
      // (Zeroing the slot here instead measured worse: the cost is the line
      // ownership transfer from the recorder's core, not the stale data.)
      if (!local_.empty()) {
        const auto* next = reinterpret_cast<const char*>(local_.back());
        const uint8_t mode = quest_prefetch_.load(std::memory_order_relaxed);
        if (!mode) [[likely]] {
          for (size_t offset = 0; offset < sizeof(Slot); offset += 64)
            __builtin_prefetch(next + offset, 1);
        } else {
          // Make() reads `constructed` first.
          __builtin_prefetch(next + offsetof(Slot, constructed), 1);
          size_t end = sizeof(Slot);
          if constexpr (requires { T::kQuestPoolHotBytes; }) {
            if (mode == 2) end = T::kQuestPoolHotBytes < sizeof(T) ? T::kQuestPoolHotBytes : sizeof(T);
          }
          for (size_t offset = 0; offset < end; offset += 64) __builtin_prefetch(next + offset, 1);
        }
      }
      return static_cast<void*>(slot->storage);
    }
   public:
    void SetQuestPrefetch(uint8_t mode) { quest_prefetch_.store(mode, std::memory_order_relaxed); }
   private:
    void do_deallocate(void* value, size_t bytes, size_t alignment) override {
      assert(bytes == sizeof(T) && alignment == alignof(T));
      (void)bytes;
      (void)alignment;
      // storage is the first member; retiring a slot requires no owner search.
      auto* slot = reinterpret_cast<Slot*>(value);
      std::lock_guard lock(mutex_);
      assert(live_ != 0);
      free_.push_back(slot);
      --live_;
    }
    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override {
      return this == &other;
    }
    mutable std::mutex mutex_;
    std::atomic<uint8_t> quest_prefetch_{0};
    std::vector<Slot*> local_;  // Allocator-private free slots.
    std::vector<Slot*> free_;   // Shared, under mutex_.
    Slab* slabs_ = nullptr;
    size_t slab_count_ = 0;
    size_t live_ = 0;
  };
  FixedResource resource_;
  std::atomic<bool> recycling_{true};
  // RetireBatchQuest's arrays (the retiring thread only; capacities kept across batches).
  struct QuestRetBin {
    FixedResource* resource = nullptr;
    std::vector<Slot*> slots;
  };
  struct QuestRetScratch {
    std::vector<Slot*> own;
    std::vector<QuestRetBin> bins;  // one per foreign pool seen (the render worker's expansion pool)
    std::vector<std::pair<FixedResource*, Slot*>> runs;  // check: today's per-run list heads, in run order
    std::vector<Slot*> walk;                             // check: a walked list
  };
  QuestRetScratch quest_ret_scratch_;
};

// Forward iteration yields commands, never handles. Element addresses stay
// stable as the handle vector grows. Take is used only for queue/batch handoff;
// moved-from batch positions must not be visited again.
template <typename T, bool Queue = false>
class NativeOwnedCommands {
 public:
  using Owner = typename NativeCommandPool<T>::Owner;
 private:
  using Container = std::conditional_t<Queue, std::deque<Owner>, std::vector<Owner>>;
  Container values_;
  template <typename It, typename Value>
  class Iterator {
   public:
    using iterator_category = std::forward_iterator_tag;
    using value_type = T;
    using difference_type = std::ptrdiff_t;
    using reference = Value&;
    using pointer = Value*;
    Iterator() = default;
    explicit Iterator(It it) : it_(it) {}
    reference operator*() const { assert(*it_); return **it_; }
    pointer operator->() const { return &**this; }
    Iterator& operator++() { ++it_; return *this; }
    Iterator operator++(int) { auto old = *this; ++*this; return old; }
    bool operator==(const Iterator&) const = default;
   private:
    It it_{};
  };
 public:
  size_t size() const { return values_.size(); }
  bool empty() const { return values_.empty(); }
  size_t capacity() const requires (!Queue) { return values_.capacity(); }
  size_t handle_bytes() const {
    if constexpr (Queue) return values_.size() * sizeof(Owner);
    else return values_.capacity() * sizeof(Owner);
  }
  void reserve(size_t n) requires (!Queue) { values_.reserve(n); }
  void clear() { values_.clear(); }
  void clear(NativeCommandPool<T>& pool) { pool.RetireBatch(values_); }
  // Hands every owner to the caller, keeping this container's capacity.
  Container TakeAll() requires (!Queue) {
    Container taken;
    taken.swap(values_);
    values_.reserve(taken.size());
    return taken;
  }
  void swap(NativeOwnedCommands& other) noexcept { values_.swap(other.values_); }
  void push_back(Owner value) { assert(value); values_.push_back(std::move(value)); }
  Owner Take(size_t i) { assert(values_[i]); return std::move(values_[i]); }
  Owner TakeFront() requires Queue {
    auto value = Take(0); values_.pop_front(); return value;
  }
  T& operator[](size_t i) { assert(values_[i]); return *values_[i]; }
  const T& operator[](size_t i) const { assert(values_[i]); return *values_[i]; }
  T& front() { return (*this)[0]; }
  const T& front() const { return (*this)[0]; }
  T& back() { return (*this)[size() - 1]; }
  const T& back() const { return (*this)[size() - 1]; }
  auto begin() { return Iterator<typename Container::iterator,T>(values_.begin()); }
  auto end() { return Iterator<typename Container::iterator,T>(values_.end()); }
  auto begin() const { return Iterator<typename Container::const_iterator,const T>(values_.begin()); }
  auto end() const { return Iterator<typename Container::const_iterator,const T>(values_.end()); }
};
// Destroys retired command batches on a background thread. Command teardown
// (dozens of shared_ptr releases and vector frees per draw) was a measurable
// slice of the single render worker on phone CPUs. Commands own no GPU
// objects, and the pool's free list is mutex-protected, so only the timing of
// the release moves; reclamation that needs use_count() == 1 simply waits a
// little longer. Declare after the pool: it drains before the pool dies.
template <typename T>
class NativeCommandRetirer {
 public:
  using Batch = std::vector<typename NativeCommandPool<T>::Owner>;
  explicit NativeCommandRetirer(NativeCommandPool<T>& pool) : pool_(pool) {
    thread_ = std::thread([this] { Run(); });
  }
  ~NativeCommandRetirer() {
    {
      std::lock_guard lock(mutex_);
      stopping_ = true;
    }
    condition_.notify_one();
    thread_.join();
  }
  NativeCommandRetirer(const NativeCommandRetirer&) = delete;
  NativeCommandRetirer& operator=(const NativeCommandRetirer&) = delete;
  // The thread's handle for its CPU clock (gta4_quest_cpu_buckets ret_cpu_ms); valid while this object
  // lives (the thread is joined in the destructor).
  std::thread::native_handle_type NativeHandle() { return thread_.native_handle(); }
  void Retire(Batch&& batch) { Retire(std::move(batch), nullptr); }
  // `keepalive` (e.g. the frame's resource pins) is released on this thread after the batch, so its teardown stays
  // off the recorder.
  // `quest` is this entry's gta4_quest_ret latch (quest/cpu/ret_cuts.inc); bits 0 = today's path.
  void Retire(Batch&& batch, std::shared_ptr<void> keepalive, const quest_ret::Latch& quest = {}) {
    if (batch.empty() && !keepalive) return;
    {
      std::lock_guard lock(mutex_);
      pending_.push_back(Entry{std::move(batch), std::move(keepalive), quest});
    }
    condition_.notify_one();
  }
  // The gta4_quest_ret counters (published by this thread after every entry with bits).
  const quest_ret::Shared& QuestRetShared() const { return quest_ret_shared_; }

 private:
  void Run() {
#if defined(__ANDROID__)
    // A name for the per-thread CPU ledger (quest/tools/m47/thread_ledger.py "retirer"; it showed up as an anonymous
    // "SDLThread" and the five-thread sums left it out).
    pthread_setname_np(pthread_self(), "GtaRetirer");
#endif
    std::unique_lock lock(mutex_);
    for (;;) {
      condition_.wait(lock, [this] { return stopping_ || !pending_.empty(); });
      if (pending_.empty()) return;  // stopping and drained
      Entry entry = std::move(pending_.front());
      pending_.pop_front();
      lock.unlock();
      // outside mutex_ (a debug.gta4.spin_retirer_us spin must not block Push).
      quest_xr::ThreadRole("retirer");
      if (entry.quest.bits) [[unlikely]] {
        RunQuest(entry);
      } else {
        if (!entry.batch.empty()) pool_.RetireBatch(entry.batch);
        entry.keepalive.reset();
      }
      lock.lock();
    }
  }
  struct Entry {
    Batch batch;
    std::shared_ptr<void> keepalive;
    quest_ret::Latch quest;
  };
  // gta4_quest_ret: the same two steps with the entry's latched cuts. P4 (kPinRelease) acts through quest_ret::t_pins
  // on exactly this entry's releases on this thread (the batch's and the keepalive's).
  void RunQuest(Entry& entry) {
    quest_ret_state_.BeginEntry(entry.quest);
    quest_ret_state_.local[quest_ret::kCmds] += entry.batch.size();
    if (entry.quest.bits & quest_ret::kPinRelease) quest_ret::t_pins = &quest_ret_state_;
    if (!entry.batch.empty()) {
      if (entry.quest.bits & (quest_ret::kPrefetch | quest_ret::kFreeArray))
        pool_.RetireBatchQuest(entry.batch, quest_ret_state_, entry.quest);
      else
        pool_.RetireBatch(entry.batch);
    }
    entry.keepalive.reset();
    quest_ret::t_pins = nullptr;
    quest_ret_state_.EndEntry(quest_ret_shared_);
  }
  NativeCommandPool<T>& pool_;
  std::mutex mutex_;
  std::condition_variable condition_;
  quest_ret::State quest_ret_state_;    // The retirer thread only
  quest_ret::Shared quest_ret_shared_;  // Read by the recorder's GTA4CPU ret line
  std::deque<Entry> pending_;
  bool stopping_ = false;
  std::thread thread_;
};

}  // namespace rex::graphics::gta4_native
