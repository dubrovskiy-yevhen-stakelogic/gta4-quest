// OCCLUSION TRUTH (gta4_quest_occ_truth N, default 0; DIAGNOSTIC census only, the picture never changes): the pure
// logic, shared by the stereo layer (quest/occ/occ_stereo.inc: draw identity), the renderer
// (quest/occ/occ_truth_rec.inc: verdicts, statistics, trip, the log line) and the host tests
// (quest/occ/tests/occ_truth_tests.cpp). No Vulkan, no Android.
//
// What a sample frame measures: every Vulkan draw recorded while the renderer's mark says "G-buffer class"
// (NdClassifyDraw == kNdClassGbuf, or a G carrier's natives) gets an occlusion query per eye (the left eye's now, the
// right eye's taped into the eye scope's replay; one query over both views in a multiview scope). A draw whose
// queries both answer 0 passed no sample of the depth / stencil tests in either eye AT THE TIME IT WAS DRAWN.
//
// Mutation hooks (OCC_MUTANT = 1..12, host tests only; 0 in every real build): each breaks one rule the tests pin.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

#include "occ_split_types.h"  // The split census record (Draw::sp)

#ifndef OCC_MUTANT
#define OCC_MUTANT 0
#endif

namespace quest_occ {

inline constexpr uint32_t kCapDefault = 4096;   // gta4_quest_occ_truth_cap 0 -> this
inline constexpr uint32_t kCapMin = 16;
inline constexpr uint32_t kCapMax = 16384;      // the pool holds 2 queries per draw: 32768 per frame slot
inline constexpr uint32_t kTripFloorMsDefault = 8;
inline constexpr uint64_t kTripAbsCpuNs = 100'000'000ull;  // a census frame's recording > 100 ms: off at once
inline constexpr uint64_t kTripAbsGpuNs = 150'000'000ull;  // a census frame's GPU span > 150 ms: off at once
inline constexpr uint32_t kBaseRing = 31;      // non-sample frames in the running median
inline constexpr uint32_t kBaseMin = 8;        // the relative rule needs this many baseline frames

// gta4_quest_occ_truth -> the sample period (0 = off). Odd, >= 3: an even value takes the next odd one, so the samples
// never phase-lock to the whole-eye refresh of every 32nd frame (eye_window_refresh).
inline uint32_t PeriodOf(uint32_t v) {
  if (!v) return 0;
  if (v < 3) v = 3;
#if OCC_MUTANT == 1
  return v;  // MUTANT 1: an even period stays even
#else
  if (!(v & 1u)) ++v;
  return v;
#endif
}
// A sample frame: frame % period == 0, and with `pair` also the next one (== 1), so persistence can be read over one
// frame (p1, what a reprojecting culler sees) as well as over the period (pN).
inline bool Sampled(uint64_t frame, uint32_t period, bool pair) {
  if (!period) return false;
  const uint64_t r = frame % period;
  return r == 0 || (pair && r == 1);
}
// gta4_quest_occ_truth_cap -> queries pairs per frame (0 = default), within the pool's pairs.
inline uint32_t CapOf(uint32_t v, uint32_t pool_pairs) {
  uint32_t c = v ? v : kCapDefault;
  c = std::clamp(c, kCapMin, kCapMax);
  return std::min(c, pool_pairs);
}

// Class bits of one draw: the renderer's mark (G, alpha test, blend, SDC item, native) | the draw's shape in the
// stereo layer (run: instanced / first_instance != 0 = an A-full merged segment or an instanced draw; non-indexed:
// vkCmdDraw, its vertex count counts as indices) | inherited (not the first Vulkan draw after its mark: e.g. an A-full
// run issued at the next command's loop top, a carrier's natives) | stale (the mark was set by an EARLIER command of
// the record loop - the loop top of every later command flags it, so a command that draws through a fast path without
// reaching OccMarkDraw cannot lend its draws the previous command's class; the A-full run issue clears the flag for its
// own draws, NdAfLiveIssue).
enum : uint16_t {
  kClsG = 1,
  kClsAlpha = 2,
  kClsBlend = 4,
  kClsSdc = 8,
  kClsNative = 16,
  kClsRun = 32,
  kClsNonIndexed = 64,
  kClsInherited = 128,
  // stencil side effects without a passing sample (a stencil fail / depth-fail op that is not KEEP): such a draw
  // changes the stencil even when the query answers 0, so it is never culler work (own group, never in opq)
  kClsSide = 256,
  kClsStale = 512,  // own group 'stalemk', never in opq
};
// How a draw's queries were begun (quest_stereo::NdQueryEyesBegin's answers 1..3).
enum : uint8_t { kModeNone = 0, kModeTaped = 1, kModeMultiview = 2, kModeLeftOnly = 3 };

struct Draw {
  uint64_t ident = 0;    // OrdinalIdent of the draw's state key (stable across frames for the same work, see doc)
  uint32_t indices = 0;  // index count x instances (vertex count x instances for vkCmdDraw)
  uint16_t cls = 0;
  uint8_t mode = 0;
  SplitInfo sp{};  // occ_split_logic.h: the split census' note (word 0 = none)
};

// One query as vkGetQueryPoolResults(VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT) writes it.
struct QueryResult {
  uint64_t value = 0;
  uint64_t avail = 0;
};

enum Verdict : uint8_t {
  kVLost = 0,       // a query not available at the read (never waited for): counted, not judged
  kVVisible,        // both eyes passed samples
  kVHiddenBoth,     // no sample in either eye (multiview: the sum of both views is 0)
  kVHiddenLeft,     // no sample in the left eye, some in the right
  kVHiddenRight,    // no sample in the right eye, some in the left
  kVLoVisible,      // left-only scope (no right-eye replay): left passed samples
  kVLoHidden,       // left-only scope: left passed none (NOT a both-eye answer)
  kVerdicts
};

inline Verdict Judge(uint8_t mode, const QueryResult& l, const QueryResult& r) {
#if OCC_MUTANT == 2
  const bool la = true, ra = true;  // MUTANT 2: availability ignored (an unwritten query reads 0 = hidden)
#else
  const bool la = l.avail != 0, ra = r.avail != 0;
#endif
  switch (mode) {
    case kModeTaped:
      if (!la || !ra) return kVLost;
#if OCC_MUTANT == 3
      if (!l.value || !r.value) return kVHiddenBoth;  // MUTANT 3: hidden in ONE eye counted as both
#else
      if (!l.value && !r.value) return kVHiddenBoth;
#endif
      if (!l.value) return kVHiddenLeft;
      if (!r.value) return kVHiddenRight;
      return kVVisible;
    case kModeMultiview:
      // (the implementation may put both views' count in either index: only the sum means anything)
      if (!la || !ra) return kVLost;
#if OCC_MUTANT == 4
      return l.value ? kVVisible : kVHiddenBoth;  // MUTANT 4: only the first view's index read
#else
      return (l.value + r.value) ? kVVisible : kVHiddenBoth;
#endif
    case kModeLeftOnly:
      if (!la) return kVLost;
      return l.value ? kVLoVisible : kVLoHidden;
    default:
      return kVLost;
  }
}
inline bool BothEyeAnswer(Verdict v) {
  return v == kVVisible || v == kVHiddenBoth || v == kVHiddenLeft || v == kVHiddenRight;
}

// Index-count buckets of the hidden histogram: [0,64) [64,256) [256,1k) [1k,4k) [4k,16k) [16k,inf).
inline constexpr uint32_t kBuckets = 6;
inline uint32_t BucketOf(uint32_t indices) {
  static constexpr uint32_t kEdge[kBuckets - 1] = {64, 256, 1024, 4096, 16384};
  uint32_t b = 0;
#if OCC_MUTANT == 5
  while (b < kBuckets - 1 && indices > kEdge[b]) ++b;  // MUTANT 5: an edge value falls into the lower bucket
#else
  while (b < kBuckets - 1 && indices >= kEdge[b]) ++b;
#endif
  return b;
}

// 64-bit mix (splitmix64 finaliser) for state keys.
inline uint64_t Mix(uint64_t h, uint64_t v) {
  uint64_t x = h ^ (v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2));
  x ^= x >> 30;
  x *= 0xBF58476D1CE4E5B9ull;
  x ^= x >> 27;
  x *= 0x94D049BB133111EBull;
  x ^= x >> 31;
  return x;
}
// A draw's identity: its state key (pipeline, index / vertex buffer and offsets, draw arguments) plus the ordinal of
// that key in the frame, so N draws of one mesh with different constants (lamp posts) stay N identities.
inline uint64_t OrdinalIdent(std::unordered_map<uint64_t, uint32_t>& seen, uint64_t key) {
#if OCC_MUTANT == 6
  return Mix(key, seen[key]);  // MUTANT 6: the ordinal never advances (duplicates collapse into one identity)
#else
  return Mix(key, seen[key]++);
#endif
}

