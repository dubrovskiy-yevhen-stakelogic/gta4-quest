// The decisions of the physics manifold guard hooks, separated from the guest wiring so the host tests run
// them. gta4_phys_guard.cpp instantiates them with the real environment; quest/phys/tests with a fake one.
// The environment:
//
//   struct Env {
//     Mem& mem();                                   // phys_manifold_guard.h reader + Store32
//     PoolView pool(uint32_t pool);                 // header of a pool object
//     PoolView world_pool();                        // *(*(0x831CD9C0) + 12)
//     bool contain();                               // containment on (read only on an event)
//     void lock(uint32_t pool); void unlock(uint32_t pool);   // the guest pool lock (recursive); a no-op in
//                                                   // the environment of a guard the title calls under
//                                                   // its own pool lock (generated-code patches)
//     uint32_t original();                          // the title's function, ctx untouched; returns r3
//     void reset_manifold(uint32_t manifold);       // sub_8296DB98(manifold), ctx restored afterwards
//     void event(Kind, const char* what, const Check&, const PoolView&, uint32_t root);
//     void count(Counter, uint32_t n);
//     FreeTracker* tracker();                       // installed tracker or null
//     FreeTracker* install(FreeTracker* fresh);     // CAS; returns the winner (takes ownership)
//     void tally(Path path, uint32_t n);            // per-path push / pop counts (summary line)
//     void peak(Peak k, uint32_t v);                // per-run maximum (relaxed atomic max)
//     bool& selfcol_reported();                     // this thread's sub_82998860 call already logged full
//     bool& alloc_checked();                        // this thread's allocate ran AllocLocked (the patch)
//   };
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <memory>

#include "phys/phys_manifold_guard.h"

