// D2 "xr-hgate" Stage B (tape chunks" and "D2 Stage B - built"): the pure logic of the tape chunks. The recorder
// frame's logical command buffer L is cut at pass boundaries (the exit of WEndRendering) into aux primaries a1 ..
// a(K-1) plus L itself, which keeps the LAST segment (the M1 tail's End + Submit and the sync path's post-drain direct
// records go into L, in order). The host gate's submit hook (quest/xr/xr_hgate.inc) then submits {pre?, a1}, {a2}, ...,
// {L} as K batches (quest_hg::BuildBatches). std only: host test quest/stereo/tests/hg_split_tests.cpp
// (run_hg_split_tests.sh). The device part: quest/stereo/hg_split.inc (stereo_tape.cpp, rexui), the cross-TU calls
// quest/stereo/hg_split_api.h.
//
// Pieces:
//  * BeginVerdict: the frame eligibility at the frame's taped vkBeginCommandBuffer (the provisional kCut(0)).
//  * Census / PlanCuts / Planner: the census map F(ordinal) (cumulative GPU fraction at every candidate, from timestamps
//    of census frames: the first 64 eligible frames, then 1 in 32), rescaled by M / M' when the candidate count changes,
//    K = clamp(round(frame_gpu_ema / target_us), 2, kmax), the cut ordinals by min-max chunk.
//  * FramePlan / AtCandidate: the recorder's per-frame cut decisions at the candidates.
//  * SplitState / Cut0 / Cut / Seal / Reset / Take: the worker's target machine (GtaVkPlay): which command buffer the
//    tape plays into, which aux buffers are ended and listed for the hook, L never re-begun and always last.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace quest_hgs {

constexpr int kKMax = 12;              // quest_hg::kKMax: at most 12 batches per recorder frame
constexpr int kAux = 13;               // aux primaries per logical frame command buffer (spec: 13)
constexpr int kMaxCand = 510;          // candidates stamped per census frame
constexpr int kQueries = kMaxCand + 2;  // the census query pool: 0 begin, 1 .. kMaxCand candidates, kMaxCand + 1 end
constexpr uint32_t kCensusFirst = 64, kCensusEvery = 32;

// The tape modes (debug.gta4.xr_hgate 2 / 3 / 4: quest_hg::kModeChunks / kModeChunksPlain / kModeChunksNoXr).
inline bool TapeMode(int mode) { return mode == 2 || mode == 3 || mode == 4; }

// Why a frame was not cut (the 5 s line's "no-cut notdef/diag/drain/query/few/async/rp2"; the same order as
// quest_hg::NoCut, checked by the host test).
enum NoCut : int { kNcNotDef = 0, kNcDiag, kNcDrain, kNcQuery, kNcFew, kNcAsync, kNcRp2, kNoCutCount };
inline const char* NoCutName(int r) {
  static const char* const k[kNoCutCount] = {"notdef", "diag", "drain", "query", "few", "async", "rp2"};
  return r >= 0 && r < kNoCutCount ? k[r] : "?";
}

// ------------------------------------------------------------------------------------------------ the frame verdict --

// At the frame's taped vkBeginCommandBuffer (the recorder thread; before the stereo BeginFrame). What is known there.
struct BeginIn {
  int mode = 0;             // the tape mode now (TapeMode)
  bool deferred = false;    // the begin was taped (Deferred(L), no pNext / inheritance): stereo_defer on
  bool diag = false;        // gpu_scopes (gputime), flow_dump, the O-GM oracle phase
  bool rp2 = false;         // the ndrp2 twins (TwinFlags) or an RP2 bit: RP2 instances may appear
  bool async = false;       // debug.gta4.stereo_async (the M5 right eye)
  bool query_hist = false;  // a recent frame held a query across its BeginFrame / end, or its submit was foreign
  bool aux_ok = true;       // the aux pool of this L exists
};
constexpr int kVerdictCut = -1;
// kVerdictCut: eligible (cut if the planner has K >= 2, else a census-only / "few" frame); else the NoCut reason.
inline int BeginVerdict(const BeginIn& b) {
  if (!b.deferred) return kNcNotDef;
  if (b.diag) return kNcDiag;
  if (b.rp2) return kNcRp2;
  if (b.async) return kNcAsync;
  if (b.query_hist) return kNcQuery;
  if (!b.aux_ok) return kNcFew;
  return kVerdictCut;
}

