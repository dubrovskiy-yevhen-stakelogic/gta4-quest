// SDC (gta4_quest_sdc bit 8388608, quest_sdc_memo::kModeBfast): a direct-mapped side table over the geometry block
// map (NdAfBlockCache::blocks, a node hash map id -> block).
//
// WHY. The recorder asks the block map for the same few blocks again and again -- per run member (the previous
// member's block, the member's block, its allocation), per solo, per shadow member: each a node hash lookup, 2-3
// cache misses (4-5 % of the recorder thread). Block ids are sequential (NdAfBlockCache::next_id), so id & (kSlots
// - 1) spreads them evenly.
//
// EXACT. Find() returns blocks.find(id)'s element address or null, AllocOk() returns allocs.count(alloc) != 0:
//   * an element's address never changes while it is in the map (node container; a rehash moves no node);
//   * a block leaves the map only through NdAfRemoveBlock / NdAfRetireAll / NdAfCacheInit, and each of them moves
//     NdAfBlockCache::evict_epoch: a slot is trusted only under the epoch it was filled in (the table is cleared at
//     the first lookup of another epoch). A new block is simply not in the table until it is asked for;
//   * an allocation leaves the allocation map only where the caller moves `alloc_gen`; a remembered "present" holds
//     for the remembered allocation id under an equal alloc_gen (an absent one is never remembered);
//   * 1 hit in 64 runs the map lookup too: a disagreement is counted `bad` (a must-zero) and the map's answer used.
// std only (host test: quest/sdc/tests/sdc_bfast_tests.cpp).
#pragma once

#include <cstdint>
#include <memory>

namespace quest_sdc_bfast {

template <class Block>
struct Fast {
  static constexpr uint32_t kSlots = 2048;
  struct Slot {
    uint64_t id = 0;
    Block* block = nullptr;
    uint64_t alloc = 0;      // the allocation id remembered present
    uint64_t alloc_gen = 0;  // ... under this alloc_gen (0: none remembered)
  };
  bool on = false;
  uint64_t epoch = 0;      // the evict epoch the slots were filled under (0: none)
  uint64_t alloc_gen = 1;  // moved by the caller whenever an allocation leaves the allocation map
  std::unique_ptr<Slot[]> slots;
  uint32_t tick = 0;
  uint64_t hit = 0, miss = 0, clear = 0, alloc_hit = 0, alloc_miss = 0, chk = 0, bad = 0;

  void Set(bool v) {
    if (v == on) return;
    on = v;
    epoch = 0;  // (the next lookup clears)
  }
  void ResetCounts() { hit = miss = clear = alloc_hit = alloc_miss = chk = bad = 0; }
};

template <class Map, class Block>
inline Block* MapFind(Map& blocks, uint64_t id) {
  const auto it = blocks.find(id);
  return it == blocks.end() ? nullptr : &it->second;
}

// blocks.find(id): the element's address, or null.
template <class Map, class Block>
inline Block* Find(Fast<Block>& f, Map& blocks, uint64_t evict_epoch, uint64_t id) {
  if (!f.on) return MapFind<Map, Block>(blocks, id);
  using Slot = typename Fast<Block>::Slot;
  if (!f.slots) f.slots = std::make_unique<Slot[]>(Fast<Block>::kSlots);
  if (f.epoch != evict_epoch) {
    for (uint32_t i = 0; i < Fast<Block>::kSlots; ++i) f.slots[i] = Slot{};
    f.epoch = evict_epoch;
    ++f.clear;
  }
  Slot& s = f.slots[id & (Fast<Block>::kSlots - 1)];
  if (s.block && s.id == id) {
    ++f.hit;
    if ((++f.tick & 63u) == 0) [[unlikely]] {
      ++f.chk;
      Block* const r = MapFind<Map, Block>(blocks, id);
      if (r != s.block) {
        ++f.bad;
        s = Slot{};
        if (r) s.id = id, s.block = r;
        return r;
      }
    }
    return s.block;
  }
  ++f.miss;
  Block* const r = MapFind<Map, Block>(blocks, id);
  if (!r) return nullptr;
  s = Slot{};
  s.id = id;
  s.block = r;
  return r;
}

// allocs.count(alloc) != 0, for the block Find() returned for `id` (alloc = that block's allocation id).
template <class AllocMap, class Block>
inline bool AllocOk(Fast<Block>& f, const AllocMap& allocs, uint64_t id, uint64_t alloc) {
  if (!f.on || !f.slots) return allocs.count(alloc) != 0;
  using Slot = typename Fast<Block>::Slot;
  Slot& s = f.slots[id & (Fast<Block>::kSlots - 1)];
  const bool mine = s.block && s.id == id;
  if (mine && s.alloc_gen == f.alloc_gen && s.alloc == alloc) {
    ++f.alloc_hit;
    if ((++f.tick & 63u) == 0) [[unlikely]] {
      ++f.chk;
      if (allocs.count(alloc) == 0) {
        ++f.bad;
        s.alloc_gen = 0;
        return false;
      }
    }
    return true;
  }
  ++f.alloc_miss;
  const bool ok = allocs.count(alloc) != 0;
  if (mine) {
    s.alloc = alloc;
    s.alloc_gen = ok ? f.alloc_gen : 0;
  }
  return ok;
}

}  // namespace quest_sdc_bfast