namespace quest_phys {

enum Kind : int {
  kWalk1,           // sub_8297CE78 first walk: bad child
  kWalk2,           // second walk: bad child
  kRootCount,       // a walked root with +124 outside 0..130
  kOverlap,         // H1a state: walked root with +124 > 0 and 3..6 contacts (diagnostic)
  kTable0,          // walked root whose table[0] is not the root itself (diagnostic)
  kRefresh,         // sub_8296E638 entry: r3 not a manifold / count outside 0..6
  kRelease,         // sub_8296DA90 would push a bad value / overflow the stack / table[0] != root
  kAlloc,           // sub_82952FD8 would pop a bad entry
  kPush,            // sub_8293FC88 would push a bad value / overflow the stack
  kAddH1a,          // sub_8296E288 adds a contact to a root with +124 == 1 and >= 2 contacts (the write
                    // that can land on table[0]); names the writing thread / lr (diagnostic)
  kAddSelfRelease,  // sub_8296E288 with +124 > 1: releases the manifold's own entry (H1b, diagnostic)
  kDoublePush,      // an entry pushed while the tracker holds it free (diagnostic)
  kPopUnmarked,     // allocate popped an entry the tracker holds in use (diagnostic)
  kInlinePush,      // an inlined free-stack push (sub_82998860 / sub_82946028) would push a bad value /
                    // overflow the stack
  kSelfColFull,     // sub_82998860: child count at 130 with pairs left (once per call; generated-code patch)
  kSelfColOverflow, // sub_82998860: child count above 130 at the final copies (diagnostics-only mode)
  kAllocNull,       // sub_829A34A8: allocate returned 0, the title would reset manifold 0 (generated-code patch)
  kAllocUnguarded,  // sub_82952FD8 ran without its check under the title's lock (gta4_recomp.76.cpp not patched
                    // by tools/apply_generated_patches.py): its free-stack top is not checked (build error sign)
  kKinds
};
constexpr const char* kKindName[kKinds] = {"walk1",   "walk2",       "root_count",   "h1a_overlap",  "table0",
                                           "refresh", "release",     "alloc",        "push",         "add_h1a",
                                           "add_self_release", "double_push", "pop_unmarked", "inline_push",
                                           "selfcol_full", "selfcol_overflow", "alloc_null",
                                           "alloc_unguarded"};

enum Counter : int {
  kSkipWalk1,
  kSkipWalk2,
  kRootZeroed,      // walked root with a garbage +124: +124 = 0
  kRefreshReturn,   // sub_8296E638 skipped (not a pool manifold)
  kRefreshReset,    // sub_8296E638 skipped and the manifold reset (sub_8296DB98) for the caller's loop
  kReleaseChild,
  kReleaseEntry,
  kReleaseOverflow,
  kReleaseCapped,
  kReleaseSlot0,
  kReleaseNegative,
  kAllocDiscard,
  kAllocClamp,
  kPushSkipped,     // sub_8293FC88 push not done
  kInlineSelfColSkipped,  // sub_82998860 inlined push not done (bad value, full stack or double push)
  kInlineProbeSkipped,    // sub_82946028 inlined push not done (bad value, full stack or double push)
  kInlineDoubleUnconfirmed,  // an inlined push the tracker held free, but the entry was not on the free
                             // stack (a stale tracker bit): pushed as the title does (not a containment)
  kSelfColStopped,    // sub_82998860 calls that stopped taking pairs at 130 children (as sub_829C06A0 does)
  kAllocNullSkipped,  // sub_829A34A8 queries left at a null allocate (the title's no-result exit)
  kReleaseNullChild,  // release of 0 - 48 (a null table slot, e.g. the left-over loops of sub_82998860 /
                      // sub_829C06A0 have no null test): not done (also counted in release_entry)
  kWalkBound,         // sub_8297CE78 walks stopped before a child slot at or past the 130-slot table
                      // (generated-code patch at the loop's next-slot test)
  // The crashes seen here all followed double pushes on the release / push-one paths, which were
  // diagnostics only (pushed): one entry 2-3 times on the free stack, 2-3 owners. Now contained as the
  // inlined pushes are.
  kPushDoubleSkipped,     // sub_8293FC88 push not done: the free stack already holds the entry
  kReleaseDoubleSkipped,  // release pushes not done: the free stack already holds the value
  kSelfReleaseKept,       // sub_8296E288's release of its own children (lr 0x8296E2BC) did not push the
                          // live manifold's own entry (table[0] - 48 = itself; it gets the contact next)
  kDoubleUnconfirmed,     // a release / push-one double the tracker reported, but the entry was not on the
                          // free stack (a stale tracker bit): pushed as the title does
  kCounters
};
constexpr const char* kCounterName[kCounters] = {
    "skip_walk1",      "skip_walk2",    "root_zeroed",      "refresh_return", "refresh_reset",
    "release_child",   "release_entry", "release_overflow", "release_capped", "release_slot0",
    "release_negative", "alloc_discard", "alloc_clamp",     "push_skipped",   "inline_selfcol_skipped",
    "inline_probe_skipped", "inline_double_unconfirmed", "selfcol_stopped", "alloc_null_skipped",
    "release_null_child", "walk_bound",    "push_double_skipped", "release_double_skipped",
    "self_release_kept", "double_unconfirmed"};

// Per-run maxima (summary line, "| peak"): the self-collision child count at the final copies of
// sub_82998860 and the pairs its loop visited, so a device lap shows how close bodies come to 130.
enum Peak : int { kPeakSelfColChildren, kPeakSelfColPairs, kPeaks };
constexpr const char* kPeakName[kPeaks] = {"selfcol_children", "selfcol_pairs"};

// The paths that put entries on the world pool's free stack (and the one that takes them off), as
// the tracker tags each entry with the last one that touched it, and as the per-path counts of the
// summary line.
enum Path : uint8_t {
  kPathNone,           // not touched by a hooked path since the tracker was built (in use at the build)
  kPathSeed,           // on the free stack when the tracker was built
  kPathRelease,        // sub_8296DA90 (hooked)
  kPathPushOne,        // sub_8293FC88 (hooked)
  kPathInlineSelfCol,  // sub_82998860 inlined push at 0x829990B4 (generated-code patch)
  kPathInlineProbe,    // sub_82946028 inlined push at 0x82946248 (generated-code patch)
  kPathAlloc,          // popped by sub_82952FD8 (hooked)
  kPaths
};
constexpr const char* kPathName[kPaths] = {"none",           "seed",         "release", "push_one",
                                           "inline_selfcol", "inline_probe", "alloc"};
// guest addresses of the two inlined pushes (the stwx), as the generated-code patch passes them
constexpr uint32_t kSiteInlineSelfCol = 0x829990B4u, kSiteInlineProbe = 0x82946248u;
// sub_8293FC88's own push (its stwx), wrapped the same way (PHYS-2): the check runs under the title's
// pool lock (PushOne below); the patch passes this literal as its site
constexpr uint32_t kSitePushOne = 0x8293FCC4u;
// sub_8296E288 (add a contact): the return address of its release call (`addi r4,r31,-48` / bl
// sub_8296DA90 when +124 > 1). It releases the children of the manifold it then adds the contact to,
// and the title's release pushes table[0] - 48 too: the manifold's own entry, while it lives on (H1b).
// Release() below keeps that entry off the stack.
constexpr uint32_t kSiteAddContactRelease = 0x8296E2BCu;
// sub_829A34A8: the return address of its allocate call (the null test sits right after it)
constexpr uint32_t kSiteAllocNull = 0x829A3558u;
// sub_82998860: the pair-loop top (bound) and the final copies (peak), the lr of their log lines
constexpr uint32_t kSiteSelfColLoop = 0x829989D0u, kSiteSelfColCopies = 0x829992B8u;

// ---- free-entry tracker (diagnostic) -----------------------------------------------------------
// One bit per pool entry: set = on the free stack. Built once per pool from stack[0..free) under the
// pool lock; every hooked push sets the bit (before the push), every pop clears it (after allocate
// returned it). Lock-free (atomic bit ops). A push already marked by another thread but not yet done
// while the tracker is built leaves that entry's bit clear (its pop then logs pop_unmarked, and a
// double push of it until then goes unseen): possible only at the first hooked call per pool. An
// entry pushed by a path that is not hooked shows up the same way (pop_unmarked).
// Each entry also keeps a 1-byte tag: the last hooked path that pushed or popped it (Path), so a
// pop_unmarked / double_push line names where the entry came from.
struct Mark {
  bool was_free = false;  // MarkFree: a double push; MarkUsed: the expected case
  Path last = kPathNone;  // the tag before this operation
};

class FreeTracker {
 public:
  explicit FreeTracker(const PoolView& p)
      : pool_(p.pool), base_(p.base), capacity_(p.capacity), words_((p.capacity + 31) / 32),
        bits_(new std::atomic<uint32_t>[words_]), tags_(new std::atomic<uint8_t>[p.capacity]) {
    for (uint32_t i = 0; i < words_; ++i) bits_[i].store(0, std::memory_order_relaxed);
    for (uint32_t i = 0; i < capacity_; ++i) tags_[i].store(kPathNone, std::memory_order_relaxed);
  }
  bool Matches(const PoolView& p) const {
    return p.valid && p.pool == pool_ && p.base == base_ && p.capacity == capacity_;
  }
  bool SamePool(const FreeTracker& o) const {
    return o.pool_ == pool_ && o.base_ == base_ && o.capacity_ == capacity_;
  }
  // index of a pool entry, -1 otherwise
  int64_t Index(uint32_t entry) const {
    if (entry < base_) return -1;
    const uint32_t d = entry - base_;
    if (d % kEntrySize) return -1;
    const uint32_t i = d / kEntrySize;
    return i < capacity_ ? int64_t(i) : -1;
  }
  // was_free: the entry already was free (a double push). Not a pool entry: nothing marked.
  Mark MarkFree(uint32_t entry, Path by) {
    const int64_t i = Index(entry);
    if (i < 0) return Mark{};
    const uint32_t bit = 1u << (uint32_t(i) & 31);
    Mark r;
    r.last = Path(tags_[uint32_t(i)].exchange(by, std::memory_order_relaxed));
#if PHYS_MUTANT == 24
    bits_[uint32_t(i) >> 5].fetch_or(bit, std::memory_order_relaxed);
#else
    r.was_free = bits_[uint32_t(i) >> 5].fetch_or(bit, std::memory_order_relaxed) & bit;
#endif
    return r;
  }
  // was_free: the entry was free (the expected case for a pop). Not a pool entry: was_free = true.
  Mark MarkUsed(uint32_t entry) {
    const int64_t i = Index(entry);
    if (i < 0) return Mark{true, kPathNone};
    const uint32_t bit = 1u << (uint32_t(i) & 31);
    Mark r;
#if PHYS_MUTANT == 31
    r.last = Path(tags_[uint32_t(i)].load(std::memory_order_relaxed));
#else
    r.last = Path(tags_[uint32_t(i)].exchange(kPathAlloc, std::memory_order_relaxed));
#endif
    r.was_free = bits_[uint32_t(i) >> 5].fetch_and(~bit, std::memory_order_relaxed) & bit;
    return r;
  }
  // the bit alone (no tag change). Not a pool entry: false.
  bool IsFree(uint32_t entry) const {
    const int64_t i = Index(entry);
    if (i < 0) return false;
    return bits_[uint32_t(i) >> 5].load(std::memory_order_relaxed) & (1u << (uint32_t(i) & 31));
  }