// ------------------------------------------------------------------------------------------------ census / planner --

struct Census {
  int m = 0;                 // candidates of the census frame
  float f[kMaxCand] = {};    // the cumulative GPU fraction at candidate i (0..1, non-decreasing)
  int64_t total_ns = 0;      // the frame's GPU time (begin stamp .. end stamp)
  bool valid = false;
};
// From the census frame's timestamps (ticks): ts[0] begin, ts[1 .. m] the candidates, end. period_ns: ns per tick
// (VkPhysicalDeviceLimits::timestampPeriod; the fractions do not need it). Refused (false): no candidates, an end not
// after the begin, a stamp outside [begin, end] or going back.
inline bool BuildCensus(const uint64_t* ts, int m, uint64_t end, double period_ns, Census* out) {
  if (!ts || m <= 0 || m > kMaxCand || !out) return false;
  const uint64_t begin = ts[0];
  if (end <= begin) return false;
  const double span = double(end - begin);
  Census c;
  c.m = m;
  uint64_t prev = begin;
  for (int i = 0; i < m; ++i) {
    const uint64_t t = ts[1 + i];
    if (t < prev || t > end) return false;
    prev = t;
    c.f[i] = float(double(t - begin) / span);
  }
  c.total_ns = int64_t(span * (period_ns > 0 ? period_ns : 1.0));
  c.valid = true;
  *out = c;
  return true;
}
// F at ordinal o of a frame with m2 candidates: the census map rescaled by m / m2 (linear between two candidates).
inline float FracAt(const Census& c, int m2, int o) {
  if (!c.valid || c.m <= 0 || m2 <= 0) return 0.f;
  if (o < 0) return 0.f;
  if (m2 == c.m) return o < c.m ? c.f[o] : 1.f;
  const double x = double(o) * double(c.m) / double(m2);
  const int i = int(x);
  if (i >= c.m - 1) return c.f[c.m - 1];
  const double w = x - i;
  return float(c.f[i] * (1.0 - w) + c.f[i + 1] * w);
}
// K = clamp(round(frame_gpu / target), 2, kmax); kmax < 2 or no GPU time: 1 (no chunks).
inline int PickK(int64_t frame_gpu_ns, int64_t target_ns, int kmax) {
  kmax = std::min(kmax, kKMax);
  if (kmax < 2 || frame_gpu_ns <= 0 || target_ns <= 0) return 1;
  const int64_t k = (frame_gpu_ns + target_ns / 2) / target_ns;
  return int(std::clamp<int64_t>(k, 2, kmax));
}

