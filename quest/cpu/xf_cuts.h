// S4 X: the std-only part of the cross-frame stream sets (gta4_quest_xf / gta4_quest_xf_n / gta4_quest_xf_nc).
// Renderer glue: quest/cpu/xf_cuts.inc (cvars, latch at the captured Present, the member touch over
// CaptureBufferResource's parts, owners, line); the lean builder's stream-set path: quest/lean/lean_builder.inc
// (B5b). Host test: quest/cpu/tests/xf_cuts_tests.cpp (bash quest/cpu/tests/run_xf_cuts_tests.sh), which drives
// these very templates over a reference model of today's CaptureBufferResource.
//
// Today a stream set lives one lean frame (its key folds in the lean frame and the validate-once event frame), so
// ~45 % of the draws build their set again every frame through CaptureBufferResource per member. X keeps the sets
// across frames (key word 0 = xf_clock: no frame, no event frame) and accepts one only when today's code would
// give the same answer:
//   step 2: the set was touched in this lean frame, at this event frame, in this pin frame, and today's frame
//           table would hold it (findable: the 4096-interned limit emulated) -- today's frame-table hit;
//   step 3: per present member, in today's order: the capture-cache way names the handle under the cache epoch
//           with the member's own control block (read only), then CaptureBufferBegin + CaptureBufferFast with the
//           member as the lookup's result (validate-once frame, or today's sampled range / watch skip with every
//           side effect: counters, QwsOnSkip, offset, last_used_frame, and the pin of today's lock path, so every
//           resource's reference count other than the X holds is today's); a way that does not name it -> today's
//           whole CaptureBufferResource; a fast path that does not answer -> today's CaptureBufferSlow. A member
//           answered by another resource ends the touch: the set is built by today's loop from there (the
//           members before it keep their answers, whose effects already happened).
// Lifetime: an X node holds owning references to its members (X1); evicted nodes hand them to the open pin frame
// (released after every frame that could read them: the FIFO of carriers, L0). Each X hold is counted on its
// resource (quest_xf_holds), so buffer reclamation sees the polls where only X kept an entry today would take
// (reclaim_blocked: counted, every node evicted). Any doubt: today's path.
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#if defined(_MSC_VER) && !defined(__clang__)
#define QUEST_XF_PREFETCH(...) ((void)0)
#else
#define QUEST_XF_PREFETCH(...) __builtin_prefetch(__VA_ARGS__)
#endif