// Groups of the line (a draw may be in several). opq = G, not blended, no stencil side effect, not stale (the
// headline); plain / run split opq by shape (opq = plain + run); alpha / sdc / nat / inh are overlapping subsets of
// opq; blend = G-class draws that blend (decals), side = G-class draws with a stencil fail / depth-fail op, stalemk =
// draws under a mark an earlier command set (all three excluded from opq; a hidden blended draw would be culler work
// too - it writes nothing -, the split is kept for the reader).
enum Group : uint32_t { kGOpq = 0, kGPlain, kGRun, kGAlpha, kGSdc, kGNat, kGInh, kGBlend, kGSide, kGStale, kGroups };
inline constexpr const char* kGroupName[kGroups] = {"opq", "plain", "run",  "alpha", "sdc",
                                                    "nat", "inh",   "blend", "side", "stalemk"};
inline uint32_t GroupMask(uint16_t cls) {
  if (!(cls & kClsG)) return 0;
#if OCC_MUTANT == 9
  // MUTANT 9: a stale mark's draw counts as opaque (the class of the previous command)
#else
  if (cls & kClsStale) return 1u << kGStale;
#endif
  if (cls & kClsSide) return 1u << kGSide;
  if (cls & kClsBlend) return 1u << kGBlend;
  uint32_t m = 1u << kGOpq;
  m |= (cls & kClsRun) ? (1u << kGRun) : (1u << kGPlain);
  if (cls & kClsAlpha) m |= 1u << kGAlpha;
  if (cls & kClsSdc) m |= 1u << kGSdc;
  if (cls & kClsNative) m |= 1u << kGNat;
  if (cls & kClsInherited) m |= 1u << kGInh;
  return m;
}