struct Cuts {
  int K = 1;                // chunks planned (n + 1)
  int n = 0;                // cuts
  int ord[kKMax] = {};      // the candidate ordinals of the cuts, ascending
  float max_chunk = 1.f;    // the largest planned chunk (a fraction of the frame)
};
namespace detail {
// Greedy over the points p[0 .. m-1] (non-decreasing), end 1: the fewest chunks with every chunk <= T (cut at the last
// candidate that keeps the chunk within T). Returns the chunk count, the cut ordinals in ord (if not null).
inline int Greedy(const float* p, int m, float T, int* ord, float* max_chunk) {
  float start = 0.f, mx = 0.f;
  int cuts = 0;
  for (int j = 0; j <= m; ++j) {
    const float v = j < m ? p[j] : 1.f;
    if (v - start > T && j > 0 && p[j - 1] > start) {
      mx = std::max(mx, p[j - 1] - start);
      start = p[j - 1];
      if (ord && cuts < kKMax) ord[cuts] = j - 1;
      ++cuts;
    }
  }
  mx = std::max(mx, 1.f - start);
  if (max_chunk) *max_chunk = mx;
  return cuts + 1;
}
}  // namespace detail
// The min-max partition of [0, 1] into at most K chunks with cuts only at the candidates (points F'(0 .. m2 - 1)): the
// smallest largest chunk T (bisection; every chunk is at least one indivisible gap), then the greedy cut set at T.
inline Cuts PlanCuts(const Census& c, int m2, int K) {
  Cuts out;
  K = std::clamp(K, 1, kKMax);
  if (K < 2 || !c.valid || m2 <= 0) return out;
  m2 = std::min(m2, kMaxCand);
  float p[kMaxCand];
  float prev = 0.f, gap = 0.f;
  for (int i = 0; i < m2; ++i) {
    p[i] = std::clamp(std::max(FracAt(c, m2, i), prev), 0.f, 1.f);
    gap = std::max(gap, p[i] - prev);
    prev = p[i];
  }
  gap = std::max(gap, 1.f - prev);
  float lo = gap, hi = 1.f;
  if (detail::Greedy(p, m2, lo, nullptr, nullptr) <= K) {
    hi = lo;
  } else {
    for (int it = 0; it < 40; ++it) {
      const float mid = 0.5f * (lo + hi);
      if (detail::Greedy(p, m2, mid, nullptr, nullptr) <= K) hi = mid;
      else lo = mid;
    }
  }
  int ord[kKMax * 2] = {};
  float mx = 1.f;
  const int chunks = detail::Greedy(p, m2, hi, ord, &mx);
  out.n = std::min(chunks - 1, K - 1);
  for (int i = 0; i < out.n; ++i) out.ord[i] = ord[i];
  // The cut budget left (the greedy at the best T may need fewer chunks): split the largest remaining chunk at its
  // most even interior candidate, while one has an interior candidate. The largest chunk never grows; the others get
  // smaller (the XR-2's wait is the running chunk's remainder, not only the largest chunk).
  while (out.n < K - 1) {
    int best_i = -1, best_c = -1;
    float best_size = 0.f;
    for (int i = 0; i <= out.n; ++i) {
      const int lo_o = i ? out.ord[i - 1] : -1, hi_o = i < out.n ? out.ord[i] : m2;
      const float a = lo_o >= 0 ? p[lo_o] : 0.f, z = hi_o < m2 ? p[hi_o] : 1.f;
      if (z - a <= best_size || hi_o - lo_o < 2) continue;
      int c_best = -1;
      float split = 2.f;
      for (int ci = lo_o + 1; ci < hi_o; ++ci) {
        const float v = std::max(p[ci] - a, z - p[ci]);
        if (v < split) {
          split = v;
          c_best = ci;
        }
      }
      if (c_best < 0 || split >= z - a) continue;  // (an empty pass: no gain)
      best_size = z - a;
      best_i = i;
      best_c = c_best;
    }
    if (best_i < 0) break;
    for (int j = out.n; j > best_i; --j) out.ord[j] = out.ord[j - 1];
    out.ord[best_i] = best_c;
    ++out.n;
  }
  float prev_f = 0.f;
  mx = 0.f;
  for (int i = 0; i < out.n; ++i) {
    mx = std::max(mx, p[out.ord[i]] - prev_f);
    prev_f = p[out.ord[i]];
  }
  out.K = out.n + 1;
  out.max_chunk = std::max(mx, 1.f - prev_f);
  return out;
}

