// The std-only part of the title-thread cuts of the lean capture (gta4_quest_title_opt / gta4_quest_title_opt_check /
// gta4_quest_title_opt_nc). Renderer glue: quest/cpu/title_opt.inc (cvars, latch at the captured Present, the producer
// / worker hooks, the GTA4CPU topt line). Host test: quest/cpu/tests/title_opt_tests.cpp (bash
// quest/cpu/tests/run_title_opt_tests.sh).
//
// Every cut keeps the command stream byte-identical: with the bits 0 the renderer runs today's code (one predictable
// branch on a producer word per site); with them on the result is identical by construction, and the oracle
// (gta4_quest_title_opt_check N: every N-th decision / copy also takes today's path and compares; must-be-zero
// counters) plus the negative controls (gta4_quest_title_opt_nc: injected faults the oracle must report) prove it on
// the headset.
//
// L1, the biggest cut: the constant ring copy (QuestLeanCaptureLive C4: ~1850 memcpy of the shader-read bank prefix,
// 4.5 MB per frame into the write-combined ring) moves to the render worker. The producer still owns the bank shadow
// (host order), decides reuse / offset / size / hash exactly as today and writes the record unchanged; it only
// appends to the frame's log the 64-byte groups that changed since the bank's previous logged copy (an entry). The
// worker replays the log in order into its mirror of each bank and memcpys the same prefix to the same ring offset
// before the record is expanded. Invariant: after entry k the mirror equals the bank as it was at entry k (every
// write to a shadow bank while L1 is latched marks its groups; the first entry of every bank in every live frame
// carries the whole bank: the producer starts a new generation at each live frame open).
//
// Each frame's log is self-contained: the worker never applies a delta onto a mirror that was not written whole earlier
// in the same frame (else `unsynced`, must be 0), the entry sequence is checked per frame, and the ring copy must stay
// inside the frame's ring segment. A gap, a malformed entry or a tracking fault therefore stays inside one frame (the
// next frame rebuilds every mirror it uses); nothing depends on the order in which the worker sees a Present and the
// next frame's records.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <vector>

