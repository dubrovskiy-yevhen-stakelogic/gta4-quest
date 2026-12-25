// DIAGNOSTIC only, the picture never changes: the truth instrument's negative controls and the PRECISE arm of the
// census' occlusion queries. Std only. Used by the stereo layer (quest/occ/occ_stereo.inc Wrapped: the brackets), the
// renderer (quest/occ/occ_truth_rec.inc: the window, the line, the frame dump) and the host tests
// (quest/occ/tests/occ_ctl_tests.cpp).
//
// Why: the value of a census query in the eye of a vf / vt violation is not this draw's samples (exact repeats 131072 x
// 3 on different meshes, levels growing with the scope). A filter on the value is rejected; the instrument has to prove
// itself on brackets that by construction count 0:
//   gta4_quest_occ_truth_ctl bit 1 (kCtlEmpty): an EMPTY bracket (begin + end, nothing between) right before the
//     draw's own bracket, in the draw's mode (taped: both eyes; multiview: one; left only: left);
//   bit 2 (kCtlTwin): the draw again with a 0 x 0 scissor (no fragment by construction) in its own bracket right after
//     the draw's bracket; the live scissor is restored right after (the right eye: the scissor and the draw are taped
//     by the stereo hooks, the queries by Op::kQuery);
//   both for every census draw that is out in an eye (the split note's FC / WIN / TOP bits) and every kCtlEvery-th;
//   bit 4 (kCtlDump): a frame with a nonzero control or a violation hit dumps its slots (k, slot, pool, class, mode,
//     scope, ql, qr) and its scopes (at most kDumpFramesMax frames per launch).
// The controls use their OWN query pool (kCtlCapMax pairs per frame slot): the draw k -> slots 2k / 2k + 1 mapping of the
// census pool never moves (DrawLeftSlot). gta4_quest_occ_truth_precise 1: VK_QUERY_CONTROL_PRECISE_BIT on every census
// and control query of both eyes (the right eye's flag rides in the taped Op::kQuery's Cmd::c), only when the device
// enabled occlusionQueryPrecise (else refused, counted).
// A nonzero control makes the lap TRUTH INVALID (quest/tools/occ/occ_truth_report.py): its vf / vt / vz are read neither
// as 0 nor as violations; a lap is admissible with every control 0 on >= kCtlAdmitMin control eye-answers.
//
// Mutation hooks (OCC_CTL_MUTANT = 1..8, host tests only; 0 in every real build): 1 the controls shift the draws' slots,
// 2 a control read from a foreign slot, 3 a nonzero control not counted, 4 the right eye's control ignored, 5 the scissor
// not restored after a twin, 6 the twin counted as a census draw, 7 the right eye's twin bracket not taped, 8 PRECISE on
// the left eye only.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "occ_split_types.h"
#include "occ_truth_logic.h"

#ifndef OCC_CTL_MUTANT
#define OCC_CTL_MUTANT 0
#endif