// The recorder's planner (stereo_tape: the recorder thread only).
struct Planner {
  Census map;
  uint64_t map_serial = 0;   // census results taken
  int64_t gpu_ema_ns = 0;    // EMA 1/8 of the census frames' GPU time
  uint32_t eligible = 0;     // eligible frames seen (the census schedule)
  int m_last = 0;            // the candidate count of the last eligible frame (the rescale's M')
  // the last plan (recomputed when the map, M', K change)
  Cuts plan;
  uint64_t plan_serial = ~0ull;
  int plan_m = -1, plan_K = -1;
  bool Warm() const { return map.valid && gpu_ema_ns > 0; }
  // An eligible frame begins: is it a census frame? (the first 64, then 1 in 32). A census frame is never cut: its
  // begin .. end stamps then hold the frame's own GPU work, no gate hold / release latency between chunks (that would
  // feed back into K and skew F toward chunks after a hold).
  // Q3S PHASE (quest/stereo/q3s_phase_logic.h B, debug.gta4.q3s_k2census): every = the census period after the first
  // 64 (default kCensusEvery = today's schedule exactly; < 2 is taken as the default: 1 would make every frame a census
  // frame, i.e. never a cut). The schedule is a pure function of the eligible index: a period changed mid-run only
  // moves the next census.
  bool CensusDue(uint32_t every = kCensusEvery) {
    const uint32_t i = eligible++;
    if (every < 2) every = kCensusEvery;
    return i < kCensusFirst || (i - kCensusFirst) % every == every - 1;
  }
  void NoteCensus(const Census& c) {
    if (!c.valid) return;
    map = c;
    ++map_serial;
    gpu_ema_ns = gpu_ema_ns ? gpu_ema_ns + (c.total_ns - gpu_ema_ns) / 8 : c.total_ns;
  }
  int K(int64_t target_ns, int kmax) const { return Warm() ? PickK(gpu_ema_ns, target_ns, kmax) : 1; }
  const Cuts& For(int64_t target_ns, int kmax) {
    const int k = K(target_ns, kmax);
    const int m2 = m_last > 0 ? m_last : map.m;
    if (plan_serial != map_serial || plan_m != m2 || plan_K != k) {
      plan = PlanCuts(map, m2, k);
      plan_serial = map_serial;
      plan_m = m2;
      plan_K = k;
    }
    return plan;
  }
};

// ------------------------------------------------------------------------------------------------ the frame's cuts --

// The recorder's state of the frame being recorded.
struct FramePlan {
  bool active = false;   // kCut(0) put: the worker plays into aux buffers until the seal
  bool census = false;   // this frame stamps its candidates
  int K = 1;             // planned chunks
  int n = 0;             // planned cuts
  int ord[kKMax] = {};
  int next = 0;          // the next planned cut
  int done = 0;          // cuts put (after kCut(0))
  int cand = 0;          // candidates seen (the ordinal of the next one)
  bool stopped = false;  // no further cut this frame (an escape drain, a query open at BeginFrame, ...)
  int stop_reason = -1;  // NoCut
  int verdict = kNcFew;  // BeginVerdict (kVerdictCut: eligible)
  int plan_m = 0;        // (B2, log only) the candidate count m' the plan was made for (Planner::plan_m)
};
enum Cand : int { kCandNone = 0, kCandCut, kCandCutLast };
// At a candidate (the exit of WEndRendering). legal: the dynamic preconditions hold (outside a scope, no open query,
// no async right eye, not an RP2 / O-GM scope, the draw packet flushed). A planned ordinal whose candidate is not legal
// is taken at the next legal candidate; planned cuts passed meanwhile collapse into that one. The last planned cut
// switches the target to L (kCandCutLast).
inline int AtCandidate(FramePlan& fp, bool legal) {
  const int o = fp.cand++;
  if (!fp.active || fp.stopped || fp.next >= fp.n) return kCandNone;
  if (o < fp.ord[fp.next] || !legal) return kCandNone;
  while (fp.next + 1 < fp.n && o >= fp.ord[fp.next + 1]) ++fp.next;
  ++fp.next;
  ++fp.done;
  return fp.next >= fp.n ? kCandCutLast : kCandCut;
}
inline void Stop(FramePlan& fp, int reason) {
  if (fp.stopped) return;
  fp.stopped = true;
  fp.stop_reason = reason;
}
// A query begun in the frame's prefix (after the taped begin, before the stereo BeginFrame: outside any pass) while the
// worker's target is an aux buffer (kCut(0) put, no cut to L yet: on_l false). Such a query is a whole-frame one
// (gta4_gpu_counters' vkCmdBeginQuery right after the begin; its end is recorded into L after EndFrame): it would begin
// in a1 and end in L. True: put the cut to L (kCutLast) right before the query's begin - a1 holds the prefix before it,
// the query lives in L only - and no further cut this frame (was a query spanning two buffers).
inline bool PrefixQueryCut(FramePlan& fp, bool on_l) {
  if (!fp.active || on_l) return false;
  Stop(fp, kNcQuery);
  fp.next = fp.n;
  ++fp.done;
  return true;
}

