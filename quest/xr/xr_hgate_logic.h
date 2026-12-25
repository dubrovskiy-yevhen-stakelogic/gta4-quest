// D2 "xr-hgate": the pure logic of the host gate. XR-2 between host-gated recorder batches: the recorder frame's one
// vkQueueSubmit is expanded into K batches (Stage A: K = 1; Stage B: the tape's chunk list, quest/stereo/hg_split.inc),
// each waits a host-signalled timeline (gate_tl >= g at ALL_COMMANDS) and signals prog_tl = g;
// a pump thread (GtaVkGate) releases them, holding one only while an XR-2 is about to be submitted (the XR gate) and,
// in Stage B, keeping at most `depth` recorder chunks queued on the GPU (trickle). The CPU keeps submitting at today's
// times, on today's threads, in today's order; the fence stays on the call.
// std only (+ xr_prefetch_logic.h for the RDR1 wake EMA): host test quest/xr/tests/xr_hgate_tests.cpp
// (run_xr_hgate_tests.sh), simulator quest/xr/xr_hgate_sim.h, golden vectors quest/xr/tests/hgate_vectors.txt (shared
// with quest/tools/m51/hgate_sim.py). The device part: quest/xr/xr_hgate.inc (quest_xr.cpp, rexui).
//
// debug.gta4.xr_hgate: presence latched at device creation, the value re-read hot at 1 Hz by the pump.
//   unset / empty: nothing installed (HEAD byte for byte: one relaxed load in the D0 export, nothing else).
//   0 sham: the batches carry the wait and the signal, the gate is signalled right after the submit (the host path).
//   1 Stage A: K = 1 + the XR gate.
//   2 Stage B: tape chunks + trickle depth + the XR gate + release on the predicted end (lead).
//   3 chunks without semaphores (the cut cost; the SPLIT_HIGH + chunks side arm).   4 chunks + trickle, no XR gate.
// Companions (hot): debug.gta4.xr_hgate_us / _kmax / _depth / _cap_us / _lead_us / _poll_us (Cfg below).
// D2 J2 ("D2 J0/J2/B2 - built"), hot, unset / 0 = today's decisions byte for byte:
//   debug.gta4.xr_hgate_wait 1 (P1): a waiter thread (GtaVkGateW) in vkWaitSemaphores(prog_tl >= the oldest released
//     unseen batch, 200 ms: long waits only) kicks the pump on every completion and stamps the seen ends with its wake
//     time (the duration samples); the pump then waits in its cv only (deadlines, the XR polls). Any wait error but
//     device lost turns the waiter off for the device (sticky; today's pump wait from then on), never a trip.
//   debug.gta4.xr_hgate_q_us Q (P2, 1..8000; 1000 recommended): the Q trickle replaces rule 2's depth test in modes 2 / 4
//     (Decide); 0 / empty keeps the depth rule.
//   debug.gta4.xr_hgate_b2 bits: 0x1 the tape's log-only diagnostics (hg_split_logic.h B2Diag); 0x2 .. 0x10 (B2-E /
//     B2-D) are refused "XR hgate refused: b2 not built" (the value stays the last accepted one).
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "xr_prefetch_logic.h"  // quest_xrpf::WakeClock: RDR1 FramePacing.h observeXrFrame (the wake EMA)

namespace quest_hg {

constexpr int64_t kUs = 1000;
constexpr int64_t kMs = 1000000;
constexpr int64_t kSecNs = 1000000000LL;
constexpr int64_t kNever = INT64_MAX;

// ------------------------------------------------------------------------------------------------ props --

enum Mode : int { kModeSham = 0, kModeGate = 1, kModeChunks = 2, kModeChunksPlain = 3, kModeChunksNoXr = 4 };
constexpr int kModeMax = 4;
constexpr int kBuiltMax = 4;  // Stage B: every mode (kParseNotBuilt / kRefNotBuilt stay for a future mode)

enum ParseResult : int { kParseOk = 0, kParseUnset, kParseBad, kParseNotBuilt };

// debug.gta4.xr_hgate: unset / "" / blanks -> kParseUnset; digits (blanks around) 0..kBuiltMax -> kParseOk; a mode
// above kBuiltMax -> kParseNotBuilt (*mode = the value; none since Stage B); anything else -> kParseBad (*mode = -1).
inline int ParseMode(const char* text, int* mode) {
  *mode = -1;
  if (!text) return kParseUnset;
  const char* p = text;
  while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') ++p;
  if (!*p) return kParseUnset;
  long v = 0;
  int digits = 0;
  while (*p >= '0' && *p <= '9') {
    v = v * 10 + (*p - '0');
    ++p;
    if (++digits > 3) return kParseBad;
  }
  while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') ++p;
  if (!digits || *p) return kParseBad;
  if (v > kModeMax) return kParseBad;
  *mode = int(v);
  return v > kBuiltMax ? kParseNotBuilt : kParseOk;
}

// The pump's 1 Hz re-read of an installed gate. unset / "" -> -1 (pass-through: nothing gated until a mode returns);
// 0..4 -> that mode; a bad text -> `cur` unchanged, *refused = kParseBad (one line).
inline int HotMode(const char* text, int cur, int* refused) {
  int mode = -1;
  const int p = ParseMode(text, &mode);
  *refused = kParseOk;
  if (p == kParseUnset) return -1;
  if (p == kParseOk) return mode;
  *refused = p;
  return cur;
}
// A mode change flushes: every reserved gate is signalled (reason flush), the new mode applies from the next submit.
inline bool FlushOnChange(int old_mode, int new_mode) { return old_mode != new_mode; }

// A companion prop: unset / not a number -> def; else clamped to [lo, hi].
inline int64_t ParseRanged(const char* text, int64_t def, int64_t lo, int64_t hi) {
  if (!text || !text[0]) return def;
  char* end = nullptr;
  const long long v = std::strtoll(text, &end, 10);
  if (end == text) return def;
  return std::clamp<int64_t>(int64_t(v), lo, hi);
}

struct Cfg {
  int mode = kModeGate;
  int64_t chunk_us = 2700;  // debug.gta4.xr_hgate_us (1000..8000): the Stage B chunk target
  int kmax = 12;            // _kmax (1..12)
  int depth = 2;            // _depth (1..3): Stage B trickle
  int64_t cap_us = 6000;    // _cap_us (0..14000): an XR hold lasts at most this
  int64_t lead_us = 1000;   // _lead_us (0..8000): release this long before the predicted end
  int64_t poll_us = 250;    // _poll_us (50..2000): the pump's poll while an XR hold is on
  int wait = 0;             // J2 P1 _wait (0 / 1): the waiter thread
  int64_t q_us = 0;         // J2 P2 _q_us (0..8000): the Q trickle (0: the depth rule)
  uint32_t b2 = 0;          // B2 _b2: the tape diagnostics bits (kB2Built only; ParseB2)
};
constexpr int kKMax = 12;
// The companions' texts (nullptr / "" = default) into cfg (mode and b2 untouched; b2: ParseB2).
inline void ParseCompanions(Cfg* cfg, const char* us, const char* kmax, const char* depth, const char* cap,
                            const char* lead, const char* poll, const char* wait = nullptr,
                            const char* q_us = nullptr) {
  cfg->chunk_us = ParseRanged(us, 2700, 1000, 8000);
  cfg->kmax = int(ParseRanged(kmax, 12, 1, kKMax));
  cfg->depth = int(ParseRanged(depth, 2, 1, 3));
  cfg->cap_us = ParseRanged(cap, 6000, 0, 14000);
  cfg->lead_us = ParseRanged(lead, 1000, 0, 8000);
  cfg->poll_us = ParseRanged(poll, 250, 50, 2000);
  cfg->wait = int(ParseRanged(wait, 0, 0, 1));
  cfg->q_us = ParseRanged(q_us, 0, 0, 8000);
}
inline bool SameCfg(const Cfg& a, const Cfg& b) {
  return a.mode == b.mode && a.chunk_us == b.chunk_us && a.kmax == b.kmax && a.depth == b.depth &&
         a.cap_us == b.cap_us && a.lead_us == b.lead_us && a.poll_us == b.poll_us && a.wait == b.wait &&
         a.q_us == b.q_us && a.b2 == b.b2;
}
// B2 (debug.gta4.xr_hgate_b2, hot): 0x1 B2 diagnostics (built: log only); 0x2 B2 anchored planner, 0x4 B2-E eye cut,
// 0x8 B2-D intra-eye split, 0x10 B2-D in GMEM: not built (J3). Unset / "" / blanks -> kParseUnset (0); decimal or 0x
// hex up to 0x1f -> kParseOk when only built bits are set, kParseNotBuilt (*bits = the value) when any other is;
// anything else (above 0x1f, not a number) -> kParseBad (*bits 0).
constexpr uint32_t kB2Diag = 0x1, kB2Built = kB2Diag, kB2Max = 0x1f;
inline int ParseB2(const char* text, uint32_t* bits) {
  *bits = 0;
  if (!text) return kParseUnset;
  const char* p = text;
  while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') ++p;
  if (!*p) return kParseUnset;
  uint32_t v = 0;
  int digits = 0;
  if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
    p += 2;
    for (;; ++p) {
      const char c = *p;
      const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
      if (d < 0) break;
      v = v * 16 + uint32_t(d);
      if (++digits > 4) return kParseBad;
    }
  } else {
    for (; *p >= '0' && *p <= '9'; ++p) {
      v = v * 10 + uint32_t(*p - '0');
      if (++digits > 4) return kParseBad;
    }
  }
  while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') ++p;
  if (!digits || *p || v > kB2Max) return kParseBad;
  *bits = v;
  return v & ~kB2Built ? kParseNotBuilt : kParseOk;
}
// The pump's 1 Hz re-read of the b2 prop: the new bits (unset -> 0), or `cur` unchanged with *refused set (a bad value
// or a bit that is not built: one line per distinct text).
inline uint32_t HotB2(const char* text, uint32_t cur, int* refused) {
  uint32_t bits = 0;
  const int p = ParseB2(text, &bits);
  *refused = kParseOk;
  if (p == kParseUnset) return 0;
  if (p == kParseOk) return bits;
  *refused = p;
  return cur;
}
// Mode properties. The trickle depth is infinite (0) outside Stage B's 2 / 4; the XR gate runs in 1 and 2; 3 builds
// the batches without semaphores (nothing to release); 0 signals at once.
inline int EffectiveDepth(int mode, int depth) { return mode == kModeChunks || mode == kModeChunksNoXr ? depth : 0; }
inline bool HasXrGate(int mode) { return mode == kModeGate || mode == kModeChunks; }
inline bool HasSemaphores(int mode) { return mode != kModeChunksPlain; }
// Stage B: the tape cuts in these modes (quest_hgs::TapeMode); K is the tape's (its planner), 1 in the others.
inline bool ChunksForMode(int mode) {
  return mode == kModeChunks || mode == kModeChunksPlain || mode == kModeChunksNoXr;
}

