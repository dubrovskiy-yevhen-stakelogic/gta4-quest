// Validity predicates for the title's physics contact manifolds and their pool. Pure, std-only; guest
// memory is reached through a reader so the host tests (quest/phys/tests) can fake it:
//
//   struct Mem {
//     uint32_t Load32(uint32_t address) const;    // big-endian guest word
//     uint16_t Load16(uint32_t address) const;
//     void Store32(uint32_t address, uint32_t v);  // only the Contained* functions write
//     bool Readable(uint32_t address, uint32_t bytes) const;
//   };
//
// Layout (offsets read from the generated code; "manifold" is an inference from the shape, Bullet's
// btPersistentManifold):
//   pool object (76 bytes, new(76) in sub_82955838, built by sub_829CB7B8(pool, n), kept at world+12,
//   world = *(0x831CD9C0)):
//     +0  entries base (block from new(n * 1248 + 16), + 16)     +4  free stack (n words)
//     +8  free count (n after construction)                      +12 critical section (sub_8285FF50)
//     +44 in-use tree (sub_8297CE78 walks it)                    +68 n (capacity)      +72 reserve
//   the free stack is seeded with base + i * 1248 (i < n): every manifold the pool ever hands out is
//   base + i * 1248 + 48.
//   pool entry: 48-byte header, manifold at entry + 48; manifold: +52/+56 the two instances, +100/+108
//   level indices, +124 child count, +128 six 176-byte contacts, +1184 contact count, +1188 = -1.
//   A composite root reuses the contact area: u16 key pairs at +128 + 4 * i, child manifold pointers
//   at +648 + 4 * i (i < +124), at most 130 (sub_829C06A0 stops adding at `cmpwi r11,130`), and slot 0
//   is the root itself (sub_829C06A0 seeds its new table with r20 = the root, keys 255 / 255).
#pragma once

#include <cstdint>

#ifndef PHYS_MUTANT
#define PHYS_MUTANT 0
#endif

