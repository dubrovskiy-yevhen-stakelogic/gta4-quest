// R7 v2 A-full, step S9: the std-only parts of the run path in shadow -- the record list L of a
// family, the worker's window placement, the byte writers of a record window and the O-R byte
// checks. Host test: quest/deferred/tests/nd_af_runs_tests.cpp (run_af_runs_tests.sh).
// Header-only, std only, no namespace of its own (as nd_af_block_plan.h). It includes what it
// uses (S10: it compiles on its own): the std headers, nd_af_sim.h (NdAfWindowCap) and
// nd_af_ring.h (NdAfRingWindowStart, kNdAfRingWindowBytes; std-only part of nd_af_layout.h).
// Inside rex::graphics::gta4_native (nd_af_runs.inc) the std headers are already included by
// graphics_system.cpp, so their include guards make these lines no-ops there.
//
// THE WINDOW, bytes from its start (a multiple of 64 in the record ring):
//   [0, 4096)            the VS bank of the window's first member (host order), the registers
//                        the nd-VS reads outside L_vs (equal for every member by the link rule)
//   [4096, 4112)         header uvec4 {nwin - 1, 0, 0, 0}
//   [4112 + q*R*16, ..)  record of slot q: R registers of 16 bytes in the order of L
// L = c0..c11 (bank 0), then the PS registers inside V_ps (bank 1, ascending), then the shared
// registers of L_sh (bank 2, ascending): NdAfRecordList. A register past the bytes a bank
// uploads (NativeConstantUploadPrefix: the stock modules never read it) is written as zeros on
// both sides, so the O-R comparison is the same rule.
//
// WHO WRITES: the render worker (WriteWorkerRingConstants, in command order) places windows and
// writes the prefix, the VS / PS slots and the header (NdAfWorkerStep decides, NdAfWritePrefix
// / NdAfWriteRecord / NdAfWriteHeader write); the recorder writes the shared slots (descriptor
// indices exist only on the recorder) with NdAfWriteSlots(bank 2).
//
// NdAfWorkerStep (one call per draw the worker sees, `link` = the draw continues the previous
// one by items 1-5 of the earlier version): a link from an unplaced draw opens a window (the
// previous draw is slot 0, this one slot 1); a link from a placed draw appends (slot nwin) or,
// when the window holds NdAfWindowCap(R) members, starts a new window with this draw as slot 0
// (a "chunk"); no link closes the window. A new ring frame (serial) restarts the segment
// cursor. A window must fit below kNdAfRingStartBytes (its 64 KiB always fits in the segment
// tail); otherwise the draw stays unplaced (`full`).
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

#include "nd_af_ring.h"
#include "nd_af_sim.h"

constexpr uint32_t kNdAfWinHeader = 4096;   // header uvec4 {nwin - 1, 0, 0, 0}
constexpr uint32_t kNdAfWinRecords = 4112;  // record 0
constexpr uint32_t kNdAfWinPrefix = 4096;   // VS bank prefix

struct NdAfSlotSrc {
  uint8_t bank = 0;  // 0 VS, 1 PS, 2 shared
  uint8_t reg = 0;
};

// L of a family: c0..c11, the PS registers of `ps_read_regs` inside the groups `v_ps` (4
// registers per 64-byte group, as nd_masks.inc NdRegsInGroups), the shared
// registers set in `shared_regs` (registers 0..63 of the shared block; the caller masks them to
// the L_sh ranges). |L| = 12 + NdRegsInGroups(ps_read_regs, v_ps) + popcount(shared_regs) =
// NdDrawFacts::regs.
inline std::vector<NdAfSlotSrc> NdAfRecordList(const std::array<uint64_t, 4>& ps_read_regs,
                                               uint64_t v_ps, uint64_t shared_regs) {
  std::vector<NdAfSlotSrc> list;
  for (uint32_t r = 0; r < 12; ++r) list.push_back({0, uint8_t(r)});
  for (uint32_t r = 0; r < 256; ++r) {
    if (!((v_ps >> (r / 4)) & 1u)) continue;
    if ((ps_read_regs[r >> 6] >> (r & 63)) & 1u) list.push_back({1, uint8_t(r)});
  }
  for (uint32_t r = 0; r < 64; ++r)
    if ((shared_regs >> r) & 1u) list.push_back({2, uint8_t(r)});
  return list;
}