// ------------------------------------------------------------------------------------------------ the target machine --

// GtaVkPlay's state of one logical frame command buffer L. cur -1: the tape plays into L; else aux[cur].
struct SplitState {
  int cur = -1;
  int used = 0;            // aux begun this frame
  bool active = false;     // between kCut(0) and the seal
  bool sealed = false;     // the chunk list is complete (the hook may take it)
  int nlist = 0;
  int list[kKMax] = {};    // aux indices, ended, in play order (a1 .. a(K-1))
  uint32_t frames = 0;     // kCut(0)s (statistics)
};
struct Step {
  int end = -1;         // vkEndCommandBuffer(aux[end])
  int begin = -1;       // vkBeginCommandBuffer(aux[begin]) with L's begin flags
  bool reset = false;   // vkResetCommandPool(the aux pool) first (kCut(0): the slot fence of L was waited)
  bool carry = false;   // re-emit the bound state (graphics snapshot + the compute shadow) into the new target
  bool to_l = false;    // the new target is L (never re-begun: L is in the recording state since its own begin)
};
// kCut(0), right after L's taped begin: the aux pool reset, a1 begun, the target a1.
inline Step Cut0(SplitState& s) {
  const uint32_t frames = s.frames + 1;
  s = SplitState{};
  s.frames = frames;
  Step st;
  st.reset = true;
  st.begin = 0;
  s.cur = 0;
  s.used = 1;
  s.active = true;
  return st;
}
// kCut(k): the current aux ended and listed; the next aux begun, or L (the planned last cut, or no aux / batch left).
inline Step Cut(SplitState& s, bool last) {
  Step st;
  if (!s.active || s.cur < 0) return st;
  st.end = s.cur;
  s.list[s.nlist++] = s.cur;
  st.carry = true;
  if (last || s.used >= kAux || s.nlist >= kKMax - 1) {
    s.cur = -1;
    st.to_l = true;
  } else {
    st.begin = s.used;
    s.cur = s.used++;
  }
  return st;
}
// kSeal (EndFrameImpl before the tail / the drain; BeginFrame of a frame that turned out not to be a stereo frame):
// the current aux ended and listed, the target L; the list complete.
inline Step Seal(SplitState& s) {
  Step st;
  if (!s.active) return st;
  if (s.cur >= 0) {
    st.end = s.cur;
    s.list[s.nlist++] = s.cur;
    s.cur = -1;
    st.to_l = true;
    st.carry = true;
  }
  s.active = false;
  s.sealed = s.nlist > 0;
  return st;
}
// L's pool reset / a non-taped begin: whatever an unfinished frame left (a frame that never reached EndFrame) is gone.
inline void Reset(SplitState& s) {
  const uint32_t frames = s.frames;
  s = SplitState{};
  s.frames = frames;
}
// The Vulkan calls of a step failed (fail fast, never record into a buffer that is not recording, never list one
// that is not executable). Every case makes L the target with no further aux this frame (the caller also stops cuts
// for this L for good and counts aux-fail):
//  * ResetFailed: vkResetCommandPool of kCut(0) - no aux this frame (nothing listed: K 1, everything in L).
inline void ResetFailed(SplitState& s) { Reset(s); }
//  * BeginFailed: vkBeginCommandBuffer of aux[cur] - nothing was recorded into it; the listed aux stay (their commands
//    precede L's), the seal completes the list as usual.
inline void BeginFailed(SplitState& s) { s.cur = -1; }
//  * EndFailed(a): vkEndCommandBuffer of aux[a] (listed by the Cut / Seal just before) - it is not executable: taken off
//    the list (its commands are lost to the frame, the submit stays valid). True: the list was sealed and is empty now
//    (the caller drops its pending count).
inline bool EndFailed(SplitState& s, int a) {
  for (int i = 0; i < s.nlist; ++i) {
    if (s.list[i] != a) continue;
    for (int j = i; j + 1 < s.nlist; ++j) s.list[j] = s.list[j + 1];
    --s.nlist;
    break;
  }
  s.cur = -1;
  if (s.sealed && !s.nlist) {
    s.sealed = false;
    return true;
  }
  return false;
}
// The hook: the sealed list (aux indices in order), cleared. 0: nothing (not cut, not sealed, taken already).
inline int Take(SplitState& s, int* out) {
  if (!s.sealed) return 0;
  const int n = s.nlist;
  for (int i = 0; i < n; ++i) out[i] = s.list[i];
  s.sealed = false;
  s.nlist = 0;
  return n;
}

