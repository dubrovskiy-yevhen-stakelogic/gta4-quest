// R7 v2 A-full earlier: the std-only parts of the LITE live path (gta4_quest_nd_runs_lean bits 128 /
// 256, nd_af_lite.inc). Host test: tests/nd_af_lite_tests.cpp (bash
// quest/deferred/tests/run_af_lite_tests.sh).
//
// WHY: with the head issue (lean 127) the recorder and the render worker still cost more than with
// nd_runs 0. The af-cpu lvl1 buckets (us / frame (calls / frame)): worker wwrite 3468 (3580: every
// draw); recorder pred 2298 (285: ~1055 predicted members, NdFactsOf + NdSharedRest each), head 1999
// (66: ~775 proven members incl. the issue 212), feed 826 (1856), notes 231, pnote 233, accept 222,
// flush 44, latch_end 59.
//
// Bits (gta4_quest_nd_runs_lean; 0..127 unchanged):
//   128 WORKER LITE (NdAfWorkerWrite; implies the bit-8 family-first order):
//       * a draw that is not A-full X (no family bit 2 / no shader state / no VS) never takes
//         worker_ring_mutex_: it touches no ring byte, only the worker's own window cursor (it
//         closes the open window, as before) and its command's nd_cmd stamp;
//       * the counters are single-writer stores (no atomic read-modify-write per draw);
//       * the run key's target / core hashes of an A-full X draw come from an exact memo of their
//         inputs (NdAfLiteMemo over NdAfCoreKey: every field the two hashes read, the fixed state
//         byte for byte with the two stencil references zeroed -- they are not hashed); texset
//         (never read by the A-full X link) is not computed;
//       * the record list L is looked up once per (VS, PS) pair change;
//       * records and the window prefix are written straight from the banks (NdAfWriteRecordFrom /
//         NdAfWritePrefixFrom): no 3.5 KiB memset + 3.5 KiB swap of the PS bank and no 192 B VS
//         copy per record (a record is at most kNdAfMaxRegs = 24 registers), the record lands in
//         the window with one memcpy. Bytes identical (host test against the writers).
//   256 RECORDER LITE:
//       * the facts of the feed and of the look-ahead (both A-full X keys only) take target / core
//         from the recorder's memo (as above) and skip texset;
//       * NdSharedRest hands out the observe-mode key's sampler LOD bias bits; the facts cache
//         (bit 2) keeps them with the compact-key mode they were built under;
//       * NdAfHeadProve (bit 64, with bit 4) builds a member's L_sh from those cached bits instead
//         of a second BuildSharedConstantKey, and writes the L_sh slots from a persistent scratch
//         block (value-initialised once; every call rewrites the same fields) -- no 1.25 KiB
//         zero / value-init / copy per member. Every kNdAfLiteKeyCheck-th reuse is checked against
//         a fresh key (lite_kd= counter); a difference uses the fresh bytes and turns the reuse off
//         for the session (lite_koff=1). (only the CHECKED member is then exact -- up to
//         kNdAfLiteKeyCheck - 1 reuses before it were not checked; the check is a tripwire, the live
//         oracle is the proof: an `af-lite key DIFF` line fails af_run.sh step live.) Exactness
//         argument of the reuse: the head proof's key is BuildSharedConstantKey with the very
//         arguments NdSharedRest used (same target signature, same compact mode); the bias bits read
//         only the command (its fetch constants and texture objects, immutable while the frame
//         records), target.temporal_jitter (in the signature) and per-session state (cvars, the
//         temporal configuration, the device's maxSamplerLodBias).
// Both bits change no visible byte: the live oracle (O-G alt 4) stays the acceptance oracle.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

#include "nd_af_runs_plan.h"

constexpr uint32_t kNdAfLeanWLite = 128, kNdAfLeanRLite = 256, kNdAfLeanMax = 511;
// A key reuse checked against a fresh BuildSharedConstantKey every N reuses (recorder lite).
constexpr uint32_t kNdAfLiteKeyCheck = 64;