namespace quest_topt {

// gta4_quest_title_opt bits.
inline constexpr uint32_t kL1Ring = 1u;     // constant ring prefix copy on the render worker (log + mirror)
inline constexpr uint32_t kL3Id = 2u;       // interned-object ids: producer load + store instead of the RMW
inline constexpr uint32_t kL3Armed = 4u;    // per-draw ring-armed test on a line-private mirror (relaxed)
inline constexpr uint32_t kL2Protect = 8u;  // texset hit: prefetch the stage resources C5 protection reads
inline constexpr uint32_t kL5Late = 16u;    // Y3b node prefetch after B3 instead of after B1 (t4 bit 2 on)
inline constexpr uint32_t kL4Cmp = 32u;     // inline word compare for the lean keys and the targets raw words
inline constexpr uint32_t kCount = 64u;     // event counters of the hint levers (prefetches, compares)
inline constexpr uint32_t kTime = 128u;     // ns of the C4 copy / C5 protect (producer) and the replay (worker)
inline constexpr uint32_t kImplemented = kL1Ring | kL3Id | kL3Armed | kL2Protect | kL5Late | kL4Cmp | kCount | kTime;

// gta4_quest_title_opt_nc bits (negative controls; never in fps runs; any bit = the check on every decision).
inline constexpr uint32_t kNcMark = 1u;  // L1: one changed group per frame is not marked (a real tracking fault ->
                                         //     the mirror differs from the bank: mirror_bad, then the resync heals)
inline constexpr uint32_t kNcRef = 2u;   // L1: one reference byte of a check entry flipped (ring_bad + mirror_bad)
inline constexpr uint32_t kNcId = 4u;    // L3a: a foreign id RMW before a checked id (id_bad)
inline constexpr uint32_t kNcCmp = 8u;   // L4: the checked compare's reference answer inverted (cmp_bad)
inline constexpr uint32_t kNcArmed = 16u;  // L3b: the checked armed reference inverted (armed_bad)
inline constexpr uint32_t kNcSkip = 32u;   // L1: the worker skips one entry's ring memcpy (its stale ring bytes differ):
                                           //     a missing / late replay, which only the independent oracles see:
                                           //     the recorder's ring_validate (v_ring) and lean O1 constants (v_o1)
inline constexpr uint32_t kNcAll = kNcMark | kNcRef | kNcId | kNcCmp | kNcArmed | kNcSkip;

// ---- L1 log ---------------------------------------------------------------------------------------------------------
inline constexpr uint32_t kGroupBytes = 64;
inline constexpr uint32_t kMaxBankBytes = 4096;  // VS 64 groups; PS 56 groups (3584 B)
inline constexpr uint32_t kMaxShadows = 1024;    // mirror pairs (devices x resets); beyond: the producer copies itself
inline constexpr uint32_t kEntryFull = 1u;       // the entry carries every group of the bank (a resync)
inline constexpr uint32_t kEntryRef = 2u;        // the oracle: the whole bank (today's copy source) follows the groups

struct EntryHeader {
  uint64_t seq = 0;          // producer entry sequence (1, 2, ...): the worker checks continuity
  uint64_t groups = 0;       // the 64-byte groups whose bytes follow, ascending
  uint32_t mirror = 0;       // worker mirror index ((shadow id - 1) * 2 + bank)
  uint32_t bank_bytes = 0;   // 4096 (VS) / 3584 (PS)
  uint32_t ring_offset = 0;  // absolute byte offset of the copy in the ring (today's copy_offset)
  uint32_t need = 0;         // bytes copied (today's memcpy size)
  uint32_t flags = 0;        // kEntryFull / kEntryRef
  uint32_t pad = 0;
};
static_assert(sizeof(EntryHeader) == 40);
inline constexpr uint32_t kHeaderBytes = 48;  // header slot (16-byte multiple)
inline constexpr uint32_t kMaxEntryBytes = kHeaderBytes + 2 * kMaxBankBytes;

// The groups of a bank of `bank_bytes` (whole 64-byte groups).
inline constexpr uint64_t BankMask(uint32_t bank_bytes) {
  const uint32_t groups = bank_bytes / kGroupBytes;
  return groups >= 64 ? ~uint64_t{0} : (uint64_t{1} << groups) - 1;
}
// The groups a write of `bytes` at `offset` touches (bytes 0: none), clipped to 64 groups.
inline uint64_t RangeGroups(uint32_t offset, uint32_t bytes) {
  if (!bytes) return 0;
  const uint32_t first = offset / kGroupBytes;
  if (first >= 64) return 0;
  const uint32_t last = std::min<uint32_t>((offset + bytes - 1) / kGroupBytes, 63);
  const uint32_t count = last - first + 1;
  const uint64_t run = count >= 64 ? ~uint64_t{0} : (uint64_t{1} << count) - 1;
  return run << first;
}
inline uint32_t EntryBytes(uint64_t groups, uint32_t flags, uint32_t bank_bytes) {
  return kHeaderBytes + uint32_t(std::popcount(groups)) * kGroupBytes + ((flags & kEntryRef) ? bank_bytes : 0u);
}

// One arena slot's log: fixed chunks (allocated by the producer on first use, kept for the process; never moved
// while the worker reads them) of entries that never straddle a chunk: an entry starts where at least
// kMaxEntryBytes remain in its chunk, else at the next chunk (Align, the same rule on both sides). Positions are
// byte cursors over the concatenated chunks. Producer: Reserve + Commit; worker: At, from the cursor of the previous
// entry's end. Records / the Present publish a cursor to the worker through the render queue (render_mutex_).
class Log {
 public:
  static constexpr uint32_t kChunkBytes = 1u << 20;
  static constexpr uint32_t kMaxChunks = 48;
  static uint32_t Align(uint32_t cursor) {
    const uint32_t offset = cursor % kChunkBytes;
    return kChunkBytes - offset < kMaxEntryBytes ? cursor - offset + kChunkBytes : cursor;
  }
  // Room for an entry of `bytes` (<= kMaxEntryBytes) at the end; null when the log is full or a chunk cannot be
  // allocated (the caller then copies itself: nothing is logged).
  uint8_t* Reserve(uint32_t bytes) {
    if (bytes > kMaxEntryBytes) return nullptr;
    const uint32_t at = Align(cursor_);
    const uint32_t chunk = at / kChunkBytes;
    if (chunk >= kMaxChunks) return nullptr;
    if (!chunks_[chunk]) {
      chunks_[chunk].reset(new (std::nothrow) uint8_t[kChunkBytes]);
      if (!chunks_[chunk]) return nullptr;
    }
    pending_ = at + bytes;
    return chunks_[chunk].get() + at % kChunkBytes;
  }
  void Commit() { cursor_ = pending_; }
  uint32_t cursor() const { return cursor_; }
  void Reset() { cursor_ = pending_ = 0; }
  // The entry at or after `cursor` (the writer's Align rule) and its start.
  const uint8_t* At(uint32_t cursor, uint32_t& at) const {
    at = Align(cursor);
    const uint32_t chunk = at / kChunkBytes;
    if (chunk >= kMaxChunks || !chunks_[chunk]) return nullptr;
    return chunks_[chunk].get() + at % kChunkBytes;
  }
  uint32_t chunks() const {
    uint32_t n = 0;
    for (const auto& chunk : chunks_) n += chunk ? 1u : 0u;
    return n;
  }