// ------------------------------------------------------------------------------------------------ refusals --

enum Refuse : int {
  kRefNone = 0,
  kRefNotBuilt,     // a mode above kBuiltMax (none since Stage B)
  kRefBadValue,     // not a mode
  kRefG3,           // debug.gta4.xr_g3 != 0
  kRefInject1,      // debug.gta4.xr_dt_inject bit 1 (its empty batch rides the recorder queue)
  kRefNoTimeline,   // timelineSemaphore not enabled on the device
  kRefNoFns,        // vkSignalSemaphore / vkWaitSemaphores / vkGetSemaphoreCounterValue missing
  kRefNotXrDevice,  // the wrapped table's device is not the XR runtime's
  kRefSemaphore,    // the timeline semaphores could not be created
  kRefImageAccess,  // the recorder's queue is not XR-1's (the image-access timeline is active: D0 same 0)
  kRefXrQueueSame,  // the XR queue is the recorder's queue (nothing could jump)
  kRefNoDefer,      // stereo_defer off (Stage B modes only)
  kRefCount
};
inline const char* RefuseName(int why) {
  switch (why) {
    case kRefNotBuilt: return "not built";
    case kRefBadValue: return "bad value (0 sham, 1 Stage A; 2 / 3 / 4 Stage B)";
    case kRefG3: return "debug.gta4.xr_g3 != 0 (G3 has its own XR-2 targets and waits)";
    case kRefInject1: return "debug.gta4.xr_dt_inject bit 1 (its empty signal batch rides the recorder queue)";
    case kRefNoTimeline: return "no timelineSemaphore on the device";
    case kRefNoFns: return "no vkSignalSemaphore / vkWaitSemaphores / vkGetSemaphoreCounterValue";
    case kRefNotXrDevice: return "the SDK table's device is not the XR device";
    case kRefSemaphore: return "timeline semaphore create failed";
    case kRefImageAccess: return "the image-access timeline is active (recorder queue != XR-1 queue, D0 same 0)";
    case kRefXrQueueSame: return "xr_queue == the recorder queue";
    case kRefNoDefer: return "stereo_defer off (Stage B)";
    default: return "?";
  }
}
// "XR hgate refused: <why>" (mode N for kRefNotBuilt / kRefBadValue).
inline int FormatRefused(char* out, size_t n, int why, int mode, const char* text) {
  if (why == kRefNotBuilt) return std::snprintf(out, n, "XR hgate refused: mode %d not built", mode);
  if (why == kRefBadValue)
    return std::snprintf(out, n, "XR hgate refused: %s (debug.gta4.xr_hgate '%s')", RefuseName(why), text ? text : "");
  return std::snprintf(out, n, "XR hgate refused: %s", RefuseName(why));
}
// The b2 prop's refusal (HotB2): "XR hgate refused: b2 not built (...)" for a bit of B2-E / B2-D (J3, not in this
// build), "XR hgate refused: b2 bad value (...)" otherwise; the bits stay `cur`.
inline int FormatB2Refused(char* out, size_t n, int refused, const char* text, uint32_t cur) {
  if (refused == kParseNotBuilt)
    return std::snprintf(out, n,
                         "XR hgate refused: b2 not built (debug.gta4.xr_hgate_b2 '%s': only 0x1 B2 diagnostics is "
                         "built; 0x2 / 0x4 / 0x8 / 0x10 are J3's; staying at 0x%x)",
                         text ? text : "", unsigned(cur));
  return std::snprintf(out, n, "XR hgate refused: b2 bad value (debug.gta4.xr_hgate_b2 '%s'; staying at 0x%x)",
                       text ? text : "", unsigned(cur));
}