// ------------------------------------------------------------------------------------------------ B2 diagnostics --

// D2 J3's B2: debug.gta4.xr_hgate_b2 bit 0x1 (quest_hg::kB2Diag; the gate refuses 0x2 .. 0x10, J3's B2-E / B2-D, "XR
// hgate
// refused: b2 not built"). Latched per frame at FrameBegin; it changes no cut, no plan, no record - only counters and
// the tape suffix of the 5 s line. Unset / 0: nothing of this runs (byte-identical decisions).
// The question it answers: is the 8-11.5 ms "M1-region" chunk ordinal drift of the planner (FracAt's linear rescale of
// candidate ordinals: a variable shadow prefix moves every later cut), illegal candidates, or simply M1 L+R?
constexpr uint32_t kB2BuiltBits = 0x1;  // = quest_hg::kB2Built

// The scope class by its SHAPE (scope_table.py's map without the pixel shaders: the recorder knows the attachments at
// WBeginRendering, not the shaders). P11 / TAA / HUD of scope_table.py need the shaders or are dispatch gaps: here P11
// and HUD.T6 fall into M1 / H3 / post by their attachments, TAA (a gap after S3T4) never ends a scope. Vulkan formats:
// 37 RGBA8, 97 RGBA16F, 9 R8, 130 D32S8; eye-size = an image >= 1000 px wide (the post chain's are <= 720).
enum ScopeClass : int { kClsOther = 0, kClsShadow, kClsRefl, kClsGbuf, kClsCopy, kClsM1, kClsH3, kClsPost, kClsCount };
constexpr int kClsBegin = kClsCount, kClsEnd = kClsCount + 1;  // (the census gap's ends: the frame begin / its end)
inline const char* ClassName(int c) {
  static const char* const k[kClsCount + 2] = {"other", "shadow", "refl", "gbuf", "copy", "M1", "H3", "post",
                                               "begin", "end"};
  return c >= 0 && c < kClsCount + 2 ? k[c] : "?";
}
constexpr uint32_t kFmtRGBA8 = 37, kFmtRGBA16F = 97, kFmtR8 = 9;
struct ScopeSig {
  bool eye = false, mixed = false;  // the scope's attachments: all eye images / eye and shared
  int ncolor = 0;
  uint32_t c0_format = 0, c0_width = 0;  // color[0]'s image (0: unknown)
  bool c0_clear = false;                 // color[0] loadOp CLEAR
  bool has_depth = false;
  uint32_t depth_format = 0, depth_width = 0;
};
inline int ClassOf(const ScopeSig& s) {
  const bool c0_full = s.c0_width >= 1000, d_full = s.has_depth && s.depth_width >= 1000;
  if (!s.eye) {
    if (s.mixed) return kClsOther;
    if (!s.ncolor) return s.has_depth ? kClsShadow : kClsOther;  // the sun atlas d1280, the lamps d128
    if (s.c0_width >= 1000) return kClsShadow;                   // the smart blit c1280
    if (s.c0_width >= 200 && s.c0_width <= 400) return kClsRefl;  // env 256, water 320
    return kClsOther;
  }
  if (s.ncolor >= 3 && s.c0_format == kFmtRGBA8 && c0_full && d_full) return kClsGbuf;  // (+ the U3 dummy: 4)
  if (!s.ncolor) return d_full ? kClsCopy : kClsOther;  // P8: the depth-only coverage rebuild
  if (!c0_full) return s.c0_width ? kClsPost : kClsOther;  // T2 / T3 bloom / lum (<= 720)
  if (s.ncolor != 1) return kClsOther;
  if (s.c0_format == kFmtRGBA16F) {
    if (d_full) return s.c0_clear ? kClsM1 : kClsH3;  // M1 lighting "97!" + D, the forward H3 / H4 "97" + D
    return s.has_depth ? kClsOther : kClsPost;        // S3T4, the copies T1T7P13, light ps16/17, HUD.T6
  }
  if ((s.c0_format == kFmtRGBA8 || s.c0_format == kFmtR8) && !s.has_depth) return kClsCopy;  // P1P2 / clear / P1mat
  return kClsOther;
}