// An exact memo of one value pair: hit only when the N input bytes equal the last miss's bytes
// byte for byte (the caller zeroes everything the computation does not read the same way).
// (cache-line aligned -- the recorder's and the worker's memos sit side by side in one static
// array and are written on every call; no false sharing between the two threads.)
template <size_t N>
struct alignas(64) NdAfLiteMemo {
  alignas(8) std::array<uint8_t, N> key{};
  bool valid = false;
  uint64_t a = 0, b = 0;
  uint64_t hits = 0, misses = 0;
  // nd_rec1.inc: the session intern id of `key` (0 = not interned yet). The record writer interns the entry
  // at most once per Put; Put clears it (a new key).
  uint32_t id = 0;
  bool Find(const void* k, uint64_t& out_a, uint64_t& out_b) {
    if (valid && std::memcmp(key.data(), k, N) == 0) {
      out_a = a;
      out_b = b;
      ++hits;
      return true;
    }
    ++misses;
    return false;
  }
  void Put(const void* k, uint64_t va, uint64_t vb) {
    std::memcpy(key.data(), k, N);
    a = va;
    b = vb;
    valid = true;
    id = 0;
  }
};

// A single-writer counter (the worker owns it; the recorder only loads): no read-modify-write.
inline void NdAfBump(std::atomic<uint64_t>& counter, uint64_t n = 1) {
  counter.store(counter.load(std::memory_order_relaxed) + n, std::memory_order_relaxed);
}

// ---- direct writers (worker lite) ----
// Register `reg` of a bank as NdAfBankCopyHost(b, tmp, limit) + NdAfReadReg(tmp, bytes, reg) of the
// record path sees it, where `bytes` = min(b.bytes, limit) (the VS: limit 192 = c0..c11; the
// PS: limit = its bank size, and NdAfReadReg's bytes = b.bytes <= the bank size): the 16 bytes in
// host order when the register lies inside min(b.bytes, limit), else zeros.
inline void NdAfRegFrom(const NdAfBankSrc& b, uint32_t limit, uint32_t reg, uint8_t out[16]) {
  const uint64_t at = uint64_t(reg) * 16;
  if (at + 16 > std::min(b.bytes, limit)) {
    std::memset(out, 0, 16);
    return;
  }
  if (b.guest) {
    const uint8_t* in = b.guest->data() + at;
    for (uint32_t i = 0; i < 16; i += 4) {
      out[i] = in[i + 3];
      out[i + 1] = in[i + 2];
      out[i + 2] = in[i + 1];
      out[i + 3] = in[i];
    }
  } else if (b.host) {
    std::memcpy(out, b.host + at, 16);
  } else {
    std::memset(out, 0, 16);  // (never: a bank with bytes has a source)
  }
}

// The worker's record q (VS slots c0..c11 from `vs` limited to 192 bytes, PS slots from `ps`
// limited to `ps_limit` = kPixelConstantsSize, shared slots zero), assembled on the stack and
// written with one memcpy. Same bytes as NdAfBankCopyHost x 2 + NdAfWriteRecord.
inline void NdAfWriteRecordFrom(uint8_t* window, uint32_t q, const std::vector<NdAfSlotSrc>& list,
                                const NdAfBankSrc& vs, const NdAfBankSrc& ps, uint32_t ps_limit) {
  const uint32_t regs = uint32_t(list.size());
  uint8_t record[256 * 16];
  for (uint32_t i = 0; i < regs && i < 256; ++i) {
    uint8_t* out = record + i * 16;
    const NdAfSlotSrc s = list[i];
    if (s.bank == 0) NdAfRegFrom(vs, 192, s.reg, out);
    else if (s.bank == 1) NdAfRegFrom(ps, ps_limit, s.reg, out);
    else std::memset(out, 0, 16);
  }
  std::memcpy(NdAfRecordAt(window, q, regs, 0), record, uint64_t(std::min<uint32_t>(regs, 256)) * 16);
}

// The window prefix from the first member's VS bank (`vs_limit` = kVertexConstantsSize = 4096):
// the first min(bytes, vs_limit, 4096) bytes in host order, zeros after. Same bytes as
// NdAfBankCopyHost(first, host, vs_limit) + NdAfWritePrefix(window, host, first.bytes) for banks of
// whole 32-bit words (every upload prefix is whole registers).
inline void NdAfWritePrefixFrom(uint8_t* window, const NdAfBankSrc& b, uint32_t vs_limit) {
  uint8_t tmp[kNdAfWinPrefix];
  const uint32_t n = std::min<uint32_t>(std::min(b.bytes, vs_limit), kNdAfWinPrefix) & ~3u;
  if (n && b.guest) {
    const uint8_t* in = b.guest->data();
    for (uint32_t i = 0; i < n; i += 4) {
      tmp[i] = in[i + 3];
      tmp[i + 1] = in[i + 2];
      tmp[i + 2] = in[i + 1];
      tmp[i + 3] = in[i];
    }
  } else if (n && b.host) {
    std::memcpy(tmp, b.host, n);
  }
  const uint32_t filled = (b.guest || b.host) ? n : 0;
  std::memset(tmp + filled, 0, kNdAfWinPrefix - filled);
  std::memcpy(window, tmp, kNdAfWinPrefix);
}