struct GroupCounts {
  // both-eye answers (taped / multiview)
  uint64_t d = 0, i = 0;    // answered draws / indices
  uint64_t hd = 0, hi = 0;  // hidden in both eyes
  uint64_t od = 0, oi = 0;  // hidden in exactly one eye (taped only)
  // left-only scopes
  uint64_t ld = 0, li = 0, lhd = 0, lhi = 0;
  // lost (no availability at the read)
  uint64_t xd = 0, xi = 0;
  void Add(Verdict v, uint32_t n) {
    if (v == kVLost) {
      ++xd, xi += n;
      return;
    }
    if (v == kVLoVisible || v == kVLoHidden) {
      ++ld, li += n;
      if (v == kVLoHidden) ++lhd, lhi += n;
      return;
    }
    ++d, i += n;
    if (v == kVHiddenBoth) ++hd, hi += n;
    if (v == kVHiddenLeft || v == kVHiddenRight) ++od, oi += n;
  }
};

// Temporal persistence of the opaque draws answered in both eyes on two samples (matched by identity). gap == 1:
// consecutive frames (p1); else any longer gap (pN; with pair = 1 that is N - 1 frames, frame 1 -> frame N).
//   ph / pop (what the popping rule needs): of the matched draws hidden on the PREVIOUS sample, how many are
//     visible now (in at least one eye) - the draws a previous-frame culler would have skipped wrongly; the rule's
//     persistence is P(hidden now | hidden before) = 1 - pop_i / ph_i.
//   hid / still (the culler's yield): of the matched draws hidden NOW, how many were hidden before too.
//   hall: every draw hidden now (matched or not), so hid_i / hall_i = the share of the hidden work the identity
//     covers (dynamic ring-buffer draws change their key between frames and fall out of 'matched').
struct PersistOut {
  uint64_t hid = 0, hid_i = 0;      // hidden now, identity answered on the previous sample
  uint64_t still = 0, still_i = 0;  // ... and hidden there too
  uint64_t cur = 0, matched = 0;    // answered now / of them answered on the previous sample (identity coverage)
  uint64_t ph = 0, ph_i = 0;        // matched, hidden on the previous sample
  uint64_t pop = 0, pop_i = 0;      // ... and visible now (hidden -> visible)
  uint64_t hall = 0, hall_i = 0;    // hidden now, matched or not
  void Add(const PersistOut& p) {
    hid += p.hid, hid_i += p.hid_i, still += p.still, still_i += p.still_i, cur += p.cur, matched += p.matched;
    ph += p.ph, ph_i += p.ph_i, pop += p.pop, pop_i += p.pop_i, hall += p.hall, hall_i += p.hall_i;
  }
};
class Persist {
 public:
  // Feeds one sample (draws and their verdicts, same order). Returns the frame gap to the previous sample (0: none,
  // nothing counted), and adds into *out.
  uint64_t Feed(uint64_t frame, const std::vector<Draw>& draws, const std::vector<Verdict>& v, PersistOut* out) {
    std::unordered_map<uint64_t, uint8_t> cur;
    cur.reserve(draws.size());
    for (size_t k = 0; k < draws.size() && k < v.size(); ++k) {
      if (!(GroupMask(draws[k].cls) & (1u << kGOpq)) || !BothEyeAnswer(v[k])) continue;
      cur[draws[k].ident] = v[k] == kVHiddenBoth ? 1 : 0;
    }
    uint64_t gap = 0;
    if (have_ && frame > prev_frame_ && out) {
      gap = frame - prev_frame_;
      for (size_t k = 0; k < draws.size() && k < v.size(); ++k) {
        if (!(GroupMask(draws[k].cls) & (1u << kGOpq)) || !BothEyeAnswer(v[k])) continue;
        ++out->cur;
        const bool hidden_now = v[k] == kVHiddenBoth;
        if (hidden_now) ++out->hall, out->hall_i += draws[k].indices;
        const auto it = prev_.find(draws[k].ident);
        if (it == prev_.end()) continue;
        ++out->matched;
        if (it->second) {
          ++out->ph, out->ph_i += draws[k].indices;
#if OCC_MUTANT == 10
          if (hidden_now) ++out->pop, out->pop_i += draws[k].indices;  // MUTANT 10: the wrong direction
#else
          if (!hidden_now) ++out->pop, out->pop_i += draws[k].indices;
#endif
        }
        if (!hidden_now) continue;
        ++out->hid, out->hid_i += draws[k].indices;
#if OCC_MUTANT == 7
        ++out->still, out->still_i += draws[k].indices;  // MUTANT 7: matched counted as still hidden
#else
        if (it->second) ++out->still, out->still_i += draws[k].indices;
#endif
      }
    }
    prev_.swap(cur);
    prev_frame_ = frame;
    have_ = true;
    return gap;
  }
  void Reset() {
    prev_.clear();
    have_ = false;
  }
  // A read sample frame: whole-eye frames are fed; a windowed one breaks the chain (its off-window draws read
  // hidden), so the next whole frame starts a new one.
  uint64_t FeedFrame(uint64_t frame, bool whole, const std::vector<Draw>& draws, const std::vector<Verdict>& v,
                     PersistOut* out) {
#if OCC_MUTANT == 11
    (void)whole;  // MUTANT 11: windowed frames are fed too
#else
    if (!whole) {
      Reset();
      return 0;
    }
#endif
    return Feed(frame, draws, v, out);
  }