namespace quest_xf {

// ---- gta4_quest_xf bits (latched at the captured Present; 0 = byte-identical) ----
inline constexpr uint32_t kCensus = 1u;  // X0: the dry predicate on every step-3 opportunity (today decides); with X1
inline constexpr uint32_t kX1 = 2u;      // the cross-frame table with owners, step 2 only (today's frame table)
inline constexpr uint32_t kX2 = 4u;      // step 3 (implies X1)
inline constexpr uint32_t kX2d = 8u;     // the buffer_watch_done_ gate inside step 3 (with X2 only)
inline constexpr uint32_t kN1 = 16u;     // check every step-3 hit (N = 1)
inline constexpr uint32_t kImplemented = kCensus | kX1 | kX2 | kX2d | kN1;
// The effective bits of a cvar value: census and X2 imply X1, X2d needs X2, N1 needs census or X2.
inline uint32_t Effective(uint32_t cvar) {
  uint32_t bits = cvar & kImplemented;
  if (!(bits & kX2)) bits &= ~kX2d;
  if (bits & (kCensus | kX2)) bits |= kX1;
  if (!(bits & (kCensus | kX2))) bits &= ~kN1;
  return bits;
}

// ---- gta4_quest_xf_nc (negative controls; never in fps runs). Each injects a defect at its own site and is caught
// only by the checks that run in every window (never in the injecting expression): a decisive injection (one that
// changed what the dry predicate says) counts inj_*, and the window needs the matching bad.
inline constexpr uint32_t kNcEpoch = 1u;   // key without the compact-epoch words and the dry slot check skipped
                                           // where the epochs moved -> set_bad (CheckMember)
inline constexpr uint32_t kNcOffset = 2u;  // the dry predicate forgets the offset shift -> fx_bad (CheckMember)
inline constexpr uint32_t kNcClean = 4u;   // the member's proof copy lies clean where the resource is not (the
                                           // predicted watch skip) -> fx_bad / set_bad (CheckMember)
inline constexpr uint32_t kNcDone = 8u;    // X2d: a check of a verified node whose done moved keeps the gate (a gate
                                           // that ignores done) -> done_missed + fx_bad / set_bad; needs bit 8 and
                                           // touches (the only bit that does not force N = 1: run it with N >= 2)
inline constexpr uint32_t kNcDead = 16u;   // one member's lifetime canary poisoned (a simulated early release,
                                           // restored after the quarantine) -> xf_dead (frame-clear / worker canary)
inline constexpr uint32_t kNcAll = kNcEpoch | kNcOffset | kNcClean | kNcDone | kNcDead;
// Every step-3 opportunity is a check (no touches): N = 1, or any control but nc 8 (which needs nodes verified by
// touches; its checks come every N-th opportunity).
inline bool ForceCheck(uint32_t bits, uint32_t nc) { return (bits & kN1) || (nc & ~kNcDone); }

// ---- refusal (a latch with gta4_quest_xf != 0 whose preconditions do not hold: effective 0) ----
enum Refusal : uint32_t {
  kRefWatch = 1u,        // gta4_quest_buffer_watch not latched on
  kRefAlias = 2u,        // the SDK's all-alias watch off (gta4_quest_watch_alias_exact)
  kRefValidate = 4u,     // gta4_quest_buffer_watch_validate on
  kRefDistrust = 8u,     // the S4 oracle distrusts the watch (session)
  kRefFastPath = 16u,    // the clean fast path is off (session)
  kRefForgets = 32u,     // per-handle epochs not counted (quest_lean_count_forgets_)
  kRefPerFrame = 64u,    // gta4_native_buffer_validation_per_frame off
  kRefSlot32 = 128u,     // gta4_quest_buffer_slot32 off
  kRefRaw = 256u,        // gta4_quest_raw_refs != 1
  kRefLean = 512u,       // gta4_quest_lean not latched at 2
};
struct Preconditions {
  bool watch = false, alias_exact = false, validate = false, distrust = false, fast_path_disabled = false,
       count_forgets = false, per_frame = false, slot32 = false;
  uint32_t raw_mode = 0, lean_mode = 0;
};
inline uint32_t RefusalMask(const Preconditions& p) {
  uint32_t mask = 0;
  if (!p.watch) mask |= kRefWatch;
  if (!p.alias_exact) mask |= kRefAlias;
  if (p.validate) mask |= kRefValidate;
  if (p.distrust) mask |= kRefDistrust;
  if (p.fast_path_disabled) mask |= kRefFastPath;
  if (!p.count_forgets) mask |= kRefForgets;
  if (!p.per_frame) mask |= kRefPerFrame;
  if (!p.slot32) mask |= kRefSlot32;
  if (p.raw_mode != 1) mask |= kRefRaw;
  if (p.lean_mode != 2) mask |= kRefLean;
  return mask;
}

// ---- counters ----
enum Counter : uint32_t {
  // Per producer frame on the line ("x").
  kHit2,       // sets: step 2 (today's frame-table hit)
  kHit3,       // sets: step 3 accepted
  kM3a,        // members accepted at the validate-once frame (a)
  kM3b,        // members accepted by today's sampled range / watch skip (b)
  kFallSlot,   // members whose way did not name them: today's whole CaptureBufferResource
  kFallSlow,   // members whose fast path did not answer: today's CaptureBufferSlow
  kTouchFail,  // touches ended by a member answered by another resource (set built by today's loop)
  kMade,       // sets built
  kFrameOnly,  // ... not X-eligible (frame semantics only)
  kDeadNodes,  // nodes killed (rebuilds, failed touches, checks, flush)
  kEvicted,    // nodes evicted
  kNodes,      // gauge at the print: live nodes
  kOwners,     // gauge at the print: owning references held
  kOpp,        // step-3 opportunities (X-eligible node found, not step 2) + misses: the c_set base
  kElig,       // ... accepted (step 3) or predicted acceptable (census, checks)
  kRefusedDraw,  // draws under the latch without step 3 (distrust / fast path moved mid-frame, compare refs)
  kFrameTable,   // sets kept in today's frame table (the X table full)
  kX2dSkips,     // members whose Clean loads the done gate skipped
  kDoneMoves,    // buffer_watch_done_ moves seen between draws
  // Must be 0 (outside nc windows).
  kSetBad,      // check: a member predicted R, today's loop answered another
  kFxBad,       // check: the predicted effect tuple differs from today's
  kCleanBad,    // check: the proof copy clean, the resource not (the copy => resource lemma)
  kHdrBad,      // check: the draw's decoded header / cached guest address differ from a fresh decode
  kSuperseded,  // check: the map no longer holds a member the way names
  kXfDead,      // canary (frame clear, worker): a stream resource of a record not alive (check windows)
  kL0Regress,   // a released pin bundle carries an older serial than one released before (FIFO broken)
  kPinRoll,     // a pin frame rolled during a touch
  kReclaimBlocked,  // buffer reclamation: entries today's poll would have reclaimed that only X holds kept
  kHoldsHigh,   // a resource's X hold count near its 16-bit limit (reclaim_blocked no longer exact)
  kDoneMissed,  // check: the X2d gate said clean, the resource is not
  // Checks (window totals).
  kChkSets, kChkMembers, kChkFx,
  kChkX2d,      // checks of a node whose X2d gate held (done_missed is not vacuous)
  // Informational.
  kOrRace,      // check: the S4 oracle / distrust / fast path moved inside today's capture (judged by S4)
  kTodayStale,  // check: a set member (<= 4 KB) whose guest bytes differ from its capture in today's answer too
  kOb,          // reclamation polls over budget while X holds lived (reclaim_blocked decides)
  // Negative controls (window totals).
  kNcEpochInj, kNcOffsetInj, kNcCleanInj, kNcDoneInj, kNcDeadInj, kNcMiss,
  kCount
};
inline constexpr const char* kCounterNames[kCount] = {
    "hit2", "hit3", "m3a", "m3b", "fall_slot", "fall_slow", "fail", "made", "frame_only", "dead", "evicted",
    "nodes", "owners", "opp", "elig", "refused_draw", "frame_table", "x2d_skips", "done_moves",
    "set_bad", "fx_bad", "clean_bad", "hdr_bad", "superseded", "xf_dead", "l0_regress", "pin_roll",
    "reclaim_blocked", "holds_high", "done_missed",
    "sets", "members", "fx", "x2d",
    "or_race", "today_stale", "ob",
    "inj_epoch", "inj_off", "inj_clean", "inj_done", "inj_dead", "miss"};
using Counts = std::array<uint64_t, kCount>;

// A requested control that injected nothing or was not caught: the window fails (a control that did not run
// proves nothing).
inline uint64_t NcMisses(const Counts& c, uint32_t nc) {
  const bool answer_bad = c[kFxBad] || c[kSetBad];
  uint64_t miss = 0;
  if ((nc & kNcEpoch) && (!c[kNcEpochInj] || !c[kSetBad])) ++miss;
  if ((nc & kNcOffset) && (!c[kNcOffsetInj] || !c[kFxBad])) ++miss;
  if ((nc & kNcClean) && (!c[kNcCleanInj] || !answer_bad)) ++miss;
  if ((nc & kNcDone) && (!c[kNcDoneInj] || !c[kDoneMissed] || !answer_bad)) ++miss;
  if ((nc & kNcDead) && (!c[kNcDeadInj] || !c[kXfDead])) ++miss;
  return miss;
}
inline bool MustNonZero(const Counts& c) {
  for (uint32_t i = kSetBad; i <= kDoneMissed; ++i)
    if (c[i]) return true;
  return false;
}
// The controls that may raise must-be-zero counter i (0: none; clean_bad, hdr_bad, superseded, l0_regress,
// pin_roll, reclaim_blocked and holds_high are never injected).
inline uint32_t NcMayRaise(uint32_t i) {
  switch (i) {
    case kSetBad: return kNcEpoch | kNcClean | kNcDone;  // a stale / predicted-skip member that today recaptured
    case kFxBad: return kNcEpoch | kNcOffset | kNcClean | kNcDone;
    case kDoneMissed: return kNcDone;
    case kXfDead: return kNcDead;
    default: return 0;
  }
}
// A must-be-zero counter of a kind no requested control injects.
inline bool UnexpectedBad(const Counts& c, uint32_t nc) {
  for (uint32_t i = kSetBad; i <= kDoneMissed; ++i)
    if (c[i] && !(NcMayRaise(i) & nc)) return true;
  return false;
}
// bad=1: outside nc windows any must-be-zero counter; inside them a missed control, or a bad of a kind that was not
// injected.
inline bool AnyBad(const Counts& c, uint32_t nc) { return NcMisses(c, nc) || UnexpectedBad(c, nc); }

// Buffer reclamation (any thread): a map entry with `use_count` references, `holds_before` / `holds_after` of them
// X holds (node owners and owner bundles, read before and after use_count; a hold is counted only while its
// reference lives) has only the map's reference today: today's poll could reclaim it. A hold count that moved
// between the reads says nothing (not counted).
inline bool TodayAlone(long use_count, uint32_t holds_before, uint32_t holds_after) {
  return holds_before && holds_before == holds_after && use_count - long(holds_before) == 1;
}
inline constexpr uint32_t kHoldsLimit = 0xF000u;  // holds_high: of the 16-bit per-resource hold count

// GTA4CPU xf w= bits= n= nc= s= frames= bad= refused=<presents>/<mask> | x <per frame> c_set= | must ... | chk ...
//   | info ... | nc ...
inline std::string FormatLine(uint64_t serial, uint32_t bits, uint32_t n, uint32_t nc, double seconds,
                              uint64_t frames, uint64_t refused, uint32_t refused_mask, Counts c) {
  using u = unsigned long long;
  c[kNcMiss] = NcMisses(c, nc);
  char b[256];
  std::string s;
  std::snprintf(b, sizeof(b), "GTA4CPU xf w=%llu bits=%u n=%u nc=%u s=%.1f frames=%llu bad=%d refused=%llu/%u", u(serial),
                bits, n, nc, seconds, u(frames), AnyBad(c, nc) ? 1 : 0, u(refused), refused_mask);
  s += b;
  const double f = frames ? double(frames) : 1.0;
  s += " | x";
  for (uint32_t i = kHit2; i <= kDoneMoves; ++i) {
    if (i == kNodes || i == kOwners) std::snprintf(b, sizeof(b), " %s=%llu", kCounterNames[i], u(c[i]));
    else std::snprintf(b, sizeof(b), " %s=%.1f", kCounterNames[i], double(c[i]) / f);
    s += b;
  }
  std::snprintf(b, sizeof(b), " c_set=%.3f", c[kOpp] ? double(c[kElig]) / double(c[kOpp]) : 0.0);
  s += b;
  const auto section = [&](const char* name, uint32_t first, uint32_t last) {
    s += " | ";
    s += name;
    for (uint32_t i = first; i <= last; ++i) {
      std::snprintf(b, sizeof(b), " %s=%llu", kCounterNames[i], u(c[i]));
      s += b;
    }
  };
  section("must", kSetBad, kDoneMissed);
  section("chk", kChkSets, kChkX2d);
  section("info", kOrRace, kOb);
  section("nc", kNcEpochInj, kNcMiss);
  return s;
}

// Every N-th call true (N 0: never); `force`: always.
inline bool CheckDue(uint32_t& phase, uint32_t n, bool force) {
  if (force) return true;
  if (!n) return false;
  if (++phase < n) return false;
  phase = 0;
  return true;
}

// ---- xf_clock: a new value whenever an input every X key folds in globally changes (no lean frame, no event
// frame: that is the point). The latch-time preconditions are inputs too (a latch change flushes anyway).
struct ClockInputs {
  uint64_t session = 0, buffer_resets = 0, cache_epoch = 0;
  bool all_volatile = false, watch = false, alias_exact = false, distrust = false, validate = false,
       hit_ok = false, count_forgets = false;
  uint32_t latch = 0;
  bool operator==(const ClockInputs&) const = default;
};
class Clock {
 public:
  uint32_t Update(const ClockInputs& in) {
    if (!valid_ || !(in == inputs_)) {
      ++value_;
      if (!value_) ++value_;
      inputs_ = in;
      valid_ = true;
    }
    return value_;
  }
  void Invalidate() { valid_ = false; }
  uint32_t value() const { return value_; }

