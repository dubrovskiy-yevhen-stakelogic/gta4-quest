// The std-only part of the title-thread capture cuts T0 + Y (gta4_quest_t4 / gta4_quest_t4_check /
// gta4_quest_t4_nc). Renderer glue: quest/cpu/t4_cuts.inc (cvars, latch at the captured Present, hooks, the GTA4CPU
// t4 line). The stream-set table with the Y3 node arena: quest/lean/live_set_table.h. Host test:
// quest/cpu/tests/t4_cuts_tests.cpp (bash quest/cpu/tests/run_t4_cuts_tests.sh).
//
// Every cut here changes bookkeeping (storage, capacity policy, prefetch, an id in place of a 276-byte compare),
// never what is captured or rendered: with the bits 0 the renderer is byte-identical to before (one predictable
// branch on a producer byte per hook), with them on the output is identical by construction, proven by the
// self-check (gta4_quest_t4_check N: every N-th decision also takes today's path and compares; must-be-zero
// counters) and by negative controls (gta4_quest_t4_nc: injected faults the check must catch; never in fps runs).
#pragma once

#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>

namespace quest_t4 {

// gta4_quest_t4 bits (design section 3; implemented ones marked *).
inline constexpr uint32_t kY3Arena = 1u;       // * stream-set node arena (applied per arena slot at its Clear)
inline constexpr uint32_t kY3Prefetch = 2u;    // * second-stage node prefetch + next Acquire node prefetch
inline constexpr uint32_t kY1Reserve = 4u;     // * producer_pending_state_ reserved to 4 KB after a swap (section 7.2)
inline constexpr uint32_t kY2 = 8u;            //   (not implemented: < 0.15 ms)
inline constexpr uint32_t kY4b = 16u;          // * bindings id + hot node header (pin serial / volatile copies)
inline constexpr uint32_t kY7 = 32u;           //   (not implemented: not in this plan's order)
inline constexpr uint32_t kT0 = 64u;           // * counters only
inline constexpr uint32_t kY6 = 128u;          //   (not implemented)
inline constexpr uint32_t kE1 = 256u;          // * compact-epoch / buffer-header prefetch
inline constexpr uint32_t kE2 = 512u;          //   (not implemented: gated on T0's ep_bf / ep_lines)
inline constexpr uint32_t kY9 = 1024u;         //   (not implemented: < 0.15 ms)
inline constexpr uint32_t kE1Hdr = 2048u;      // * QLCL guest buffer header prefetch (TranslateVirtual per present slot;
                                               //   slot32's Set*-time prefetch already covers re-Set buffers)
inline constexpr uint32_t kY4a = 4096u;        //   (not implemented: < 0.15 ms)
inline constexpr uint32_t kImplemented = kY3Arena | kY3Prefetch | kY1Reserve | kY4b | kT0 | kE1 | kE1Hdr;

// gta4_quest_t4_nc bits (negative controls; any bit forces the check on every decision, N = 1).
inline constexpr uint32_t kNcReserve = 1u;  // Y1: no reserve (pend_regrow returns to T0's base; a sensitivity control)
inline constexpr uint32_t kNcBind = 2u;   // Y4b: once per window a bindings change keeps the old id -> bind_bad
inline constexpr uint32_t kNcHdr = 4u;    // Y4b: once per window a committed node's volatile copy lies -> hdr_bad
inline constexpr uint32_t kNcY3 = 8u;     // Y3: once per window the commit check looks one node off -> y3_bad
inline constexpr uint32_t kNcAll = kNcReserve | kNcBind | kNcHdr | kNcY3;

// Y1. NativeCommand::RecycleInPlace's `kept = {}` is the initializer_list assignment (an empty assign): it never
// frees, so a recycled command keeps every capacity today and kKeptBytes = 1024 has no effect (MSVC: capacity 5000
// after `v = {}`; NDK r29 libc++: vector::__assign_with_size). Raising that threshold (the design's Y1) would change
// nothing. What the producer pays is the growth chain of a small vector it gets back in a swap (a command that never
// carried a large pending state): with the bit it is reserved to kReservePending at once (one allocation instead of
// up to ~7 regrows + copies; the reserved vector then stays large in the pool). Capacity only: same bytes.
inline constexpr size_t kReservePending = 4096;
inline size_t PendingReserve(uint32_t bits, uint32_t nc, size_t capacity) {
  return (bits & kY1Reserve) && !(nc & kNcReserve) && capacity < kReservePending ? kReservePending : 0;
}
// pend_cap_in buckets: <= 1 KB, <= 4 KB, <= 16 KB, more.
inline uint32_t PendBucket(size_t capacity) {
  return capacity <= 1024 ? 0u : capacity <= 4096 ? 1u : capacity <= 16384 ? 2u : 3u;
}

enum Counter : uint32_t {
  // T0, per producer frame on the line.
  kEpRdB, kEpRdT,      // compact-epoch reads (buffers: key + miss recheck; textures: key + packed / miss rechecks
                       // + packed build)
  kEpBpB, kEpBpT,      // bumps through Forget*Capture with command_capture_mutex_ held
  kEpBfB, kEpBfT,      // bumps from the housekeeping sites (texture destroy, buffer reclaim; foreign threads)
  kEpLines,            // distinct 64-byte compact-epoch lines the housekeeping sites bumped (per frame)
  kRowSlots, kRowRep,  // present stream / IB slots; ... whose handle equals the previous draw's in that slot
  kPendRegrow,         // producer_pending_state_ capacity changes inside AppendBytes (not the mode-1 shadow stream)
  kPendReserve,        // Y1: reserves after a swap
  kPendIn1k, kPendIn4k, kPendIn16k, kPendInBig,  // capacity producer_pending_state_ got back in a swap
  kCdRegrow,           // ValidateAndCopyCommand: constant delta vectors whose capacity grew
  kBindChg,            // Set* bindings content changes (the streams_rev branch)
  kBindCmp,            // 276-byte bindings compares on a set hit (today: every hit)
  kBindIdHit,          // Y4b: hits decided by the id
  kSetHit, kSetMiss, kSetRebuild,  // stream-set table (counts3 mirror)
  kIdRmw,              // g_quest_lean_next_id RMWs
  kPfEpoch,            // E1: epoch / header prefetch slots
  kPfNode,             // Y3b/c: node prefetches
  // Must be 0 (outside negative-control windows).
  kEpNoLock,           // a Forget*Capture bump without command_capture_mutex_ (the premise of E2)
  kBindBad,            // Y4b: the id disagrees with the content
  kHdrBad,             // Y4b: a node header copy differs from the set field
  kY3Bad,              // Y3: Commit's number does not map to the committed node
  // Checks (window totals).
  kChkSets, kBindChk, kHdrChk, kY3Chk,
  // Negative controls (injections, window totals); nc_miss: an injection the check did not catch.
  kNcBindInj, kNcHdrInj, kNcY3Inj, kNcReserveFrames, kNcMiss,
  // Gauges at the print.
  kTids, kTidOverflow, kPoolLive, kPoolFree, kPoolSlabs,
  kCount
};
inline constexpr const char* kCounterNames[kCount] = {
    "ep_rd_b", "ep_rd_t", "ep_bp_b", "ep_bp_t", "ep_bf_b", "ep_bf_t", "ep_lines", "row_slots", "row_rep",
    "pend_regrow", "pend_reserve", "pend_in_1k", "pend_in_4k", "pend_in_16k", "pend_in_big", "cd_regrow", "bind_chg", "bind_cmp",
    "bind_idhit", "set_hit", "set_miss", "set_rebuild", "id_rmw", "pf_epoch", "pf_node",
    "ep_nolock", "bind_bad", "hdr_bad", "y3_bad",
    "sets", "bind", "hdr", "y3",
    "bind_inj", "hdr_inj", "y3_inj", "rsv_off_frames", "miss",
    "tids", "tid_over", "live", "free", "slabs"};
using Counts = std::array<uint64_t, kCount>;

// The negative-control misses of a window (`nc`: the latched gta4_quest_t4_nc): a requested injection kind (2 / 4 / 8)
// whose injections were not caught -- or that injected nothing at all (its cut bit off, no opportunity in the
// window): a control that did not run proves nothing, so it fails the window too.
inline uint64_t NcMisses(const Counts& c, uint32_t nc) {
  uint64_t miss = 0;
  if ((nc & kNcBind) && (!c[kNcBindInj] || !c[kBindBad])) ++miss;
  if ((nc & kNcHdr) && (!c[kNcHdrInj] || !c[kHdrBad])) ++miss;
  if ((nc & kNcY3) && (!c[kNcY3Inj] || !c[kY3Bad])) ++miss;
  return miss;
}
// bad=1: outside nc windows any must-be-zero counter; inside them a requested control that missed or never
// injected (the injected kinds' bad counters are expected there) or a bad of a kind that was not injected.
inline bool AnyBad(const Counts& c, uint32_t nc) {
  if (c[kEpNoLock]) return true;
  if (!nc) return c[kBindBad] || c[kHdrBad] || c[kY3Bad];
  if (NcMisses(c, nc)) return true;
  if (c[kBindBad] && !c[kNcBindInj]) return true;
  if (c[kHdrBad] && !c[kNcHdrInj]) return true;
  if (c[kY3Bad] && !c[kNcY3Inj]) return true;
  return false;
}

// GTA4CPU t4 w= bits= chk= nc= s= frames= bad= | t0 <per frame> | must ... | chk ... | nc ... | pool ...
inline std::string FormatLine(uint64_t serial, uint32_t bits, uint32_t check, uint32_t nc, double seconds,
                              uint64_t frames, Counts c) {
  using u = unsigned long long;
  c[kNcMiss] = NcMisses(c, nc);
  char b[256];
  std::string s;
  std::snprintf(b, sizeof(b), "GTA4CPU t4 w=%llu bits=%u chk=%u nc=%u s=%.1f frames=%llu bad=%d", u(serial), bits,
                check, nc, seconds, u(frames), AnyBad(c, nc) ? 1 : 0);
  s += b;
  const double f = frames ? double(frames) : 1.0;
  s += " | t0";
  for (uint32_t i = kEpRdB; i <= kPfNode; ++i) {
    std::snprintf(b, sizeof(b), " %s=%.1f", kCounterNames[i], double(c[i]) / f);
    s += b;
  }
  const auto section = [&](const char* name, uint32_t first, uint32_t last) {
    s += " | ";
    s += name;
    for (uint32_t i = first; i <= last; ++i) {
      std::snprintf(b, sizeof(b), " %s=%llu", kCounterNames[i], u(c[i]));
      s += b;
    }
  };
  section("must", kEpNoLock, kY3Bad);
  section("chk", kChkSets, kY3Chk);
  section("nc", kNcBindInj, kNcMiss);
  section("pool", kTids, kPoolSlabs);
  return s;
}

// Every N-th call true (N 0: never); `force`: always (negative-control windows).
inline bool CheckDue(uint32_t& phase, uint32_t n, bool force) {
  if (force) return true;
  if (!n) return false;
  if (++phase < n) return false;
  phase = 0;
  return true;
}

// Y4b: content -> id for the packed Set* bindings. Direct-mapped by the content hash; an entry is reused only for
// the identical content (full compare), any other content gets a fresh id. So an id names exactly one content
// for its whole life (ids are never reused; Flush keeps the counter): equal ids => equal contents. Different ids may
// still share a content (an evicted or flushed entry, the caller's id 0 = none): the caller then compares the
// contents as today. The hash is never trusted.
template <size_t Words, size_t Entries>
class BindIdCache {
  static_assert(std::has_single_bit(Entries));