struct Launch {
  bool set = false;     // the prop was present (non-empty) at device creation
  bool launch = false;  // installed (the device side may still refuse: ResolveDevice / ResolveQueues)
  int mode = -1;
  int refused = kRefNone;
};
// CreateVulkanDevice: the prop text, debug.gta4.xr_g3 (launch value), debug.gta4.xr_dt_inject bits (launch value),
// debug.gta4.stereo_defer 0 (the tape cannot cut without the deferral: Stage B modes only).
inline Launch ResolveLaunch(const char* text, int g3_mode, uint32_t inject_bits, bool defer_off = false) {
  Launch l;
  int mode = -1;
  const int p = ParseMode(text, &mode);
  if (p == kParseUnset) return l;
  l.set = true;
  l.mode = mode;
  if (p == kParseBad) {
    l.refused = kRefBadValue;
  } else if (p == kParseNotBuilt) {
    l.refused = kRefNotBuilt;
  } else if (g3_mode != 0) {
    l.refused = kRefG3;
  } else if (inject_bits & 1u) {
    l.refused = kRefInject1;
  } else if (defer_off && ChunksForMode(mode)) {
    l.refused = kRefNoDefer;
  } else {
    l.launch = true;
  }
  return l;
}
// The device creation's wrap (DtWrapDevice): the device facts.
inline int ResolveDevice(bool timeline_feature, bool fns, bool xr_device) {
  if (!xr_device) return kRefNotXrDevice;
  if (!timeline_feature) return kRefNoTimeline;
  if (!fns) return kRefNoFns;
  return kRefNone;
}
// The first recorder frame submit seen after XR-1's queue is known: -1 = not known yet (pass through, ask again).
inline int ResolveQueues(uint64_t rec_queue, uint64_t xr1_queue, uint64_t xr_queue) {
  if (!rec_queue || !xr1_queue) return -1;
  if (rec_queue != xr1_queue) return kRefImageAccess;
  if (xr_queue && rec_queue == xr_queue) return kRefXrQueueSame;
  return kRefNone;
}

// ------------------------------------------------------------------------------------------------ frame registry --

// The last 4 logical frame command buffers (DtRecFrameBegin, the recorder thread: one writer); read by the submit hook
// on any thread with relaxed loads (a frame is begun long before its submit; a stale entry is a handle of an older frame
// of the same pool, still the recorder's frame buffer).
struct FrameCbs {
  static constexpr int kN = 4;
  std::atomic<uint64_t> h[kN] = {};
  std::atomic<uint32_t> next{0};
  void Note(uint64_t cb) {
    if (!cb || Has(cb)) return;
    const uint32_t i = next.load(std::memory_order_relaxed);
    h[i % kN].store(cb, std::memory_order_relaxed);
    next.store(i + 1, std::memory_order_relaxed);
  }
  bool Has(uint64_t cb) const {
    if (!cb) return false;
    for (const auto& x : h)
      if (x.load(std::memory_order_relaxed) == cb) return true;
    return false;
  }
  void Clear() {
    for (auto& x : h) x.store(0, std::memory_order_relaxed);
    next.store(0, std::memory_order_relaxed);
  }
};

// ------------------------------------------------------------------------------------------------ batches --

constexpr uint32_t kAllCommandsStage = 0x00010000u;  // VK_PIPELINE_STAGE_ALL_COMMANDS_BIT (static_assert in the .inc)
constexpr int kMaxBatches = kKMax;
constexpr int kMaxCbs = 16;

// The original vkQueueSubmit as the hook sees it (std only).
struct SubmitShape {
  uint32_t submit_count = 0;
  bool pnext = false;       // submits[0].pNext
  uint32_t waits = 0, signals = 0;
  uint32_t cbs = 0;          // submits[0].commandBufferCount: {pre..., L}
  bool last_is_frame = false;  // the last command buffer is a registered frame (L)
};
enum Build : int { kBuildPass = 0, kBuildGate, kBuildPlain, kBuildForeign };
inline const char* BuildName(int b) {
  switch (b) {
    case kBuildGate: return "gate";
    case kBuildPlain: return "plain";
    case kBuildForeign: return "foreign";
    default: return "pass";
  }
}
struct PlanBatch {
  uint32_t cb_first = 0, cb_count = 0;  // into the materialised array {pre..., a1 .. a(K-1), L}
  uint64_t g = 0;                       // gate_tl wait value = prog_tl signal value (0: no semaphores)
  bool wait = false, signal = false;
  uint32_t stage = 0;                   // pWaitDstStageMask
};
struct Plan {
  int kind = kBuildPass;
  uint32_t n = 0;  // batches (K)
  PlanBatch b[kMaxBatches];
  uint32_t cb_total = 0;
  uint64_t g_first = 0, g_last = 0;
  bool fence_on_call = true;  // the original fence goes on the one vkQueueSubmit carrying every batch
};
// HgBuildBatches: B1 = {pre?, a1}, Bk = {ak}, BK = {L}; nchunks = K - 1 aux buffers (Stage A: 0, B1 = {pre?, L}).
// Every batch waits gate_tl >= g_k (ALL_COMMANDS: TOP_OF_PIPE would wait for nothing) and signals prog_tl = g_k,
// g_k = g0 + k - 1 (one counter for both timelines; the caller reserved K values). Mode 3: the same batches without
// semaphores. A foreign pNext, any semaphore, wait or signal, or more than one VkSubmitInfo: pass-through (foreign).
inline Plan BuildBatches(const SubmitShape& in, uint32_t nchunks, uint64_t g0, int mode) {
  Plan p;
  if (!in.last_is_frame || in.cbs == 0) return p;  // not a recorder frame: pass through
  if (in.submit_count != 1 || in.pnext || in.waits || in.signals || nchunks + 1 > uint32_t(kMaxBatches) ||
      in.cbs + nchunks > uint32_t(kMaxCbs) || (HasSemaphores(mode) && !g0)) {
    p.kind = kBuildForeign;
    return p;
  }
  const bool sem = HasSemaphores(mode);
  p.kind = sem ? kBuildGate : kBuildPlain;
  p.n = nchunks + 1;
  p.cb_total = in.cbs + nchunks;
  const uint32_t pre = in.cbs - 1;
  for (uint32_t k = 0; k < p.n; ++k) {
    PlanBatch& b = p.b[k];
    if (k == 0) {
      b.cb_first = 0;
      b.cb_count = pre + 1;  // pre..., then a1 (or L when K = 1)
    } else {
      b.cb_first = pre + k;
      b.cb_count = 1;
    }
    if (sem) {
      b.g = g0 + k;
      b.wait = b.signal = true;
      b.stage = kAllCommandsStage;
    }
  }
  p.g_first = sem ? g0 : 0;
  p.g_last = sem ? g0 + p.n - 1 : 0;
  return p;
}
// The materialised command buffer array {pre..., a1 .. a(K-1), L} that BuildBatches' cb_first / cb_count index (handles
// as uint64_t): cbs[0 .. n-1] = the caller's submit info's buffers (the last is L), aux[0 .. naux-1] = L's chunks in
// play order. Returns the count n + naux; 0 (out untouched) when n is 0 or it does not fit max. The hook's gated path
// and HgSubmitPlain both build their arrays with it (one order, host-tested, also by the tape models of
// hg_split_tests.cpp).
inline uint32_t Materialize(const uint64_t* cbs, uint32_t n, const uint64_t* aux, uint32_t naux, uint64_t* out,
                            uint32_t max) {
  if (!cbs || !out || n == 0 || (naux && !aux) || uint64_t(n) + naux > max) return 0;
  uint32_t m = 0;
  for (uint32_t i = 0; i + 1 < n; ++i) out[m++] = cbs[i];
  for (uint32_t k = 0; k < naux; ++k) out[m++] = aux[k];
  out[m++] = cbs[n - 1];
  return m;
}