 private:
  ClockInputs inputs_{};
  uint32_t value_ = 0;
  bool valid_ = false;
};

// ---- one member of an X node (a present stream / IB slot, in present_mask order) ----
inline constexpr uint32_t kMaxMembers = 18;
struct Member {
  const void* resource = nullptr;  // the captured resource (alive: owned by the node)
  const uint8_t* guest = nullptr;  // TranslateVirtual of its guest address (deterministic: fixed heap offsets)
  uint32_t handle = 0;
  uint32_t size = 0;               // guest size (== the resource's)
  uint64_t serial = 0;             // copy of the resource's quest_watch_serial (0: no proof), refreshed on use
  uint32_t physical = 0;           // ... and quest_watch_physical
  uint32_t epoch = 0;              // the compact epoch at the build (step 2 under nc 1, whose key drops it)
};

// The X part of a stream-set node (renderer: QuestLeanProducer::XfStreamNode::xf). Owner: an owning reference.
template <typename Owner>
struct NodeExt {
  uint32_t table_index = 0;   // set by SetTable::Acquire
  bool interned = false;      // findable in the X table
  bool frame_only = true;     // no step 3 (built while X could not hold it: not eligible / not live)
  bool touched_findable = false;  // today's frame table would hold it after its last touch
  uint32_t touched_frame = 0, touched_event = 0;
  uint64_t touched_pin_serial = 0;
  uint32_t last_frame = 0;    // the last lean frame a record named its set in (eviction)
  bool verified_valid = false;  // X2d: every member was proved clean at done == verified_done
  uint64_t verified_done = 0;
  uint32_t members = 0;
  std::array<uint8_t, kMaxMembers> slot{};  // member -> stream / IB slot
  std::array<Member, kMaxMembers> m{};
  std::array<Owner, kMaxMembers> owner{};
};

// Step 2: today's frame-table hit (the node touched in this lean frame, at this event frame, in this pin frame,
// and held by the frame table, whose interned count is emulated).
template <typename Owner>
inline bool Step2(const NodeExt<Owner>& n, uint32_t frame, uint32_t event, uint64_t pin_serial) {
  return n.touched_findable && n.touched_frame == frame && n.touched_event == event &&
         n.touched_pin_serial == pin_serial;
}
// Today's frame table interns at most kInterned sets per lean frame (QuestLeanLiveSetTable::kInterned): under the
// latch every set today would commit (a build, or a step-3 touch, which today is a miss and a build) takes a place.
class FrameIntern {
 public:
  static constexpr uint32_t kInterned = 4096;
  // Whether today's frame table would make a set committed with `intern` (its condition) findable.
  bool Take(uint32_t frame, bool intern) {
    if (frame != frame_) {
      frame_ = frame;
      count_ = 0;
    }
    if (!intern || count_ >= kInterned) return false;
    ++count_;
    return true;
  }
  uint32_t count() const { return count_; }