// ---- the window write of one placed draw ----
// What nd_af_runs.inc NdAfWorkerWrite writes after a placing step `p` (moved here unchanged, so the command writer and
// the native G record writer, NdAfRecordWrite, share it; host-tested in nd_af_runs_tests): `lite` (lean bit 128)
// straight from the banks (NdAfWritePrefixFrom / NdAfWriteRecordFrom), else through host staging (NdAfBankCopyHost +
// NdAfWritePrefix / NdAfWriteRecord) -- the same bytes for banks of whole 32-bit words; the prefix from the window's
// first member (the head, one draw late, when p.head), record 0 from the head's banks, record q from this draw's, the
// header {nwin - 1}. `kVs` / `kPs` = kVertexConstantsSize / kPixelConstantsSize (kVs == kNdAfWinPrefix).
template <uint32_t kVs, uint32_t kPs>
void NdAfWriteWindow(uint8_t* window, const NdAfWorkerPlace& p, bool lite, const std::vector<NdAfSlotSrc>& list,
                     const NdAfBankSrc& prev_vs, const NdAfBankSrc& prev_ps, const NdAfBankSrc& vs,
                     const NdAfBankSrc& ps) {
  static_assert(kVs == kNdAfWinPrefix);
  if (lite) {
    if (p.open_window) NdAfWritePrefixFrom(window, p.head ? prev_vs : vs, kVs);
    if (p.head) NdAfWriteRecordFrom(window, 0, list, prev_vs, prev_ps, kPs);
    NdAfWriteRecordFrom(window, p.q, list, vs, ps, kPs);
  } else {
    uint8_t host_vs[kVs], host_ps[kPs];
    if (p.open_window) {
      const NdAfBankSrc& first = p.head ? prev_vs : vs;
      NdAfBankCopyHost(first, host_vs, kVs);
      NdAfWritePrefix(window, host_vs, first.bytes);
    }
    const auto record = [&](uint32_t q, const NdAfBankSrc& v, const NdAfBankSrc& pp) {
      NdAfBankCopyHost(v, host_vs, 192);  // only c0..c11 are slots
      std::memset(host_ps, 0, sizeof(host_ps));
      NdAfBankCopyHost(pp, host_ps, kPs);
      NdAfWriteRecord(window, q, list, host_vs, std::min<uint32_t>(v.bytes, 192), host_ps, pp.bytes);
    };
    if (p.head) record(0, prev_vs, prev_ps);
    record(p.q, vs, ps);
  }
  NdAfWriteHeader(window, p.nwin);
}

// The command sink's stamp (NdCmd: window_offset / record_k / eye_serial = the ring serial; the native sink is
// quest/ndp/ndp_g.h NdpStampNative).
template <class NdCmdT>
void NdAfStampCmd(NdCmdT& nd_cmd, uint32_t offset, uint32_t q, uint32_t serial) {
  nd_cmd.window_offset = offset;
  nd_cmd.record_k = uint16_t(q);
  nd_cmd.eye_serial = serial;
}