// Host signal bookkeeping: the reserved values (seq) and the highest value host-signalled on gate_tl. Every signal is
// strictly increasing (VUID-VkSemaphoreSignalInfo-value-03258); a release up to g covers every lower value.
struct SignalSeq {
  uint64_t seq = 0, signalled = 0;
  uint64_t Reserve(uint32_t k) {
    const uint64_t g0 = seq + 1;
    seq += k;
    return g0;
  }
  // The value to signal for a release up to g (0: already covered, nothing to signal).
  uint64_t ReleaseUpTo(uint64_t g) {
    if (g <= signalled || g > seq) return 0;
    signalled = g;
    return g;
  }
  // Disarm / flush / trip: everything reserved (0: nothing outstanding). A second call returns 0.
  uint64_t All() { return ReleaseUpTo(seq); }
};

// ------------------------------------------------------------------------------------------------ release rules --

enum Reason : int {
  kRNone = 0,
  kRIdle,      // all earlier batches done (prog >= g - 1): never idle the GPU on purpose
  kRTrickle,   // Stage B: g - depth ended (seen or predicted - lead)
  kRXr2,       // the XR-2 of the held-for frame was submitted
  kRNocopy,    // the XR frame decided not to copy
  kRLead,      // PredEnd(g - 1) - lead reached
  kRCap,       // hold_start + cap
  kRFar,       // no XR-2 pending and the next wake lies beyond the cap
  kRStale,     // the XR thread's wake is stale (no hold)
  kRValve,     // the XR gate is off (valve)
  kRWatchdog,  // tripped: everything released, sticky pass-through
  kRSham,      // mode 0: right after the submit
  kRFlush,     // a hot value change / disarm
  kReasonCount
};
inline const char* ReasonName(int r) {
  static const char* const k[kReasonCount] = {"none", "idle", "trickle", "xr2", "nocopy", "lead", "cap",
                                              "far", "stale", "valve", "watchdog", "sham", "flush"};
  return r >= 0 && r < kReasonCount ? k[r] : "?";
}

// What the XR thread published (HgAfterWaitFrame / HgXr2Submitted / HgFrameDecided: stores only); a snapshot.
struct XrView {
  int64_t wake_ns = 0;        // the last xrWaitFrame return (0: none yet)
  int64_t interval_ns = 0;    // the wake EMA (quest_xrpf::WakeClock)
  uint64_t wake_epoch = 0;    // wakes seen
  uint64_t done_epoch = 0;    // the wake epoch whose copy was decided (XR-2 submitted or no copy)
  uint64_t xr2_epoch = 0;     // frame XR-2 submits (+ the empty fallback of a failed one)
  uint64_t nocopy_epoch = 0;  // no-copy decisions
};
enum XrStatus : int { kXrFar = 0, kXrPending, kXrSoon, kXrStale };
// An XR frame whose copy is undecided longer than this is stale (the XR thread is stuck: never hold for it).
inline int64_t StaleNs(int64_t interval_ns) {
  return interval_ns > 0 ? std::max<int64_t>(40 * kMs, 2 * interval_ns + 10 * kMs) : 60 * kMs;
}
// At `now`, for a hold that may last until window_end: pending (woken, copy undecided), soon (decided, the next wake
// - last + interval - falls before window_end: hold for it), stale, or far.
inline int XrStatusAt(const XrView& x, int64_t now, int64_t window_end) {
  if (!x.wake_ns) return kXrFar;
  const bool stale = now - x.wake_ns > StaleNs(x.interval_ns);
  if (x.wake_epoch > x.done_epoch) return stale ? kXrStale : kXrPending;
  if (stale) return kXrStale;
  if (x.interval_ns > 0 && x.wake_ns + x.interval_ns <= window_end) return kXrSoon;
  return kXrFar;
}

// One gated batch, as the pump knows it (released / seen: the prediction).
struct Track {
  uint64_t g = 0;
  int k = 1, K = 1;
  bool released = false, seen = false;
  int64_t push_ns = 0, release_ns = 0, seen_ns = 0, pred_ns = 0;
};
constexpr int64_t kLatDefaultNs = 300 * kUs;  // host signal -> GPU dispatch (assumed 0.25..0.5 ms; Stage A measures it)
constexpr int64_t kChainGapNs = 10 * kUs;     // back-to-back gap after a recorder job (D0: 0.007..0.013 ms)
struct Pred {
  static constexpr int kN = 64;  // (Stage B: K up to 12 per frame, a few frames pending / in flight)
  Track t[kN];
  int64_t lat_ns = kLatDefaultNs;
  int64_t dur[kKMax + 1][kKMax + 1] = {};  // [K][k]: EMA 1/8 of the GPU durations (0: unknown)
  Track* Find(uint64_t g) {
    Track& x = t[g % kN];
    return g && x.g == g ? &x : nullptr;
  }
  const Track* Find(uint64_t g) const {
    const Track& x = t[g % kN];
    return g && x.g == g ? &x : nullptr;
  }
  void Pushed(uint64_t g, int k, int K, int64_t push_ns) {
    Track& x = t[g % kN];
    x = Track{};
    x.g = g;
    x.k = std::clamp(k, 1, kKMax);
    x.K = std::clamp(K, 1, kKMax);
    x.push_ns = push_ns;
  }
  void Released(uint64_t g, int64_t now) {
    if (Track* x = Find(g)) {
      x->released = true;
      x->release_ns = now;
      x->pred_ns = PredEnd(g);
    }
  }
  // The pump saw prog >= g at `now` (its vkWaitSemaphores wake): the duration sample dur = seen(g) - max(seen(g - 1),
  // release(g) + lat). Returns the sample (0: none).
  int64_t Seen(uint64_t g, int64_t now) {
    Track* x = Find(g);
    if (!x || x->seen) return 0;
    x->seen = true;
    x->seen_ns = now;
    if (!x->released) return 0;
    int64_t start = x->release_ns + lat_ns;
    if (const Track* p = Find(g - 1)) start = std::max(start, p->seen ? p->seen_ns : start);
    const int64_t d = now - start;
    if (d <= 0) return 0;
    int64_t& e = dur[x->K][x->k];
    e = e ? e + (d - e) / 8 : d;
    return d;
  }
  // J2 P2: the predicted GPU duration of g (dur[K][k] of its track; 0: untracked / unknown).
  int64_t Dur(uint64_t g) const {
    const Track* x = Find(g);
    return x ? dur[x->K][x->k] : 0;
  }
  // PredEnd(g): the seen end if known; else max(release + lat, PredEnd(g - 1) + 10 us) + dur[K][k]. 0: unknown (not
  // released, no duration yet). An untracked / seen predecessor starts nothing later than release + lat.
  int64_t PredEnd(uint64_t g) const {
    const Track* x = Find(g);
    if (!x) return 0;
    if (x->seen) return x->seen_ns;
    // the oldest unseen tracked predecessor, then forward
    uint64_t first = g;
    while (first > 1 && g - first < uint64_t(kN - 1)) {
      const Track* p = Find(first - 1);
      if (!p || p->seen) break;
      --first;
    }
    bool have_prev = false;
    int64_t prev = 0;
    if (const Track* p = Find(first - 1)) {
      have_prev = p->seen;
      prev = p->seen_ns;
    }
    for (uint64_t i = first; i <= g; ++i) {
      const Track* y = Find(i);
      if (!y || !y->released) return 0;
      const int64_t d = dur[y->K][y->k];
      if (!d) return 0;
      const int64_t start = have_prev ? std::max(y->release_ns + lat_ns, prev + kChainGapNs) : y->release_ns + lat_ns;
      prev = start + d;
      have_prev = true;
    }
    return prev;
  }
};

