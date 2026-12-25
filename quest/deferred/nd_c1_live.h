// C1 steps Sh2-Sh4: the shared, std-only part of the title-side cull of shadowzdir_vs0 shadow occluders that lie
// entirely outside the atlas clip volume. Used by three
// modules: the title hooks (gta4-recomp gta4_native_hooks.cpp: the DrawIndexedPrimitive hook decides), the renderer
// (quest/deferred/nd_c1_live.inc: the worker fills the bounds table, checks marked draws; the recorder's O-C1) and the
// host test quest/m28/tests/c1_live_tests.cpp. The geometry test itself is nd_c1_clip.h (Sh1, unchanged).
//
// The title and the renderer are different .so files: the one C1Shared instance is allocated by the renderer (never
// freed) and handed to the title once through ExecuteTitleCommand(kQuestShadowDecision, op kC1OpShared); after that
// both sides touch only atomics in it.
//
// KEY. Both sides build the C1BoundsKey (nd_c1_clip.h) with C1MakeKey from the same facts, read on each side where
// that side has them: the title from the guest device words, the guest buffer objects (C1DecodeBuffer = the
// renderer's DecodeNativeBufferMetadata) and the lean-noted Set* slots (gta4_quest_lean_state 2: the slots the
// renderer emits right before this very command, so they ARE the worker's state for it); the worker from the command
// (resources captured from the same device words / objects, the pipeline state built from those Set* slots).
// decl_epoch is 0 on both sides (the title cannot see the renderer's declaration generation); the declaration HANDLE
// and its POSITION element (stream, offset, type) are in the key, which is all the vs0 position reads of it.
//
// TABLE. 32768 slots (open addressing, linear probing over at most 8 slots), one writer (the worker), one reader (the
// title): a seqlock per slot, every payload word an atomic (relaxed) between an acquire of the sequence and an acquire
// fence (Boehm's seqlock), so a torn read is never accepted. Eviction: the slot of the oldest max(last title hit,
// fill) frame of the chain; the title alone writes hit_frame. The table epoch makes every slot of an older epoch a
// non-match at once (trust 0 -> 1, negative-control changes).
//
// STALENESS (7.3). A positive slot holds the VB / IB watch proofs (serial, physical) the worker read from the
// captured resources; the title accepts a hit only while C1WatchCleanAt (the renderer's QuestBufferWatchCleanAt,
// lock-free over the published epoch arrays) says neither buffer was written since, and only while the watch is
// trusted (active, not validate, no S4 distrust, every alias watched).
//
// MIRROR. The lean-noted slots are the worker's state only while no Set* reached the renderer around them: a
// cached-list replay and every Set* the hooks submit while their lean mode is not 2 (forced 0: traces, gpu-pass,
// capture; lean_state 0 / 1) update the producer's "last" but not the noted slots, and the producer emits only dirty
// slots. The title keeps a mask of such slots (C1UnsyncedModel below is its std-only model; the hooks keep it in
// g_c1_unsynced): a bit is set by every non-mode-2 Set* of the slot and (all bits) by every replay, cleared by the
// slot's next mode-2 note; a candidate is kept ("unsynced") while a bit it depends on (VS, PS, declaration, the
// POSITION stream, IB, depth, RT0) is set. The title also keeps a draw on a thread that is not the last noting thread
// ("owner": the slots are owner-only, unlocked).
//
// KEY CHECK (defect 4). A marked / requested draw carries the low 8 bits of the title's table epoch
// (kC1OriginEpochShift); the worker looks its own key up in THAT epoch (a draw whose epoch moved on is not counted)
// and does not count a miss whose probe chain lost a slot to eviction in the last frames (key_miss_evict).
//
// W (gta4_quest_cull_sh_lite 1, 7.17; at the end of this file): the same test on the worker after the lean expansion,
// with its own table; the title path stays the one of value 0.
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "nd_c1_clip.h"