// One 16-byte register of a host-order bank of `bytes` uploaded bytes (zeros past them).
inline void NdAfReadReg(const uint8_t* bank, uint32_t bytes, uint32_t reg, uint8_t out[16]) {
  const uint64_t at = uint64_t(reg) * 16;
  if (bank && at + 16 <= bytes) std::memcpy(out, bank + at, 16);
  else std::memset(out, 0, 16);
}

// ---- constant banks in host order ----
// The bytes a draw's VS / PS bank uploads (`want` = NativeConstantUploadPrefix or the whole bank),
// in host order, as the worker ring holds them. Two sources:
//  * the version's materialized GUEST bytes (old-path draws: SnapshotDrawConstants materializes
//    them before WriteWorkerRingConstants), swapped per 32-bit word;
//  * a lean expansion's version (gta4_quest_lean 2, quest/lean/lean_builder.inc
//    QuestLeanExpandRecord): no materialized bytes (lazy), but `quest_lean_host` names the
//    producer's HOST-order ring copy (`quest_lean_host_bytes`, the prefix the shaders read; it
//    lives until the GPU completed its lean frame).
// root cause: S9 / S10 read only the first source, and the worker hook sat in
// WriteWorkerRingConstants, which lean expansions never call -- yet only lean draws carry the
// NdCmd masks the link rule requires (kNdLinkMask), so the worker never linked a draw:
// windows_pf=0, no run predicted, no live run, O-G alt 3 'afull3-no-runs'.
struct NdAfBankSrc {
  std::shared_ptr<const std::vector<uint8_t>> guest;  // materialized guest bytes (kept alive)
  const uint8_t* host = nullptr;                      // lean ring copy (host order)
  uint32_t bytes = 0;                                 // uploaded bytes; 0 = no source
  explicit operator bool() const { return bytes != 0; }
};

// `Version`: ConstantStateVersion or a test double with the same four fields.
template <typename Version>
NdAfBankSrc NdAfBankFrom(const Version* v, uint32_t want) {
  NdAfBankSrc b;
  if (!v || !want) return b;
  auto m = v->materialized;
  if (m && m->size() >= want && (!v->materialized_bytes || v->materialized_bytes >= want)) {
    b.guest = std::move(m);
    b.bytes = want;
  } else if (v->quest_lean_host && v->quest_lean_host_bytes >= want) {
    b.host = v->quest_lean_host;
    b.bytes = want;
  }
  return b;
}

// The first min(bytes, limit) bytes of the bank in host order into `out` (whole 32-bit words).
inline void NdAfBankCopyHost(const NdAfBankSrc& b, uint8_t* out, uint32_t limit) {
  const uint32_t n = std::min(b.bytes, limit) & ~3u;
  if (!n) return;
  if (b.guest) {
    const uint8_t* in = b.guest->data();
    for (uint32_t i = 0; i < n; i += 4) {
      out[i] = in[i + 3];
      out[i + 1] = in[i + 2];
      out[i + 2] = in[i + 1];
      out[i + 3] = in[i];
    }
  } else if (b.host) {
    std::memcpy(out, b.host, n);
  }
}

// ---- worker placement ----
struct NdAfWorkerWindow {
  uint32_t serial = 0;  // ring frame the cursor belongs to
  uint64_t cursor = 0;  // bytes of the segment in use
  bool open = false;    // the previous draw is the last slot of window `start`
  uint64_t start = 0;
  uint32_t nwin = 0, regs = 0;
  // Counters (whole session).
  uint64_t windows = 0, records = 0, chunks = 0, full = 0, closes = 0;
};

struct NdAfWorkerPlace {
  bool open_window = false;  // a new window starts at `start`: write its prefix
  bool head = false;         // the previous draw becomes slot 0 of it (record from its banks)
  bool placed = false;       // this draw has slot `q` of window `start`
  uint64_t start = 0;        // window offset from the segment base
  uint32_t q = 0;
  uint32_t nwin = 0;         // header value + 1 after this step
};

