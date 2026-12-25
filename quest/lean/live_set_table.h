// The producer's per-lean-frame stream-set table (mode 2), moved out of quest/lean/lean_builder.inc so the host
// test (quest/cpu/tests/t4_cuts_tests.cpp) runs the very code the renderer runs. Std only. Included by
// graphics_system.cpp at global scope; lean_builder.inc names it through a using-declaration.
//
// One lean frame's stream sets, keyed by a POD key held in the node (Node: key array, words, hash, dead). 8192
// slots of 8 bytes (64 KB: the probe stays in L2), at most half of them used: later sets of a frame that has 4096
// interned ones are built but not findable (each draw then builds its own). The nodes (one per record at most) are
// recycled when the slot opens again, like QuestLeanFrameTable.
//
// Y3 (gta4_quest_t4 bit 1, applied by SetArena right before the Clear of a released arena slot): the nodes live in
// chunks of kChunkNodes (stable addresses, as before) instead of one heap object per node behind a
// vector<unique_ptr<Node>>. Find then reads the node through the chunk table (a few pointers, always in L1)
// instead of a random 8-byte entry of a 32 KB pointer array: one dependent cache miss less per probe. Storage
// only: the slot numbers, the probe order, which node Acquire returns (the used_-th) and every result are the same
// in both modes (host test: both modes and a verbatim copy of the old template on a grid of seeds).
// Y3b/c (bit 2): PrefetchNode (the first probe slot's node, when its tag matches) and PrefetchAcquire (the node the
// next miss overwrites). Hints only.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

// The host test builds with MSVC (no __builtin_prefetch); the renderer with clang.
#if defined(_MSC_VER) && !defined(__clang__)
#define QUEST_LIVE_SET_PREFETCH(...) ((void)0)
#else
#define QUEST_LIVE_SET_PREFETCH(...) __builtin_prefetch(__VA_ARGS__)
#endif

namespace quest_live_set {

template <typename Node>
class QuestLeanLiveSetTable {
 public:
  static constexpr size_t kSlots = 8192;
  static constexpr size_t kInterned = kSlots / 2;
  static constexpr size_t kChunkNodes = 256;
  explicit QuestLeanLiveSetTable(size_t capacity) : capacity_(capacity), slots_(kSlots) {
    positions_.reserve(kInterned);
  }
  void Prefetch(uint64_t hash) const { QUEST_LIVE_SET_PREFETCH(&slots_[size_t(hash) & (kSlots - 1)]); }
  Node* Find(uint64_t hash, const uint32_t* key, uint32_t words) const {
    const uint32_t tag = uint32_t(hash >> 32);
    for (size_t index = size_t(hash) & (kSlots - 1);; index = (index + 1) & (kSlots - 1)) {
      const Slot slot = slots_[index];
      if (!slot.node) return nullptr;
      if (slot.tag != tag) continue;
      Node* node = NodeAt(slot.node - 1);
      if (!node->dead && node->hash == hash && node->words == words &&
          std::memcmp(node->key.data(), key, words * sizeof(uint32_t)) == 0) {
        return node;
      }
    }
  }
  // The next (recycled) node, every field to be overwritten by the caller,
  // then Commit()ed; null when every node of the frame is in use.
  Node* Acquire() {
    if (used_ >= capacity_) return nullptr;
    if (arena_) {
      if (used_ == allocated_) {
        chunks_.push_back(std::make_unique<Node[]>(kChunkNodes));
        allocated_ += kChunkNodes;
      }
      return &chunks_[used_ / kChunkNodes][used_ % kChunkNodes];
    }
    if (used_ == nodes_.size()) nodes_.push_back(std::make_unique<Node>());
    return nodes_[used_].get();
  }
  // Commits the node Acquire() returned; findable when `intern` and the slots
  // are at most half full. Returns whether it was made findable (S4: only the Y3 check reads it).
  bool Commit(Node* node, bool intern) {
    ++used_;
    if (!intern || positions_.size() >= kInterned) return false;
    const uint32_t number = uint32_t(used_);  // NodeAt(number - 1) == node
    for (size_t index = size_t(node->hash) & (kSlots - 1);; index = (index + 1) & (kSlots - 1)) {
      if (!slots_[index].node) {
        slots_[index] = {uint32_t(node->hash >> 32), number};
        positions_.push_back(uint32_t(index));
        return true;
      }
    }
  }
  void Clear() {
    for (const uint32_t position : positions_) slots_[position] = Slot{};
    positions_.clear();
    used_ = 0;
  }
  size_t size() const { return used_; }