 private:
  std::unordered_map<uint64_t, uint8_t> prev_;
  uint64_t prev_frame_ = 0;
  bool have_ = false;
};

// GPU-hang safety: running median of non-sample frames; a sample frame over 2 x median + floor (once kBaseMin
// baseline frames exist) or over the absolute limit trips the census off for the launch.
class Trip {
 public:
  void Base(uint64_t ns) {
    ring_[pos_] = ns;
    pos_ = (pos_ + 1) % kBaseRing;
    if (n_ < kBaseRing) ++n_;
  }
  uint64_t Median() const {
    if (!n_) return 0;
    std::array<uint64_t, kBaseRing> s{};
    std::copy(ring_.begin(), ring_.begin() + n_, s.begin());
    std::nth_element(s.begin(), s.begin() + n_ / 2, s.begin() + n_);
    return s[n_ / 2];
  }
  uint32_t Count() const { return n_; }
  bool Over(uint64_t ns, uint64_t floor_ns, uint64_t abs_ns) const {
    if (ns > abs_ns) return true;
    if (n_ < kBaseMin) return false;
#if OCC_MUTANT == 8
    return ns > Median() + floor_ns;  // MUTANT 8: the relative rule loses its factor 2 (trips on a normal frame)
#else
    return ns > 2 * Median() + floor_ns;
#endif
  }
  // the CPU side only: a split census sample frame records in ~90 ms on the Quest 3 by design (TRI + UNMERGE on
  // the recorder), which the relative rule and the 100 ms limit read as a hang. A set limit
  // (gta4_quest_occ_truth_trip_cpu_ms) replaces both for the recording time; 0 keeps the common rule. The GPU rule
  // (the hang safety proper) never goes through here.
  bool OverCpu(uint64_t ns, uint64_t floor_ns, uint64_t abs_ns, uint64_t cpu_limit_ns) const {
#if OCC_MUTANT == 13
    (void)cpu_limit_ns;
    return Over(ns, floor_ns, abs_ns);  // MUTANT 13: the set CPU limit is ignored
#elif OCC_MUTANT == 14
    (void)floor_ns; (void)abs_ns;
    return cpu_limit_ns ? ns > cpu_limit_ns : false;  // MUTANT 14: without a limit the CPU rule never trips
#else
    return cpu_limit_ns ? ns > cpu_limit_ns : Over(ns, floor_ns, abs_ns);
#endif
  }