 public:
  using Content = std::array<uint32_t, Words>;
  struct Entry {
    uint64_t hash = 0;
    uint64_t id = 0;  // 0: empty
    Content content{};
  };
  // The id for `content` (hash: its content hash) and the entry slot holding it.
  uint64_t Assign(uint64_t hash, const Content& content, uint32_t& slot, bool& reused) {
    slot = uint32_t(hash & (Entries - 1));
    Entry& entry = entries_[slot];
    if (entry.id && entry.hash == hash && entry.content == content) {
      reused = true;
      return entry.id;
    }
    reused = false;
    entry.hash = hash;
    entry.content = content;
    entry.id = next_++;
    return entry.id;
  }
  // Check: the entry `slot` still names `id` with exactly `content` (a producer's current id is the last one
  // assigned or reused, so its entry cannot have been overwritten since).
  bool Holds(uint32_t slot, uint64_t id, const Content& content) const {
    const Entry& entry = entries_[slot & (Entries - 1)];
    return id && entry.id == id && entry.content == content;
  }
  void Flush() {
    for (Entry& entry : entries_) entry.id = 0;
  }
  uint64_t next() const { return next_; }

 private:
  std::array<Entry, Entries> entries_{};
  uint64_t next_ = 1;
};

// T0 ep_lines: distinct 64-byte lines of the two compact epoch tables bumped by the housekeeping sites since the
// last Take (any thread marks, the producer takes at its Present). The tables (32 KB each) are not line-aligned:
// up to 513 lines per kind, textures at 0, buffers at 1024.
class LineBitmap {
 public:
  static constexpr uint32_t kLines = 2048;
  void Mark(uint32_t line) {
    line &= kLines - 1;
    words_[line >> 6].fetch_or(uint64_t{1} << (line & 63), std::memory_order_relaxed);
  }
  uint32_t Take() {
    uint32_t count = 0;
    for (auto& word : words_) count += uint32_t(std::popcount(word.exchange(0, std::memory_order_relaxed)));
    return count;
  }