namespace quest_nd {

// ------------------------------------------------------------------------------------------- origin bits --
// DrawIndexedPrimitiveCommand::origin_flags (title_commands.h kDrawCommandOriginC1Req / C1Marked / C1Neg; bit 0 is
// kDrawCommandOriginCachedReplay). Req: the title found no usable bounds and asks the worker to fill them. Marked:
// the title proved the draw outside the atlas clip volume and kept it (value 2; value 3 with check 1: every N-th
// would-be drop). Neg: marked by a negative control (neg 1 / 2 / 4), never dropped.
inline constexpr uint32_t kC1OriginReq = 1u << 1;
inline constexpr uint32_t kC1OriginMarked = 1u << 2;
inline constexpr uint32_t kC1OriginNeg = 1u << 3;
// Bits 8..15 of origin_flags (only with Req / Marked): the low 8 bits of the title's table epoch for the draw.
inline constexpr uint32_t kC1OriginEpochShift = 8;
inline constexpr uint32_t kC1OriginEpochMask = 0xFFu << kC1OriginEpochShift;
inline constexpr uint32_t C1OriginEpoch(uint32_t epoch) { return (epoch & 0xFFu) << kC1OriginEpochShift; }
// The full epoch of a tag: the newest epoch <= current with these low 8 bits (the title's latch is never ahead of the
// worker's read: the epoch only grows).
inline constexpr uint32_t C1EpochOfTag(uint32_t current, uint32_t origin) {
  return current - ((current - ((origin & kC1OriginEpochMask) >> kC1OriginEpochShift)) & 0xFFu);
}
inline constexpr uint64_t kC1Vs0Hash = 0x606CAAE14A8D7016ull;  // shadowzdir_vs0 (stock)
inline constexpr uint32_t kC1OpShared = 0xC1u;  // QuestShadowDecisionCommand::op of the shared-block query

// ---------------------------------------------------------------------------------- buffer object words --
// The renderer's DecodeNativeBufferMetadata (native_buffer_metadata.h; host test compares): kind 1 (vertex) masks
// address / size, kind 2 (index) keeps them; any other kind is not a buffer.
struct C1BufferMeta {
  uint32_t address = 0, size = 0;
  bool locked = false;
  bool ok = false;
};
inline C1BufferMeta C1DecodeBuffer(uint32_t flags, uint32_t address_word, uint32_t size_word) {
  C1BufferMeta m;
  switch (flags & 0xFu) {
    case 1:
      m.address = address_word & 0xFFFFFFFCu;
      m.size = size_word & 0x03FFFFFCu;
      break;
    case 2:
      m.address = address_word;
      m.size = size_word;
      break;
    default:
      return m;
  }
  m.locked = (flags & 0xF00u) != 0;
  m.ok = true;
  return m;
}
inline constexpr uint32_t kC1Index32Flag = 0x80000000u;  // graphics_system.cpp kIndex32Flag

// ------------------------------------------------------------------------------------------- the key --
// The vertex element facts both sides read (title: lean DeclarationContent; worker: NativeVertexDeclaration).
struct C1DeclPos {
  bool found = false;    // a POSITION (usage 0, index 0) element
  bool skinned = false;  // BLENDWEIGHT / BLENDINDICES present
  uint32_t stream = 0, offset = 0, type = 0;
};
template <typename Element>
C1DeclPos C1FindPosition(const Element* elements, size_t count) {
  C1DeclPos p;
  for (size_t i = 0; i < count; ++i) {
    const Element& e = elements[i];
    if (e.usage == 1 || e.usage == 2) p.skinned = true;
    if (e.usage == 0 && e.usage_index == 0 && !p.found) {
      p.found = true;
      p.stream = e.stream;
      p.offset = e.offset;
      p.type = e.type;
    }
  }
  return p;
}
inline constexpr uint32_t kC1Float3 = 0x2A23B9u, kC1Float4 = 0x1A23A6u;
inline constexpr uint32_t kC1VertexStreams = 16;
// Triangle list 4, fan 5, strip 6 (rect 8, quad 13, points / lines: never cut, 7.1 step 4).
inline bool C1PrimCuttable(uint32_t prim) { return prim == 4 || prim == 5 || prim == 6; }

struct C1DrawArgs {
  uint32_t prim = 0, start = 0, count = 0;
  int32_t base_vertex = 0;
  bool restart = false;
  uint32_t restart_index = 0;  // already masked to 24 bits (as DrawIndexedPrimitiveCommand)
};
struct C1BufView {  // a buffer as the key sees it
  uint32_t handle = 0, address = 0, size = 0, flags = 0;
};
enum C1KeyWhy : uint8_t {
  kC1KeyOk = 0,
  kC1KeyDecl,     // no declaration / no POSITION element
  kC1KeySkin,     // skinned declaration
  kC1KeyPosFmt,   // POSITION not FLOAT3 / FLOAT4
  kC1KeyStream,   // POSITION stream out of range, no VB, no stride
  kC1KeyIb,       // no IB
  kC1KeyPrim,     // not a triangle list / fan / strip
  kC1KeyWhyCount
};
inline uint8_t C1MakeKey(const C1DrawArgs& a, uint32_t decl, const C1DeclPos& pos, uint32_t stream_offset,
                         uint32_t stride, const C1BufView& vb, const C1BufView& ib, C1BoundsKey& k) {
  k = C1BoundsKey{};
  if (!C1PrimCuttable(a.prim)) return kC1KeyPrim;
  if (!decl || !pos.found) return kC1KeyDecl;
  if (pos.skinned) return kC1KeySkin;
  if (pos.type != kC1Float3 && pos.type != kC1Float4) return kC1KeyPosFmt;
  if (pos.stream >= kC1VertexStreams || !vb.handle || !stride) return kC1KeyStream;
  if (!ib.handle) return kC1KeyIb;
  k.pos_stream = pos.stream;
  k.vb_handle = vb.handle;
  k.vb_address = vb.address;
  k.vb_size = vb.size;
  k.stream_offset = stream_offset;
  k.stride = stride;
  k.pos_offset = pos.offset;
  k.pos_type = pos.type;
  k.decl = decl;
  k.decl_epoch = 0;
  k.ib_handle = ib.handle;
  k.ib_address = ib.address;
  k.ib_size = ib.size;
  k.ib_32 = (ib.flags & kC1Index32Flag) ? 1u : 0u;
  k.start = a.start;
  k.count = a.count;
  k.base_vertex = a.base_vertex;
  k.restart = a.restart ? 1u : 0u;
  k.restart_index = a.restart ? a.restart_index : 0u;
  k.prim = a.prim;
  k.indexed = 1;
  return kC1KeyOk;
}

// Packed key (16 words): every field of C1BoundsKey a live key can hold (decl < 2^32, decl_epoch 0).
inline constexpr uint32_t kC1KeyWords = 16;
struct C1PackedKey {
  uint32_t w[kC1KeyWords] = {};
  bool operator==(const C1PackedKey& o) const { return std::memcmp(w, o.w, sizeof(w)) == 0; }
};
inline bool C1PackKey(const C1BoundsKey& k, C1PackedKey& p) {
  if (k.decl > 0xFFFFFFFFull || k.decl_epoch != 0 || k.pos_stream >= 16 || k.prim >= 256 || k.ib_32 > 1 ||
      k.restart > 1 || k.indexed > 1)
    return false;
  p.w[0] = k.vb_handle;
  p.w[1] = k.vb_address;
  p.w[2] = k.vb_size;
  p.w[3] = k.stream_offset;
  p.w[4] = k.stride;
  p.w[5] = k.pos_offset;
  p.w[6] = k.pos_type;
  p.w[7] = uint32_t(k.decl);
  p.w[8] = k.ib_handle;
  p.w[9] = k.ib_address;
  p.w[10] = k.ib_size;
  p.w[11] = k.start;
  p.w[12] = k.count;
  p.w[13] = uint32_t(k.base_vertex);
  p.w[14] = k.restart_index;
  p.w[15] = k.pos_stream | k.ib_32 << 4 | k.restart << 5 | k.indexed << 6 | k.prim << 8;
  return true;
}
inline uint32_t C1PackedHash(const C1PackedKey& p) {
  uint64_t h = 0xC1C1C1C1ull;
  for (uint32_t i = 0; i < kC1KeyWords; i += 2) h = C1Mix(h, uint64_t(p.w[i]) << 32 | p.w[i + 1]);
  return uint32_t(h ^ (h >> 32));
}

// ---------------------------------------------------------------------------------------- the table --
inline constexpr uint32_t kC1Slots = 32768;
inline constexpr uint32_t kC1SlotMask = kC1Slots - 1;
inline constexpr uint32_t kC1Probe = 8;
enum : uint32_t { kC1SlotEmpty = 0, kC1SlotPos = 1, kC1SlotNeg = 2 };
// Why a negative slot keeps its draws (C1Entry::neg_why; also the worker's fill counters).
enum C1NegWhy : uint32_t {
  kC1NegNone = 0,
  kC1NegUnwatched,  // the VB or IB has no watch proof (quest_watch_serial 0)
  kC1NegBudget,     // more indices than the whole fill budget
  kC1NegScan,       // the scan is partial / empty / saw a non-finite position
  kC1NegWhyCount
};
inline constexpr uint32_t kC1NegRetryFrames = 300;  // a negative slot is retried after this many title frames
// Word layout of a slot payload.
enum : uint32_t {
  kC1WKey = 0,  // 16 words
  kC1WHash = 16,
  kC1WState,
  kC1WEpoch,
  kC1WRetry,     // negative: the title frame from which a new request is made
  kC1WNegWhy,
  kC1WFill,      // title frame of the fill
  kC1WBox,       // 6 words: mn xyz, mx xyz (float bits)
  kC1WVbSerLo = kC1WBox + 6,
  kC1WVbSerHi,
  kC1WVbPhys,
  kC1WIbSerLo,
  kC1WIbSerHi,
  kC1WIbPhys,
  kC1SlotWords
};
struct C1Entry {
  C1PackedKey key;
  uint32_t hash = 0, state = kC1SlotEmpty, epoch = 0, retry = 0, neg_why = 0, fill = 0;
  float mn[3] = {0, 0, 0}, mx[3] = {0, 0, 0};
  uint64_t vb_serial = 0, ib_serial = 0;
  uint32_t vb_phys = 0, ib_phys = 0;
};
struct C1Slot {
  std::atomic<uint32_t> seq{0};  // odd while the worker writes
  std::atomic<uint32_t> w[kC1SlotWords];
};
inline uint32_t C1FloatBits(float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  return u;
}
inline float C1BitsFloat(uint32_t u) {
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}
// The single writer.
inline void C1SlotWrite(C1Slot& s, const C1Entry& e) {
  const uint32_t seq = s.seq.load(std::memory_order_relaxed);
  s.seq.store(seq + 1, std::memory_order_relaxed);
  std::atomic_thread_fence(std::memory_order_release);
  uint32_t v[kC1SlotWords];
  std::memcpy(&v[kC1WKey], e.key.w, sizeof(e.key.w));
  v[kC1WHash] = e.hash;
  v[kC1WState] = e.state;
  v[kC1WEpoch] = e.epoch;
  v[kC1WRetry] = e.retry;
  v[kC1WNegWhy] = e.neg_why;
  v[kC1WFill] = e.fill;
  for (int i = 0; i < 3; ++i) {
    v[kC1WBox + i] = C1FloatBits(e.mn[i]);
    v[kC1WBox + 3 + i] = C1FloatBits(e.mx[i]);
  }
  v[kC1WVbSerLo] = uint32_t(e.vb_serial);
  v[kC1WVbSerHi] = uint32_t(e.vb_serial >> 32);
  v[kC1WVbPhys] = e.vb_phys;
  v[kC1WIbSerLo] = uint32_t(e.ib_serial);
  v[kC1WIbSerHi] = uint32_t(e.ib_serial >> 32);
  v[kC1WIbPhys] = e.ib_phys;
  for (uint32_t i = 0; i < kC1SlotWords; ++i) s.w[i].store(v[i], std::memory_order_relaxed);
  s.seq.store(seq + 2, std::memory_order_release);
}
// Any reader: false when a write was in progress or happened during the read (nothing accepted).
inline bool C1SlotRead(const C1Slot& s, C1Entry& e) {
  const uint32_t s1 = s.seq.load(std::memory_order_acquire);
  if (s1 & 1u) return false;
  uint32_t v[kC1SlotWords];
  for (uint32_t i = 0; i < kC1SlotWords; ++i) v[i] = s.w[i].load(std::memory_order_relaxed);
  std::atomic_thread_fence(std::memory_order_acquire);
  if (s.seq.load(std::memory_order_relaxed) != s1) return false;
  std::memcpy(e.key.w, &v[kC1WKey], sizeof(e.key.w));
  e.hash = v[kC1WHash];
  e.state = v[kC1WState];
  e.epoch = v[kC1WEpoch];
  e.retry = v[kC1WRetry];
  e.neg_why = v[kC1WNegWhy];
  e.fill = v[kC1WFill];
  for (int i = 0; i < 3; ++i) {
    e.mn[i] = C1BitsFloat(v[kC1WBox + i]);
    e.mx[i] = C1BitsFloat(v[kC1WBox + 3 + i]);
  }
  e.vb_serial = uint64_t(v[kC1WVbSerHi]) << 32 | v[kC1WVbSerLo];
  e.ib_serial = uint64_t(v[kC1WIbSerHi]) << 32 | v[kC1WIbSerLo];
  e.vb_phys = v[kC1WVbPhys];
  e.ib_phys = v[kC1WIbPhys];
  return true;
}

struct C1Table {
  C1Slot slots[kC1Slots];
  std::atomic<uint32_t> hit_frame[kC1Slots];  // title only (relaxed stores); the worker reads it to evict
};

enum C1FindResult : uint8_t { kC1FindMiss = 0, kC1FindHit, kC1FindTorn };
// The title's (and the worker's) lookup: a slot of this epoch with this key. Probing stops at an empty slot (slots
// are never emptied: a stale-epoch slot is a non-match and probing goes on). Torn: a write raced the read (the
// draw is kept; the next frame looks again).
// Each probe first reads only the state / hash / epoch words; the whole payload is copied (and validated by the
// sequence) only for a candidate. An unvalidated "empty" or "other hash / epoch" can only turn a hit into a miss (the
// draw is kept), never accept anything.
inline C1FindResult C1Find(const C1Table& t, const C1PackedKey& key, uint32_t hash, uint32_t epoch, C1Entry& out,
                           uint32_t& slot) {
  for (uint32_t i = 0; i < kC1Probe; ++i) {
    const uint32_t idx = (hash + i) & kC1SlotMask;
    const C1Slot& s = t.slots[idx];
    if (s.seq.load(std::memory_order_acquire) & 1u) return kC1FindTorn;
    if (s.w[kC1WState].load(std::memory_order_relaxed) == kC1SlotEmpty) return kC1FindMiss;
    if (s.w[kC1WHash].load(std::memory_order_relaxed) != hash ||
        s.w[kC1WEpoch].load(std::memory_order_relaxed) != epoch)
      continue;
    C1Entry e;
    if (!C1SlotRead(s, e)) return kC1FindTorn;
    if (e.state == kC1SlotEmpty) return kC1FindMiss;
    if (e.epoch == epoch && e.hash == hash && e.key == key) {
      out = e;
      slot = idx;
      return kC1FindHit;
    }
  }
  return kC1FindMiss;
}
// The worker's insert (the one writer): the same key's slot (any epoch), else the first empty or stale-epoch slot,
// else the slot of the oldest max(hit_frame, fill) of the chain (evicted = true). Returns the slot written.
inline uint32_t C1Insert(C1Table& t, const C1Entry& e, bool& evicted) {
  evicted = false;
  int same = -1, free_slot = -1, oldest = -1;
  uint32_t oldest_age = 0xFFFFFFFFu;
  for (uint32_t i = 0; i < kC1Probe; ++i) {
    const uint32_t idx = (e.hash + i) & kC1SlotMask;
    C1Entry cur;
    if (!C1SlotRead(t.slots[idx], cur)) cur.state = kC1SlotNeg;  // (cannot happen: the writer reads its own slots)
    if (cur.state != kC1SlotEmpty && cur.hash == e.hash && cur.key == e.key) {
      same = int(idx);
      break;
    }
    if (free_slot < 0 && (cur.state == kC1SlotEmpty || cur.epoch != e.epoch)) free_slot = int(idx);
    if (cur.state == kC1SlotEmpty) break;  // (no slot after an empty one is in this chain)
    const uint32_t age = std::max(t.hit_frame[idx].load(std::memory_order_relaxed), cur.fill);
    if (age < oldest_age) {
      oldest_age = age;
      oldest = int(idx);
    }
  }
  int idx = same >= 0 ? same : free_slot >= 0 ? free_slot : oldest;
  if (idx < 0) idx = int(e.hash & kC1SlotMask);
  evicted = same < 0 && free_slot < 0;
  C1SlotWrite(t.slots[uint32_t(idx)], e);
  return uint32_t(idx);
}

// ------------------------------------------------------------------------------------- the buffer watch --
// graphics_system.cpp QuestBufferWatchCleanAt over the published epoch arrays (4 KiB pages, 64 pages a block).
inline constexpr uint32_t kC1WatchPageShift = 12, kC1WatchBlockShift = 6;
inline constexpr uint64_t kC1WatchSpan = 0x20000000ull;
inline bool C1WatchCleanAt(const std::atomic<uint64_t>* pages, const std::atomic<uint64_t>* blocks, uint64_t serial,
                           uint32_t physical, uint32_t size) {
  if (!serial || !pages || !blocks || !size || uint64_t(physical) + size > kC1WatchSpan) return false;
  const uint32_t first = physical >> kC1WatchPageShift;
  const uint32_t last = (physical + (size - 1)) >> kC1WatchPageShift;
  for (uint32_t block = first >> kC1WatchBlockShift; block <= (last >> kC1WatchBlockShift); ++block) {
    if (blocks[block].load(std::memory_order_acquire) <= serial) continue;
    const uint32_t low = std::max(first, block << kC1WatchBlockShift);
    const uint32_t high = std::min(last, ((block + 1) << kC1WatchBlockShift) - 1);
    for (uint32_t page = low; page <= high; ++page)
      if (pages[page].load(std::memory_order_acquire) > serial) return false;
  }
  return true;
}

// The worker reads a resource's (quest_watch_serial, quest_watch_physical) while the producer may be re-proving it
// (plain stores: serial, then physical). A proof is used only when its physical address is the one the resource's
// guest address maps to (the worker computes it itself) and not 0: a fresh serial read with a not yet written physical
// 0 (or any other mix) never stamps the slot with the wrong pages (kC1ProofRace: no fill now).
enum C1ProofWhy : uint8_t { kC1ProofOk = 0, kC1ProofNone, kC1ProofRace };
inline uint8_t C1ProofCheck(uint64_t serial, uint32_t physical, uint32_t expected_physical) {
  if (!serial) return kC1ProofNone;
  if (!physical || !expected_physical || physical != expected_physical) return kC1ProofRace;
  return kC1ProofOk;
}

// ---------------------------------------------------------------------------------- the decision --
// Why a candidate (a vs0 draw into the atlas) was not marked: the keep=[...] of the c1 line.
enum C1Keep : uint8_t {
  kC1KeepAtlas = 0,  // atlas size unknown
  kC1KeepVs,         // the noted VS / PS disagree with the device registers, a PS, lean_state not 2, capture
  kC1KeepPrim,       // not a triangle list / fan / strip
  kC1KeepBounds,     // no usable slot: miss, negative slot, torn read
  kC1KeepDirtyBuf,   // the slot's VB or IB was written since (stale)
  kC1KeepDecl,       // declaration: none / not interned / no POSITION / skinned / not FLOAT3/4 / handle mismatch
  kC1KeepPosStream,  // POSITION stream / IB: handle mismatch, no buffer, not a buffer, locked
  kC1KeepTrust,      // the watch is not trusted (or its epochs are not published)
  kC1KeepA0,         // a0 < 0 (or the bank is short)
  kC1KeepNonFinite,  // a non-finite constant, box, or magnitudes near overflow
  kC1KeepInside,     // tested: not outside
  kC1KeepUnsynced,   // a slot the draw depends on was submitted around the lean notes (replay / forced 0) (defect 1)
  kC1KeepOwner,      // not the thread of the last lean note (the slots are owner-only) (defect 14)
  kC1KeepVeto,       // the renderer substitutes the casters' constants (S2-A stagger build recently) (defect 3)
  kC1KeepCount
};
inline const char* C1KeepName(uint8_t k) {
  static const char* const kNames[kC1KeepCount] = {"atlas", "vs",        "prim",   "bounds",   "dirty_buf",
                                                   "decl",  "pos_stream", "trust", "a0",       "nonfinite",
                                                   "inside", "unsynced",  "owner", "veto"};
  return k < kC1KeepCount ? kNames[k] : "?";
}

struct C1Decision {
  uint8_t keep = kC1KeepCount;  // kC1KeepCount: outside (cut under value 3, marked under 2)
  bool neg_cross = false;       // neg 2: outside with the inward epsilon only
  bool neg_fake = false;        // neg 4: the substituted point box tests outside (the real box does not)
  C1Result r;
};
// regs: 256 host-float registers (only c0..c3, c56, c57, c60..c63, c[208 + a0] are read). neg: 2 = also test with the
// inward epsilon (-5 % max|Wc|), 4 = also test a point far beyond the +x plane in place of the box.
inline C1Decision C1DecideForms(const C1Forms& f, const float mn[3], const float mx[3], const C1Params& prm,
                                uint32_t neg) {
  C1Decision d;
  if (f.why == kC1A0Neg || f.why == kC1BankShort) {
    d.keep = kC1KeepA0;
    return d;
  }
  if (f.why != kC1Ok) {
    d.keep = kC1KeepNonFinite;
    return d;
  }
  d.r = C1Test(f, mn, mx, prm);
  if (d.r.why != kC1Ok) {
    d.keep = kC1KeepNonFinite;
    return d;
  }
  if (d.r.outside) {
    d.keep = kC1KeepCount;
    return d;
  }
  d.keep = kC1KeepInside;
  if (neg == 2) {
    C1Params in = prm;
    in.margin_rel = -0.05;
    in.o_max = 0.0;
    in.fp_rel = 0.0;
    d.neg_cross = C1Test(f, mn, mx, in).outside;
  } else if (neg == 4) {
    // A point p beyond the +x plane: l(p) = (gX - gW) . p + (hX - hW) = target, p = c + t (gX - gW).
    double g[3], c[3], n2 = 0.0;
    for (int i = 0; i < 3; ++i) {
      g[i] = f.g[kC1FormX][i] - f.g[kC1FormW][i];
      c[i] = 0.5 * (double(mn[i]) + double(mx[i]));
      n2 += g[i] * g[i];
    }
    if (n2 > 0.0 && std::isfinite(n2)) {
      const double h = f.h[kC1FormX] - f.h[kC1FormW];
      const double at_c = g[0] * c[0] + g[1] * c[1] + g[2] * c[2] + h;
      const double target = 1.0e3 * (1.0 + std::fabs(d.r.max_w));
      const double t = (target - at_c) / n2;
      float p[3];
      bool ok = true;
      for (int i = 0; i < 3; ++i) {
        p[i] = float(c[i] + t * g[i]);
        ok = ok && std::isfinite(p[i]);
      }
      d.neg_fake = ok && C1Test(f, p, p, prm).outside;
    }
  }
  return d;
}
inline C1Decision C1Decide(const float* regs, const float mn[3], const float mx[3], const C1Params& prm, uint32_t neg) {
  return C1DecideForms(C1Vs0Forms(regs, 256), mn, mx, prm, neg);
}

// C1Vs0Forms of the last bank: the forms read only c0..c3, c56, c57, c60..c63 and c[208 + a0] (a0 from c56.y),
// shared by every draw of a cascade group. Compared bit for bit (NaN payloads included).
struct C1FormsMemo {
  static constexpr uint32_t kFixed[10] = {0, 1, 2, 3, 56, 57, 60, 61, 62, 63};
  bool valid = false;
  uint32_t bits[11 * 4] = {};
  uint32_t a0_reg = 0;  // 0: none (C1Vs0Forms then refuses on the fixed registers alone)
  C1Forms forms;
  uint64_t hits = 0, misses = 0;
  const C1Forms& Get(const float* regs) {
    uint32_t now[11 * 4];
    for (uint32_t i = 0; i < 10; ++i) std::memcpy(&now[i * 4], &regs[kFixed[i] * 4], 16);
    const uint32_t need = C1Vs0RegsNeeded(regs[56 * 4 + 1]);
    const uint32_t reg = need > 64 ? need - 1 : 0u;
    if (reg) std::memcpy(&now[40], &regs[reg * 4], 16);
    else std::memset(&now[40], 0, 16);
    if (valid && reg == a0_reg && std::memcmp(now, bits, sizeof(now)) == 0) {
      ++hits;
      return forms;
    }
    ++misses;
    forms = C1Vs0Forms(regs, 256);
    std::memcpy(bits, now, sizeof(now));
    a0_reg = reg;
    valid = true;
    return forms;
  }
};

// The check sample of the cull arm: a function of the key hash and the title frame, so a stable drop sequence
// does not check the same draws every frame (and never the others).
inline bool C1CheckPick(uint32_t hash, uint32_t frame, uint32_t n) {
  return n <= 1 || ((hash ^ (frame * 0x9E3779B9u)) % n) == 0;
}

// The title's unsynced mask, std-only model (the hooks keep g_c1_unsynced over the quest_lean slot numbers the same
// way; quest/m28/tests/c1_live_tests.cpp MIRROR checks this model against a model of the lean producer).
struct C1UnsyncedModel {
  uint64_t bits = ~0ull;  // everything unsynced until noted in mode 2
  void Note(uint32_t slot, bool mode2) {
    if (mode2) bits &= ~(1ull << slot);
    else bits |= 1ull << slot;
  }
  void Replay() { bits = ~0ull; }
  bool Clean(uint64_t need) const { return (bits & need) == 0; }
};

// S2-A stagger vs C1: a staggered build substitutes the casters' VS c57 / c60..c63 / c208.. at recording, so the
// title's test would use another matrix than the GPU draws with. The stagger is refused while the title may drop
// (gta4_quest_cull_sh >= 3 or a title frame latched with value >= 3 in the last kC1StaggerGapFrames title frames:
// nd_sh_held.inc kShRefuseC1), and the title keeps every candidate ("veto") while the renderer ran a stagger build
// frame in the last kC1StaggerGapFrames title frames.
inline constexpr uint32_t kC1StaggerGapFrames = 16;
inline bool C1RecentFrame(uint32_t now, uint32_t mark) { return mark != 0 && now - mark < kC1StaggerGapFrames; }

// neg 5 (both sides): the key of the same draw one vertex later (stream offset + stride): a key the worker never fills
// for the real draw outside neg 5, so every title mark under neg 5 must be a worker neg_key_miss.
inline void C1NegKeyShift(C1BoundsKey& k) { k.stream_offset += k.stride; }

// neg 1: the first inside draw of each a0 value (0..255) with at least 300 indices in a frame.
struct C1NegInner {
  uint64_t seen[4] = {0, 0, 0, 0};
  void Reset() { seen[0] = seen[1] = seen[2] = seen[3] = 0; }
  bool Pick(int a0, uint32_t count) {
    if (a0 < 0 || a0 > 255 || count < 300) return false;
    uint64_t& word = seen[a0 >> 6];
    const uint64_t bit = 1ull << (a0 & 63);
    if (word & bit) return false;
    word |= bit;
    return true;
  }
};

// lost_dirty (check 1, value 3): the dirty words the device held at each dropped draw must all come back in the
// next consume (consumed & seen == seen); a guest path that cleared them without a capture breaks it.
struct C1DirtyWatch {
  uint64_t seen[5] = {0, 0, 0, 0, 0};
  bool pending = false;
  void NoteDrop(const uint64_t words[5]) {
    for (int i = 0; i < 5; ++i) seen[i] |= words[i];
    pending = true;
  }
  // true: lost bits.
  bool NoteConsume(const uint64_t consumed[5]) {
    if (!pending) return false;
    bool lost = false;
    for (int i = 0; i < 5; ++i) {
      lost = lost || (consumed[i] & seen[i]) != seen[i];
      seen[i] = 0;
    }
    pending = false;
    return lost;
  }
};

// --------------------------------------------------------------------------------- the shared block --
inline constexpr uint32_t kC1SharedMagic = 0xC1C15A4Eu;
inline constexpr uint32_t kC1SharedVersion = 2;
// Title counters (flushed by the title at each Present, read and zeroed by the worker's c1 line).
enum C1TitleCount : uint32_t {
  kC1TFrames = 0,  // title frames with value >= 2
  kC1TCand,        // vs0 draws into the atlas (device VS register a vs0 object, PS 0 or not)
  kC1THit,         // positive slot, clean buffers
  kC1TMiss,        // no slot
  kC1TStale,       // positive slot, a buffer written since
  kC1TNegSlot,     // negative slot
  kC1TTorn,        // a write raced the read
  kC1TReq,         // draws sent with kC1OriginReq
  kC1TMarked,      // draws sent with kC1OriginMarked (proved outside; not negative-control marks)
  kC1TDropped,     // draws not captured (value 3)
  kC1TCheckPass,   // value 3, check 1: would-be drops sent marked instead
  kC1TNegInner,    // neg 1 marks
  kC1TNegCross,    // neg 2 marks
  kC1TNegFake,     // neg 4 marks
  kC1TLostDirty,   // check 1: consumes that lost dirty bits of a dropped draw
  kC1TLostChecked, // ... consumes checked
  kC1TNotTrusted,  // frames the watch was not trusted
  kC1TNegKey,      // neg 5 marks (the title looked up the key shifted by one vertex)
  kC1TNegUnsync,   // neg 6 marks (kept unsynced / owner without the control; tested anyway)
  kC1TNegStale,    // neg 7 marks (a stale slot used as if clean)
  kC1TVetoFrames,  // title frames with the stagger veto
  kC1TFormsMemo,   // decisions whose forms came from the memo
  kC1TKeep,        // + kC1KeepCount
  kC1TCount = kC1TKeep + kC1KeepCount
};
struct C1Shared {
  uint32_t magic = kC1SharedMagic, version = kC1SharedVersion, size = uint32_t(sizeof(C1Shared));
  // Renderer -> title.
  std::atomic<uint64_t> atlas{0};    // the atlas depth surface handle (bits 0..31), width (32..47), height (48..63)
  std::atomic<uint32_t> trusted{0};  // the watch is trusted (producer, every captured Present)
  std::atomic<const std::atomic<uint64_t>*> page_epochs{nullptr}, block_epochs{nullptr};
  std::atomic<uint32_t> stagger_frame{0};  // the title frame of the last S2-A stagger build frame (recorder latch)
  // Title -> renderer.
  std::atomic<uint32_t> drop_frame{0};  // the last title frame latched with value >= 3 (drops possible)
  // Both.
  std::atomic<uint32_t> epoch{1};  // the table epoch
  std::atomic<uint32_t> frame{1};  // title frames (every title Present once the block is known)
  std::atomic<uint64_t> title_counts[kC1TCount];
  C1Table table;
};
inline uint64_t C1PackAtlas(uint32_t d0, uint32_t width, uint32_t height) {
  return uint64_t(d0) | uint64_t(std::min<uint32_t>(width, 0xFFFF)) << 32 |
         uint64_t(std::min<uint32_t>(height, 0xFFFF)) << 48;
}

// ===================================================================================== W: the worker decides --
// gta4_quest_cull_sh_lite (renderer quest/deferred/nd_c1_live.inc C1wFilter; host test
// quest/m28/tests/c1_lite_tests.cpp). The title's test costs +0.28..0.32 ms of title CPU per frame at c3 (~1.2 us per
// candidate, cache misses of the key and the 4.5 MiB table) and the title thread is on the critical chain. W moves the
// whole test to the worker, AFTER the lean record is expanded (QuestLeanExpandRecord), BEFORE the record is retained:
// the title path is the one of value 0 (no latch, no Set* note, no key, no lookup). The worker tests with the data the
// recorder will get -- its own key (C1WorkerKeyOf), the bank it uploads with the draw (NdAfBankFrom of the ring copy),
// the clip control after its own clamp edit, the atlas side of the draw's depth surface -- which is exactly the data of
// the check-1 geometry re-test (bad_geom: 441 011 re-tests, 0 bad on the headset): the title's mirror / owner /
// unsynced guards have nothing to guard.
//   value 1, gta4_quest_cull_sh 2: the draws proved outside are sent with kC1OriginMarked | kC1OriginW (picture
//            identical); 3: they are not retained (dropped), the check sample (check 1) is marked instead.
//   value 2 (COMPARE): the title path as gta4_quest_cull_sh says; the worker evaluates W for every candidate without
//            acting and compares it with the title's marks (title marked + W outside = agree; title marked + W keeps
//            = div, "hard" when W keeps for a data reason: inside / nonfinite / a0 / prim / decl / pos_stream / vs;
//            and the other direction from the title's keep class in origin bits 5..7: W outside + the title kept for
//            a data reason = more_hard; C1wCompare below).
// The table is the worker's own (C1Table, one thread: the seqlock is uncontended), its epoch the shared epoch (trust
// 0 -> 1 bumps it) plus a W offset (switch-on, a new negative control). A miss, a negative slot whose retry frame came
// or a stale positive slot is filled NOW (the fill rules of the Req fill: watch proofs of the resources, budget, scan),
// so W decides on the first sighting (the title needed a Req round trip: kept that frame).
inline constexpr uint32_t kC1OriginW = 1u << 4;  // the mark is the worker's own (W); the title never sets it

// The fill callback's answer (C1wDecide): a slot was written (filled), or none now.
enum C1wFillResult : uint8_t {
  kC1wFilled = 0,
  kC1wFillDefer,      // the frame's fill budget is spent
  kC1wFillRace,       // a watch proof is being rewritten
  kC1wFillResultCount
};
struct C1wOutcome {
  C1Decision dec;           // dec.keep == kC1KeepCount: outside
  bool stale_used = false;  // neg 7: a stale positive slot tested as clean (marks only)
  bool filled = false;      // a fill was asked for this candidate (miss / due negative / stale)
  uint8_t fill = kC1wFillResultCount;  // its answer
  uint32_t slot = 0;
};
// One keyed candidate on the worker (the only thread that touches `t`). The rules of the title's QuestC1Draw: a slot
// of this epoch with this key; a negative slot keeps until its retry frame; a positive slot is used only while
// clean(entry) (the watch over its VB / IB serials at the worker's time) --
// except that what the title would request (miss, due negative slot, stale positive slot) is filled now:
// fill(entry&, slot&) -> C1wFillResult; a filled slot must be positive and clean again. regs(): the host floats of the
// bank the recorder uploads with this draw (nullptr: no bank -> keep a0). counts: C1TitleCount indices.
// WHY A SLOT IS SOUND ("the worker's time is later" alone proves nothing: the fill reads the serial at the worker's
// time, possibly newer than the capture of a draw that later uses the slot). It rests on four facts of the renderer:
// (a) a captured NativeBufferResource's payload never changes (a guest change makes a new object, graphics_system.cpp
// buffer capture); (b) an object is proved (quest_watch_serial / _physical set) only while it is the CURRENT object of
// its handle and its payload equals the guest bytes at the proof's serial (the first proof at its creation,
// prove_watch; a re-proof compares the payload after arming, the reverify path); (c) the objects of one handle replace
// each other monotonically (a superseded object never becomes current again); (d) W fills only from the command in
// hand, in submission order. So a positive slot holds box(payload P) of object O with serial S at which O was current;
// a later draw (submitted after the filling one) holds O or a newer object, a newer one only after O stopped being
// current, i.e. after a write past S; clean(S) at that draw = no write since S = it holds O, payload P. The host test
// (c1_lite_tests EQUIV) models (a)-(d) including a later re-proof of a current object, and as a NEGATIVE CONTROL a
// proof of a superseded object (breaks (b)): SOUND sees it.
template <typename Fill, typename Clean, typename Regs>
C1wOutcome C1wDecide(C1Table& t, const C1PackedKey& key, uint32_t hash, uint32_t epoch, uint32_t frame, bool trusted,
                     Fill&& fill, Clean&& clean, Regs&& regs, const C1Params& prm, uint32_t neg, C1FormsMemo& memo,
                     uint64_t* counts) {
  C1wOutcome o;
  const auto keep = [&](uint8_t why) {
    o.dec = C1Decision{};
    o.dec.keep = why;
    return o;
  };
  if (!trusted) return keep(kC1KeepTrust);
  C1Entry e;
  uint32_t slot = 0;
  const C1FindResult r = C1Find(t, key, hash, epoch, e, slot);
  if (r == kC1FindTorn) {  // (cannot happen: one thread)
    ++counts[kC1TTorn];
    return keep(kC1KeepBounds);
  }
  bool need = false;
  if (r == kC1FindMiss) {
    ++counts[kC1TMiss];
    need = true;
  } else if (e.state != kC1SlotPos) {
    ++counts[kC1TNegSlot];
    if (frame < e.retry) return keep(kC1KeepBounds);
    need = true;
  } else if (!clean(e)) {
    ++counts[kC1TStale];
    if (neg == 7) o.stale_used = true;  // NEGATIVE CONTROL 7: the stale box as if clean (marks only)
    else need = true;
  } else {
    ++counts[kC1THit];
  }
  if (need) {
    ++counts[kC1TReq];
    o.filled = true;
    o.fill = fill(e, slot);
    if (o.fill != kC1wFilled || e.state != kC1SlotPos) return keep(kC1KeepBounds);
    if (!clean(e)) return keep(kC1KeepDirtyBuf);
  }
  t.hit_frame[slot].store(frame, std::memory_order_relaxed);
  o.slot = slot;
  const float* const bank = regs();
  if (!bank) return keep(kC1KeepA0);
  const uint64_t misses = memo.misses;
  const C1Forms& forms = memo.Get(bank);
  if (memo.misses == misses) ++counts[kC1TFormsMemo];
  const bool stale_used = o.stale_used;
  o.dec = C1DecideForms(forms, e.mn, e.mx, prm, neg);
  o.stale_used = stale_used;
  return o;
}
// COMPARE (value 2): W keeps a draw the title marked for a data reason (not a timing / budget / trust one).
inline bool C1wHardKeep(uint8_t keep) {
  return keep == kC1KeepInside || keep == kC1KeepNonFinite || keep == kC1KeepA0 || keep == kC1KeepPrim ||
         keep == kC1KeepDecl || keep == kC1KeepPosStream || keep == kC1KeepVs;
}

// COMPARE, the other direction: W outside where the TITLE kept for a data reason. While the title latched value 2 it
// writes the class of its keep of every candidate into origin bits 5..7 (free in title_commands.h, below the epoch
// tag; never with values 0 / 1: the bits stay 0 there). The data classes (inside / nonfinite / a0 / prim: the same
// payload, bank and arguments give the same verdict, SAME of the host test) are "hard": W outside there is a
// divergence the gate counts (more_hard); key / mirror refusals (the title's own guards on guest words W does not
// need) and timing keeps (no slot yet, stale, trust, veto, atlas) are INFO.
inline constexpr uint32_t kC1OriginTKeepShift = 5;
inline constexpr uint32_t kC1OriginTKeepMask = 7u << kC1OriginTKeepShift;
enum C1TKeepClass : uint8_t {
  kC1TkNone = 0,  // no class: not a title candidate (or the title marked / dropped it)
  kC1TkInside,
  kC1TkNonFinite,
  kC1TkA0,
  kC1TkPrim,
  kC1TkKey,     // vs / decl / pos_stream / unsynced / owner: the title's guest-word guards
  kC1TkTiming,  // atlas / bounds / dirty_buf / trust / veto
  kC1TkCount
};
inline uint8_t C1TKeepClassOf(uint8_t keep) {
  switch (keep) {
    case kC1KeepInside: return kC1TkInside;
    case kC1KeepNonFinite: return kC1TkNonFinite;
    case kC1KeepA0: return kC1TkA0;
    case kC1KeepPrim: return kC1TkPrim;
    case kC1KeepVs:
    case kC1KeepDecl:
    case kC1KeepPosStream:
    case kC1KeepUnsynced:
    case kC1KeepOwner: return kC1TkKey;
    default: return kC1TkTiming;  // atlas / bounds / dirty_buf / trust / veto
  }
}
inline uint32_t C1TKeepTag(uint8_t keep) { return uint32_t(C1TKeepClassOf(keep)) << kC1OriginTKeepShift; }
inline uint8_t C1TKeepClassOfOrigin(uint32_t origin) {
  return uint8_t((origin & kC1OriginTKeepMask) >> kC1OriginTKeepShift);
}
inline bool C1TKeepHard(uint8_t cls) { return cls >= kC1TkInside && cls <= kC1TkPrim; }
inline const char* C1TKeepClassName(uint8_t cls) {
  static const char* const kNames[kC1TkCount] = {"none", "inside", "nonfinite", "a0", "prim", "key", "timing"};
  return cls < kC1TkCount ? kNames[cls] : "?";
}
// One COMPARE candidate: W's verdict against the title's origin bits of the same draw. neg: the negative control (a
// title neg mark / neg 7 stale box tests other data: more_hard only at neg 0).
enum C1wCmpResult : uint8_t {
  kC1wCmpKeepBoth = 0,  // both keep (or the title marked a negative control and W keeps)
  kC1wCmpAgree,         // title marked (not neg), W outside
  kC1wCmpMore,          // W outside, the title kept for a key / timing reason (INFO: W decides the title's misses)
  kC1wCmpMoreHard,      // W outside, the title kept for a data reason (gate: 0)
  kC1wCmpUnseen,        // W outside, no title class: the title did not see this draw as a candidate (INFO)
  kC1wCmpDiv,           // title marked, W keeps for a timing reason
  kC1wCmpDivHard,       // title marked, W keeps for a data reason (gate: 0)
  kC1wCmpCount
};
inline uint8_t C1wCompare(bool w_outside, uint8_t w_keep, uint32_t title_origin, uint32_t neg) {
  const bool t_marked = (title_origin & kC1OriginMarked) && !(title_origin & (kC1OriginNeg | kC1OriginW));
  if (!w_outside) return t_marked ? (C1wHardKeep(w_keep) ? kC1wCmpDivHard : kC1wCmpDiv) : kC1wCmpKeepBoth;
  if (t_marked) return kC1wCmpAgree;
  const uint8_t cls = C1TKeepClassOfOrigin(title_origin);
  if (cls == kC1TkNone && !(title_origin & kC1OriginMarked)) return kC1wCmpUnseen;
  return neg == 0 && C1TKeepHard(cls) ? kC1wCmpMoreHard : kC1wCmpMore;
}

// What W does with one decided candidate (C1wFilter; std-only so the host test covers the choice).
// compare: nothing. Outside: neg 7's stale box -> a negative mark (never a drop); value 3 -> dropped, except the check
// sample (check 1 and check_pick()) which is marked; value 2 -> marked. Kept: the keep reason counted; negative
// controls 1 / 2 / 4 -> a negative mark (never a drop; pick_inner() asked only for neg 1 on an inside verdict).
// A draw that already carries the title's own C1 bits (Req / Marked / Neg / epoch tag: value 1 switched on less than
// 8 title frames ago, the title latches every 8th Present) gets no W mark (W's epoch tag ORed into the title's spoils
// both, and its W bit would skip the title mark's key check); a drop stays (W's decision stands on its own data).
// counts: C1TitleCount indices to bump (kC1TCount: none).
struct C1wAction {
  uint32_t mark = 0;  // kC1OriginMarked [| kC1OriginNeg]; the caller ORs kC1OriginW and its epoch tag
  bool drop = false;
  bool overlap = false;  // a mark withheld (the title's own bits on the draw)
  uint32_t count[2] = {kC1TCount, kC1TCount};
};
inline constexpr uint32_t kC1OriginTitleBits = kC1OriginReq | kC1OriginMarked | kC1OriginNeg | kC1OriginEpochMask;
template <typename PickInner, typename CheckPick>
C1wAction C1wAct(const C1wOutcome& out, bool compare, uint32_t mode, uint32_t neg, bool check, uint32_t title_origin,
                 PickInner&& pick_inner, CheckPick&& check_pick) {
  C1wAction a;
  if (compare) return a;
  const bool outside = out.dec.keep == kC1KeepCount;
  if (outside) {
    if (out.stale_used) {  // NEGATIVE CONTROL 7: marked, never dropped
      a.mark = kC1OriginMarked | kC1OriginNeg;
      a.count[0] = kC1TNegStale;
    } else if (mode >= 3) {
      if (check && check_pick()) {  // checked in the cull arm too (7.5)
        a.mark = kC1OriginMarked;
        a.count[0] = kC1TMarked;
        a.count[1] = kC1TCheckPass;
      } else {
        a.drop = true;
        a.count[0] = kC1TDropped;
      }
    } else {
      a.mark = kC1OriginMarked;
      a.count[0] = kC1TMarked;
    }
  } else {
    a.count[0] = kC1TKeep + (out.stale_used ? kC1KeepDirtyBuf : out.dec.keep);
    if (neg == 1 && out.dec.keep == kC1KeepInside && pick_inner()) {
      a.mark = kC1OriginMarked | kC1OriginNeg;
      a.count[1] = kC1TNegInner;
    } else if (neg == 2 && out.dec.neg_cross) {
      a.mark = kC1OriginMarked | kC1OriginNeg;
      a.count[1] = kC1TNegCross;
    } else if (neg == 4 && out.dec.neg_fake) {
      a.mark = kC1OriginMarked | kC1OriginNeg;
      a.count[1] = kC1TNegFake;
    }
  }
  if (a.mark && (title_origin & kC1OriginTitleBits)) {
    a.mark = 0;
    a.overlap = true;
    if (outside) a.count[0] = a.count[1] = kC1TCount;  // (neither marked nor dropped: counted as overlap only)
    else a.count[1] = kC1TCount;
  }
  return a;
}

// The S2-A stagger handshake in worker frames. Clock: duck-typed {std::atomic<uint32_t> frame (starts at 1),
// stagger, drop} (graphics_system.h C1wClockState; the host test's model). The worker ticks it at every Present
// whatever W does (C1wClockTick), so a stagger build noted before W's first frame still vetoes W's first
// kC1StaggerGapFrames frames (defect 4: the clock used to start only with W). The recorder notes every stagger build
// frame (C1wClockNoteStagger) and refuses a stagger build while W dropped in the last kC1StaggerGapFrames worker
// frames (C1wClockDropRecent, in C1StaggerBlocked). W's latch (C1wClockLatch): its veto, and with drops possible the
// drop frame. 0 is never a frame (C1RecentFrame: mark 0 = never).
template <typename Clock>
void C1wClockTick(Clock& c) {
  const uint32_t f = c.frame.load(std::memory_order_relaxed) + 1;
  c.frame.store(f ? f : 1u, std::memory_order_relaxed);
}
template <typename Clock>
uint32_t C1wClockNow(const Clock& c) {
  return std::max<uint32_t>(c.frame.load(std::memory_order_relaxed), 1u);
}
template <typename Clock>
void C1wClockNoteStagger(Clock& c) {
  c.stagger.store(C1wClockNow(c), std::memory_order_release);
}
template <typename Clock>
bool C1wClockDropRecent(const Clock& c) {
  return C1RecentFrame(c.frame.load(std::memory_order_relaxed), c.drop.load(std::memory_order_acquire));
}
template <typename Clock>
bool C1wClockLatch(Clock& c, bool drops) {  // true = veto (a stagger build in the last kC1StaggerGapFrames frames)
  const uint32_t f = C1wClockNow(c);
  if (drops) c.drop.store(f, std::memory_order_release);
  return C1RecentFrame(f, c.stagger.load(std::memory_order_acquire));
}

// A dropped record vs the NdCmd masks (lean_builder.inc QuestLeanExpandRecord: a record's "changed" / "dirty" groups
// are relative to the device's previous lean RECORD; nd_masks.inc NdRunLinkFail links on them). The title's drop never
// made a record; W's drop removes one AFTER the producer computed the next record's masks against it. So the next
// expanded record of the same lean frame takes the dropped one's masks ORed in: a group that differs between A and C
// differs between A and B or between B and C (changed(A->C) is inside changed(A->B) | changed(B->C)), dirty the same,
// the bool flags ORed. A record without masks stays without (nothing to widen); a dropped record without masks takes
// the next one's away (flags 0). Every link condition is "(changed & read ...) == 0" or "flag set -> refuse": wider
// masks only refuse more links, never grant one. Runs never span frames (record 0 keeps its own masks: the carry of
// another frame is dropped). Carry / masks: duck-typed (NdCmd and the renderer's C1wCarry; the host test's models).
inline constexpr uint8_t kC1wMasksValid = 1, kC1wBoolChanged = 2, kC1wBoolDirty = 4;  // NdCmd::k* (static_assert)
struct C1wMaskCarry {
  bool pending = false;
  uint32_t frame = 0;
  uint8_t flags = 0;
  uint64_t vs_changed = 0, ps_changed = 0, vs_dirty = 0, ps_dirty = 0;
};
// The record expanded after a drop (W on or off: the carry is consumed once). Returns 1 widened, 2 masks taken away,
// 0 nothing (another frame, or the record has no masks).
template <typename Carry, typename Masks>
uint32_t C1wCarryApply(Carry& c, Masks& next, uint32_t frame) {
  if (!c.pending) return 0;
  c.pending = false;
  if (c.frame != frame || !(next.flags & kC1wMasksValid)) return 0;
  if (!(c.flags & kC1wMasksValid)) {
    next.flags = 0;
    next.vs_changed = next.ps_changed = next.vs_dirty = next.ps_dirty = 0;
    return 2;
  }
  next.vs_changed |= c.vs_changed;
  next.ps_changed |= c.ps_changed;
  next.vs_dirty |= c.vs_dirty;
  next.ps_dirty |= c.ps_dirty;
  next.flags = uint8_t(next.flags | (c.flags & (kC1wBoolChanged | kC1wBoolDirty)));
  return 1;
}
// The dropped record (after its own C1wCarryApply: a run of drops accumulates).
template <typename Carry, typename Masks>
void C1wCarryTake(Carry& c, const Masks& dropped, uint32_t frame) {
  c.pending = true;
  c.frame = frame;
  c.flags = uint8_t(dropped.flags);
  c.vs_changed = dropped.vs_changed;
  c.ps_changed = dropped.ps_changed;
  c.vs_dirty = dropped.vs_dirty;
  c.ps_dirty = dropped.ps_dirty;
}

}  // namespace quest_nd