namespace quest_phys {

// ---- layout -----------------------------------------------------------------------------------
constexpr uint32_t kEntryHeader = 48;      // sub_82952FD8: addi r31,r11,48
constexpr uint32_t kEntrySize = 1248;      // sub_829CB7B8: mulli r11,r18,1248 / addi r31,r31,1248
constexpr uint32_t kManifoldBytes = 1192;  // +1188 is the last word
constexpr uint32_t kInstance0 = 52, kInstance1 = 56, kLevel0 = 100, kLevel1 = 108;
constexpr uint32_t kChildCount = 124, kKeys = 128, kContacts = 128, kContactSize = 176, kMaxContacts = 6;
constexpr uint32_t kTable = 648, kContactCount = 1184;
constexpr uint32_t kTableCapacity = 130;  // sub_829C06A0: cmpwi cr6,r11,130 / bge before every add
// pool object
constexpr uint32_t kPoolBase = 0, kPoolStack = 4, kPoolFree = 8, kPoolLock = 12, kPoolCapacity = 68;
constexpr uint32_t kPoolBytes = 76;
constexpr uint32_t kMaxPoolCapacity = 1u << 20;  // sanity bound for a pool header read from memory
// world: *(0x831CD9C0) (lis r11,-31971 / lwz r11,-9792(r11)), the pool at world+12
constexpr uint32_t kWorldGlobal = 0x831CD9C0u, kWorldPool = 12;

// ---- results ----------------------------------------------------------------------------------
enum class Reason : uint8_t {
  kOk = 0,
  kNull,           // pointer 0
  kBelowHeader,    // a child below 48: no entry can hold it
  kMisaligned,     // fallback (no pool header): entry not 16-byte aligned
  kOutsidePool,    // entry outside [base, base + n * 1248)
  kOffEntry,       // inside the pool but not on an entry boundary
  kUnreadable,     // fallback: the 1248 bytes of the entry are not readable
  kContactCount,   // +1184 outside 0..6
  kChildCount,     // +124 outside 0..130
  kStackFull,      // a push would write past the free stack (n words)
  kStackCount,     // free count above the capacity
  kTable0,         // release of a composite root whose table[0] is not the root itself
};

inline const char* ReasonName(Reason r) {
  switch (r) {
    case Reason::kOk: return "ok";
    case Reason::kNull: return "null";
    case Reason::kBelowHeader: return "below_header";
    case Reason::kMisaligned: return "misaligned";
    case Reason::kOutsidePool: return "outside_pool";
    case Reason::kOffEntry: return "off_entry";
    case Reason::kUnreadable: return "unreadable";
    case Reason::kContactCount: return "contact_count";
    case Reason::kChildCount: return "child_count";
    case Reason::kStackFull: return "stack_full";
    case Reason::kStackCount: return "stack_count";
    case Reason::kTable0: return "table0_not_root";
  }
  return "?";
}

struct Check {
  Reason reason = Reason::kOk;
  uint32_t value = 0;           // the offending pointer / count
  int32_t index = -1;           // table slot (release), -1 otherwise
  bool ok() const { return reason == Reason::kOk; }
};

// The pool header as read from memory. valid = false: no usable header (the predicates then fall
// back to 16-byte alignment + readable).
struct PoolView {
  uint32_t pool = 0, base = 0, capacity = 0;
  bool valid = false;
};

template <class Mem>
PoolView ReadPoolHeader(const Mem& m, uint32_t pool) {
  PoolView p;
  p.pool = pool;
  p.base = m.Load32(pool + kPoolBase);
  p.capacity = m.Load32(pool + kPoolCapacity);
#if PHYS_MUTANT == 15
  p.valid = p.capacity != 0 && p.capacity <= kMaxPoolCapacity &&
            uint64_t(p.base) + uint64_t(p.capacity) * kEntrySize <= 0x100000000ull;
#else
  p.valid = p.base != 0 && p.capacity != 0 && p.capacity <= kMaxPoolCapacity &&
            uint64_t(p.base) + uint64_t(p.capacity) * kEntrySize <= 0x100000000ull;
#endif
  return p;
}

template <class Mem>
PoolView ReadPool(const Mem& m, uint32_t pool) {
  if (!pool || !m.Readable(pool, kPoolBytes)) return PoolView{pool, 0, 0, false};
  return ReadPoolHeader(m, pool);
}

// The pool hanging off the world (sub_8297CE78, sub_829C06A0 and their release calls use it).
template <class Mem>
uint32_t WorldPool(const Mem& m) {
  const uint32_t world = m.Load32(kWorldGlobal);
  if (!world || !m.Readable(world + kWorldPool, 4)) return 0;
  return m.Load32(world + kWorldPool);
}

// ---- predicates -------------------------------------------------------------------------------
// A pool entry (header address), as pushed to / popped from the free stack.
template <class Mem>
Reason EntryReason(const Mem& m, const PoolView& p, uint32_t entry) {
#if PHYS_MUTANT == 12
  if (!entry) return Reason::kOk;
#else
  if (!entry) return Reason::kNull;
#endif
  if (p.valid) {
    const uint32_t span = p.capacity * kEntrySize;
#if PHYS_MUTANT == 3
    if (entry < p.base || entry - p.base > span) return Reason::kOutsidePool;
#else
    if (entry < p.base || entry - p.base >= span) return Reason::kOutsidePool;
#endif
#if PHYS_MUTANT != 2
    if ((entry - p.base) % kEntrySize) return Reason::kOffEntry;
#endif
    return Reason::kOk;
  }
#if PHYS_MUTANT != 10
  if (entry & 15u) return Reason::kMisaligned;
#endif
  if (!m.Readable(entry, kEntrySize)) return Reason::kUnreadable;
  return Reason::kOk;
}

template <class Mem>
Check FreeEntryOk(const Mem& m, const PoolView& p, uint32_t entry) {
  return Check{EntryReason(m, p, entry), entry, -1};
}

// A manifold pointer as a release / sub_8293FC88 pushes it (manifold - 48): memory safety of the push
// only (a pool entry); its contact count does not matter, allocate resets it.
template <class Mem>
Reason SlotEntryReason(const Mem& m, const PoolView& p, uint32_t manifold) {
  if (!manifold) return Reason::kNull;
  if (manifold < kEntryHeader) return Reason::kBelowHeader;
  return EntryReason(m, p, manifold - kEntryHeader);
}

// A manifold pointer (a table child, or the r3 of sub_8296E638): an entry + 48 whose contact count
// is 0..6 (a count above 6 indexes past the six contacts into the count field itself).
template <class Mem>
Check ChildOk(const Mem& m, const PoolView& p, uint32_t child) {
  if (!child) return Check{EntryReason(m, p, 0), child, -1};
#if PHYS_MUTANT == 4
  const uint32_t entry = child;
#else
  if (child < kEntryHeader) return Check{Reason::kBelowHeader, child, -1};
  const uint32_t entry = child - kEntryHeader;
#endif
  const Reason r = EntryReason(m, p, entry);
  if (r != Reason::kOk) return Check{r, child, -1};
  const uint32_t count = m.Load32(child + kContactCount);
#if PHYS_MUTANT == 1
  if (count > kMaxContacts + 1) return Check{Reason::kContactCount, count, -1};
#else
  if (count > kMaxContacts) return Check{Reason::kContactCount, count, -1};
#endif
  return Check{};
}

// A composite root's child count (+124) within the table capacity the layout allows.
template <class Mem>
Check RootOk(const Mem& m, uint32_t root) {
  const int32_t n = int32_t(m.Load32(root + kChildCount));
#if PHYS_MUTANT == 5
  if (n < 0 || n > int32_t((kContactCount - kTable) / 4)) return Check{Reason::kChildCount, uint32_t(n), -1};
#else
  if (n < 0 || n > int32_t(kTableCapacity)) return Check{Reason::kChildCount, uint32_t(n), -1};
#endif
  return Check{};
}

// ---- sub_8296DA90 (release) ---------------------------------------------------------------------
// The original (pool r3, entry r4), under the pool lock: +124 == 0 pushes the entry; otherwise it
// pushes table[i] - 48 for every i < +124 (re-reading +124 each step) and zeroes +124.
// ReleaseCheck: kOk when the original is correct and memory-safe on this state: +124 in 0..130,
// table[0] is the root itself (both builders, sub_829569E0 and sub_829C06A0, put it there), every
// other value it would push is a pool entry, the stack has room. Loads only.
template <class Mem>
Check ReleaseCheck(const Mem& m, const PoolView& p, uint32_t entry) {
  Check c = FreeEntryOk(m, p, entry);
  if (!c.ok()) return c;
  const uint32_t root = entry + kEntryHeader;
  const int32_t n = int32_t(m.Load32(root + kChildCount));
  [[maybe_unused]] const uint32_t pushes = n > 0 ? uint32_t(n) : 1u;
#if PHYS_MUTANT == 16
  if (n > 0 && n <= int32_t((kContactCount - kTable) / 4)) {
#else
  if (n != 0) {
    c = RootOk(m, root);
    if (!c.ok()) return c;
#endif
    for (int32_t i = 0; i < n; ++i) {
      const uint32_t child = m.Load32(root + kTable + 4u * uint32_t(i));
#if PHYS_MUTANT != 13
      if (i == 0 && child != root) return Check{Reason::kTable0, child, 0};
#endif
      const Reason r = SlotEntryReason(m, p, child);
      if (r != Reason::kOk) return Check{r, child, i};
    }
  }
#if PHYS_MUTANT != 6
  if (p.valid) {
    const uint32_t free = m.Load32(p.pool + kPoolFree);
#if PHYS_MUTANT == 17
    if (free <= p.capacity && pushes > p.capacity - free) return Check{Reason::kStackFull, free, -1};
#else
    if (free > p.capacity || pushes > p.capacity - free) return Check{Reason::kStackFull, free, -1};
#endif
  }
#endif
  return Check{};
}

struct ReleaseStats {
  uint32_t pushed = 0, skipped_children = 0, skipped_entry = 0, overflow = 0, capped = 0;
  uint32_t slot0_replaced = 0;  // table[0] was not the root: the root's own entry pushed instead
  uint32_t negative = 0;        // +124 < 0: treated as a plain manifold (its entry pushed)
  uint32_t vetoed = 0;          // pushes the caller's veto refused (already on the free stack, or the
                                // live manifold's own entry)
};

struct NoPushHook {
  void operator()(uint32_t) const {}
};

struct NoVeto {
  bool operator()(uint32_t) const { return false; }
};

template <class Mem, class OnPush, class Veto = NoVeto>
void Push(Mem& m, const PoolView& p, uint32_t value, ReleaseStats& s, OnPush&& on_push, Veto&& veto = Veto{}) {
  if (veto(value)) {
    ++s.vetoed;  // (checked first: a refused push neither marks nor needs room)
    return;
  }
  const uint32_t free = m.Load32(p.pool + kPoolFree);
  if (p.valid && free >= p.capacity) {
    ++s.overflow;  // would write past the n-word free stack
    return;
  }
  on_push(value);
  m.Store32(m.Load32(p.pool + kPoolStack) + 4u * free, value);  // stwx r9,r11,r10
  m.Store32(p.pool + kPoolFree, free + 1);                       // count + 1
  ++s.pushed;
}

// The contained release (caller holds the pool lock). On a state ReleaseCheck accepts it writes
// exactly what the original writes, in the same order. Otherwise every entry that belongs on the
// free stack and is a pool entry goes there, nothing else, never past the stack:
//   - slot 0 pushes the root's own entry (in a healthy root table[0] == root, so this is what the
//     original pushes); garbage in table[0] (the H1a shape) no longer leaks the root's entry,
//   - slots 1.. push child - 48 when that is a pool entry (its contact count does not matter),
//   - +124 < 0 is released like a plain manifold (the original pushes nothing there: a leak),
//   - +124 above 130 reads only the 130 table slots;
// and +124 is zeroed as the original does.
// veto(value) true = that one push is not done (counted in vetoed; a value the free stack already holds,
// or the own entry of a manifold that lives on); the default vetoes nothing, and then a state ReleaseCheck
// accepts is written exactly as the original writes it.
template <class Mem, class OnPush = NoPushHook, class Veto = NoVeto>
ReleaseStats ContainedRelease(Mem& m, const PoolView& p, uint32_t entry, OnPush&& on_push = OnPush{},
                              Veto&& veto = Veto{}) {
  ReleaseStats s;
  if (!FreeEntryOk(m, p, entry).ok()) {
    ++s.skipped_entry;  // not a pool entry: the original would read and write through it
    return s;
  }
  const uint32_t root = entry + kEntryHeader;
  const int32_t n = int32_t(m.Load32(root + kChildCount));
  if (n == 0) {
    Push(m, p, entry, s, on_push, veto);
    return s;
  }
  if (n < 0) {
    ++s.negative;
#if PHYS_MUTANT != 14
    Push(m, p, entry, s, on_push, veto);
#endif
#if PHYS_MUTANT != 18
    m.Store32(root + kChildCount, 0);
#endif
    return s;
  }
  int32_t limit = n;
  if (limit > int32_t(kTableCapacity)) {
    limit = int32_t(kTableCapacity);
    ++s.capped;
  }
  for (int32_t i = 0; i < limit; ++i) {
    const uint32_t child = m.Load32(root + kTable + 4u * uint32_t(i));
#if PHYS_MUTANT == 7
    Push(m, p, child - kEntryHeader, s, on_push, veto);
#elif PHYS_MUTANT == 11
    if (SlotEntryReason(m, p, child) == Reason::kOk) Push(m, p, child, s, on_push, veto);
    else ++s.skipped_children;
#else
#if PHYS_MUTANT == 20
    if (false) {
#else
    if (i == 0) {
#endif
      if (child != root) ++s.slot0_replaced;
      Push(m, p, entry, s, on_push, veto);
    } else if (SlotEntryReason(m, p, child) == Reason::kOk) {
      Push(m, p, child - kEntryHeader, s, on_push, veto);
    } else {
      ++s.skipped_children;
    }
#endif
  }
#if PHYS_MUTANT != 8
  m.Store32(root + kChildCount, 0);
#endif
  return s;
}

// ---- sub_82952FD8 (allocate) --------------------------------------------------------------------
// The original pops stack[--free] (when free > 0 and, unless forced, free > reserve) and returns
// entry + 48 after resetting it. AllocCheck: kOk when the entry it would pop is a pool entry.
template <class Mem>
Check AllocCheck(const Mem& m, const PoolView& p) {
  if (!p.valid) return Check{};
  const uint32_t free = m.Load32(p.pool + kPoolFree);
  if (free == 0) return Check{};  // the original returns 0
  if (free > p.capacity) return Check{Reason::kStackCount, free, -1};
  const uint32_t top = m.Load32(m.Load32(p.pool + kPoolStack) + 4u * (free - 1));
  return FreeEntryOk(m, p, top);
}

struct AllocStats {
  uint32_t discarded = 0, clamped = 0;
};

// Contained allocate, before the original runs (caller holds the pool lock): clamp a free count
// above the capacity to the capacity, then drop invalid top entries until a valid one or none is
// left; the original then pops that one or, on an empty stack, returns 0 as it always does.
template <class Mem>
AllocStats ContainedAllocPrepare(Mem& m, const PoolView& p) {
  AllocStats s;
  if (!p.valid) return s;
  uint32_t free = m.Load32(p.pool + kPoolFree);
  const uint32_t start = free;
  if (free > p.capacity) {
    free = p.capacity;
    ++s.clamped;
  }
  const uint32_t stack = m.Load32(p.pool + kPoolStack);
  while (free > 0 && !FreeEntryOk(m, p, m.Load32(stack + 4u * (free - 1))).ok()) {
    --free;
    ++s.discarded;
  }
#if PHYS_MUTANT == 9
  if (free > 0) {
    --free;
    ++s.discarded;
  }
#endif
  if (free != start) m.Store32(p.pool + kPoolFree, free);
  return s;
}

// ---- sub_82998860 (self-collision of one articulated body; r3 collider, r4 root) -----------------
// The collider keeps the part pairs to test as two int arrays, part A at *(collider + 724), part B at
// *(collider + 732), with a u16 length at +728 (sub_8299AA18 sizes them, both callers pass 256); the
// pair loop ends at the first A == -1 or at the length (gta4_recomp.79.cpp 20333-20340, 21543-21550).
// Each overlapping pair adds at most one child to the frame's temp table and its count (r1+84,
// starts at 1 = the root), and the final copies write count * 4 bytes to root+648 and root+128 with
// no bound: past 130 children the key words land on table[0..] and the table runs into +1168..+1188
// and the next pool entry. sub_829C06A0 (the composite twin) stops taking pairs at `cmpwi r11,130` /
// `bge`; the generated-code patch does the same here (kSelfColBound is the literal it writes, bound
// by the patch-tool tests).
constexpr uint32_t kPairsA = 724, kPairsLength = 728, kPairsB = 732;
constexpr uint32_t kSelfColBound = kTableCapacity;

struct SelfColPair {
  // end: the title itself leaves the pair loop at this index (index >= the u16 length, or A == -1), so
  // nothing would be lost by stopping. Decided on the collider header and A only, as the title does
  // (it reads B only for a pair whose part A has a bound). false also when the collider or A is not
  // readable: the guard cannot see the end, so the bound stops (the title would fault on that read).
  bool end = false;
  bool listed = false;  // A and B read (A != -1): the pair the title would test next
  bool b_unreadable = false;  // A read and != -1, B not readable (log text only)
  int32_t a = -1, b = -1;
};

// The pair at a loop index (loads only; every read checked readable, event path only).
template <class Mem>
SelfColPair SelfColPairAt(const Mem& m, uint32_t collider, uint32_t index) {
  SelfColPair r;
  if (!collider || !m.Readable(collider + kPairsA, kPairsB + 4 - kPairsA)) return r;
#if PHYS_MUTANT != 58
  if (index >= m.Load16(collider + kPairsLength)) {
    r.end = true;
    return r;
  }
#endif
  const uint32_t a = m.Load32(collider + kPairsA), b = m.Load32(collider + kPairsB);
  if (!m.Readable(a + 4u * index, 4)) return r;
  r.a = int32_t(m.Load32(a + 4u * index));
  if (r.a == -1) {
    r.end = true;
    return r;
  }
  if (!m.Readable(b + 4u * index, 4)) {
    r.b_unreadable = true;
    return r;
  }
  r.b = int32_t(m.Load32(b + 4u * index));
  r.listed = true;
  return r;
}

// How many pairs the loop would visit (up to the first A == -1 or the length).
template <class Mem>
uint32_t SelfColPairsListed(const Mem& m, uint32_t collider) {
  if (!collider || !m.Readable(collider + kPairsA, kPairsB + 4 - kPairsA)) return 0;
  const uint32_t length = m.Load16(collider + kPairsLength);
  const uint32_t a = m.Load32(collider + kPairsA);
  uint32_t n = 0;
  while (n < length && m.Readable(a + 4u * n, 4) && int32_t(m.Load32(a + 4u * n)) != -1) ++n;
  return n;
}

// ---- diagnostics on a composite root (loads only) -----------------------------------------------
// h1a: a root with +124 > 0 and at least 3 contacts: contact 2 (+480..+655) covers table[0] (+648)
// and table[1] (+652), so a contact write there leaves contact data in the child table.
struct RootObservation {
  int32_t children = 0;
  uint32_t contacts = 0;
  uint32_t table0 = 0;
  bool overlap = false;       // children > 0 && contacts >= 3
  bool table0_not_root = false;
};

template <class Mem>
RootObservation ObserveRoot(const Mem& m, uint32_t root) {
  RootObservation o;
  o.children = int32_t(m.Load32(root + kChildCount));
  o.contacts = m.Load32(root + kContactCount);
  o.table0 = m.Load32(root + kTable);
  const uint32_t overlap_contacts = (kTable - kContacts) / kContactSize + 1;  // = 3
#if PHYS_MUTANT == 19
  o.overlap = o.children > 0 && o.contacts >= overlap_contacts;
#else
  o.overlap = o.children > 0 && o.contacts >= overlap_contacts && o.contacts <= kMaxContacts;
#endif
  o.table0_not_root = o.children > 0 && o.table0 != root;
  return o;
}

}  // namespace quest_phys