 private:
  std::array<std::atomic<uint64_t>, kLines / 64> words_{};
};
// The bitmap line of a compact-epoch slot at address `slot` in the table starting at `table` (its slot 0): the
// real cache line, counted from the table's first line.
inline uint32_t EpochLine(bool buffers, uintptr_t slot, uintptr_t table) {
  return (buffers ? 1024u : 0u) + uint32_t((slot >> 6) - (table >> 6));
}

// T0 tids: up to 4 distinct thread ids that took command_capture_mutex_ in a window (more: overflow).
class TidSet {
 public:
  void Insert(uint32_t tid) {
    if (!tid) return;
    for (auto& slot : slots_) {
      uint32_t seen = slot.load(std::memory_order_relaxed);
      if (seen == tid) return;
      if (!seen) {
        if (slot.compare_exchange_strong(seen, tid, std::memory_order_relaxed) || seen == tid) return;
      }
    }
    overflow_.fetch_add(1, std::memory_order_relaxed);
  }
  uint32_t Count() const {
    uint32_t n = 0;
    for (const auto& slot : slots_) n += slot.load(std::memory_order_relaxed) ? 1u : 0u;
    return n;
  }
  uint64_t Overflow() const { return overflow_.load(std::memory_order_relaxed); }
  void Reset() {
    for (auto& slot : slots_) slot.store(0, std::memory_order_relaxed);
    overflow_.store(0, std::memory_order_relaxed);
  }