 private:
  std::array<uint64_t, kBaseRing> ring_{};
  uint32_t n_ = 0, pos_ = 0;
};

// The stereo layer's per-frame counters (quest_stereo::OccDisarm), in this order.
enum StereoCount : uint32_t {
  kScDraws = 0,     // draws seen on the armed command buffer (any mark)
  kScMarked,        // ... with a G mark
  kScQueried,       // ... that got their queries (= draws recorded)
  kScOver,          // G draws past the cap (drawn without a query)
  kScNested,        // G draws while another query was open (a game / diagnostic occlusion query): not wrapped
  kScNoScope,       // G draws outside a scope / in a dead-skipped scope
  kScRp2,           // G draws in an RP2 instance (a split would end the render pass inside the query)
  kScAsync,         // G draws with the M5 async right eye (another submit / secondary)
  kScNoRec,         // G draws on a command buffer that is not the recorded stereo frame's
  kScIndirect,      // reserved: indirect draws are never wrapped (none in the G pass by default)
  kScStale0,        // draws under a stale mark that was not G (a fast path's draws, never classed)
  kScCount
};
inline constexpr const char* kScName[kScCount] = {"draws", "marked", "queried", "over",     "nested", "noscope",
                                                   "rp2",   "async",  "norec",   "indirect", "stale0"};