 private:
  std::array<std::unique_ptr<uint8_t[]>, kMaxChunks> chunks_{};
  uint32_t cursor_ = 0;
  uint32_t pending_ = 0;
};

// Producer: the header, the groups' bytes of `bank` (host order, as the shadow holds them now) and, with kEntryRef,
// the whole bank: today's copy source, for the worker's comparison.
inline void WriteEntry(uint8_t* out, const EntryHeader& header, const uint8_t* bank) {
  std::memcpy(out, &header, sizeof(header));
  out += kHeaderBytes;
  for (uint64_t mask = header.groups; mask; mask &= mask - 1) {
    std::memcpy(out, bank + size_t(std::countr_zero(mask)) * kGroupBytes, kGroupBytes);
    out += kGroupBytes;
  }
  if (header.flags & kEntryRef) std::memcpy(out, bank, header.bank_bytes);
}
inline EntryHeader ReadHeader(const uint8_t* entry) {
  EntryHeader header;
  std::memcpy(&header, entry, sizeof(header));
  return header;
}
// Worker: the entry's groups into `mirror` (bank_bytes); returns the reference (null without kEntryRef).
inline const uint8_t* ApplyEntry(uint8_t* mirror, const EntryHeader& header, const uint8_t* entry) {
  const uint8_t* in = entry + kHeaderBytes;
  for (uint64_t mask = header.groups; mask; mask &= mask - 1) {
    std::memcpy(mirror + size_t(std::countr_zero(mask)) * kGroupBytes, in, kGroupBytes);
    in += kGroupBytes;
  }
  return (header.flags & kEntryRef) ? in : nullptr;
}

// The producer's per-bank decision at a copy: the groups to log (the whole bank when the bank's generation is not
// the current one) and whether the entry is a resync.
inline uint64_t EntryGroups(uint32_t bank_generation, uint32_t generation, uint64_t dirty, uint32_t bank_bytes,
                            bool& full) {
  full = bank_generation != generation;
  return full ? BankMask(bank_bytes) : dirty & BankMask(bank_bytes);
}

// ---- L1 protocol (the renderer's TitleOptLogCopy / TitleOptWorkerReplay wrap these; the host test drives them) ----

// The producer's L1 state: the generation (a bank logged whole under it is current; a shadow's 0 never equals it; the
// renderer starts a new one at every live frame open, so every frame's first entry of a bank is whole), the entry
// sequence, the mirror pair ids handed out.
struct L1Producer {
  uint32_t generation = 1;
  uint64_t seq = 0;
  uint32_t next_shadow = 0;
  void NextGeneration() {
    if (!++generation) ++generation;  // never 0
  }
};
struct LogCopyResult {
  bool logged = false;  // false: nothing logged (no mirror id left, or the log is full): the caller copies itself
  bool full = false;
  uint32_t bytes = 0;
  uint64_t groups = 0;
  uint8_t* entry = nullptr;  // the committed entry (the negative control may still edit its reference)
};
// A ring copy the producer decided (today: memcpy(ring + ring_offset, source, need)) as one entry. Shadow: the bank
// pair's tracking fields topt_id (0: none yet), topt_gen[2], topt_dirty[2]. `check`: the entry carries the whole bank.
template <typename Shadow>
LogCopyResult LogCopy(L1Producer& producer, Log& log, Shadow& shadow, uint32_t bank, const uint8_t* source,
                      uint32_t bank_bytes, uint32_t ring_offset, uint32_t need, bool check) {
  LogCopyResult result;
  if (!shadow.topt_id) {
    if (producer.next_shadow >= kMaxShadows) return result;
    shadow.topt_id = ++producer.next_shadow;
  }
  EntryHeader header;
  header.groups =
      EntryGroups(shadow.topt_gen[bank], producer.generation, shadow.topt_dirty[bank], bank_bytes, result.full);
  header.mirror = (shadow.topt_id - 1) * 2 + bank;
  header.bank_bytes = bank_bytes;
  header.ring_offset = ring_offset;
  header.need = need;
  header.flags = (result.full ? kEntryFull : 0u) | (check ? kEntryRef : 0u);
  const uint32_t bytes = EntryBytes(header.groups, header.flags, bank_bytes);
  uint8_t* const out = log.Reserve(bytes);
  if (!out) return result;
  header.seq = ++producer.seq;
  WriteEntry(out, header, source);
  log.Commit();
  shadow.topt_dirty[bank] = 0;
  shadow.topt_gen[bank] = producer.generation;
  result.logged = true;
  result.bytes = bytes;
  result.groups = header.groups;
  result.entry = out;
  return result;
}

// The render worker's L1 state: the replay position (lean frame, log cursor), the expected entry sequence of the
// frame (0: its first entry), the mirror of every bank ((shadow id - 1) * 2 + bank, host order, kMaxBankBytes each)
// and the frame that last wrote each mirror whole (an entry with only some groups needs it to be the current frame).
struct L1Worker {
  uint32_t frame = 0;
  uint32_t cursor = 0;
  uint64_t next_seq = 0;
  std::vector<std::unique_ptr<uint8_t[]>> mirrors;
  std::vector<uint32_t> mirror_frame;
};
struct ReplayStats {
  uint64_t entries = 0, groups = 0, ring_bytes = 0, gaps = 0, unsynced = 0, new_mirrors = 0, skip_inj = 0;
};
// Frame `frame`'s log replayed up to `end` (a record's end before its expansion; the log's cursor at the frame's
// Present), in order: each entry's groups into its mirror, then the prefix to the entry's ring offset (ring null:
// mirrors only). A new frame starts at cursor 0 and a new sequence. Frames are self-contained: replaying a frame again
// from its start (its Present after records of the next frame) writes the same bytes again.
// - gaps: a sequence break inside the frame (entries skipped), or a malformed entry: a bad position / size, or a ring
//   copy outside [ring_lo, ring_hi) (the frame's ring segment): nothing more is written, the rest of the frame is
//   skipped.
// - unsynced: an entry with only some groups onto a mirror not written whole in this frame (the producer did not
//   start the frame's generation).
// Both must be 0; a frame with one leaves the next frame unaffected. skip_ring (negative control kNcSkip): while > 0,
// one entry whose ring bytes differ from the mirror's prefix is not copied (decremented; stats.skip_inj).
// on_ref(header, mirror, reference) for a check entry, after the ring copy.
template <typename OnRef>
void Replay(L1Worker& worker, const Log& log, uint32_t frame, uint32_t end, uint8_t* ring, uint64_t ring_lo,
            uint64_t ring_hi, uint32_t& skip_ring, ReplayStats& stats, OnRef&& on_ref) {
  if (worker.frame != frame) {
    worker.frame = frame;
    worker.cursor = 0;
    worker.next_seq = 0;
  }
  while (worker.cursor < end) {
    uint32_t at = 0;
    const uint8_t* const entry = log.At(worker.cursor, at);
    const EntryHeader header = entry && at < end ? ReadHeader(entry) : EntryHeader{};
    if (!entry || at >= end || header.mirror >= kMaxShadows * 2 || header.bank_bytes > kMaxBankBytes ||
        header.bank_bytes % kGroupBytes || header.need > header.bank_bytes || !header.seq ||
        at + EntryBytes(header.groups, header.flags, header.bank_bytes) > end ||
        (ring && header.need &&
         (header.ring_offset < ring_lo || uint64_t(header.ring_offset) + header.need > ring_hi))) [[unlikely]] {
      ++stats.gaps;
      worker.cursor = end;
      return;
    }
    if (worker.next_seq && header.seq != worker.next_seq) [[unlikely]] ++stats.gaps;
    worker.next_seq = header.seq + 1;
    if (header.mirror >= worker.mirrors.size()) {
      worker.mirrors.resize(header.mirror + 1);
      worker.mirror_frame.resize(header.mirror + 1, 0);
    }
    std::unique_ptr<uint8_t[]>& mirror = worker.mirrors[header.mirror];
    if (!mirror) {
      mirror.reset(new uint8_t[kMaxBankBytes]());
      ++stats.new_mirrors;
    }
    if (header.flags & kEntryFull) worker.mirror_frame[header.mirror] = frame;
    else if (worker.mirror_frame[header.mirror] != frame) [[unlikely]] ++stats.unsynced;
    const uint8_t* const reference = ApplyEntry(mirror.get(), header, entry);
    if (ring && header.need) {
      if (skip_ring && std::memcmp(ring + header.ring_offset, mirror.get(), header.need) != 0) [[unlikely]] {
        --skip_ring;  // the negative control: this copy never reaches the ring
        ++stats.skip_inj;
      } else {
        std::memcpy(ring + header.ring_offset, mirror.get(), header.need);
      }
    }
    if (reference) [[unlikely]] on_ref(header, static_cast<const uint8_t*>(mirror.get()), reference);
    ++stats.entries;
    stats.groups += uint64_t(std::popcount(header.groups));
    stats.ring_bytes += header.need;
    worker.cursor = at + EntryBytes(header.groups, header.flags, header.bank_bytes);
  }
}
// The producer ring segment of lean frame `frame` (QuestLeanBeginLiveFrame: base + (frame % segments) * bytes),
// clipped to the buffer: the only bytes the frame's entries may write.
struct RingRange {
  uint64_t lo = 0, hi = 0;
};
inline RingRange SegmentRange(uint64_t base, uint64_t segment_bytes, uint32_t segments, uint64_t capacity,
                              uint32_t frame) {
  RingRange range;
  if (!segments || !segment_bytes) return range;
  range.lo = std::min<uint64_t>(base + uint64_t(frame % segments) * segment_bytes, capacity);
  range.hi = std::min<uint64_t>(range.lo + segment_bytes, capacity);
  return range;
}

// A check entry: the first byte where the mirror differs from today's copy source (the whole bank) and where the ring
// bytes differ from today's bytes (UINT32_MAX: none; ring null: not compared). ring_at is a self-consistency check
// only (bytes this thread has just copied from the mirror, at the same offset): it cannot see a reader that runs
// before the replay, a wrong offset or a later overwrite. Those are the independent oracles' job (the recorder's
// ring_validate re-hash against the producer's XXH3 of the bank; lean O1's constants part), proven by kNcSkip.
inline void CompareReference(const EntryHeader& header, const uint8_t* mirror, const uint8_t* reference,
                             const uint8_t* ring, uint32_t& mirror_at, uint32_t& ring_at) {
  mirror_at = ring_at = UINT32_MAX;
  for (uint32_t i = 0; i < header.bank_bytes; ++i) {
    if (mirror[i] != reference[i]) {
      mirror_at = i;
      break;
    }
  }
  if (!ring || !header.need || std::memcmp(ring + header.ring_offset, reference, header.need) == 0) return;
  for (uint32_t i = 0; i < header.need; ++i) {
    if (ring[header.ring_offset + i] != reference[i]) {
      ring_at = i;
      break;
    }
  }
}

// ---- L4 -------------------------------------------------------------------------------------------------------------
// Equality of `bytes` (a multiple of 4) at a and b: the result of memcmp(a, b, bytes) == 0, inline (no libc call /
// ifunc; 8-byte loads OR-accumulated per 32 bytes with an early exit).
inline bool BytesEqual(const void* a, const void* b, size_t bytes) {
  const auto* x = static_cast<const uint8_t*>(a);
  const auto* y = static_cast<const uint8_t*>(b);
  size_t i = 0;
  for (; i + 32 <= bytes; i += 32) {
    uint64_t a0, a1, a2, a3, b0, b1, b2, b3;
    std::memcpy(&a0, x + i, 8);
    std::memcpy(&a1, x + i + 8, 8);
    std::memcpy(&a2, x + i + 16, 8);
    std::memcpy(&a3, x + i + 24, 8);
    std::memcpy(&b0, y + i, 8);
    std::memcpy(&b1, y + i + 8, 8);
    std::memcpy(&b2, y + i + 16, 8);
    std::memcpy(&b3, y + i + 24, 8);
    if (((a0 ^ b0) | (a1 ^ b1) | (a2 ^ b2) | (a3 ^ b3)) != 0) return false;
  }
  for (; i + 8 <= bytes; i += 8) {
    uint64_t p, q;
    std::memcpy(&p, x + i, 8);
    std::memcpy(&q, y + i, 8);
    if (p != q) return false;
  }
  for (; i + 4 <= bytes; i += 4) {
    uint32_t p, q;
    std::memcpy(&p, x + i, 4);
    std::memcpy(&q, y + i, 4);
    if (p != q) return false;
  }
  for (; i < bytes; ++i)
    if (x[i] != y[i]) return false;
  return true;
}

// ---- counters and the line ------------------------------------------------------------------------------------------
enum Counter : uint32_t {
  // L1 producer (window totals; printed per frame).
  kEntries, kGroups, kLogBytes, kFull, kFallback, kCopiesTotal,
  // L1 worker.
  kWEntries, kWGroups, kWRingBytes, kWFrames,
  // Hint levers (kCount bit).
  kPfProtect, kPfNodeLate, kCmpCalls, kIds,
  // Timing (kTime bit), ns.
  kC4Ns, kC5Ns, kWNs,
  // Must be 0 (outside negative-control windows). v_ring / v_o1: the independent oracles while the bits are on (the
  // recorder's ring_validate mismatches; lean O1 audited records whose constants part differs).
  kRingBad, kMirrorBad, kGap, kUnsynced, kIdBad, kArmedBad, kCmpBad, kVRing, kVO1,
  // Checks (window totals).
  kChkL1, kChkId, kChkArmed, kChkCmp, kArmedLag,
  // Negative controls (injections) and their misses.
  kNcMarkInj, kNcRefInj, kNcIdInj, kNcCmpInj, kNcArmedInj, kNcSkipInj, kNcMiss,
  // Gauges.
  kLogChunks, kMirrors, kGeneration,
  kCounterCount
};
inline constexpr const char* kCounterNames[kCounterCount] = {
    "entries", "groups", "log_kb", "full", "fallback", "copies",
    "w_entries", "w_groups", "w_ring_kb", "w_frames",
    "pf_prot", "pf_node", "cmp", "ids",
    "c4_us", "c5_us", "w_us",
    "ring_bad", "mirror_bad", "gap", "unsynced", "id_bad", "armed_bad", "cmp_bad", "v_ring", "v_o1",
    "l1", "id", "armed", "cmp", "armed_lag",
    "mark_inj", "ref_inj", "id_inj", "cmp_inj", "armed_inj", "skip_inj", "miss",
    "chunks", "mirrors", "gen"};
using Counts = std::array<uint64_t, kCounterCount>;

// A requested control that injected nothing or whose injection was not reported (each one a miss).
inline uint64_t NcMisses(const Counts& c, uint32_t nc) {
  uint64_t miss = 0;
  if ((nc & kNcMark) && (!c[kNcMarkInj] || !c[kMirrorBad])) ++miss;
  if ((nc & kNcRef) && (!c[kNcRefInj] || !c[kRingBad] || !c[kMirrorBad])) ++miss;
  if ((nc & kNcId) && (!c[kNcIdInj] || !c[kIdBad])) ++miss;
  if ((nc & kNcCmp) && (!c[kNcCmpInj] || !c[kCmpBad])) ++miss;
  if ((nc & kNcArmed) && (!c[kNcArmedInj] || !c[kArmedBad])) ++miss;
  // A skipped ring copy must be seen by both independent oracles (gta4_native_worker_constant_ring_validate and
  // gta4_quest_lean_audit on); ring_bad (this thread's own re-read) does not count.
  if ((nc & kNcSkip) && (!c[kNcSkipInj] || !c[kVRing] || !c[kVO1])) ++miss;
  return miss;
}
// bad=1: outside nc windows any must-be-zero counter; inside them a missed control or a bad of a kind not injected.
inline bool AnyBad(const Counts& c, uint32_t nc) {
  if (c[kGap] || c[kUnsynced]) return true;
  const bool l1_inj = c[kNcMarkInj] || c[kNcRefInj] || c[kNcSkipInj];
  // Wrong ring bytes reach the readers only with an unmarked group (nc 1) or a skipped copy (nc 32).
  const bool ring_inj = c[kNcMarkInj] || c[kNcSkipInj];
  if (!nc)
    return c[kRingBad] || c[kMirrorBad] || c[kIdBad] || c[kArmedBad] || c[kCmpBad] || c[kVRing] || c[kVO1];
  if (NcMisses(c, nc)) return true;
  if ((c[kRingBad] || c[kMirrorBad]) && !l1_inj) return true;
  if ((c[kVRing] || c[kVO1]) && !ring_inj) return true;
  if (c[kIdBad] && !c[kNcIdInj]) return true;
  if (c[kCmpBad] && !c[kNcCmpInj]) return true;
  if (c[kArmedBad] && !c[kNcArmedInj]) return true;
  return false;
}

// GTA4CPU topt w= bits= chk= nc= s= frames= bad= | l1 <per frame> | hint <per frame> | t <us per frame>
//   | must ... | chk ... | nc ... | gauge ...
inline std::string FormatLine(uint64_t serial, uint32_t bits, uint32_t check, uint32_t nc, double seconds,
                              uint64_t frames, Counts c) {
  using u = unsigned long long;
  c[kNcMiss] = NcMisses(c, nc);
  char b[256];
  std::string s;
  std::snprintf(b, sizeof(b), "GTA4CPU topt w=%llu bits=%u chk=%u nc=%u s=%.1f frames=%llu bad=%d", u(serial), bits,
                check, nc, seconds, u(frames), AnyBad(c, nc) ? 1 : 0);
  s += b;
  const double f = frames ? double(frames) : 1.0;
  const auto per_frame = [&](const char* name, uint32_t first, uint32_t last) {
    s += " | ";
    s += name;
    for (uint32_t i = first; i <= last; ++i) {
      double v = double(c[i]);
      if (i == kLogBytes || i == kWRingBytes) v /= 1024.0;
      if (i >= kC4Ns && i <= kWNs) v /= 1000.0;
      std::snprintf(b, sizeof(b), " %s=%.1f", kCounterNames[i], v / f);
      s += b;
    }
  };
  const auto totals = [&](const char* name, uint32_t first, uint32_t last) {
    s += " | ";
    s += name;
    for (uint32_t i = first; i <= last; ++i) {
      std::snprintf(b, sizeof(b), " %s=%llu", kCounterNames[i], u(c[i]));
      s += b;
    }
  };
  per_frame("l1", kEntries, kWFrames);
  per_frame("hint", kPfProtect, kIds);
  per_frame("t", kC4Ns, kWNs);
  totals("must", kRingBad, kVO1);
  totals("chk", kChkL1, kArmedLag);
  totals("nc", kNcMarkInj, kNcMiss);
  totals("gauge", kLogChunks, kGeneration);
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

// ---- L3a ------------------------------------------------------------------------------------------------------------
// The producer's id allocation without the atomic RMW: the only writers of the id counter run on the producer under
// command_capture_mutex_, so load + store yields the same sequence as fetch_add. `expect` is the value the producer
// stored last (0: unknown, after a latch change); a checked allocation that loads anything else saw a foreign writer.
struct IdState {
  uint64_t expect = 0;
  uint32_t phase = 0;
};
// Returns the id (the counter's old value). check: compare the loaded value with `expect` (bad on a difference);
// inject: a foreign RMW first (the negative control).
inline uint64_t NextId(std::atomic<uint64_t>& next, IdState& state, bool check, bool inject, bool& bad) {
  if (inject) next.fetch_add(1, std::memory_order_relaxed);
  const uint64_t id = next.load(std::memory_order_relaxed);
  bad = check && state.expect && id != state.expect;
  next.store(id + 1, std::memory_order_relaxed);
  state.expect = id + 1;
  return id;
}

}  // namespace quest_topt
