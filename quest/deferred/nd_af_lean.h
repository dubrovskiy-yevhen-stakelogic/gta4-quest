// R7 v2 A-full earlier: the std-only parts of the lean live path (gta4_quest_nd_runs_lean,
// nd_af_lean.inc) and of the CPU timers (gta4_quest_nd_af_cpu, nd_af_cpu.inc). Host test:
// tests/nd_af_lean_tests.cpp (bash quest/deferred/tests/run_af_lean_tests.sh).
//
// gta4_quest_nd_runs_lean bits (latched per recorded frame; 0 = the live path exactly): 1 live
//   frames (gta4_quest_nd_runs >= 2; the shadow keeps the oracle): O-R strictly
//      sampled, gta4_quest_nd_runs_or 0 = never (not "every frame"); off-frames
//      skip the look-ahead's shared BYTES hash and the prediction-time L_sh slot writes (only
//      O-R reads them before NdAfLiveAccept rewrites them).
//   2  one facts computation per command per frame: the title-order feed (nd_af_block.inc) and
//      the look-ahead (nd_af_runs.inc) share an epoch-stamped cache (no 0.7 MB assign per frame).
//   4  NdAfLiveAccept writes L_sh from the observe-mode shared key and the command's index arrays
//      only (no FillNativeSharedConstants of the whole 1.25 KiB block).
//   8  worker: the family bit first (NdFactsOf without its hashes); the full facts only for
//      A-full X draws (the only ones that can link); counters published only when they moved.
//   16 bind deferral: an expected (predicted, non-head) member of an open live run records its
//      binds into the state cache without emitting them (nor taping them for the right eye);
//      at its hook the cache is restored to the emitted state, or, when the member is cut,
//      everything it deferred is emitted before its own draw.
//   32 issue stencil: faces with equal values as one FRONT_AND_BACK call, values equal to the
//      bound state skipped.
//   64 HEAD ISSUE: the predicted members are proven at the run head and drawn there with it; the
//      record loop skips them entirely (nd_af_head.h / nd_af_head.inc). 127 = all.
//   128 / 256 worker lite / recorder lite: nd_af_lite.h / nd_af_lite.inc. 511 = all.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

constexpr uint32_t kNdAfLeanOr = 1, kNdAfLeanFacts = 2, kNdAfLeanSh = 4, kNdAfLeanWorker = 8,
                   kNdAfLeanDefer = 16, kNdAfLeanStencil = 32, kNdAfLeanAll = 63;

// O-R frame decision (nd_af_runs.inc NdAfRunsLatch). period 0 = every frame; lean bit 1: period
// 0 = never, N = every N-th frame. `counter` advances only when a period is set.
inline bool NdAfOrFrameDecide(bool window_on, uint32_t period, uint32_t& counter, bool lean) {
  if (!window_on) return false;
  if (!period) return !lean;
  return ++counter % period == 0;
}

// Per-index cache valid for one epoch (a frame and a target signature). Begin() starts a new
// epoch without touching the entries (assigned size x 192 B every frame and at every target
// change); entries of older epochs read as absent. Epoch 0 is never used (entries start there).
template <typename T>
struct NdAfEpochCache {
  struct Entry {
    uint32_t epoch = 0;
    T value{};
  };
  std::vector<Entry> entries;
  uint32_t epoch = 0;
  uint64_t key = 0;
  // A new epoch for `size` indices under `key`. On the (theoretical) wrap every entry is cleared.
  void Begin(size_t size, uint64_t new_key) {
    if (entries.size() < size) entries.resize(size);
    key = new_key;
    if (++epoch == 0) {
      for (Entry& e : entries) e.epoch = 0;
      epoch = 1;
    }
  }
  // Keeps the epoch when `size` / `new_key` are the current ones (resizing never drops entries).
  void Ensure(size_t size, uint64_t new_key) {
    if (epoch == 0 || key != new_key) Begin(size, new_key);
    else if (entries.size() < size) entries.resize(size);
  }
  void Invalidate() {
    if (++epoch == 0) {
      for (Entry& e : entries) e.epoch = 0;
      epoch = 1;
    }
  }
  T* Find(size_t i) {
    return i < entries.size() && entries[i].epoch == epoch && epoch ? &entries[i].value : nullptr;
  }
  T& Put(size_t i) {
    Entry& e = entries[i];
    e.epoch = epoch;
    e.value = T{};
    return e.value;
  }
};

// Stencil dynamic state calls (lean bit 32). Values {front ref, front compare, front write, back
// ref, back compare, back write} as NativeDrawStateCache::UpdateStencil keeps them. `bound` = the
// state the command buffer holds (empty: unknown, every face is set). Kinds 0 reference, 1 compare
// mask, 2 write mask; faces 1 front, 2 back, 3 both (VkStencilFaceFlagBits values).
struct NdAfStencilCall {
  uint8_t kind = 0, faces = 0;
  uint32_t value = 0;
};
inline uint32_t NdAfStencilCalls(const std::optional<std::array<uint32_t, 6>>& bound,
                                 const std::array<uint32_t, 6>& want, bool lean,
                                 std::array<NdAfStencilCall, 6>& out) {
  uint32_t n = 0;
  for (uint8_t kind = 0; kind < 3; ++kind) {
    const uint32_t front = want[kind], back = want[3 + kind];
    const bool front_ok = lean && bound && (*bound)[kind] == front;
    const bool back_ok = lean && bound && (*bound)[3 + kind] == back;
    if (!lean) {  // Both faces, always (set_stencil of NdAfLiveIssue)
      out[n++] = {kind, 1, front};
      out[n++] = {kind, 2, back};
      continue;
    }
    if (front_ok && back_ok) continue;
    if (front == back) {
      out[n++] = {kind, 3, front};
      continue;
    }
    if (!front_ok) out[n++] = {kind, 1, front};
    if (!back_ok) out[n++] = {kind, 2, back};
  }
  return n;
}
// The state after `calls` on `state` (host test / the issue's own tracking).
inline void NdAfStencilApply(std::array<uint32_t, 6>& state, const NdAfStencilCall* calls, uint32_t n) {
  for (uint32_t i = 0; i < n; ++i) {
    if (calls[i].faces & 1u) state[calls[i].kind] = calls[i].value;
    if (calls[i].faces & 2u) state[3 + calls[i].kind] = calls[i].value;
  }
}