// The stereo layer's mark (quest/occ/occ_stereo.inc; recorder thread of the armed frame). Set: the renderer's class of
// the command it is about to draw (OccMarkDraw / OccMarkCarrier). LoopTop: the record loop moved to a later command:
// the mark stays, flagged stale, so that command's fast-path draws (a `continue` before OccMarkDraw) go to the
// 'stalemk' group, not to the previous command's class. IssueBegin / IssueEnd: the A-full run issue (NdAfLiveIssue, at
// the next command's loop top, a cut member's hook or a scope / frame end) draws the run under the LAST member's
// mark: the stale flag is lifted for exactly those draws. EndRendering: a scope's end clears the mark.
struct MarkState {
  uint16_t mark = 0;
  bool fresh = false;  // the mark has not been consumed by a G draw yet (else the next draw is 'inherited')
  uint16_t saved = 0;
  bool saved_fresh = false, in_issue = false;
  // occ_split_logic.h: the geometric note of the marked command (OccSplitNote, after Set and before its draw); valid
  // only for the mark's FIRST Vulkan draw (fresh, not stale), cleared by every Set / Clear.
  SplitInfo sp{};
  bool sp_set = false, saved_sp = false;
#ifndef OCC_SPLIT_MUTANT
#define OCC_SPLIT_MUTANT 0
#endif
#if OCC_SPLIT_MUTANT == 10
  void Set(uint16_t cls) { mark = cls, fresh = true; }  // MUTANT 10 (split): the previous command's note survives
#else
  void Set(uint16_t cls) { mark = cls, fresh = true, sp_set = false; }
#endif
  void Note(const SplitInfo& s) { sp = s, sp_set = true; }
  void Clear() { mark = 0, fresh = false, saved = 0, saved_fresh = false, sp_set = false; }  // (inside an issue too)
  void LoopTop() {
#if OCC_MUTANT == 12
    (void)0;  // MUTANT 12: the loop top leaves the previous command's mark as it is
#else
    if (!in_issue) mark |= kClsStale;
#endif
  }
  void IssueBegin() {
    if (in_issue) return;
    saved = mark, saved_fresh = fresh, in_issue = true;
    saved_sp = sp_set, sp_set = false;  // (a run's draws never take the note; it is back after the issue)
    mark = uint16_t(mark & ~kClsStale);
  }
  void IssueEnd() {
    if (!in_issue) return;
    mark = saved, fresh = saved_fresh;
    sp_set = saved_sp;
    in_issue = false;
  }
  // One Vulkan draw: its class (false: not a G mark, forwarded unqueried). sc: kScDraws / kScMarked / kScStale0.
  bool Take(uint16_t* cls, uint64_t* sc, SplitInfo* split = nullptr);
};

// One 5-s window of the census (renderer thread).
struct Window {
  uint64_t sampled = 0;   // sample frames armed
  uint64_t read = 0;      // sample frames read back
  uint64_t whole = 0;     // ... of them whole-eye frames (windows off)
  uint64_t refused = 0;   // sample frames refused before arming (slot busy, no recorder, hgate, init, conflict)
  uint64_t stale = 0;     // rolled-back recordings (never read)
  uint64_t notready = 0;  // read frames with at least one lost draw (a query unavailable at the read)
  uint64_t queries = 0;   // query pairs read
  std::array<uint64_t, kScCount> sc{};
  uint64_t cpu_smp_ns = 0, cpu_n = 0;  // recording time of sample frames
  uint64_t gpu_smp_ns = 0, gpu_n = 0;  // GPU span of sample frames
  std::array<GroupCounts, kGroups> g{};
  std::array<uint64_t, kBuckets> hist_t{}, hist_h{};  // opq both-eye answered indices / hidden-both indices
  PersistOut p1, pn;
  void AddSample(const std::vector<Draw>& draws, const std::vector<Verdict>& v) {
    for (size_t k = 0; k < draws.size() && k < v.size(); ++k) {
      const uint32_t m = GroupMask(draws[k].cls);
      for (uint32_t gi = 0; gi < kGroups; ++gi)
        if (m & (1u << gi)) g[gi].Add(v[k], draws[k].indices);
      if ((m & (1u << kGOpq)) && BothEyeAnswer(v[k])) {
        const uint32_t b = BucketOf(draws[k].indices);
        hist_t[b] += draws[k].indices;
        if (v[k] == kVHiddenBoth) hist_h[b] += draws[k].indices;
      }
    }
  }
};

inline bool MarkState::Take(uint16_t* cls, uint64_t* sc, SplitInfo* split) {
  ++sc[kScDraws];
  if (!(mark & kClsG)) {
    if (mark & kClsStale) ++sc[kScStale0];
    return false;
  }
  ++sc[kScMarked];
  *cls = uint16_t(mark | (fresh ? 0 : kClsInherited));
  if (split) *split = fresh && sp_set && !(mark & kClsStale) ? sp : SplitInfo{};
  fresh = false;
  sp_set = false;
  return true;
}

// Eye windows: a whole-eye frame (windows off this frame: the eye_window prop 0, or the every-32nd refresh). On a
// windowed frame the render area / scissor are the windows, so a draw wholly outside reads 0 samples - window
// culling, not occlusion: such frames are never fed to persistence and the decision needs whole frames.
inline bool WholeEye(uint32_t window_bits) { return !(window_bits & 1u) || (window_bits & 2u); }
// A read frame with at least one lost draw (VK_NOT_READY alone also comes from the never-begun right query of a
// left-only draw, which loses nothing).
inline bool AnyLost(const std::vector<Verdict>& v) {
  for (Verdict x : v)
    if (x == kVLost) return true;
  return false;
}