inline NdAfWorkerPlace NdAfWorkerStep(NdAfWorkerWindow& w, uint32_t serial, bool link,
                                      uint32_t regs) {
  NdAfWorkerPlace p;
  if (serial != w.serial) {
    w.serial = serial;
    w.cursor = 0;
    w.open = false;
  }
  const uint32_t cap = NdAfWindowCap(regs);
  if (!link || regs == 0 || cap < 2 || (w.open && regs != w.regs)) {
    if (w.open) ++w.closes;
    w.open = false;
    return p;
  }
  const auto open = [&](uint32_t members) {
    const uint64_t start = NdAfRingWindowStart(w.cursor);
    if (start == UINT64_MAX) {
      ++w.full;
      w.open = false;
      return false;
    }
    w.open = true;
    w.start = start;
    w.nwin = members;
    w.regs = regs;
    w.cursor = start + kNdAfWinRecords + uint64_t(members) * regs * 16;
    ++w.windows;
    p.open_window = true;
    p.start = start;
    return true;
  };
  if (!w.open) {
    if (!open(2)) return p;
    p.head = true;
    p.placed = true;
    p.q = 1;
    p.nwin = 2;
    w.records += 2;
    return p;
  }
  if (w.nwin < cap) {
    p.placed = true;
    p.start = w.start;
    p.q = w.nwin++;
    p.nwin = w.nwin;
    w.cursor = w.start + kNdAfWinRecords + uint64_t(w.nwin) * regs * 16;
    ++w.records;
    return p;
  }
  ++w.chunks;  // full window: this draw is slot 0 of the next chunk
  if (!open(1)) return p;
  p.placed = true;
  p.q = 0;
  p.nwin = 1;
  ++w.records;
  return p;
}

// ---- writers (window = the window's first byte; host or write-combined memory) ----
inline void NdAfWritePrefix(uint8_t* window, const uint8_t* vs_bank, uint32_t vs_bytes) {
  const uint32_t n = vs_bank ? std::min<uint32_t>(vs_bytes, kNdAfWinPrefix) : 0;
  uint8_t tmp[kNdAfWinPrefix];
  if (n) std::memcpy(tmp, vs_bank, n);
  std::memset(tmp + n, 0, kNdAfWinPrefix - n);
  std::memcpy(window, tmp, kNdAfWinPrefix);
}

inline void NdAfWriteHeader(uint8_t* window, uint32_t nwin) {
  const uint32_t header[4] = {nwin ? nwin - 1 : 0, 0, 0, 0};
  std::memcpy(window + kNdAfWinHeader, header, 16);
}

inline uint8_t* NdAfRecordAt(uint8_t* window, uint32_t q, uint32_t regs, uint32_t slot) {
  return window + kNdAfWinRecords + (uint64_t(q) * regs + slot) * 16;
}

// The slots of record q whose source bank is `bank` (0 VS, 1 PS, 2 shared) from that host-order
// bank (`bytes` uploaded bytes). The other slots are not touched.
inline void NdAfWriteSlots(uint8_t* window, uint32_t q, const std::vector<NdAfSlotSrc>& list,
                           uint32_t bank, const uint8_t* source, uint32_t bytes) {
  const uint32_t regs = uint32_t(list.size());
  for (uint32_t i = 0; i < regs; ++i) {
    if (list[i].bank != bank) continue;
    uint8_t reg[16];
    NdAfReadReg(source, bytes, list[i].reg, reg);
    std::memcpy(NdAfRecordAt(window, q, regs, i), reg, 16);
  }
}

// The worker's record: VS and PS slots from the member's banks, shared slots zero (the recorder
// writes them).
inline void NdAfWriteRecord(uint8_t* window, uint32_t q, const std::vector<NdAfSlotSrc>& list,
                            const uint8_t* vs_bank, uint32_t vs_bytes, const uint8_t* ps_bank,
                            uint32_t ps_bytes) {
  NdAfWriteSlots(window, q, list, 0, vs_bank, vs_bytes);
  NdAfWriteSlots(window, q, list, 1, ps_bank, ps_bytes);
  NdAfWriteSlots(window, q, list, 2, nullptr, 0);
}