 private:
  uint32_t frame_ = 0, count_ = 0;
};

// The eviction rule of the lean tables (LB: kQuestLeanEvictAge, worker_done): unused for `age` frames, or dead, and
// the worker processed its last frame (no record names its set any more).
template <typename Owner>
inline bool Evictable(const NodeExt<Owner>& n, bool dead, uint32_t frame, uint32_t done, uint32_t age) {
  return (dead || n.last_frame + age <= frame) && int32_t(done - n.last_frame) >= 0;
}

// ---- the X table: open addressing (16384 slots {tag, number}, linear probing, load <= 1/2) over nodes in stable
// chunks of 256, free list, at most kCapacity live nodes. Node: hash, words, dead, key (as LiveStreamNode) and
// xf (NodeExt). Nodes are never freed while the table lives; a node is reused only after EvictIf released it.
template <typename Node>
class SetTable {
 public:
  static constexpr size_t kSlots = 16384;
  static constexpr size_t kCapacity = kSlots / 2;
  static constexpr size_t kChunk = 256;
  SetTable() : slots_(kSlots) { live_.reserve(kCapacity); }
  void Prefetch(uint64_t hash) const { QUEST_XF_PREFETCH(&slots_[size_t(hash) & (kSlots - 1)]); }
  void PrefetchNode(uint64_t hash, uint32_t lines) const {
    const Slot slot = slots_[size_t(hash) & (kSlots - 1)];
    if (!slot.node || slot.tag != uint32_t(hash >> 32)) return;
    const auto* const bytes = reinterpret_cast<const char*>(NodeAt(slot.node - 1));
    for (uint32_t line = 0; line < lines; ++line) QUEST_XF_PREFETCH(bytes + line * 64);
  }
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
  // A free node (its fields are the caller's to overwrite), null at kCapacity live (or acquired) nodes. Give it
  // back with Unacquire when it is not committed.
  Node* Acquire() {
    if (live_.size() + acquired_ >= kCapacity) return nullptr;
    uint32_t index;
    if (!free_.empty()) {
      index = free_.back();
      free_.pop_back();
    } else {
      if (allocated_ == chunks_.size() * kChunk) chunks_.push_back(std::make_unique<Node[]>(kChunk));
      index = uint32_t(allocated_++);
    }
    ++acquired_;
    Node* node = NodeAt(index);
    node->xf.table_index = index;
    return node;
  }
  // Allocates chunks (outside a draw: QuestXfBeginFrame) until `spare` more nodes can be acquired without one,
  // within kCapacity: Acquire allocates (and value-initializes a chunk) inside a draw only past that many builds.
  void Reserve(size_t spare) {
    const size_t want = std::min(kCapacity, live_.size() + acquired_ + spare);
    // (Every allocated node is live, acquired or free: the acquirable ones are chunks * kChunk - live - acquired.)
    while (chunks_.size() * kChunk < want) chunks_.push_back(std::make_unique<Node[]>(kChunk));
  }
  size_t allocated_nodes() const { return chunks_.size() * kChunk; }
  void Unacquire(Node* node) {
    --acquired_;
    free_.push_back(node->xf.table_index);
  }
  // The node becomes live (EvictIf frees it) and, with `intern`, findable. Returns whether it is findable.
  bool Commit(Node* node, bool intern) {
    --acquired_;
    live_.push_back(node->xf.table_index);
    node->xf.interned = intern;
    if (intern) Place(*node);
    return intern;
  }
  // Frees every live node `evict(node)` names (calling `sink(node)` first); the slots are rebuilt only when
  // something went. Returns the count.
  template <typename Pred, typename Sink>
  size_t EvictIf(Pred&& evict, Sink&& sink) {
    size_t kept = 0, evicted = 0;
    for (const uint32_t index : live_) {
      Node* node = NodeAt(index);
      if (evict(*node)) {
        sink(*node);
        node->xf.interned = false;
        node->dead = true;
        free_.push_back(index);
        ++evicted;
      } else {
        live_[kept++] = index;
      }
    }
    if (!evicted) return 0;
    live_.resize(kept);
    std::fill(slots_.begin(), slots_.end(), Slot{});
    for (const uint32_t index : live_) {
      Node* node = NodeAt(index);
      if (node->xf.interned) Place(*node);
    }
    return evicted;
  }
  template <typename F>
  void ForEachLive(F&& f) const {
    for (const uint32_t index : live_) f(*NodeAt(index));
  }
  size_t size() const { return live_.size(); }
  Node* NodeAt(size_t index) const { return &chunks_[index / kChunk][index % kChunk]; }