// The head of the pending ring (the lowest unsignalled g): its hold state.
struct Head {
  uint64_t g = 0;
  int k = 1, K = 1;
  int64_t push_ns = 0;
  int64_t hold_ns = 0;  // the first "hold" decision (0: never held)
  bool xr_hold = false;
  uint64_t done0 = 0, xr20 = 0;  // the XR epochs at the hold start
};

struct DecideIn {
  int64_t now = 0;
  int mode = kModeGate;
  int depth = 0;  // EffectiveDepth (0: none)
  int64_t cap_ns = 6 * kMs, lead_ns = 1 * kMs;
  bool xr_gate_open = true;  // the valve
  uint64_t prog = 0;         // prog_tl as last read
  // J2 P2 (debug.gta4.xr_hgate_q_us; 0: today's depth rule): the Q trickle, and the cascade budget the previous head of
  // the same decision step left (Decision::cascade_left; 0: none)
  int64_t q_ns = 0;
  int64_t cascade_ns = 0;
};
enum TrickleKind : int { kTrNone = 0, kTrDepth, kTrQ, kTrCascade };
struct Decision {
  bool release = false;
  int reason = kRNone;
  int64_t deadline_ns = kNever;  // hold: re-evaluate at this time at the latest
  bool poll = false;             // hold for XR: poll at poll_us (the XR thread only stores)
  // J2 P2: which trickle test let the head pass (kTrNone: no trickle in this mode / not reached), and the cascade
  // budget for the NEXT head of the same step (Q at a Q release, minus each cascaded chunk's duration; 0 otherwise)
  int trickle = kTrNone;
  int64_t cascade_left = 0;
};
// HgDecide (rules 1-4 of the spec, head = the lowest unsignalled g). Updates the head's hold state.
inline Decision Decide(const DecideIn& in, Head& h, const XrView& x, const Pred& p) {
  Decision d;
  if (in.mode == kModeSham || in.mode == kModeChunksPlain) {
    d.release = true;
    d.reason = kRSham;
    return d;
  }
  // 1. idle: every earlier batch is done
  if (h.g <= 1 || in.prog >= h.g - 1) {
    d.release = true;
    d.reason = kRIdle;
    return d;
  }
  // 2. trickle (Stage B): g - depth must have ended (seen, or predicted end - lead reached)
  bool trickle_hold = false;
  int64_t trickle_deadline = kNever;
  if (in.depth > 0 && h.g > uint64_t(in.depth)) {
    const uint64_t back = h.g - uint64_t(in.depth);
    if (in.prog < back) {
      const int64_t pe = p.PredEnd(back);
      if (!pe || pe - in.lead_ns > in.now) {
        trickle_hold = true;
        trickle_deadline = pe ? pe - in.lead_ns : kNever;
      }
    }
  }
  // 2'. J2 P2, the Q trickle (q_ns > 0 in a trickle mode; 0 = the depth rule above, byte for byte). g goes when
  // PredEnd(g - 1) - now <= Q (g - 1 about to end: at most Q of predicted GPU work queued ahead of g), or as a cascade:
  // the previous head of this decision step passed the Q rule (or the cascade) and g's own predicted duration fits the
  // budget it left (Q at the Q release, minus every cascaded chunk's duration) - predicted-tiny chunks go together, not
  // one pump wake each. The depth test above stays the upper bound of every release, a cascade included (g - depth
  // must have ended, seen or predicted - lead): a cascade only replaces the Q test, never a depth-rule hold. An unknown
  // PredEnd(g - 1) (no duration yet) keeps the depth rule's verdict. The XR gate (rule 3) and the cap are unchanged.
  int trickle = in.depth > 0 ? kTrDepth : kTrNone;
  int64_t cascade_left = 0;
  if (in.depth > 0 && in.q_ns > 0) {
    const int64_t dg = p.Dur(h.g);
    if (!trickle_hold && in.cascade_ns > 0 && dg > 0 && dg <= in.cascade_ns) {
      trickle = kTrCascade;
      cascade_left = in.cascade_ns - dg;
    } else if (!trickle_hold) {
      const int64_t pe1 = p.PredEnd(h.g - 1);
      if (pe1 && pe1 - in.q_ns > in.now) {
        trickle_hold = true;
        trickle_deadline = pe1 - in.q_ns;
      } else if (pe1) {
        trickle = kTrQ;
        cascade_left = in.q_ns;
      }
    } else if (trickle_deadline != kNever) {
      // (the depth bound holds: re-evaluate when both rules can pass - the later of its deadline and the Q one)
      const int64_t pe1 = p.PredEnd(h.g - 1);
      if (pe1) trickle_deadline = std::max(trickle_deadline, pe1 - in.q_ns);
    }
  }
  if (!trickle_hold) {
    d.trickle = trickle;
    d.cascade_left = cascade_left;
  }
  // 3. the XR gate (d = 1 while an XR-2 is pending). A hold once begun ends only by its own rules (the frame it waits
  // for decided, lead, cap, stale): the status of a later frame never ends it early.
  if (HasXrGate(in.mode)) {
    if (!in.xr_gate_open) {
      if (!trickle_hold) {
        d.release = true;
        d.reason = kRValve;
        return d;
      }
    } else {
      bool hold = h.xr_hold;
      int reason = kRNone;
      if (!hold) {
        const int st = XrStatusAt(x, in.now, in.now + in.cap_ns);
        if (st == kXrPending || st == kXrSoon) {
          hold = true;
          h.xr_hold = true;
          h.hold_ns = in.now;
          h.done0 = x.done_epoch;
          h.xr20 = x.xr2_epoch;
        } else {
          reason = st == kXrStale ? kRStale : kRFar;
        }
      }
      if (hold) {
        const int64_t pe1 = p.PredEnd(h.g - 1);
        if (x.done_epoch > h.done0) {
          reason = x.xr2_epoch > h.xr20 ? kRXr2 : kRNocopy;
        } else if (XrStatusAt(x, in.now, h.hold_ns + in.cap_ns) == kXrStale) {
          reason = kRStale;
        } else if (pe1 && pe1 - in.lead_ns <= in.now) {
          reason = kRLead;
        } else if (in.now >= h.hold_ns + in.cap_ns) {
          reason = kRCap;
        }
        if (reason == kRNone) {
          d.poll = true;
          d.deadline_ns = std::min({h.hold_ns + in.cap_ns, pe1 ? pe1 - in.lead_ns : kNever, trickle_deadline});
          return d;
        }
      }
      if (!trickle_hold) {
        d.release = true;
        d.reason = reason;
        return d;
      }
    }
  }
  if (trickle_hold) {
    if (!h.hold_ns) h.hold_ns = in.now;
    d.deadline_ns = trickle_deadline;
    return d;
  }
  d.release = true;
  d.reason = in.depth > 0 ? kRTrickle : kRFar;
  return d;
}