 private:
  uint32_t pool_, base_, capacity_, words_;
  std::unique_ptr<std::atomic<uint32_t>[]> bits_;
  std::unique_ptr<std::atomic<uint8_t>[]> tags_;
};

template <class Env>
FreeTracker* EnsureTracker(Env& e, const PoolView& seen) {
  if (!seen.valid) return nullptr;
  FreeTracker* t = e.tracker();
  if (t && t->Matches(seen)) return t;
  // only the world's pool (every call site passes it); another pool never rebuilds the tracker
  if (e.world_pool().pool != seen.pool) return nullptr;
  auto& m = e.mem();
  e.lock(seen.pool);
  const PoolView p = e.pool(seen.pool);
  FreeTracker* fresh = nullptr;
  uint32_t seeded = 0;  // distinct pool entries marked free by the build (the summary's paths seed=)
  if (p.valid) {
    fresh = new FreeTracker(p);
    uint32_t free = m.Load32(p.pool + kPoolFree);
    if (free > p.capacity) free = p.capacity;
    const uint32_t stack = m.Load32(p.pool + kPoolStack);
    for (uint32_t i = 0; i < free; ++i) {
      const uint32_t entry = m.Load32(stack + 4u * i);
      if (fresh->MarkFree(entry, kPathSeed).was_free) {
        e.event(kDoublePush, "free stack holds an entry twice", Check{Reason::kOk, entry, int32_t(i)}, p, 0);
      } else if (fresh->Index(entry) >= 0) {
        ++seeded;
      }
    }
  }
  e.unlock(seen.pool);
  if (!fresh) return nullptr;
  [[maybe_unused]] const uintptr_t mine = reinterpret_cast<uintptr_t>(fresh);
  FreeTracker* const winner = e.install(fresh);  // (fresh is deleted when another thread won)
#if PHYS_MUTANT == 35
  seeded = 0;
#endif
#if PHYS_MUTANT == 47
  e.tally(kPathSeed, seeded);
#else
  if (reinterpret_cast<uintptr_t>(winner) == mine) e.tally(kPathSeed, seeded);  // once per tracker
#endif
  return winner;
}

// Under the pool lock: does stack[0..free) hold the entry? (an unreadable stack: false)
template <class Mem>
bool StackHolds(const Mem& m, const PoolView& p, uint32_t entry) {
  if (!p.valid) return false;
  uint32_t free = m.Load32(p.pool + kPoolFree);
  if (free > p.capacity) free = p.capacity;
  if (!free) return false;
  const uint32_t stack = m.Load32(p.pool + kPoolStack);
  if (!m.Readable(stack, 4u * free)) return false;
  for (uint32_t i = 0; i < free; ++i) {
    if (m.Load32(stack + 4u * i) == entry) return true;
  }
  return false;
}

// The double_push line: which path pushes now, which hooked path touched the entry last, the root
// (manifold) whose table held the entry (0 = not known: sub_8293FC88), and an optional note.
template <class Env>
void DoublePushEvent(Env& e, Path by, const Mark& mark, const PoolView& p, uint32_t entry, int32_t slot,
                     uint32_t root, const char* note = nullptr) {
  char what[160];
  std::snprintf(what, sizeof(what), "push by %s of an entry already free (last hooked: %s)%s%s", kPathName[by],
                kPathName[mark.last < kPaths ? mark.last : kPathNone], note ? " " : "", note ? note : "");
  e.event(kDoublePush, what, Check{Reason::kOk, entry, slot}, p, root);
}

// Marks an entry a hooked path is about to push (before the push); true = it already was free.
template <class Env>
bool TrackPush(Env& e, FreeTracker* t, const PoolView& p, uint32_t entry, int32_t slot, Path by,
               uint32_t root = 0) {
  if (!t) return false;
  const Mark mark = t->MarkFree(entry, by);
  if (mark.was_free) DoublePushEvent(e, by, mark, p, entry, slot, root);
  return mark.was_free;
}

// After allocate returned. The pop_unmarked line names the last hooked path that touched the entry
// (alloc = it was handed out by a hooked allocate and came back by an unhooked push; none = in use
// when the tracker was built) and, as its root, the popped manifold: allocate's reset (sub_8296DB98)
// leaves +52 / +56 / +100 / +108 and the old child table of its previous life.
template <class Env>
void TrackPop(Env& e, FreeTracker* t, const PoolView& p, uint32_t manifold) {
  if (!manifold) return;
  e.tally(kPathAlloc, 1);
  if (!t || manifold < kEntryHeader) return;
  const Mark mark = t->MarkUsed(manifold - kEntryHeader);
  if (!mark.was_free) {
    char what[80];
    std::snprintf(what, sizeof(what), "popped an entry not marked free (last hooked: %s)",
                  kPathName[mark.last < kPaths ? mark.last : kPathNone]);
    e.event(kPopUnmarked, what, Check{Reason::kOk, manifold - kEntryHeader, -1}, p, manifold);
  }
}

// ---- sub_8297CE78 child walks -------------------------------------------------------------------
// root = the table base (r11 = entry + 48), index = the table slot. True = use the child as today.
// state: what the stale-child guard of glue/.../android_stale_object_guard.cpp already found for the
// child (it calls this for every live child, and at slot 0 for every child, so the root's +124 is
// checked at slot 0 before any early return): kChildNull = the title's own null child (walk 1: true
// after the root check), kChildStale = the stale guard's path (false after the root check; the stale
// guard logged and counted it).
enum ChildState : int { kChildLive = 0, kChildNull = 1, kChildStale = 2 };

template <class Env>
bool WalkChild(Env& e, uint32_t child, uint32_t root, uint32_t index, int walk, ChildState state = kChildLive) {
#if PHYS_MUTANT == 63
  if (state != kChildLive) return state == kChildNull;  // the integration without the bound
#endif
  auto& m = e.mem();
  const PoolView p = e.world_pool();
  const Counter skip = walk == 1 ? kSkipWalk1 : kSkipWalk2;
  if (index == 0 && root && root >= kEntryHeader && EntryReason(m, p, root - kEntryHeader) == Reason::kOk) {
    const Check rc = RootOk(m, root);
    if (!rc.ok()) {
      e.event(kRootCount, "walked root", rc, p, root);
      if (e.contain()) {
        // the walks re-read +124 every step: 0 ends this walk; walk 2 then takes the root itself
#if PHYS_MUTANT != 23
        m.Store32(root + kChildCount, 0);
#endif
        e.count(kRootZeroed, 1);
        e.count(skip, 1);
        return false;
      }
#if PHYS_MUTANT == 68
    } else if (walk == 1) {
#else
    } else if (walk == 1 && state == kChildLive) {
#endif
      // the state diagnostics once per frame (walk 2 sees the same roots), for a live slot-0 child only
      // (for a null / stale child at slot 0 its table0 line would only repeat what the stale guard
      // logged)
      const RootObservation o = ObserveRoot(m, root);
      if (o.overlap) e.event(kOverlap, "root with 3..6 contacts and children", Check{Reason::kOk, o.contacts}, p, root);
      if (o.table0_not_root) e.event(kTable0, "table[0] is not the root", Check{Reason::kOk, o.table0}, p, root);
    }
  }
  if (state == kChildNull) return true;
  if (state == kChildStale) return false;
  Check c = ChildOk(m, p, child);
  if (c.ok()) return true;
  c.index = int32_t(index);
  e.event(walk == 1 ? kWalk1 : kWalk2, "child", c, p, root);
  if (!e.contain()) return true;
  e.count(skip, 1);
  return false;
}

// The walks' next-slot test (generated-code patch at the `+124 - 1` compare of both loops, before the
// index is incremented): the patch calls this only when the next slot index is at or past
// kTableCapacity - which a root with +124 <= 130 never reaches (healthy: one compare, no call). The
// title's own next step would load table[next] (and table[next] again) past the 130-slot table before
// any guard sees the child: the root's +124 was changed after slot 0 checked it, or the
// diagnostics-only mode let a garbage +124 through. True (contain) = leave this root's walk by the
// title's own path (on to the next root), +124 zeroed when it is still above 130, as at slot 0;
// false = the title goes on (diagnostics-only mode: it reads past the table as before).
template <class Env>
bool WalkBound(Env& e, uint32_t root, uint32_t next_index, int walk) {
#if PHYS_MUTANT == 65
  if (next_index <= kTableCapacity) return false;
#else
  if (next_index < kTableCapacity) return false;  // (the patch tests this before the call)
#endif
  auto& m = e.mem();
  const PoolView p = e.world_pool();
  const bool entry = root && root >= kEntryHeader && EntryReason(m, p, root - kEntryHeader) == Reason::kOk;
  Check rc = entry ? RootOk(m, root) : Check{Reason::kChildCount, 0, -1};
  if (rc.ok()) rc = Check{Reason::kChildCount, m.Load32(root + kChildCount), -1};  // (changed again since)
  rc.index = int32_t(next_index);
  e.event(kRootCount, walk == 1 ? "walk 1 at the end of the 130-slot table" : "walk 2 at the end of the 130-slot table",
          rc, p, entry ? root : 0);
#if PHYS_MUTANT == 66
  if (true) {
#else
  if (e.contain()) {
#endif
#if PHYS_MUTANT == 64
    return false;
#endif
#if PHYS_MUTANT == 69
    if (!entry) return false;
#endif
#if PHYS_MUTANT == 73
    if (entry) {
#else
    if (entry && !RootOk(m, root).ok()) {
#endif
      m.Store32(root + kChildCount, 0);
      e.count(kRootZeroed, 1);
    }
    e.count(kWalkBound, 1);
    return true;
  }
  return false;
}

// ---- sub_8296E638 (refresh contact points; r3 manifold) ----------------------------------------
// After it returns, sub_8297CE78 runs its own loop over the same manifold's +1184 contacts (writes
// contact+165/166, appends to two per-frame arrays sized 6 x in-use): skipping alone does not contain
// a bad count. For a pool manifold with a bad count the guard resets it (sub_8296DB98: +1184 = 0,
// +1188 = -1, as the title's own bail-out loc_8296E7C0 does). A pointer that is not a pool manifold
// can only be skipped (the caller's loop then reads through it as before).
template <class Env>
void Refresh(Env& e, uint32_t manifold) {
  auto& m = e.mem();
  const PoolView p = e.world_pool();
  const Check c = ChildOk(m, p, manifold);
  if (c.ok()) {
    e.original();
    return;
  }
  e.event(kRefresh, "manifold", c, p, manifold);
  if (!e.contain()) {
    e.original();
    return;
  }
#if PHYS_MUTANT != 21
  if (c.reason == Reason::kContactCount) {
    e.reset_manifold(manifold);
    e.count(kRefreshReset, 1);
    return;
  }
#endif
  e.count(kRefreshReturn, 1);
}

// ---- sub_8296DA90 (pool release: r3 pool, r4 entry) --------------------------------------------
// What the original sub_8296DA90 pushes: +124 == 0 the entry, +124 < 0 nothing, otherwise table[i] - 48
// for i < +124. Read at most 130 table slots (all inside the entry; the original reads at least as
// many): only a garbage +124 the diagnostics-only mode lets through has more, those pushes stay unmarked.
// Not a pool entry (only the diagnostics-only slow path gets one): nothing read through it.
// Returns how many of those pushes the tracker already held free (double pushes).
template <class Env>
uint32_t TrackRelease(Env& e, FreeTracker* t, const PoolView& p, uint32_t entry) {
  if (!t) return 0;
#if PHYS_MUTANT != 46
  if (t->Index(entry) < 0) return 0;
#endif
  auto& m = e.mem();
  const uint32_t root = entry + kEntryHeader;
  const int32_t n = int32_t(m.Load32(entry + kEntryHeader + kChildCount));
  uint32_t doubles = 0;
  if (n <= 0) {
    if (n == 0) {
      doubles += TrackPush(e, t, p, entry, -1, kPathRelease, root);
#if PHYS_MUTANT != 41
      e.tally(kPathRelease, 1);
#endif
    }
    return doubles;
  }
#if PHYS_MUTANT == 33
  const int32_t limit = n;
#else
  const int32_t limit = n < int32_t(kTableCapacity) ? n : int32_t(kTableCapacity);
#endif
  for (int32_t i = 0; i < limit; ++i) {
    doubles += TrackPush(e, t, p, m.Load32(entry + kEntryHeader + kTable + 4u * uint32_t(i)) - kEntryHeader, i,
                         kPathRelease, root);
  }
#if PHYS_MUTANT != 42
  e.tally(kPathRelease, uint32_t(n));
#endif
  return doubles;
}

// Called by a generated-code patch in sub_8296DA90 itself, right after the title took its pool lock
// and before its first read of the entry (the check used to run in a function hook before the title's
// lock, so another thread's push between check and release could fill the stack the check had found room
// in). Check, tracker marks and the contained release all run under the title's lock; nothing is read
// twice. True = the title releases as today; false = the guard did the contained release here (or
// nothing), the title goes straight to its unlock.
// Healthy: ReleaseCheck's loads, the tracker marks, one per-path count; nothing written.
//
// Double pushes (contain only; diagnostics-only mode as before):
//   - lr == kSiteAddContactRelease (sub_8296E288 drops the children of the manifold it adds a contact to,
//     +124 > 1): the release is done here without the manifold's own entry (slot 0 = itself, and any
//     other slot that names it): its children go to the free stack, +124 = 0, the manifold lives on
//     owned once (self_release_kept). The title pushes its own entry there and keeps writing contacts
//     into it - one entry, two owners as soon as an allocate pops it.
//   - a push the tracker already holds free (double_push) is not done when the free stack really holds
//     the value (scan of stack[0..free) under the title's lock, on that event only; also a value that
//     appears twice in one table): release_double_skipped. Not on the stack (a stale tracker bit): pushed
//     as the title does, double_unconfirmed.
//   Healthy path unchanged: no double, another caller - TrackRelease's marks, the title releases.
template <class Env>
bool Release(Env& e, uint32_t pool, uint32_t entry, uint32_t lr = 0) {
  auto& m = e.mem();
  const PoolView locked = e.pool(pool);
#if PHYS_MUTANT == 72
  FreeTracker* t = e.tracker();
#else
  FreeTracker* t = EnsureTracker(e, locked);  // (under the title's lock: Env::lock is a no-op here)
#endif
  // the veto of the contained releases below: the own entry of a manifold that lives on, then a value
  // the free stack already holds - scanned only when the tracker holds the value free (no tracker: always),
  // re-scanned per push, so a duplicate inside one table is caught too (its first push set the bit)
#if PHYS_MUTANT == 74
  (void)lr;
  const bool keep_self = false;
#else
  const bool keep_self = lr == kSiteAddContactRelease && e.contain();
#endif
  uint32_t kept = 0, held = 0;
  auto veto = [&](uint32_t v) {
    if (keep_self && v == entry) {
      ++kept;
      return true;
    }
#if PHYS_MUTANT == 75
    return false;
#else
    if ((!t || t->IsFree(v)) && StackHolds(m, locked, v)) {
      ++held;
      return true;
    }
    return false;
#endif
  };
  auto count_vetoes = [&] {
    e.count(kSelfReleaseKept, kept);
    e.count(kReleaseDoubleSkipped, held);
  };
  const Check c = ReleaseCheck(m, locked, entry);
  bool run = false;
  if (c.ok() && keep_self) {
    // sub_8296E288's own-children release: marks only what is pushed (the own entry stays in use)
    const ReleaseStats s = ContainedRelease(m, locked, entry, [&](uint32_t v) { TrackPush(e, t, locked, v, -1, kPathRelease); }, veto);
    e.tally(kPathRelease, s.pushed);
    count_vetoes();
  } else if (c.ok()) {
#if PHYS_MUTANT != 45
    const uint32_t doubles = TrackRelease(e, t, locked, entry);
#else
    const uint32_t doubles = 0;
#endif
    if (doubles && e.contain()) {
      // (TrackRelease marked every value already: the vetoed ones are on the stack, the rest pushed now)
      ContainedRelease(m, locked, entry, NoPushHook{}, veto);
      count_vetoes();
      if (doubles > held) e.count(kDoubleUnconfirmed, doubles - held);
    } else {
      run = true;
    }
  } else {
    const uint32_t root = FreeEntryOk(m, locked, entry).ok() ? entry + kEntryHeader : 0;
    e.event(kRelease, "release", c, locked, root);
    if (e.contain()) {
      const ReleaseStats s =
          ContainedRelease(m, locked, entry, [&](uint32_t v) {
#if PHYS_MUTANT == 71
            (void)v;
#else
            TrackPush(e, t, locked, v, -1, kPathRelease);
#endif
          }, veto);
      count_vetoes();
      e.tally(kPathRelease, s.pushed);
      e.count(kReleaseChild, s.skipped_children);
      e.count(kReleaseEntry, s.skipped_entry);
      e.count(kReleaseOverflow, s.overflow);
      e.count(kReleaseCapped, s.capped);
      e.count(kReleaseSlot0, s.slot0_replaced);
      e.count(kReleaseNegative, s.negative);
#if PHYS_MUTANT != 55
      // a null table slot released as child - 48 (the left-over loops of sub_82998860 at 0x829992A4
      // and sub_829C06A0 have no null test): FreeEntryOk refused it, nothing was read or pushed
      if (entry == 0u - kEntryHeader) e.count(kReleaseNullChild, 1);
#endif
#if PHYS_MUTANT == 25
      run = true;  // the title's own release after the contained one
#endif
    } else {
      // diagnostics only: the original pushes what TrackRelease models (unmarked, its pushes would
      // later read as pop_unmarked of an unhooked path)
#if PHYS_MUTANT != 29
      TrackRelease(e, t, locked, entry);
#endif
      run = true;
    }
  }
  return run;
}

// ---- sub_82952FD8 (pool allocate: r3 pool, r4 force) -------------------------------------------
// AllocLocked: called by a generated-code patch in sub_82952FD8 itself, right after the title took its
// pool lock and before it reads the free count / reserve / stack top (the check used to run in the
// function hook before the title's lock, so another allocate between check and pop could leave the
// title popping an entry nobody had checked). The check and the discard / clamp of a bad top run in
// the same critical section as the pop: the entry checked is the entry the title pops. Healthy: the
// pool header, the free count and the top read; nothing written.
template <class Env>
void AllocLocked(Env& e, uint32_t pool) {
  e.alloc_checked() = true;  // (the hook's sign that the patch ran: Alloc below)
#if PHYS_MUTANT == 61
  return;  // no check under the title's lock (the patch without its check)
#endif
  auto& m = e.mem();
  const PoolView locked = e.pool(pool);
  const Check c = AllocCheck(m, locked);
  if (c.ok()) return;
  e.event(kAlloc, "free-stack top", c, locked, 0);
#if PHYS_MUTANT == 70
  if (true) {
#else
  if (e.contain()) {
#endif
    const AllocStats s = ContainedAllocPrepare(m, locked);
    e.count(kAllocDiscard, s.discarded);
    e.count(kAllocClamp, s.clamped);
  }
}

// The function hook (strong sub_82952FD8): the tracker (built under the pool lock on the first call),
// the title's allocate (its lock, AllocLocked, its pop), the tracker mark of what it returned. The
// containment lives only in the generated-code patch: a title allocate that returns without having run
// AllocLocked on this thread (gta4_recomp.76.cpp regenerated without tools/apply_generated_patches.py)
// raises alloc_unguarded on every call, so a build without the patch shows on the summary line.
template <class Env>
void Alloc(Env& e, uint32_t pool) {
  const PoolView p = e.pool(pool);
  FreeTracker* t = EnsureTracker(e, p);
  bool& checked = e.alloc_checked();
  checked = false;
  const uint32_t got = e.original();
#if PHYS_MUTANT != 67
  if (!checked) {
    e.event(kAllocUnguarded,
            "allocate ran without its check under the title's lock (gta4_recomp.76.cpp not patched by "
            "tools/apply_generated_patches.py?): its free-stack top is NOT checked",
            Check{}, p, 0);
  }
#endif
  TrackPop(e, t, p, got);
}

// ---- sub_8293FC88 (push one manifold: r3 pool, r4 manifold; pushes r4 - 48 under the lock) -------
// Called by sub_829C06A0 (composite collider, worker threads) for children of a replaced table.
template <class Env>
Check PushCheck(Env& e, const PoolView& p, uint32_t manifold) {
  auto& m = e.mem();
  const Reason r = SlotEntryReason(m, p, manifold);
  if (r != Reason::kOk) return Check{r, manifold, -1};
#if PHYS_MUTANT != 62
  if (p.valid) {
    const uint32_t free = m.Load32(p.pool + kPoolFree);
    if (free >= p.capacity) return Check{Reason::kStackFull, free, -1};
  }
#endif
  return Check{};
}

// Called by a generated-code patch in sub_8293FC88 itself (its stwx + free++ wrapped as the inlined
// pushes are, GTA4_PhysInlinePush with site kSitePushOne), after the title took its pool lock (the room
// test used to run in a function hook before the title's lock, so another push in between could fill the
// stack). True = the title pushes manifold - 48 as today; false = it skips the push (the unlock runs
// either way). A double push stays diagnostics only on this path (the tracker line; the push is done),
// unlike the inlined pushes; a double push the free stack confirms is skipped too (contain). Healthy:
// the pool header and free count loads, the tracker mark, one per-path count; nothing written to guest
// memory.
template <class Env>
bool PushOne(Env& e, uint32_t pool, uint32_t manifold) {
  const PoolView locked = e.pool(pool);
  FreeTracker* t = EnsureTracker(e, locked);  // (under the title's lock: Env::lock is a no-op here)
  const Check c = PushCheck(e, locked, manifold);
  if (c.ok()) {
    const uint32_t entry = manifold - kEntryHeader;
    const Mark mark = t ? t->MarkFree(entry, kPathPushOne) : Mark{};
    if (mark.was_free) {
      // contained as the inlined pushes are
      const bool held = StackHolds(e.mem(), locked, entry);
      DoublePushEvent(e, kPathPushOne, mark, locked, entry, -1, 0,
                      held ? "(on the free stack)" : "(NOT on the free stack: stale tracker bit, pushed)");
#if PHYS_MUTANT == 76
      if (false) {
#else
      if (held && e.contain()) {
#endif
        e.count(kPushDoubleSkipped, 1);  // a second push = one entry, two owners
        return false;
      }
      if (!held) e.count(kDoubleUnconfirmed, 1);
    }
#if PHYS_MUTANT != 43
    e.tally(kPathPushOne, 1);
#endif
    return true;
  }
  e.event(kPush, "push", c, locked, 0);
#if PHYS_MUTANT == 22
  return true;
#else
  if (e.contain()) {
    e.count(kPushSkipped, 1);
    return false;
  }
  // diagnostics only: the title pushes manifold - 48 (marked when it is a pool entry)
#if PHYS_MUTANT != 30
  if (manifold >= kEntryHeader) TrackPush(e, t, locked, manifold - kEntryHeader, -1, kPathPushOne);
#endif
  e.tally(kPathPushOne, 1);
  return true;
#endif
}

// ---- inlined free-stack pushes (generated-code patch, tools/apply_generated_patches.py) ------------
// Two functions push to the world pool's free stack with their own inlined copy of sub_8293FC88 (lock
// pool+12, stack[free] = manifold - 48, free++, unlock), which no function hook sees:
//   sub_82998860 at 0x829990B4 (gta4_recomp.79.cpp): an obsolete old child of a self-collision root,
//   sub_82946028 at 0x82946248 (gta4_recomp.75.cpp): each child 1..+124-1 of a probe's root.
// The patch calls this after the title took the pool lock and before its stwx; true = the title does
// its push (stwx + free++), false = it skips them (the unlock runs either way). Runs under the title's
// lock, so it takes none (Env::lock of the patch environment does nothing). Healthy: the pool header
// loads, PushCheck, the tracker mark, one counter; nothing written to guest memory.
// A push the tracker holds double is skipped (contain) only when the free stack really holds the
// entry (scan of stack[0..free) under the title's lock, only on that event): a stale tracker bit
// (e.g. the title's own release race, an unlocked +124 read) then never leaks a pool entry, it is
// pushed as today and counted inline_double_unconfirmed.
template <class Env>
bool InlinePush(Env& e, uint32_t pool, uint32_t manifold, uint32_t root, Path by) {
  const PoolView p = e.pool(pool);
#if PHYS_MUTANT == 38
  FreeTracker* t = e.tracker();
  if (t && !t->Matches(p)) t = nullptr;
#else
  FreeTracker* t = EnsureTracker(e, p);
#endif
  const Counter skipped = by == kPathInlineSelfCol ? kInlineSelfColSkipped : kInlineProbeSkipped;
  const Check c = PushCheck(e, p, manifold);
  if (c.ok()) {
    const uint32_t entry = manifold - kEntryHeader;
#if PHYS_MUTANT == 27
    const Mark mark{};
#else
    const Mark mark = t ? t->MarkFree(entry, by) : Mark{};
#endif
    if (mark.was_free) {
#if PHYS_MUTANT == 37
      const bool held = true;
#else
      const bool held = StackHolds(e.mem(), p, entry);
#endif
#if PHYS_MUTANT == 36
      DoublePushEvent(e, by, mark, p, entry, -1, 0, held ? "(on the free stack)" : "(NOT on the free stack: stale tracker bit, pushed)");
#else
      DoublePushEvent(e, by, mark, p, entry, -1, root,
                      held ? "(on the free stack)" : "(NOT on the free stack: stale tracker bit, pushed)");
#endif
#if PHYS_MUTANT == 28
      if (false) {
#else
      if (held && e.contain()) {
#endif
        e.count(skipped, 1);  // already on the free stack: a second push = one entry, two owners
#if PHYS_MUTANT == 44
        e.tally(by, 1);
#endif
        return false;
      }
      if (!held) e.count(kInlineDoubleUnconfirmed, 1);
    }
#if PHYS_MUTANT != 34
    e.tally(by, 1);
#endif
    return true;
  }
  char what[48];
  std::snprintf(what, sizeof(what), "push by %s", kPathName[by]);
  e.event(kInlinePush, what, c, p, root);
#if PHYS_MUTANT == 26
  if (true) {
#elif PHYS_MUTANT == 32
  if (false) {
#else
  if (!e.contain()) {
#endif
#if PHYS_MUTANT != 39
    if (manifold >= kEntryHeader) TrackPush(e, t, p, manifold - kEntryHeader, -1, by, root);
#endif
#if PHYS_MUTANT != 40
    e.tally(by, 1);
#endif
    return true;
  }
  e.count(skipped, 1);
  return false;
}

// ---- sub_82998860 self-collision child-table bound (generated-code patch) ------------------------
// The patch at the pair-loop top (loc_829989D0) calls this only when the child count (r1+84) has
// reached kSelfColBound (130): the healthy path is one frame load and a compare in the generated code.
// True = leave the pair loop by the title's own exit for the end of the list (loc_82999274: the
// left-over old children are released, the final copies write count = 130), which is what
// sub_829C06A0 does at its own `cmpwi r11,130`: nothing was allocated for the pair, nothing leaks, the
// remaining pairs get no manifold this frame. False = the title goes on (diagnostics-only mode: it
// overflows as before; or the list really ends here, so the title leaves the loop itself).
// One selfcol_full event per call of sub_82998860 (selfcol_reported, re-armed by SelfColDone).
template <class Env>
bool SelfColFull(Env& e, uint32_t root, uint32_t collider, uint32_t count, uint32_t pair_index) {
  if (int32_t(count) < int32_t(kSelfColBound)) return false;  // (the patch tests this before the call)
  auto& m = e.mem();
  const SelfColPair pair = SelfColPairAt(m, collider, pair_index);
#if PHYS_MUTANT == 57
  if (!pair.listed) return false;  // an unreadable B (or A) must not let the count pass 130
#elif PHYS_MUTANT != 49
  // The title's own end of the list (past the length, A == -1): nothing would be lost, no report.
  // Anything else stops, also when the guard cannot read the collider, A or B (a false
  // "unreadable" must not let the count pass 130 silently).
  if (pair.end) return false;
#endif
  bool& reported = e.selfcol_reported();
#if PHYS_MUTANT == 50
  reported = false;
#endif
  if (!reported) {
    reported = true;
    char what[256];
#if PHYS_MUTANT == 59
    const uint32_t key_mask = 0xFFFFu;
#else
    const uint32_t key_mask = 0xFFu;  // the title's key: (part & 0xFF)
#endif
    std::snprintf(what, sizeof(what),
                  "self-collision child table full with pairs left: pair %u = parts %d/%d (keys %02X/%02X)%s, "
                  "%u pairs listed, collider %08X",
                  unsigned(pair_index), int(pair.a), int(pair.b), unsigned(pair.a) & key_mask,
                  unsigned(pair.b) & key_mask,
                  pair.listed ? "" : (pair.b_unreadable ? " [B unreadable]" : " [collider or A unreadable]"),
                  unsigned(SelfColPairsListed(m, collider)), unsigned(collider));
    e.event(kSelfColFull, what, Check{Reason::kChildCount, count, int32_t(pair_index)}, e.world_pool(), root);
  }
#if PHYS_MUTANT == 48
  if (true) {
#else
  if (e.contain()) {
#endif
    e.count(kSelfColStopped, 1);
    return true;
  }
  return false;
}

// The patch before the final copies (loc_829992B8, r30 = the new count, r1+88 = pairs visited):
// per-run maxima (two relaxed atomic max), re-arm the once-per-call report, and an event when the
// count is above 130 (only the diagnostics-only mode lets it get there). Writes no guest memory.
template <class Env>
void SelfColDone(Env& e, [[maybe_unused]] uint32_t root, [[maybe_unused]] uint32_t collider, uint32_t count,
                 uint32_t pairs_seen) {
#if PHYS_MUTANT != 51
  e.peak(kPeakSelfColChildren, count);
#endif
  e.peak(kPeakSelfColPairs, pairs_seen);
  bool& reported = e.selfcol_reported();
#if PHYS_MUTANT == 56
  (void)reported;
#else
  if (reported) reported = false;
#endif
#if PHYS_MUTANT != 52
  if (int32_t(count) > int32_t(kTableCapacity)) {
    char what[160];
    std::snprintf(what, sizeof(what),
                  "self-collision child count above the 130-slot table: the copies write %u bytes from +648 "
                  "(collider %08X, %u pairs visited)",
                  unsigned(count) * 4u, unsigned(collider), unsigned(pairs_seen));
#if PHYS_MUTANT == 60
    e.event(kSelfColOverflow, what, Check{Reason::kChildCount, count, -1}, e.world_pool(), 0);
#else
    e.event(kSelfColOverflow, what, Check{Reason::kChildCount, count, -1}, e.world_pool(), root);
#endif
  }
#endif
}

// ---- sub_829A34A8 null allocate (generated-code patch) ---------------------------------------------
// The only allocate caller without a null test: it passes the result straight to sub_8296DB98 (reset,
// first store at +1184 = guest 0x4A0) and uses it as a manifold. The patch calls this only when the
// result is 0: the free stack was empty, or (a non-forced allocate) the free count was at or below
// the pool's reserve (+72). True = the title's exit for a query without result (loc_829A3840: r3 = 0,
// as after its own -1 test); false = the title goes on.
template <class Env>
bool AllocNull(Env& e) {
  e.event(kAllocNull,
          "allocate returned 0 (free stack empty, or free <= reserve +72 on a non-forced call): the title "
          "would reset manifold 0",
          Check{Reason::kNull, 0, -1}, e.world_pool(), 0);
#if PHYS_MUTANT == 53
  if (false) {
#elif PHYS_MUTANT == 54
  if (true) {
#else
  if (e.contain()) {
#endif
    e.count(kAllocNullSkipped, 1);
    return true;
  }
  return false;
}

// ---- sub_8296E288 (add a contact: r3 manifold, r4 contact) -------------------------------------
// Diagnostic only: the two writes that can turn a composite root's table into garbage, with the
// calling thread / lr. +124 > 1: the title releases the manifold's own entry first (H1b: table[0] is
// the manifold itself, so its live entry goes onto the free stack). +124 == 1 and >= 2 contacts: the
// new contact (index >= 2, or a replaced one) can cover table[0] at +648 (H1a).
template <class Env>
void AddContact(Env& e, uint32_t manifold) {
  auto& m = e.mem();
  const PoolView p = e.world_pool();
  if (SlotEntryReason(m, p, manifold) == Reason::kOk) {
    const int32_t n = int32_t(m.Load32(manifold + kChildCount));
    const uint32_t contacts = m.Load32(manifold + kContactCount);
    if (n > 1) {
      const bool self = m.Load32(manifold + kTable) == manifold;
      e.event(kAddSelfRelease, self ? "releases its own entry (table[0] = self)" : "releases its own entry",
              Check{Reason::kOk, uint32_t(n)}, p, manifold);
    } else if (n == 1 && int32_t(contacts) >= 2) {
      e.event(kAddH1a, "contact write over the child table", Check{Reason::kOk, contacts}, p, manifold);
    }
  }
  e.original();
}

}  // namespace quest_phys