// Why a candidate at (or past) a planned ordinal was not legal (hgs::Candidate's `legal` terms; each failing term
// counted): in_scope / async / pending (the M5 right eye) / rp2 (an ndrp2 instance open) / go (O-GM) / mv (the
// multiview exit) / query (a query open).
enum Illegal : int { kIlInScope = 0, kIlAsync, kIlPending, kIlRp2, kIlGo, kIlMv, kIlQuery, kIlCount };
// Whether the candidate at ordinal o is where a planned cut is due (AtCandidate would cut it if legal). Call before
// AtCandidate (which advances fp.cand).
inline bool CutDue(const FramePlan& fp, int o) {
  return fp.active && !fp.stopped && fp.next < fp.n && o >= fp.ord[fp.next];
}

// A small sample reservoir (the last kN values), signed.
struct Res {
  static constexpr int kN = 128;
  int32_t v[kN] = {};
  uint32_t n = 0;
  void Add(int32_t x) { v[n++ % kN] = x; }
  int Count() const { return int(n < uint32_t(kN) ? n : uint32_t(kN)); }
  int32_t Pct(double q) const {  // (0 when empty)
    const int c = Count();
    if (!c) return 0;
    int32_t t[kN];
    std::memcpy(t, v, sizeof(int32_t) * size_t(c));
    std::sort(t, t + c);
    int i = int(q / 100.0 * c + 0.999999) - 1;
    i = std::clamp(i, 0, c - 1);
    return t[i];
  }
};
// One frame's B2 record (the recorder thread; merged into B2Stats at the frame's end).
struct B2Frame {
  int ndelta = 0;
  int32_t delta[kKMax] = {};  // per taken cut: the candidate ordinal it was taken at - its planned ordinal
  uint32_t illegal[kIlCount] = {};
  uint32_t cut_at[kClsCount] = {};
};
struct B2Stats {
  uint32_t cut_frames = 0;  // frames with kCut(0) (fp.active at their begin)
  Res cand_m;               // per cut frame: its candidate count
  Res plan_dm;              // per cut frame: its candidate count - the m' its plan was made for (the rescale's drift)
  Res delta;                // per taken cut: taken - planned ordinal
  int census_m = 0;         // the planner's census map m at the last cut frame
  uint32_t illegal[kIlCount] = {};
  uint32_t cut_at[kClsCount] = {};
  uint32_t census_gaps = 0;  // census results with a class per candidate
  float gap_max = 0.f;       // the largest census gap (a fraction of the frame) in the window
  int gap_a = kClsBegin, gap_b = kClsEnd;  // the classes at its two ends (the scope ending at each candidate)
};
// The frame's end: its record into the window.
inline void B2Merge(B2Stats& s, const B2Frame& f, int cand_m, int plan_m, int census_m) {
  ++s.cut_frames;
  s.cand_m.Add(cand_m);
  s.plan_dm.Add(cand_m - plan_m);
  s.census_m = census_m;
  for (int i = 0; i < f.ndelta && i < kKMax; ++i) s.delta.Add(f.delta[i]);
  for (int i = 0; i < kIlCount; ++i) s.illegal[i] += f.illegal[i];
  for (int i = 0; i < kClsCount; ++i) s.cut_at[i] += f.cut_at[i];
}
// The census frame's largest gap between two consecutive stamps (begin, the candidates, end) and the classes at its
// ends: cls[i] = the class of the scope that ended at candidate i (kClsBegin / kClsEnd for the frame's begin / end).
// false: no valid census or no classes.
inline bool CensusGap(const Census& c, const uint8_t* cls, float* frac, int* a, int* b) {
  if (!c.valid || c.m <= 0 || !cls) return false;
  float best = -1.f, prev = 0.f;
  int ba = kClsBegin, bb = kClsEnd;
  for (int i = 0; i <= c.m; ++i) {
    const float f = i < c.m ? c.f[i] : 1.f;
    if (f - prev > best) {
      best = f - prev;
      ba = i ? int(cls[i - 1]) : kClsBegin;
      bb = i < c.m ? int(cls[i]) : kClsEnd;
    }
    prev = f;
  }
  *frac = best < 0.f ? 0.f : best;
  *a = ba;
  *b = bb;
  return true;
}
inline void B2NoteGap(B2Stats& s, float frac, int a, int b) {
  ++s.census_gaps;
  if (frac > s.gap_max) {
    s.gap_max = frac;
    s.gap_a = a;
    s.gap_b = b;
  }
}
// The B2 line (printed after the gate's 5 s line as its own logcat line, only with bit 0x1 latched in the window:
// the 5 s line + tape suffix already fill most of __android_log_print's 1023 bytes).
inline int FormatB2(char* out, size_t n, uint32_t bits, const B2Stats& s) {
  return std::snprintf(
      out, n,
      "XR hgate b2: 0x%x cand m p10/p50/p90 %d/%d/%d (cut frames %u, census m %d) plan-m delta p50/p90 %d/%d planned-taken "
      "delta p50/p90 %d/%d (cuts %d) illegal in_scope/async/pending/rp2/go/mv/query %u/%u/%u/%u/%u/%u/%u cut-at "
      "shadow/refl/gbuf/copy/M1/H3/post/other %u/%u/%u/%u/%u/%u/%u/%u census gap max %.3f (%s..%s, %u census)",
      unsigned(bits), s.cand_m.Pct(10), s.cand_m.Pct(50), s.cand_m.Pct(90), s.cut_frames, s.census_m,
      s.plan_dm.Pct(50), s.plan_dm.Pct(90), s.delta.Pct(50), s.delta.Pct(90), s.delta.Count(), s.illegal[kIlInScope],
      s.illegal[kIlAsync], s.illegal[kIlPending], s.illegal[kIlRp2], s.illegal[kIlGo], s.illegal[kIlMv],
      s.illegal[kIlQuery], s.cut_at[kClsShadow], s.cut_at[kClsRefl], s.cut_at[kClsGbuf], s.cut_at[kClsCopy],
      s.cut_at[kClsM1], s.cut_at[kClsH3], s.cut_at[kClsPost], s.cut_at[kClsOther], double(s.gap_max),
      ClassName(s.gap_a), ClassName(s.gap_b), s.census_gaps);
}