// Rule 6: the watchdog. 50 ms since a batch's submit with its gate unsignalled, or prog stalled 2 s with batches
// outstanding: signal everything, sticky pass-through, "XR hgate TRIPPED".
enum Trip : int { kTripNone = 0, kTripHeld, kTripStalled, kTripSubmit, kTripSignal, kTripWait, kTripCount };
inline const char* TripName(int t) {
  switch (t) {
    case kTripHeld: return "a batch held > 50 ms after its submit";
    case kTripStalled: return "prog_tl stalled 2 s with batches outstanding";
    case kTripSubmit: return "the expanded vkQueueSubmit failed";
    case kTripSignal: return "vkSignalSemaphore / vkGetSemaphoreCounterValue failed";
    case kTripWait: return "the pump's vkWaitSemaphores failed (an error code, or 200 early non-success returns in a row)";
    default: return "none";
  }
}
constexpr int64_t kWatchHeldNs = 50 * kMs;
constexpr int64_t kWatchStallNs = 2 * kSecNs;
// The time a held batch is counted from (Stage B): its push, or - with the trickle - the release of g - depth, the
// batch it waits for (a trickle hold is a queue of GPU work, legitimately longer than 50 ms after the submit when
// two frames are queued; 50 ms after the awaited batch was released it is stuck).
inline int64_t HeldSince(const Head& h, int depth, const Pred& p) {
  int64_t t = h.push_ns;
  if (depth > 0 && h.g > uint64_t(depth))
    if (const Track* x = p.Find(h.g - uint64_t(depth)); x && x->released) t = std::max(t, x->release_ns);
  return t;
}
// oldest_held_push: the push time of the oldest batch not host-signalled (0: none); outstanding: released batches not
// seen done; prog_change_ns: when prog_tl last moved (or the oldest outstanding release, whichever is later).
inline int Watchdog(int64_t now, int64_t oldest_held_push, bool outstanding, int64_t prog_change_ns) {
  if (oldest_held_push && now - oldest_held_push > kWatchHeldNs) return kTripHeld;
  if (outstanding && prog_change_ns && now - prog_change_ns > kWatchStallNs) return kTripStalled;
  return kTripNone;
}

// The pump's wait. prog_target: prog_tl >= the oldest released unseen batch (0: none); use_cv: park in the condition
// variable (nothing held, nothing to wait on). Tripped: never a prog_tl target and always the cv. The trip signals
// every reserved gate (seq.signalled = seq) while the tripped pump no longer reads seen ends, so a target seen_upto + 1
// would stay reached for good and every vkWaitSemaphores return at once: a busy loop on a core of a CPU-bound title for
// the rest of the device's life. The tripped pump only prints its 5 s line (the cv's timeout).
struct PumpWait {
  uint64_t prog_target = 0;
  bool use_cv = false;
};
inline PumpWait PumpWaitFor(bool tripped, uint64_t seen_upto, uint64_t signalled, uint32_t pend_count) {
  PumpWait w;
  if (tripped) {
    w.use_cv = true;
    return w;
  }
  if (seen_upto < signalled) w.prog_target = seen_upto + 1;
  w.use_cv = !pend_count && !w.prog_target;
  return w;
}
// A vkWaitSemaphores result other than VK_SUCCESS / VK_TIMEOUT (device lost, out of memory): terminal, the pump trips
// (kTripWait) instead of waiting again at once (an error return is immediate: a retry loop would spin).
// (the Adreno driver's code for an expired wait is not VK_TIMEOUT) only an error code (< 0) is terminal; a positive
// code is an expired wait. Spin guard: a non-success return well before its timeout, kWaitEarlyTrip times in a row,
// trips too.
constexpr int32_t kVkSuccess = 0, kVkTimeout = 2;  // (VkResult values; this header is std only)
inline bool WaitFailed(int32_t vk_result) { return vk_result < 0; }
constexpr int kWaitEarlyTrip = 200;
// (vkWaitSemaphores returned -3 VK_ERROR_INITIALIZATION_FAILED after 15 us on a 52 us timeout; the 200 ms waits of
// the sham never failed) a wait shorter than kVkWaitMinNs is a cv wait (the hook notifies the cv; the GPU end is read
// by the counter on wake); an error other than device lost turns the driver wait off for the session (cv poll every
// kCvPollNs), never a trip. Device lost (-4) trips.
constexpr int64_t kVkWaitMinNs = 2'000'000, kCvPollNs = 1'000'000;
constexpr int32_t kVkDeviceLost = -4;
inline bool UseCvPoll(bool use_cv, bool vk_wait_off, int64_t timeout_ns) {
  return !use_cv && (vk_wait_off || timeout_ns < kVkWaitMinNs);
}
inline int64_t CvPollNs(bool vk_wait_off, int64_t timeout_ns) {
  return vk_wait_off ? (timeout_ns < kCvPollNs ? timeout_ns : kCvPollNs) : timeout_ns;
}
struct WaitGuard {
  int early = 0;
  // true: trip (kTripWait). elapsed / timeout in ns.
  bool Note(int32_t vk_result, int64_t elapsed_ns, int64_t timeout_ns) {
    if (WaitFailed(vk_result)) return true;
    if (vk_result == kVkSuccess || elapsed_ns * 2 >= timeout_ns) {
      early = 0;
      return false;
    }
    return ++early >= kWaitEarlyTrip;
  }
};

// J2 P1: the waiter thread (debug.gta4.xr_hgate_wait 1). It waits ONLY long waits (kWaiterTimeoutNs: the Adreno -3 came
// on waits under 2 ms only; the 200 ms waits never failed) on prog_tl >= the oldest released batch it has not seen
// (WaiterTarget; 0: park in its own cv - nothing released unseen, the switch off, the waiter off or the gate tripped).
constexpr int64_t kWaiterTimeoutNs = 200 * kMs;
inline uint64_t WaiterTarget(bool on, bool off, bool tripped, uint64_t w_seen, uint64_t signalled) {
  if (!on || off || tripped || w_seen >= signalled) return 0;
  return w_seen + 1;
}
// The pump with the waiter running waits in its cv for the whole timeout (the waiter notifies it on every completion,
// the hook on every push; deadlines and the XR polls are the cv's timeouts); without it, today's rule (CvPollNs).
inline int64_t PumpCvNs(bool waiter, bool vk_wait_off, int64_t timeout_ns) {
  return waiter ? timeout_ns : CvPollNs(vk_wait_off, timeout_ns);
}
// One waiter wait's result: kWaiterOk (VK_SUCCESS: a completion), kWaiterAgain (an expired wait / another positive
// code after most of the timeout), kWaiterOff (any error but device lost, or kWaitEarlyTrip early non-success returns in
// a row: sticky off, the pump's own wait from then on - never a trip), kWaiterTrip (device lost -4 only).
enum WaiterAct : int { kWaiterOk = 0, kWaiterAgain, kWaiterOff, kWaiterTrip };
struct WaiterGuard {
  int early = 0;
  int Note(int32_t vk_result, int64_t elapsed_ns, int64_t timeout_ns) {
    if (vk_result == kVkDeviceLost) return kWaiterTrip;
    if (vk_result < 0) return kWaiterOff;
    if (vk_result == kVkSuccess) {
      early = 0;
      return kWaiterOk;
    }
    if (elapsed_ns * 2 >= timeout_ns) {
      early = 0;
      return kWaiterAgain;
    }
    return ++early >= kWaitEarlyTrip ? kWaiterOff : kWaiterAgain;
  }
};