 private:
  std::array<std::atomic<uint32_t>, 4> slots_{};
  std::atomic<uint64_t> overflow_{0};
};

// ---- The producer's latched state and the Y4b / Y3 decision protocol (renderer: quest/cpu/t4_cuts.inc holds one
// State, g_t4, under command_capture_mutex_; the host test drives these very functions). Templates over the
// renderer's private producer / node / table types.
struct State {
  uint32_t bits = 0;           // latched, implemented bits only
  uint32_t check = 0;          // latched N
  uint32_t nc = 0;             // latched negative controls (0 while bits is 0)
  bool force_check = false;    // nc != 0
  uint32_t set_phase = 0, hdr_phase = 0, commit_phase = 0;
  uint32_t nc_bind_left = 0, nc_hdr_left = 0, nc_y3_left = 0;  // injections left (per frame / window)
  Counts p{};                  // producer counters of the open window
};

// The Set* bindings content changed (Producer: view_bindings, view_bindings_hash, view_bind_id, view_bind_slot,
// t4_bind_ids), with s.bits != 0. Y4b: the content's id (0 when off: a consistent "no id").
template <typename Producer>
void OnBindingsChanged(State& s, Producer& producer) {
  if (s.bits & kT0) ++s.p[kBindChg];
  if (!(s.bits & kY4b)) {
    producer.view_bind_id = 0;
    return;
  }
  if (!producer.t4_bind_ids)
    producer.t4_bind_ids = std::make_unique<typename decltype(producer.t4_bind_ids)::element_type>();
  if (s.nc_bind_left && producer.view_bind_id) [[unlikely]] {
    // Negative control: the old id stays with the new content (a skipped id assignment).
    --s.nc_bind_left;
    ++s.p[kNcBindInj];
    return;
  }
  uint32_t slot = 0;
  bool reused = false;
  producer.view_bind_id = producer.t4_bind_ids->Assign(producer.view_bindings_hash, producer.view_bindings, slot, reused);
  producer.view_bind_slot = slot;
}

// A stream-set lookup (the Find result, null on a miss; Node: bind_id, bindings), with s.bits != 0: the hit's
// bindings test (today: node->bindings != view_bindings). Returns "differ" (false without a node). A check lookup
// (every N-th, every one in nc windows) decides by today's compare and verifies the producer's pair (its id names
// its content: the entry the id came from still holds exactly view_bindings) and, on a hit, that an equal id never
// meets other bindings.
template <typename Node, typename Producer>
bool BindingsDiffer(State& s, const Node* node, const Producer& producer) {
  const bool t0 = s.bits & kT0;
  const bool y4b = s.bits & kY4b;
  const bool check = y4b && CheckDue(s.set_phase, s.check, s.force_check);
  if (check) {
    ++s.p[kChkSets];
    if (producer.view_bind_id &&
        !(producer.t4_bind_ids &&
          producer.t4_bind_ids->Holds(producer.view_bind_slot, producer.view_bind_id, producer.view_bindings))) {
      ++s.p[kBindBad];
    }
  }
  if (!node) return false;
  const bool id_equal = producer.view_bind_id && node->bind_id == producer.view_bind_id;
  if (y4b && !check && id_equal) {
    if (t0) ++s.p[kBindIdHit];
    return false;
  }
  if (t0) ++s.p[kBindCmp];
  const bool differ = node->bindings != producer.view_bindings;  // today's test: the decision
  if (check) {
    ++s.p[kBindChk];
    if (id_equal && differ) ++s.p[kBindBad];
  }
  return differ;
}

// A set hit's pin serial / volatile flag (today: node.set.pin_serial / node.set.volatile_set), Y4b on (Node:
// pin_serial_copy, volatile_copy, set).
template <typename Node>
void NodeHeader(State& s, const Node& node, uint64_t& pin_serial, bool& volatile_set) {
  pin_serial = node.pin_serial_copy;
  volatile_set = node.volatile_copy;
  if (!CheckDue(s.hdr_phase, s.check, s.force_check)) [[likely]] return;
  ++s.p[kHdrChk];
  if (pin_serial != node.set.pin_serial || volatile_set != node.set.volatile_set) ++s.p[kHdrBad];
  pin_serial = node.set.pin_serial;  // the check decides by today's fields
  volatile_set = node.set.volatile_set;
}

// A stream set was committed (miss path, after Commit; `interned`: Commit made it findable), with s.bits != 0.
template <typename Table, typename Node>
void OnSetCommitted(State& s, Table& table, Node& node, bool interned) {
  if ((s.bits & kY4b) && s.nc_hdr_left && !node.set.volatile_set) [[unlikely]] {
    --s.nc_hdr_left;
    ++s.p[kNcHdrInj];
    node.volatile_copy = true;  // lies on the safe side (a rebuild); found only within this nc frame (checked)
  }
  if ((s.bits & kY3Arena) && CheckDue(s.commit_phase, s.check, s.force_check)) {
    ++s.p[kY3Chk];
    size_t shift = 0;
    if (s.nc_y3_left) [[unlikely]] {
      --s.nc_y3_left;
      ++s.p[kNcY3Inj];
      shift = 1;
    }
    if (!table.CheckCommitted(&node, interned, shift)) ++s.p[kY3Bad];
  }
  if (s.bits & kY3Prefetch) {
    table.PrefetchAcquire();
    if (s.bits & kT0) ++s.p[kPfNode];
  }
}

}  // namespace quest_t4
