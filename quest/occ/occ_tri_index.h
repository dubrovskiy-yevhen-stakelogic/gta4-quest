// SPLIT CENSUS: the per-triangle pass' index reads (gta4_quest_occ_split bit 4; quest/occ/occ_split_rec.inc
// OccSplitDraw step 7). Std only; host tests quest/occ/tests/occ_tri_index_tests.cpp (AddressSanitizer + a guard
// page). DIAGNOSTIC: it only reads; the picture never changes.
//
// SIGSEGV SEGV_ACCERR in the GtaRecorder at a page boundary, in the lo / hi loop of the old step 7, which read every
// index through one lambda `index32 ? memcpy 4 bytes: memcpy 2 bytes`. In the Android build (-O3 + the PGO profile,
// NDK r29) that loop was vectorized with BOTH loads unconditional and the lanes picked by a mask
// (librexgpu-gta4-native.so, 0x1ca5e90..0x1ca5ee8: ldp q18,q19 = 16 x u16 at index_bytes + 32 k, ldp q22,q21 / q25,q24
// = 16 x u32 at index_bytes + 64 k, bif by w27 = index32): a 16-bit draw read 4 * count bytes, twice its indices. The
// registers of the crash (x27 = 0: a 16-bit draw; x8 = 0x702 = 1794 indices; index_bytes = ...df000) put the 16-bit
// reads at 0 .. 3588 bytes and the faulting 32-bit load at +4096: the next page, not readable. The bytes the GS hands
// over (host_index_count * element) were all there; the over-read was the compiler's.
// Here: (1) the width is a template parameter, so no loop holds a load of the other width; (2) before any read, the
// indices must lie in a region OccSplitDraw can name (TriIndexAvail: the draw's host index payload, its reordered
// copy, its fan, the frame's upload ring), count * width within it (TriIndexCheck); otherwise the pass is skipped for
// the draw and the reason counted (TriIndexRefusals: the line's `trirefuse=src,short`).
//
// Mutation hooks (OCC_TRI_MUTANT, host tests only; 0 in every real build): 1 the bound removed (every pointer passes),
// 2 the region's offset ignored (avail = the whole region from any pointer in it), 3 a refusal not counted.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

#ifndef OCC_TRI_MUTANT
#define OCC_TRI_MUTANT 0
#endif

namespace quest_occ {

inline constexpr uint32_t kTriIdxOk = 0;     // count indices of the width lie in a named region
inline constexpr uint32_t kTriIdxSrc = 1;    // the pointer lies in no region OccSplitDraw can name
inline constexpr uint32_t kTriIdxShort = 2;  // count * width runs past the region's end
inline constexpr uint32_t kTriIdxKinds = 3;

// The bytes readable from p inside [base, base + size) (0: p is not in it). Integer compares: the region and p may be
// different objects.
inline size_t TriIndexAvail(const uint8_t* p, const uint8_t* base, size_t size) {
  if (!p || !base || !size) return 0;
  const uintptr_t a = reinterpret_cast<uintptr_t>(p), b = reinterpret_cast<uintptr_t>(base);
  if (a < b || a - b >= size) return 0;
#if OCC_TRI_MUTANT == 2
  return size;  // MUTANT 2: the offset of p in the region ignored
#else
  return size - size_t(a - b);
#endif
}

// kTriIdxOk when `count` indices of the width can be read from p (avail = TriIndexAvail of the region holding p).
inline uint32_t TriIndexCheck(const uint8_t* p, size_t avail, uint32_t count, bool index32) {
#if OCC_TRI_MUTANT == 1
  (void)avail, (void)count, (void)index32;
  return p ? kTriIdxOk : kTriIdxSrc;  // MUTANT 1: the bound removed
#else
  if (!p || !avail) return kTriIdxSrc;
  return uint64_t(count) * (index32 ? 4u : 2u) <= uint64_t(avail) ? kTriIdxOk : kTriIdxShort;
#endif
}

// Index i of a buffer of one width (Index = uint16_t / uint32_t, host endian; the caller checked i < count).
template <typename Index>
inline uint32_t TriIndexLoad(const uint8_t* p, uint32_t i) {
  static_assert(sizeof(Index) == 2 || sizeof(Index) == 4);
  Index v;
  std::memcpy(&v, p + size_t(i) * sizeof(Index), sizeof(Index));
  return uint32_t(v);
}

// lo / hi of indices [0, count) of one width (UINT32_MAX / 0 when count is 0). Reads count * sizeof(Index) bytes.
template <typename Index>
inline void TriIndexMinMax(const uint8_t* p, uint32_t count, uint32_t& lo, uint32_t& hi) {
  lo = UINT32_MAX, hi = 0;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t v = TriIndexLoad<Index>(p, i);
    lo = v < lo ? v : lo;
    hi = v > hi ? v : hi;
  }
}

// The window's refusals of the pass (reset with the occ-split line): [kTriIdxSrc], [kTriIdxShort].
struct TriIndexRefusals {
  uint64_t n[kTriIdxKinds] = {};
  void Note(uint32_t why) {
#if OCC_TRI_MUTANT == 3
    (void)why;  // MUTANT 3: a refusal not counted
#else
    if (why && why < kTriIdxKinds) ++n[why];
#endif
  }
  // the line's token: " trirefuse=<src>,<short>"
  std::string Token() const {
    return " trirefuse=" + std::to_string(n[kTriIdxSrc]) + "," + std::to_string(n[kTriIdxShort]);
  }
};

}  // namespace quest_occ