// J2: the gate-made GPU idle before batch g (the "bubble-gpu" of the 5 s line). g's begin ~ its release + the host
// signal -> dispatch latency `lat`; g - 1's end ~ its seen stamp (the waiter's wake with P1, else the pump's step: later
// than the true end, so the estimate is a lower bound without P1). Counted only when g was pushed before g - 1 ended
// (its work was there, the gate held it): max(0, release + lat - end(g - 1)); 0 when either stamp is missing.
inline int64_t GateBubbleNs(int64_t prev_end_ns, int64_t push_ns, int64_t release_ns, int64_t lat_ns) {
  if (!prev_end_ns || !push_ns || !release_ns || push_ns >= prev_end_ns) return 0;
  return std::max<int64_t>(0, release_ns + lat_ns - prev_end_ns);
}

// Rule 7: the valve. Cap releases > 50 % of XR holds within 2 s (at least kValveMinHolds holds) turn the XR gate off
// for 3 s; 3 trips in 30 s turn it off for the session (trickle continues).
struct Valve {
  static constexpr int64_t kWindowNs = 2 * kSecNs;
  static constexpr int64_t kOffNs = 3 * kSecNs;
  static constexpr int64_t kTripsSpanNs = 30 * kSecNs;
  static constexpr int kMinHolds = 4;
  static constexpr int kTripsOff = 3;
  int64_t win_start = 0;
  int holds = 0, caps = 0;
  int64_t off_until = 0;
  int64_t trips[kTripsOff] = {};
  int ntrips = 0;
  bool session_off = false;
  uint32_t trips_total = 0;
  bool Open(int64_t now) const { return !session_off && now >= off_until; }
  // An XR hold ended with `reason`. 0: nothing, 1: a 3 s trip, 2: off for the session.
  int Note(int reason, int64_t now) {
    if (session_off) return 0;
    if (!win_start || now - win_start > kWindowNs) {
      win_start = now;
      holds = caps = 0;
    }
    ++holds;
    if (reason == kRCap) ++caps;
    if (holds >= kMinHolds && 2 * caps > holds) {
      off_until = now + kOffNs;
      win_start = 0;
      holds = caps = 0;
      ++trips_total;
      // the trips of the last 30 s
      int k = 0;
      for (int i = 0; i < ntrips; ++i)
        if (now - trips[i] <= kTripsSpanNs) trips[k++] = trips[i];
      ntrips = k;
      if (ntrips < kTripsOff) trips[ntrips++] = now;
      if (ntrips >= kTripsOff) {
        session_off = true;
        return 2;
      }
      return 1;
    }
    return 0;
  }
  void Reset() { *this = Valve{}; }
};

// ------------------------------------------------------------------------------------------------ the dependency graph --

// Who may wait on whom: X = the XR thread, R = the recorder / M1 tail (the hook, under its queue lock), P = the pump, Q
// = the recorder VkQueue's GPU work, G = a held batch, W = XR-2's GPU work, V = vkDeviceWaitIdle (teardown). `capped`:
// the wait ends by a bounded rule whatever the waited side does (a cap, a timeout, the watchdog); uncapped waits are
// hard dependencies.
enum Node : int { kNodeX = 0, kNodeR, kNodeP, kNodeQ, kNodeG, kNodeW, kNodeV, kNodeCount };
struct WaitEdge {
  int from, to;
  bool capped;
  const char* why;
};
inline const WaitEdge* WaitEdges(int* n) {
  static const WaitEdge k[] = {
      {kNodeG, kNodeP, true, "a held batch waits the pump's host signal (cap / lead / idle / watchdog)"},
      {kNodeQ, kNodeG, false, "same-VkQueue followers sit FIFO behind a held batch"},
      {kNodeP, kNodeQ, true, "the pump waits prog_tl with a timeout (vkWaitSemaphores, never a fence)"},
      {kNodeR, kNodeQ, false, "the recorder of frame N waits frame N - 2's slot fence (W1, unchanged)"},
      {kNodeW, kNodeQ, false, "D1: an in-flight XR-2 waits xr1_tl; XR-1 N is FIFO behind BK(N), released without XR-2"},
      {kNodeV, kNodeQ, false, "teardown: the idle wait drains the GPU after the disarm signalled every gate"},
  };
  *n = int(sizeof(k) / sizeof(k[0]));
  return k;
}
// The XR thread waits on nothing of the gate (no edge from X); every hold (an edge out of G) is capped; the uncapped
// waits form no cycle (a capped wait ends by time whatever the waited side does, so it closes no deadlock).
inline bool WaitGraphOk(const WaitEdge* e, int n) {
  for (int i = 0; i < n; ++i) {
    if (e[i].from == kNodeX) return false;
    if (e[i].from == kNodeG && !e[i].capped) return false;
  }
  int state[kNodeCount] = {};
  struct Dfs {
    const WaitEdge* e;
    int n;
    int* state;
    bool Cycle(int v) {
      state[v] = 1;
      for (int i = 0; i < n; ++i) {
        if (e[i].from != v || e[i].capped) continue;
        const int w = e[i].to;
        if (state[w] == 1) return true;
        if (state[w] == 0 && Cycle(w)) return true;
      }
      state[v] = 2;
      return false;
    }
  } dfs{e, n, state};
  for (int v = 0; v < kNodeCount; ++v)
    if (state[v] == 0 && dfs.Cycle(v)) return false;
  return true;
}

// ------------------------------------------------------------------------------------------------ the 5 s line --