inline double Pct(uint64_t a, uint64_t b) { return b ? 100.0 * double(a) / double(b) : 0.0; }

// The GTA4ND line (one per ~5 s window with samples). Raw counts first (the parser pools them); the two headline
// shares are printed for reading only. Stays under the logcat payload (~4 KB): < 2.2 KB with every counter at 10
// digits (+ the renderer's armref / conflict tail).
inline std::string FormatLine(const Window& w, uint32_t period, bool pair, uint32_t cap, uint32_t pool_queries,
                              bool tripped, uint64_t cpu_base_ns, uint64_t gpu_base_ns) {
  std::string s;
  char b[512];
  const auto ms = [](uint64_t ns, uint64_t n) { return n ? double(ns) / double(n) * 1e-6 : 0.0; };
  std::snprintf(b, sizeof(b),
                "occ-truth v=2 N=%u pair=%u cap=%u pool=%u smp=%llu rd=%llu whole=%llu refused=%llu stale=%llu "
                "notready=%llu trip=%u qf=%.1f",
                period, pair ? 1u : 0u, cap, pool_queries, (unsigned long long)w.sampled, (unsigned long long)w.read,
                (unsigned long long)w.whole, (unsigned long long)w.refused, (unsigned long long)w.stale,
                (unsigned long long)w.notready, tripped ? 1u : 0u,
                w.read ? double(w.queries) / double(w.read) : 0.0);
  s += b;
  s += " sc=";
  for (uint32_t k = 0; k < kScCount; ++k) {
    std::snprintf(b, sizeof(b), "%s%llu", k ? "," : "", (unsigned long long)w.sc[k]);
    s += b;
  }
  std::snprintf(b, sizeof(b), " cpu_ms=%.2f/%.2f gpu_ms=%.2f/%.2f", ms(w.cpu_smp_ns, w.cpu_n), cpu_base_ns * 1e-6,
                ms(w.gpu_smp_ns, w.gpu_n), gpu_base_ns * 1e-6);
  s += b;
  const GroupCounts& o = w.g[kGOpq];
  std::snprintf(b, sizeof(b), " HB_idx=%.2f%% HB_draws=%.2f%%", Pct(o.hi, o.i), Pct(o.hd, o.d));
  s += b;
  for (uint32_t gi = 0; gi < kGroups; ++gi) {
    const GroupCounts& c = w.g[gi];
    std::snprintf(b, sizeof(b), " %s=%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu", kGroupName[gi],
                  (unsigned long long)c.d, (unsigned long long)c.i, (unsigned long long)c.hd,
                  (unsigned long long)c.hi, (unsigned long long)c.od, (unsigned long long)c.oi,
                  (unsigned long long)c.ld, (unsigned long long)c.li, (unsigned long long)c.lhd,
                  (unsigned long long)c.lhi, (unsigned long long)c.xd, (unsigned long long)c.xi);
    s += b;
  }
  s += " ht=";
  for (uint32_t k = 0; k < kBuckets; ++k) {
    std::snprintf(b, sizeof(b), "%s%llu", k ? "," : "", (unsigned long long)w.hist_t[k]);
    s += b;
  }
  s += " hh=";
  for (uint32_t k = 0; k < kBuckets; ++k) {
    std::snprintf(b, sizeof(b), "%s%llu", k ? "," : "", (unsigned long long)w.hist_h[k]);
    s += b;
  }
  const auto pers = [&](const char* name, const PersistOut& p) {
    std::snprintf(b, sizeof(b), " %s=%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu", name,
                  (unsigned long long)p.hid, (unsigned long long)p.hid_i, (unsigned long long)p.still,
                  (unsigned long long)p.still_i, (unsigned long long)p.cur, (unsigned long long)p.matched,
                  (unsigned long long)p.ph, (unsigned long long)p.ph_i, (unsigned long long)p.pop,
                  (unsigned long long)p.pop_i, (unsigned long long)p.hall, (unsigned long long)p.hall_i);
    s += b;
  };
  pers("p1", w.p1);
  pers("pN", w.pn);
  return s;
}

}  // namespace quest_occ