// ---- O-R: one member against the window it is placed in ----
struct NdAfOrCounts {
  uint64_t members = 0, regs = 0;
  uint64_t hdr = 0;       // header nwin - 1 < q
  uint64_t rec_vs = 0, rec_ps = 0, rec_sh = 0;  // slot != the member's register
  uint64_t prefix = 0;    // a VS register read outside L_vs differs from the member's
  uint64_t ps_rest = 0;   // a PS register read outside L_ps differs from the window head's
  uint64_t sh_rest = 0;   // shared bytes outside L_sh differ from the head's (caller)
  uint64_t Diffs() const { return hdr + rec_vs + rec_ps + rec_sh + prefix + ps_rest + sh_rest; }
  void Add(const NdAfOrCounts& o) {
    members += o.members; regs += o.regs; hdr += o.hdr; rec_vs += o.rec_vs; rec_ps += o.rec_ps;
    rec_sh += o.rec_sh; prefix += o.prefix; ps_rest += o.ps_rest; sh_rest += o.sh_rest;
  }
};

struct NdAfOrBanks {
  const uint8_t* vs = nullptr;  // host order
  uint32_t vs_bytes = 0;
  const uint8_t* ps = nullptr;
  uint32_t ps_bytes = 0;
  const uint8_t* sh = nullptr;  // NativeSharedConstants bytes (null: shared slots not checked)
  uint32_t sh_bytes = 0;
};

// `window`: a copy of the window's bytes (kNdAfRingWindowBytes); `member`: the member's banks as
// the old path binds them; `head_ps`: the PS bank the run binds (the window's head); the read
// masks of the family's VS / PS (per register). Returns the diffs added.
inline uint64_t NdAfOrMember(const uint8_t* window, uint32_t q, const std::vector<NdAfSlotSrc>& list,
                             const NdAfOrBanks& member, const uint8_t* head_ps,
                             uint32_t head_ps_bytes, const std::array<uint64_t, 4>& vs_read,
                             const std::array<uint64_t, 4>& ps_read, NdAfOrCounts& c) {
  const uint64_t before = c.Diffs();
  ++c.members;
  const uint32_t regs = uint32_t(list.size());
  uint32_t header = 0;
  std::memcpy(&header, window + kNdAfWinHeader, 4);
  if (header < q) ++c.hdr;
  std::array<bool, 256> in_ps{};
  for (uint32_t i = 0; i < regs; ++i) {
    const NdAfSlotSrc s = list[i];
    uint8_t want[16];
    if (s.bank == 0) NdAfReadReg(member.vs, member.vs_bytes, s.reg, want);
    else if (s.bank == 1) NdAfReadReg(member.ps, member.ps_bytes, s.reg, want);
    else if (member.sh) NdAfReadReg(member.sh, member.sh_bytes, s.reg, want);
    else continue;
    if (s.bank == 1) in_ps[s.reg] = true;
    ++c.regs;
    if (std::memcmp(window + kNdAfWinRecords + (uint64_t(q) * regs + i) * 16, want, 16) != 0)
      ++(s.bank == 0 ? c.rec_vs : s.bank == 1 ? c.rec_ps : c.rec_sh);
  }
  for (uint32_t r = 12; r < 256; ++r) {
    if (!((vs_read[r >> 6] >> (r & 63)) & 1u)) continue;
    uint8_t want[16];
    NdAfReadReg(member.vs, member.vs_bytes, r, want);
    ++c.regs;
    if (r * 16 + 16 > kNdAfWinPrefix || std::memcmp(window + r * 16, want, 16) != 0) ++c.prefix;
  }
  for (uint32_t r = 0; r < 256; ++r) {
    if (!((ps_read[r >> 6] >> (r & 63)) & 1u) || in_ps[r]) continue;
    uint8_t want[16], got[16];
    NdAfReadReg(member.ps, member.ps_bytes, r, want);
    NdAfReadReg(head_ps, head_ps_bytes, r, got);
    ++c.regs;
    if (std::memcmp(want, got, 16) != 0) ++c.ps_rest;
  }
  return c.Diffs() - before;
}

// ---- run decisions (O-R part 1) ----
// The recorder's prediction at a head against the run the title-order feed observed there.
enum NdAfRunCmp : uint8_t { kNdAfCmpEqual, kNdAfCmpLong, kNdAfCmpShort, kNdAfCmpCount };
inline NdAfRunCmp NdAfCompareRun(uint32_t predicted, uint32_t observed) {
  return predicted == observed ? kNdAfCmpEqual : predicted > observed ? kNdAfCmpLong : kNdAfCmpShort;
}