// A fixed sample reservoir (the pump's thread; sorted at the report).
struct Samples {
  static constexpr int kN = 512;
  int64_t v[kN] = {};
  uint32_t n = 0;  // total added (the window)
  void Add(int64_t x) { v[n++ % kN] = x; }
  int Count() const { return int(std::min<uint32_t>(n, uint32_t(kN))); }
  // q in [0, 100]; 0 when empty
  int64_t Pct(double q) const {
    const int c = Count();
    if (!c) return 0;
    int64_t tmp[kN];
    std::memcpy(tmp, v, sizeof(int64_t) * size_t(c));
    std::sort(tmp, tmp + c);
    int i = int(q / 100.0 * c + 0.999999) - 1;
    i = std::clamp(i, 0, c - 1);
    return tmp[i];
  }
  int64_t Max() const {
    int64_t m = 0;
    for (int i = 0; i < Count(); ++i) m = std::max(m, v[i]);
    return m;
  }
  void Reset() { n = 0; }
};
enum NoCut : int { kNcNotDef = 0, kNcDiag, kNcDrain, kNcQuery, kNcFew, kNcAsync, kNcRp2, kNoCutCount };
struct Window {
  uint32_t frames = 0;   // recorder frame submits gated
  uint32_t chunked = 0;  // Stage B: frames with K > 1
  uint32_t k_max = 1, census = 0;
  uint32_t nocut[kNoCutCount] = {};
  Samples chunk_us, hold_us, pred_err_us, submit_us;
  uint32_t k_samples[kKMax + 1] = {};
  uint32_t gates = 0;
  uint32_t reasons[kReasonCount] = {};
  int64_t bubble_ns = 0;
  uint32_t carry_only = 0;
  uint32_t xr2_jump = 0, xr2_opp = 0;  // XR-2 submits while a batch was held / while gated work was outstanding
  uint32_t d1_behind = 0;              // D1 in-flight XR-2 submits while a batch was held
  uint32_t foreign = 0;
  // J2 (the suffix): the waiter's switch / completion wakes / error returns / sticky off, the Q trickle's switch and its
  // releases / cascaded releases, the gate-made GPU idle (GateBubbleNs); span_ns: the window's length (wakes per s).
  // q_rel / q_cascade count every release whose trickle test was the Q rule / a cascade, whatever rule 3's reason
  // (valve, far, stale, an XR-hold end): with the XR gate off or far the trickle is the binding test, so those are
  // Q-made; an XR-hold end (xr2 / lead / cap) passed the Q test too but was bound by the hold. bubble_gpu_ns is release
  // + lat - the seen end of g - 1: without the waiter (wait 0) that end is the pump's late step (a lower bound), with
  // it the waiter's earlier stamp - the A/B wait 0 vs 1 reads a larger value on the wait 1 arm at the same real idle.
  // dtrace.py's bubble-gpu uses the same seen stamps (kEvHgChunk), so it carries the same
  // bias: never compare the bubble across the wait 0 / wait 1 arms; read it within an arm (or on wait-0 configs) only.
  int wait = 0;
  uint32_t wakes = 0, w_err = 0;
  bool w_off = false;
  int64_t q_us = 0;
  uint32_t q_rel = 0, q_cascade = 0;
  int64_t bubble_gpu_ns = 0;
  int64_t span_ns = 5 * kSecNs;
  void Reset() { *this = Window{}; }
};
inline int KPct(const Window& w, double q) {
  uint32_t total = 0;
  for (uint32_t c : w.k_samples) total += c;
  if (!total) return 0;
  const uint32_t want = std::max<uint32_t>(1, uint32_t(q / 100.0 * total + 0.999999));
  uint32_t acc = 0;
  for (int k = 0; k <= kKMax; ++k) {
    acc += w.k_samples[k];
    if (acc >= want) return k;
  }
  return kKMax;
}
// "XR hgate: mode M | frames F chunked C% (K p50/max, census N) no-cut ... | chunk gpu ms p50/p90/max | gates G: ... |
//  holds p50/p99/max | pred err us p50/p90 | bubble ms/frame | submit cpu us p50/p99 | carry-only draws X |
//  xr2 jumps J/O | d1 inflight-behind-gate I | foreign Z | wait W (wakes/s N, err E, off O) | q_us Q (rel R cascade C)
//  | bubble-gpu ms/frame B" (J2: the suffix after foreign; hg_proof.sh's anchors are unchanged)
inline int FormatLine(char* out, size_t n, int mode, const Window& w) {
  const double f = w.frames ? double(w.frames) : 1.0;
  const double span_s = w.span_ns > 0 ? double(w.span_ns) / 1e9 : 5.0;
  return std::snprintf(
      out, n,
      "XR hgate: mode %d | frames %u chunked %.0f%% (K %d/%u, census %u) no-cut notdef/diag/drain/query/few/async/rp2 "
      "%u/%u/%u/%u/%u/%u/%u | chunk gpu ms p50/p90/max %.2f/%.2f/%.2f | gates %u: "
      "idle/trickle/xr2/nocopy/lead/cap/far/stale/valve/watchdog %u/%u/%u/%u/%u/%u/%u/%u/%u/%u (sham %u flush %u) | "
      "holds ms p50/p99/max %.2f/%.2f/%.2f | pred err us p50/p90 %lld/%lld | bubble ms/frame %.3f | submit cpu us "
      "p50/p99 %lld/%lld | carry-only draws %u | xr2 jumps %u/%u | d1 inflight-behind-gate %u | foreign %u | wait %d "
      "(wakes/s %.1f, err %u, off %d) | q_us %lld (rel %u cascade %u) | bubble-gpu ms/frame %.3f",
      mode, w.frames, 100.0 * w.chunked / f, KPct(w, 50), w.k_max, w.census, w.nocut[kNcNotDef], w.nocut[kNcDiag],
      w.nocut[kNcDrain], w.nocut[kNcQuery], w.nocut[kNcFew], w.nocut[kNcAsync], w.nocut[kNcRp2],
      double(w.chunk_us.Pct(50)) / 1000.0, double(w.chunk_us.Pct(90)) / 1000.0, double(w.chunk_us.Max()) / 1000.0,
      w.gates, w.reasons[kRIdle], w.reasons[kRTrickle], w.reasons[kRXr2], w.reasons[kRNocopy], w.reasons[kRLead],
      w.reasons[kRCap], w.reasons[kRFar], w.reasons[kRStale], w.reasons[kRValve], w.reasons[kRWatchdog],
      w.reasons[kRSham], w.reasons[kRFlush], double(w.hold_us.Pct(50)) / 1000.0, double(w.hold_us.Pct(99)) / 1000.0,
      double(w.hold_us.Max()) / 1000.0, (long long)w.pred_err_us.Pct(50), (long long)w.pred_err_us.Pct(90),
      double(w.bubble_ns) / 1e6 / f, (long long)w.submit_us.Pct(50), (long long)w.submit_us.Pct(99), w.carry_only,
      w.xr2_jump, w.xr2_opp, w.d1_behind, w.foreign, w.wait, double(w.wakes) / span_s, w.w_err, w.w_off ? 1 : 0,
      (long long)w.q_us, w.q_rel, w.q_cascade, double(w.bubble_gpu_ns) / 1e6 / f);
}
// The launch proof line.
inline int FormatLaunch(char* out, size_t n, const Cfg& c, bool timeline, bool signal_ok, int same_queue,
                        bool image_access, bool d0_outer) {
  return std::snprintf(out, n,
                       "XR hgate: on mode %d kmax %d depth %d cap %lld lead %lld poll %lld wait %d q_us %lld b2 0x%x; "
                       "timeline %s, host signal %s, queues same %d, image-access %s, wrapper inner (D0 outer %s)",
                       c.mode, c.kmax, c.depth, (long long)c.cap_us, (long long)c.lead_us, (long long)c.poll_us,
                       c.wait, (long long)c.q_us, unsigned(c.b2),
                       timeline ? "ok" : "MISSING", signal_ok ? "ok" : "MISSING", same_queue,
                       image_access ? "on" : "off", d0_outer ? "yes" : "no");
}
// The one-shot line: the first gate (gpu_begin_us < 0: no GPU time, xr_dtrace off).
inline int FormatFirst(char* out, size_t n, uint64_t g, int64_t signal_after_submit_us, int64_t gpu_begin_us) {
  if (gpu_begin_us < 0)
    return std::snprintf(out, n,
                         "XR hgate first gate: g %llu signalled +%lld us after submit, GPU begin n/a (xr_dtrace off: "
                         "dtrace.py hgate gives it)",
                         (unsigned long long)g, (long long)signal_after_submit_us);
  return std::snprintf(out, n, "XR hgate first gate: g %llu signalled +%lld us after submit, GPU begin +%lld us after signal",
                       (unsigned long long)g, (long long)signal_after_submit_us, (long long)gpu_begin_us);
}

// D0 event encodings (xr_dtrace_logic.h kEvHgGate / kEvHgChunk; dtrace.py decodes the same):
//   kEvHgGate  (ring rec, at the host signal): serial = pose serial of the frame, t = signal time, a = g, b = D0 token,
//              c = submit ns (vkQueueSubmit returned), d = release ns, e = prog at release,
//              aux = reason | k << 8 | K << 12 (4 bits each)
//   kEvHgChunk (ring rec, the pump saw prog >= g): t = seen time, a = g, b = token, c = release ns, d = predicted end ns
//              at release (0 unknown), e = duration sample ns (0 none), aux = k | K << 8
inline uint16_t GateAux(int reason, int k, int K) {
  return uint16_t((reason & 0xff) | ((k & 0xf) << 8) | ((K & 0xf) << 12));
}
inline uint16_t ChunkAux(int k, int K) { return uint16_t((k & 0xff) | ((K & 0xff) << 8)); }

}  // namespace quest_hg