namespace quest_occ {

// gta4_quest_occ_truth_ctl
enum : uint32_t { kCtlEmpty = 1, kCtlTwin = 2, kCtlDump = 4, kCtlMax = 7 };
inline constexpr uint32_t kCtlEvery = 16;          // every kCtlEvery-th census draw gets controls (plus every out draw)
inline constexpr uint32_t kCtlCapMax = 4096;       // control pairs per frame slot (their own pool: 2 x this queries)
inline constexpr uint32_t kDumpFramesMax = 8;      // frames dumped per launch (bit 4)
inline constexpr uint32_t kDumpRecMax = 256;       // query records per dumped frame
inline constexpr uint64_t kCtlAdmitMin = 300000;   // control eye-answers a lap needs (all 0) to be admissible
inline constexpr uint32_t kQueryPrecise = 1;       // VK_QUERY_CONTROL_PRECISE_BIT (std-only header: the value)

// The control kinds.
enum : uint8_t { kCkEmpty = 0, kCkTwin = 1, kCkCount = 2 };
inline const char* CkName(uint8_t k) { return k == kCkEmpty ? "empty" : k == kCkTwin ? "twin" : "?"; }
// The controls' refusals (counted per draw that would have had one).
enum : uint32_t {
  kCrCap = 0,      // the control pool of the frame is full
  kCrScissor = 1,  // twin: no valid live scissor to restore
  kCrCount = 2     // (a census draw the layer refused never gets controls: its refusal is the census' own sc counter)
};

// The k-th census draw's own query pair in the census pool: always 2k / 2k + 1, whatever controls the frame used.
inline uint32_t DrawLeftSlot(uint32_t used, uint32_t ctl_used) {
#if OCC_CTL_MUTANT == 1
  return 2 * (used + ctl_used);  // MUTANT 1: the controls shift the draws' slots
#else
  (void)ctl_used;
  return 2 * used;
#endif
}

// Which census draw gets controls: out in an eye by the split note (FC / WIN / TOP, either eye), or every kCtlEvery-th.
inline bool CtlPick(uint32_t word, uint32_t k) {
  constexpr uint32_t kOut = kSpFcL | kSpFcR | kSpWinL | kSpWinR | kSpTopL | kSpTopR;
  return (word & kOut) != 0 || k % kCtlEvery == 0;
}

// One control query pair (pairs 2j / 2j + 1 of the frame slot's control pool, j = its index in the frame's list).
struct CtlRec {
  uint32_t draw = 0;  // the census draw it belongs to (its k)
  uint8_t kind = 0;   // kCk*
  uint8_t mode = 0;   // the bracket's mode (kModeTaped / kModeMultiview / kModeLeftOnly)
};
// The frame's control bookkeeping: the record list and the pair counter (the census draws' counter is NOT touched).
inline void CtlNote(std::vector<CtlRec>& recs, uint32_t& ctl_used, uint32_t& used, uint32_t k, uint8_t kind,
                    uint8_t mode) {
  recs.push_back(CtlRec{k, kind, mode});
  ++ctl_used;
#if OCC_CTL_MUTANT == 6
  ++used;  // MUTANT 6: the twin counted as a census draw
#else
  (void)used;
#endif
}

// ---- the brackets (Ops: Begin(pool, query, flags), End(pool, query), Tape(pool, query, begin, flags) - the right eye's
// Op::kQuery -, Flush() - PkFlushOwner -, Scissor(rect) - the stereo layer's WSetScissor: recorded AND taped) --------
template <typename Ops, typename Pool>
inline void BeginPair(Ops& ops, Pool pool, uint32_t left, uint8_t mode, uint32_t flags) {
  ops.Begin(pool, left, flags);
  if (mode == kModeTaped)
#if OCC_CTL_MUTANT == 8
    ops.Tape(pool, left + 1, true, 0u);  // MUTANT 8: PRECISE on the left eye only
#else
    ops.Tape(pool, left + 1, true, flags);
#endif
}
template <typename Ops, typename Pool>
inline void EndPair(Ops& ops, Pool pool, uint32_t left, uint8_t mode) {
  ops.Flush();  // (a pending draw packet first: the query brackets exactly the calls before it)
  ops.End(pool, left);
  if (mode == kModeTaped) ops.Tape(pool, left + 1, false, 0u);
}
// The empty bracket of control pair j.
template <typename Ops, typename Pool>
inline void CtlEmpty(Ops& ops, Pool pool, uint32_t j, uint8_t mode, uint32_t flags) {
  BeginPair(ops, pool, 2 * j, mode, flags);
  EndPair(ops, pool, 2 * j, mode);
}
// The twin of a draw in control pair j: a 0 x 0 scissor, the draw again, the live scissor back.
template <typename Ops, typename Pool, typename Rect, typename DrawFn>
inline void CtlTwin(Ops& ops, Pool pool, uint32_t j, uint8_t mode, uint32_t flags, const Rect& saved, const Rect& zero,
                    DrawFn&& draw) {
  ops.Scissor(zero);
#if OCC_CTL_MUTANT == 7
  const uint8_t m = mode == kModeTaped ? kModeLeftOnly : mode;  // MUTANT 7: the right eye's twin bracket not taped
#else
  const uint8_t m = mode;
#endif
  BeginPair(ops, pool, 2 * j, m, flags);
  draw();
  EndPair(ops, pool, 2 * j, m);
#if OCC_CTL_MUTANT != 5
  ops.Scissor(saved);  // (MUTANT 5: not restored - the next draws would count nothing)
#else
  (void)saved;
#endif
}

// One census draw with its controls (quest/occ/occ_stereo.inc Wrapped, after its refusals): the empty bracket, the
// draw's own bracket at 2k / 2k + 1 of the census pool, the twin. `used` / `ctl_used` / `recs` / `ref` are the frame's
// (the caller records the draw and counts it after this returns). With bits 0 and flags 0 the calls are exactly the
// census' own: Begin(2k), [Tape begin 2k + 1], the draw, Flush, End(2k), [Tape end 2k + 1].
template <typename Pool>
struct CtlCtx {
  Pool pool{}, ctl_pool{};
  uint32_t bits = 0;   // gta4_quest_occ_truth_ctl (kCtlEmpty / kCtlTwin used here)
  uint32_t flags = 0;  // the query control flags of every bracket (kQueryPrecise or 0)
  uint32_t ctl_cap = 0;
  uint32_t* used = nullptr;
  uint32_t* ctl_used = nullptr;
  std::vector<CtlRec>* recs = nullptr;
  uint64_t* ref = nullptr;  // [kCrCount]
};
template <typename Ops, typename Pool, typename Rect, typename DrawFn>
inline uint32_t CensusDraw(Ops& ops, CtlCtx<Pool>& c, uint8_t mode, uint32_t word, bool scissor_valid,
                           const Rect& saved, const Rect& zero, DrawFn&& draw) {
  const uint32_t k = *c.used;
  const bool pick = (c.bits & (kCtlEmpty | kCtlTwin)) && CtlPick(word, k);
  if (pick && (c.bits & kCtlEmpty)) {
    if (*c.ctl_used >= c.ctl_cap) {
      ++c.ref[kCrCap];
    } else {
      CtlEmpty(ops, c.ctl_pool, *c.ctl_used, mode, c.flags);
      CtlNote(*c.recs, *c.ctl_used, *c.used, k, kCkEmpty, mode);
    }
  }
  const uint32_t left = DrawLeftSlot(*c.used, *c.ctl_used);
  BeginPair(ops, c.pool, left, mode, c.flags);
  draw();
  EndPair(ops, c.pool, left, mode);
  if (pick && (c.bits & kCtlTwin)) {
    if (!scissor_valid) {
      ++c.ref[kCrScissor];
    } else if (*c.ctl_used >= c.ctl_cap) {
      ++c.ref[kCrCap];
    } else {
      CtlTwin(ops, c.ctl_pool, *c.ctl_used, mode, c.flags, saved, zero, draw);
      CtlNote(*c.recs, *c.ctl_used, *c.used, k, kCkTwin, mode);
    }
  }
  return left;
}

// ---- the readback ---------------------------------------------------------------------------------------------------
// One control's answer per eye: 0 zero, 1 nonzero, 2 lost (not available at the read), 3 not asked (no such eye).
enum : uint8_t { kCaZero = 0, kCaNonzero = 1, kCaLost = 2, kCaNone = 3 };
struct CtlAnswer {
  uint8_t l = kCaNone, r = kCaNone;
};
inline CtlAnswer CtlJudge(uint8_t mode, const QueryResult& l, const QueryResult& r) {
  const auto one = [](const QueryResult& q) -> uint8_t { return !q.avail ? kCaLost : q.value ? kCaNonzero : kCaZero; };
  CtlAnswer a;
  switch (mode) {
    case kModeTaped:
      a.l = one(l);
#if OCC_CTL_MUTANT == 4
      a.r = kCaNone;  // MUTANT 4: the right eye's control ignored
#else
      a.r = one(r);
#endif
      break;
    case kModeMultiview:  // (one query over both views: Vulkan uses left and left + 1, only the sum means anything)
      a.l = !l.avail || !r.avail ? kCaLost : (l.value + r.value) ? kCaNonzero : kCaZero;
      break;
    case kModeLeftOnly:
      a.l = one(l);
      break;
    default:
      break;
  }
  return a;
}

// The 5-s window of the controls (the 'occ-truth ctl v=1' line; quest/occ/occ_truth_rec.inc).
struct CtlWindow {
  uint32_t bits = 0;     // OR of the frames' gta4_quest_occ_truth_ctl
  uint32_t precise = 0;  // OR of the frames' gta4_quest_occ_truth_precise
  bool mix = false;      // the bits / precise changed inside the window
  uint32_t last = ~0u;   // (bits | precise << 8 of the last frame)
  uint64_t frames = 0;   // census frames read with controls or PRECISE wanted
  uint64_t pr_on = 0;    // ... of them with PRECISE engaged
  uint64_t pr_ref = 0;   // ... of them with PRECISE wanted and refused (the device did not enable occlusionQueryPrecise)
  uint64_t n[kCkCount] = {}, nz[kCkCount] = {}, lost[kCkCount] = {};  // control eye-answers / nonzero / lost
  uint64_t ref[kCrCount] = {};
  uint64_t dumps = 0;
  // One read census frame (before AddFrame).
  void NoteFrame(uint32_t frame_bits, uint32_t frame_precise, bool precise_on) {
    const uint32_t key = frame_bits | frame_precise << 8;
    if (frames && key != last) mix = true;
    last = key;
    bits |= frame_bits, precise |= frame_precise;
    ++frames;
    if (frame_precise) ++(precise_on ? pr_on : pr_ref);
  }
  // The frame's controls: res = the control pool's results of the frame slot (2 per record). Returns the nonzero eyes.
  uint32_t AddFrame(const CtlRec* recs, uint32_t count, const QueryResult* res, const uint64_t* refusals) {
    uint32_t hot = 0;
    for (uint32_t j = 0; j < count; ++j) {
      const CtlRec& c = recs[j];
      const uint8_t kind = c.kind < kCkCount ? c.kind : kCkEmpty;
#if OCC_CTL_MUTANT == 2
      const uint32_t at = 2 * c.draw;  // MUTANT 2: read from the draw's census slot index (a foreign slot)
#else
      const uint32_t at = 2 * j;
#endif
      const CtlAnswer a = CtlJudge(c.mode, res[at], res[at + 1]);
      for (const uint8_t v : {a.l, a.r}) {
        if (v == kCaNone) continue;
        ++n[kind];
        if (v == kCaLost) {
          ++lost[kind];
        } else if (v == kCaNonzero) {
#if OCC_CTL_MUTANT != 3
          ++nz[kind];  // (MUTANT 3: a nonzero control not counted)
#endif
          ++hot;
        }
      }
    }
    if (refusals)
      for (uint32_t k = 0; k < kCrCount; ++k) ref[k] += refusals[k];
    return hot;
  }
};
// 'occ-truth ctl v=1 bits=B precise=P mix=0|1 f=F pr=on,refused e=n,nz,lost t=n,nz,lost ref=cap,scissor dumps=D'
inline std::string FormatCtlLine(const CtlWindow& w) {
  char b[384];
  std::snprintf(b, sizeof(b),
                "occ-truth ctl v=1 bits=%u precise=%u mix=%u f=%llu pr=%llu,%llu e=%llu,%llu,%llu t=%llu,%llu,%llu "
                "ref=%llu,%llu dumps=%llu",
                w.bits, w.precise, w.mix ? 1u : 0u, (unsigned long long)w.frames, (unsigned long long)w.pr_on,
                (unsigned long long)w.pr_ref, (unsigned long long)w.n[kCkEmpty], (unsigned long long)w.nz[kCkEmpty],
                (unsigned long long)w.lost[kCkEmpty], (unsigned long long)w.n[kCkTwin],
                (unsigned long long)w.nz[kCkTwin], (unsigned long long)w.lost[kCkTwin],
                (unsigned long long)w.ref[kCrCap], (unsigned long long)w.ref[kCrScissor], (unsigned long long)w.dumps);
  return b;
}

// ---- the frame dump (bit 4) -------------------------------------------------------------------------------------------
// The frame's scopes: 'scopes=<scope>:<first k>-<last k>,...' (census draws per scope ordinal, in draw order).
inline std::string DumpScopes(const Draw* draws, uint32_t n, uint32_t max_scopes = 64) {
  std::string s;
  char b[48];
  uint32_t listed = 0;
  for (uint32_t k = 0; k < n;) {
    uint32_t e = k;
    while (e + 1 < n && draws[e + 1].sp.scope == draws[k].sp.scope) ++e;
    if (listed++ < max_scopes) {
      std::snprintf(b, sizeof(b), "%s%u:%u-%u", s.empty() ? "" : ",", unsigned(draws[k].sp.scope), k, e);
      s += b;
    }
    k = e + 1;
  }
  if (listed > max_scopes) {
    std::snprintf(b, sizeof(b), ",+%u", listed - max_scopes);
    s += b;
  }
  return s.empty() ? "-" : s;
}
// One record: 'q=<what>,<k>,<pool d|c>,<left slot>,<mode>,<class hex>,<scope>,<ql>,<qr>,<al>,<ar>' (what: hit-vf /
// hit-vt / hit-vz / near / empty / twin; ql / qr the values, al / ar availability).
inline std::string DumpRec(const char* what, uint32_t k, char pool, uint32_t left, uint8_t mode, uint16_t cls,
                           uint16_t scope, const QueryResult& l, const QueryResult& r) {
  char b[192];
  std::snprintf(b, sizeof(b), "q=%s,%u,%c,%u,%u,%x,%u,%llu,%llu,%u,%u", what, k, pool, left, unsigned(mode),
                unsigned(cls), unsigned(scope), (unsigned long long)l.value, (unsigned long long)r.value,
                l.avail ? 1u : 0u, r.avail ? 1u : 0u);
  return b;
}

}  // namespace quest_occ