// ------------------------------------------------------------------------------------------------ statistics --

// The tape's counters for the host gate's 5 s line (quest_stereo::HgTapeTakeStats).
struct TapeStats {
  uint32_t frames = 0;      // frames begun with the tape mode set
  uint32_t eligible = 0;    // ... eligible (BeginVerdict)
  uint32_t cut = 0;         // ... sealed with K > 1
  uint32_t census = 0;      // census frames
  uint32_t census_ok = 0;   // census results taken
  uint32_t nocut[kNoCutCount] = {};
  uint32_t carry_only = 0;  // draws / dispatches whose pipeline or sets came only from the carry
  uint32_t seal_query = 0;  // a query was open at the seal (must stay 0)
  uint32_t aux_fail = 0;    // aux pool / buffer / query pool creation failed, an aux Reset / Begin / End failed, or the
                            // split table was full (a 9th frame command buffer: never cut)
  uint32_t k_plan_max = 0;  // the largest planned K
  uint32_t max_chunk_pm = 0;  // the largest planned chunk (per mille of the frame)
  uint32_t foreign_hold = 0;  // of nocut[kNcQuery]: frames held only by a foreign recorder submit (HgTapeNoteForeign)
  uint32_t query_cut = 0;     // frames cut to L before a query begun in the prefix (PrefixQueryCut)
  uint32_t b2 = 0;            // B2: the b2 bits latched by any frame of the window (0x1: `d` below is filled)
  B2Stats d;
};

}  // namespace quest_hgs