  // --- Y3 ---
  // Switches the node storage. Only right before Clear() of a slot whose frame the worker processed (no record
  // reads a node any more): the nodes of the other storage are freed. Returns true when the storage changed.
  bool SetArena(bool on) {
    if (on == arena_) return false;
    Clear();
    nodes_.clear();
    nodes_.shrink_to_fit();
    chunks_.clear();
    chunks_.shrink_to_fit();
    allocated_ = 0;
    arena_ = on;
    return true;
  }
  bool arena() const { return arena_; }
  // The node of number index + 1 (null past the allocated ones).
  Node* NodeAt(size_t index) const {
    if (arena_) return &chunks_[index / kChunkNodes][index % kChunkNodes];
    return nodes_[index].get();
  }
  Node* NodeAtChecked(size_t index) const {
    if (arena_) return index < allocated_ ? NodeAt(index) : nullptr;
    return index < nodes_.size() ? nodes_[index].get() : nullptr;
  }
  // Check (gta4_quest_t4_check): the node Commit just numbered is the one NodeAt maps the number to (Commit's
  // `NodeAt(number - 1) == node`, the one assumption the arena could break), and, when Commit made it findable
  // (`interned`), a Find of its own key returns exactly it: the whole path a later hit takes (slot, tag, number ->
  // chunk / offset, key). Why Find must return it: the caller commits a set only after its Find for this key
  // returned null or a node it then marked dead (a volatile key, never looked up, is never interned), nothing is
  // committed in between, and Commit fills the first empty slot of the probe chain, so every earlier node on the
  // chain still fails the key or is dead. `shift` != 0: the negative control (the expected number one off).
  bool CheckCommitted(const Node* node, bool interned, size_t shift = 0) const {
    if (!used_ || NodeAtChecked(used_ - 1 + shift) != node) return false;
    return !interned || Find(node->hash, node->key.data(), node->words) == node;
  }
  // Y3b: the node of the hash's first probe slot (the slot Prefetch fetched) when its tag matches: its first
  // `lines` cache lines (header, key start). A hint only.
  void PrefetchNode(uint64_t hash, uint32_t lines) const {
    const Slot slot = slots_[size_t(hash) & (kSlots - 1)];
    if (!slot.node || slot.tag != uint32_t(hash >> 32)) return;
    const auto* const bytes = reinterpret_cast<const char*>(NodeAt(slot.node - 1));
    for (uint32_t line = 0; line < lines; ++line) QUEST_LIVE_SET_PREFETCH(bytes + line * 64);
  }
  // Y3c: the node the next Acquire returns (recycled), for writing.
  void PrefetchAcquire() const {
    if (used_ >= capacity_) return;
    const Node* node = NodeAtChecked(used_);
    if (node) QUEST_LIVE_SET_PREFETCH(node, 1);
  }

 private:
  struct Slot {
    uint32_t tag = 0;
    uint32_t node = 0;  // node index + 1 (0: empty)
  };
  size_t capacity_;
  size_t used_ = 0;
  std::vector<Slot> slots_;
  std::vector<uint32_t> positions_;
  std::vector<std::unique_ptr<Node>> nodes_;
  // Y3 arena: chunks of kChunkNodes nodes, allocated_ = chunks_.size() * kChunkNodes.
  bool arena_ = false;
  size_t allocated_ = 0;
  std::vector<std::unique_ptr<Node[]>> chunks_;
};

}  // namespace quest_live_set