// Bind deferral (lean bit 16): does this command defer its binds? The caller knows the open run.
inline bool NdAfLeanDefers(uint32_t lean, bool live_frame, bool run_open, bool replay, bool expected,
                           bool probe_draw) {
  return (lean & kNdAfLeanDefer) && live_frame && run_open && !replay && expected && !probe_draw;
}
// At the end of a deferring command: restore the cache to the emitted state when no issue ran
// meanwhile (an issue resets the cache itself: nothing to restore).
inline bool NdAfLeanRestores(bool deferred, uint64_t issue_serial_begin, uint64_t issue_serial_end) {
  return deferred && issue_serial_begin == issue_serial_end;
}

// --------------------------------------------------------------------- CPU timers --
// Buckets of gta4_quest_nd_af_cpu (recorder 0..kNdAfCpuRecCount-1, worker after). Level of each:
// 1 coarse, 2 sub-bucket.
enum NdAfCpuBucket : uint8_t {
  kAfcFeed, kAfcFeedFacts, kAfcFeedRest, kAfcNotes, kAfcFlush, kAfcSim, kAfcPred, kAfcPredFacts,
  kAfcFactsBytes, kAfcPredLsh, kAfcPredOr, kAfcAccept, kAfcAccSh, kAfcAccPos, kAfcAccIdb, kAfcLive,
  kAfcIssue, kAfcPnote, kAfcLatchEnd,
  kAfcHead, kAfcHeadProve, kAfcHeadPipe, kAfcHeadSkip,  // Head issue (lean bit 64, nd_af_head.inc)
  // nd_rec1.inc NdF2Fact: pred_rest = the old look-ahead's NdSharedRest (pred_facts minus it = the facts alone;
  // skeptic: pred_facts wrapped both); f2_pred / f2_feed = the record-made facts inside pred / feed (incl. the
  // recorder-time read and the memo); f2_miss = the memo's misses (NdSharedRest, inside f2_*); f2_chk = the oracle
  // (inside f2_*, level 1: subtract it from pred / feed on oracle laps).
  kAfcPredRest, kAfcF2Pred, kAfcF2Feed, kAfcF2Miss, kAfcF2Chk,
  // nd_af_head.inc NdAfHeadProve: prove_front = the proof up to the member key (its lines 196-265, head_pipe nested
  // inside); cal_nest = an empty scope nested inside it (the cost of one child scope on its parent, to deflate
  // prove_front / head_prove).
  kAfcProveFront, kAfcCalNest,
  kAfcRecCount,
  kAfcWWrite = kAfcRecCount, kAfcWLock, kAfcWFacts, kAfcWPlace,
  kAfcWRec1,  // nd_rec1.inc: the dense record line at retain_assembled
  kAfcWNdpRec,  // nd_af_runs.inc NdAfRecordWrite: the native G record writer (wwrite's twin)
  kAfcCount
};
constexpr const char* kNdAfCpuNames[kAfcCount] = {
    "feed", "feed_facts", "feed_rest", "notes", "flush", "sim", "pred", "pred_facts", "facts_bytes",
    "pred_lsh", "pred_or", "accept", "acc_sh", "acc_pos", "acc_idb", "live", "issue", "pnote",
    "latch_end", "head", "head_prove", "head_pipe", "head_skip", "pred_rest", "f2_pred", "f2_feed", "f2_miss",
    "f2_chk", "prove_front", "cal_nest", "wwrite", "w_lock", "w_facts", "w_place", "w_rec1", "w_ndp_rec"};
constexpr uint8_t kNdAfCpuLevel[kAfcCount] = {1, 2, 2, 1, 1, 2, 1, 2, 2, 2, 2, 1, 2, 2, 2, 1, 1, 1, 1,
                                              1, 2, 2, 1,  // Head, head_prove, head_pipe, head_skip
                                              2, 2, 2, 2, 1,  // F2 pred_rest, f2_pred, f2_feed, f2_miss, f2_chk
                                              2, 2,           // F3-0 prove_front, cal_nest
                                              1, 2, 2, 2,
                                              1,   // A5 F1 w_rec1
                                              1};  // S2 w_ndp_rec
// Net microseconds per frame of a bucket: its summed scope time minus the scopes' own clock
// reads (calls x timer_ns, the mean back-to-back delta), never negative.
inline double NdAfCpuNetUs(uint64_t ns, uint64_t calls, double timer_ns, double frames) {
  if (frames <= 0) return 0;
  const double net = double(ns) - double(calls) * timer_ns;
  return net > 0 ? net / 1000.0 / frames : 0.0;
}
// Thread CPU per frame (ms) from a CLOCK_*_CPUTIME delta over `frames` frames.
inline double NdAfCpuMsPerFrame(uint64_t ns, uint64_t frames) {
  return frames ? double(ns) / 1e6 / double(frames) : 0.0;
}