 private:
  struct Slot {
    uint32_t tag = 0;
    uint32_t node = 0;  // node index + 1 (0: empty)
  };
  void Place(const Node& node) {
    for (size_t index = size_t(node.hash) & (kSlots - 1);; index = (index + 1) & (kSlots - 1)) {
      if (!slots_[index].node) {
        slots_[index] = {uint32_t(node.hash >> 32), node.xf.table_index + 1};
        return;
      }
    }
  }
  std::vector<Slot> slots_;
  std::vector<uint32_t> live_, free_;
  std::vector<std::unique_ptr<Node[]>> chunks_;
  size_t allocated_ = 0, acquired_ = 0;
};

// ---- the producer's latched state ----
struct State {
  uint32_t cvar = 0, bits = 0, n = 64, nc = 0;
  bool force_check = false;
  uint32_t chk_phase = 0;
  uint32_t refused_mask = 0;   // the last refusal
  uint64_t refused = 0;        // Presents refused in the window
  bool flush = false;          // the latch changed: every node goes (dead)
  FrameIntern intern;
  uint64_t last_done = 0;      // X2d: done at the previous draw (done_moves)
  uint32_t nc_dead_left = 0;   // nc 16: poisonings left in the window
  Counts p{};
};
inline bool Latched(const State& s) { return s.bits & kX1; }

// ---- step 3: the touch protocol (the renderer's backend: QuestXfTouch over CaptureBuffer*; the host test's: a
// reference model of today's CaptureBufferResource) ----
//   uint32_t Count();               the node's members
//   const void* Expected(k);        member k's resource
//   bool SlotNames(k);              read only: a way naming the handle under the cache epoch with k's control block
//   const void* Capture(k);         today's whole CaptureBufferResource (k's way did not name it)
//   void Begin(k);                  CaptureBufferBegin (recency, epoch, pins, ++captures)
//   Accept Fast(k);                 CaptureBufferFast with k's resource as the lookup's result
//   const void* Slow(k);            CaptureBufferSlow (after Fast said no)
//   bool Abort();                   a capture turned the clean fast path off (the draw goes to the old path)
enum class Accept { kNo, kA, kB };
enum class Outcome { kOk, kFail, kAbort };
struct TouchResult {
  Outcome outcome = Outcome::kOk;
  uint32_t k = 0;               // kFail / kAbort: the member
  const void* today = nullptr;  // kFail: today's answer for member k (null: no resource)
};
template <typename Backend>
TouchResult Touch(State& s, Backend& b) {
  const uint32_t count = b.Count();
  for (uint32_t k = 0; k < count; ++k) {
    const void* const expected = b.Expected(k);
    const void* today;
    if (!b.SlotNames(k)) {
      ++s.p[kFallSlot];
      today = b.Capture(k);
    } else {
      b.Begin(k);
      const Accept accept = b.Fast(k);
      if (accept != Accept::kNo) {
        ++s.p[accept == Accept::kA ? kM3a : kM3b];
        continue;
      }
      ++s.p[kFallSlow];
      today = b.Slow(k);
    }
    if (b.Abort()) return {Outcome::kAbort, k, today};
    if (today != expected) return {Outcome::kFail, k, today};
  }
  return {};
}

// ---- the dry predicate (census, self-check): what today's capture of member k does, without doing it (member by
// member, interleaved with today's loop, which decides) ----
//   bool SlotNames(k); bool PerFrame(); uint32_t Event(); uint32_t LastUsed(k); size_t Offset(k); uint32_t Size(k);
//   const uint8_t* Guest(k); bool Clean(k) (the clean the touch would pass); bool SkipAllowed() (!validate &&
//   !distrust); bool RangeEqual(k, offset, length) (today's sampled compare, pure)
struct Effects {
  uint32_t requests = 0, validations = 0, skipped = 0, reuses = 0;
  size_t offset = 0;
  uint32_t last_used = 0;
  bool operator==(const Effects&) const = default;
};
enum class Path : uint8_t { kFallback, kFast, kSkip, kCompare };
struct Prediction {
  Path path = Path::kFallback;
  Effects fx{};
};
// `range(size, offset)` -> {offset, length, next_offset}: GetNativeBufferShadowValidationRange. Called for member
// k right before today's capture of it (after the earlier members' captures: they may have moved a way, the
// validate-once frame of a buffer bound to two slots, the recency).
template <typename Backend, typename RangeFn>
Prediction Predict(Backend& b, uint32_t k, RangeFn&& range, bool forget_offset = false) {
  Prediction p;
  if (!b.SlotNames(k)) return p;
  const size_t offset = b.Offset(k);
  const uint32_t last_used = b.LastUsed(k);
  if (b.PerFrame() && last_used == b.Event()) {
    p.path = Path::kFast;
    p.fx = {0, 0, 0, 0, offset, last_used};
    return p;
  }
  if (!b.Guest(k)) return p;
  const auto r = range(b.Size(k), offset);
  const size_t next = forget_offset ? offset : r.next_offset;
  if (b.Clean(k) && b.SkipAllowed()) {
    p.path = Path::kSkip;
    p.fx = {1, 1, 1, 1, next, b.Event()};
    return p;
  }
  if (b.RangeEqual(k, r.offset, r.length)) {
    p.path = Path::kCompare;
    p.fx = {1, 1, 0, 1, next, b.Event()};
    return p;
  }
  return p;  // the slot is cleared, the slow path decides: no prediction
}
// A checked member: the prediction against today's answer and effects. `moved`: the S4 oracle / distrust / fast
// path moved inside today's capture (the oracle may answer today's compare in place of the skip: judged by S4).
inline void CheckMember(State& s, const Prediction& p, const void* expected, const void* today, const Effects& fx,
                        bool moved) {
  ++s.p[kChkMembers];
  if (p.path == Path::kFallback) return;  // X would call today's capture itself
  if (moved) {
    ++s.p[kOrRace];
    return;
  }
  if (today != expected) {
    ++s.p[kSetBad];
    return;
  }
  ++s.p[kChkFx];
  if (!(p.fx == fx)) ++s.p[kFxBad];
}

}  // namespace quest_xf