// ---- the commit tail ----
// The body of nd_af_runs.inc NdAfWorkerCommit (shared c = 0 code: every old-path and lean A-full draw passes it) as a
// std-only template, so the host test (nd_af_runs_tests 7) runs THIS code against a transcription of the pre-S2 tail of
// NdAfWorkerWrite: the window counters snapshotted, NdAfWorkerStep on the writer's cursor, a placed draw handed to
// `placed(p, write)` -- the sink finds the window (ring base + p.start), calls write(window) exactly once (the window
// write from the writer's PREVIOUS banks for the late head and this draw's for record q), stamps itself and reports the
// lane's real decision -- an unplaced one to `unplaced(p)`, then the counter deltas (all five fetch_adds when !lean;
// only the moved ones through `bump` when lean / lite), and last the previous draw = this one (prev_ok = cur_ok, facts,
// banks moved in, list). `W`: NdAfWorkerState or a test double with the same fields; `Facts`: NdDrawFacts or a double
// with `regs`; `bump(atomic, n)`: the writer's counter add.
template <uint32_t kVs, uint32_t kPs, class W, class Facts, class Bump, class Placed, class Unplaced>
NdAfWorkerPlace NdAfCommitTail(W& w, const Facts& f, NdAfBankSrc& vs, NdAfBankSrc& ps,
                               const std::vector<NdAfSlotSrc>* list, bool link, bool cur_ok, bool lite, bool lean,
                               uint32_t serial, const Bump& bump, const Placed& placed, const Unplaced& unplaced) {
  const uint64_t windows = w.win.windows, records = w.win.records, chunks = w.win.chunks, full = w.win.full,
                 closes = w.win.closes;
  const NdAfWorkerPlace p = NdAfWorkerStep(w.win, serial, link, cur_ok ? f.regs : 0);
  if (p.placed) {
    placed(p, [&](uint8_t* window) {
      NdAfWriteWindow<kVs, kPs>(window, p, lite, *list, w.prev_vs, w.prev_ps, vs, ps);
    });
  } else {
    unplaced(p);
  }
  if (!lean) {
    w.windows.fetch_add(w.win.windows - windows, std::memory_order_relaxed);
    w.records.fetch_add(w.win.records - records, std::memory_order_relaxed);
    w.chunks.fetch_add(w.win.chunks - chunks, std::memory_order_relaxed);
    w.full.fetch_add(w.win.full - full, std::memory_order_relaxed);
    w.closes.fetch_add(w.win.closes - closes, std::memory_order_relaxed);
  } else {  // Lean bit 8: the same sums, only the ones that moved (lite: plain stores)
    if (w.win.windows != windows) bump(w.windows, w.win.windows - windows);
    if (w.win.records != records) bump(w.records, w.win.records - records);
    if (w.win.chunks != chunks) bump(w.chunks, w.win.chunks - chunks);
    if (w.win.full != full) bump(w.full, w.win.full - full);
    if (w.win.closes != closes) bump(w.closes, w.win.closes - closes);
  }
  w.prev_ok = cur_ok;
  w.prev = f;
  w.prev_vs = std::move(vs);
  w.prev_ps = std::move(ps);
  w.prev_list = list;
  return p;
}

// ---- L_sh scratch (recorder lite) ----
// The L_sh fields of a NativeSharedConstants (Block) as nd_af_lean.inc NdAfLshBytes writes them:
// the four texture index arrays and the sampler indices from the command's arrays, the LOD biases
// from the key's bits, for stages 0 .. count-1. A block that was zeroed and value-initialised once
// and only ever rewritten by this function holds, after it, the same bytes as a fresh zero +
// value-init + this fill (every call writes the same fields; nothing else is ever written).
template <typename Block, typename Indices, typename Samplers>
void NdAfLshFill(Block& block, const Indices& textures, const Samplers& samplers, const uint32_t* lod_bits,
                 uint32_t count) {
  for (uint32_t stage = 0; stage < count; ++stage) {
    block.texture_2d_indices[stage] = textures[stage];
    block.texture_2d_array_indices[stage] = textures[stage];
    block.texture_3d_indices[stage] = textures[stage];
    block.texture_cube_indices[stage] = textures[stage];
    block.sampler_indices[stage] = samplers[stage];
    float bias;
    std::memcpy(&bias, &lod_bits[stage], sizeof(bias));
    block.sampler_lod_bias[stage] = bias;
  }
}

// Counters of the lite path (af-cpu line, "lite:"). Recorder fields are plain (recorder thread);
// worker fields are single-writer atomics (NdAfBump) the recorder reads at the log.
// (the worker's atomics sit on their own cache line -- w_nolock moves ~2500 times a frame on the
// worker while the recorder bumps r_core_* / key_* thousands of times a frame; on one line every
// bump of either thread would bounce it.)
struct NdAfLiteCounts {
  uint64_t r_core_hit = 0, r_core_miss = 0;   // recorder facts: memo hits / misses
  uint64_t key_reuse = 0, key_fresh = 0;      // head proof L_sh: cached bits / a fresh key
  uint64_t key_checks = 0, key_diffs = 0;     // sampled checks of a reuse; differing bits
  bool key_off = false;                       // session: a check differed, reuse off
  alignas(64) std::atomic<uint64_t> w_nolock{0};  // worker: draws taken without the ring lock
  std::atomic<uint64_t> w_core_hit{0}, w_core_miss{0};
  alignas(64) uint64_t w_nolock_seen = 0, w_core_hit_seen = 0, w_core_miss_seen = 0;  // recorder: last log
};
