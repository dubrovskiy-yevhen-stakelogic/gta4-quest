// The O5 slice comparator (layer T of the rewrite oracles) and the R11 tally with negative
// controls.
//
// TapCompare(old, new) is THE decision behind quest_oracle::CountSliceCompare (cmd_tap.cpp, the
// tap5s counters) and the renderer's R11 dual-run (quest/cpu/cpu_buckets.inc,
// gta4_quest_r11_tap 2/3):
//   - either side invalid (not digested: mode 0, no slice open)  -> skipped;
//   - L2s compared always (structure);
//   - either side degraded (a content hash fell back to identity) -> degraded, L1/L2 not compared;
//   - else L1 (hash or event count), L2 (hash or draw count) and the set of call kinds whose L1
//     sub-digest or count differs (l1_kinds, tap_kinds.h).
// TapL1DiffOnly(r, allowed) is the R11 criterion "L1 differs only by these kinds".
//
// TapOracleTally counts the pairs of a window with what each pair was EXPECTED to show:
//   kExpectEqual   a plain pair (old path twice, or old vs new of a phase that must not change
//                  calls): any L1 / L2 / L2s difference is a failure;
//   kExpectL1Diff  negative control A (one side deliberately changed in a way L1 must see):
//                  must show an L1 difference -- undetected = the oracle is blind;
//   kExpectL1Only  control B (one side adds calls of `allowed` kinds that change no state, e.g. a
//                  redundant vkCmdSetViewport): must show an L1 difference ONLY in `allowed` kinds
//                  and NO L2 / L2s difference -- the R11 acceptance pattern, end to end.
//   kExpectL1Dyn   R11 (gta4_quest_r11 bit 1): a REAL pair, old path (dry side: every dynamic
//                  state re-emitted after the pipeline change) vs new path (real side: equal values
//                  elided): same criterion as control B, counted apart (dynE ok/total). A failure
//                  is a real elision error (the draw saw other dynamic state than the old path).
// Verdict: FAIL on any failure; INCONCLUSIVE when nothing was compared, a pair was degraded or
// skipped, or a control kind never ran; else PASS.
// Host test: quest/oracle/tests/tap_compare_tests.cpp.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>

#include "cmd_tap.h"

namespace quest_oracle {

struct TapCompareResult {
  bool skipped = false, degraded = false;
  bool l1 = false, l2 = false, l2s = false;  // differences
  uint32_t l1_kinds = 0;                     // TapKindBit of every kind whose L1 part differs
  bool equal() const { return !skipped && !degraded && !l1 && !l2 && !l2s; }
};

inline TapCompareResult TapCompare(const TapDigest& a, const TapDigest& b) {
  TapCompareResult r;
  if (!a.valid || !b.valid) {
    r.skipped = true;
    return r;
  }
  r.l2s = a.l2s != b.l2s;
  if (a.degraded || b.degraded) {
    r.degraded = true;
    return r;
  }
  r.l1 = a.l1 != b.l1 || a.events != b.events;
  r.l2 = a.l2 != b.l2 || a.draws != b.draws;
  for (uint32_t k = 0; k < kTapKindCount; ++k)
    if (a.l1k[k] != b.l1k[k] || a.evk[k] != b.evk[k]) r.l1_kinds |= 1u << k;
  // An L1 difference the per-kind split cannot place (a slice digested without kinds, e.g. a
  // whole recording) is reported as kind "other".
  if (r.l1 && !r.l1_kinds) r.l1_kinds = TapKindBit(kTapKindOther);
  return r;
}

// True when L1 differs only in kinds of `allowed` (and L2 / L2s do not differ at all).
inline bool TapL1DiffOnly(const TapCompareResult& r, uint32_t allowed) {
  return !r.skipped && !r.degraded && r.l1 && !r.l2 && !r.l2s && (r.l1_kinds & ~allowed) == 0;
}

inline std::string TapKindList(uint32_t mask) {
  std::string s;
  for (uint32_t k = 0; k < kTapKindCount; ++k) {
    if (!(mask & (1u << k))) continue;
    if (!s.empty()) s += '+';
    s += kTapKindNames[k];
  }
  return s.empty() ? std::string("-") : s;
}

enum class TapExpect : uint8_t { kEqual, kL1Diff, kL1Only, kL1Dyn };
enum class TapVerdict : uint8_t { kPass, kFail, kInconclusive };
inline const char* TapVerdictName(TapVerdict v) {
  return v == TapVerdict::kPass ? "PASS" : v == TapVerdict::kFail ? "FAIL" : "INCONCLUSIVE";
}

struct TapOracleTally {
  // plain pairs
  uint32_t cmp = 0, l1 = 0, l2 = 0, l2s = 0, degraded = 0, skipped = 0;
  // controls
  uint32_t neg_a = 0, neg_a_detected = 0;  // kL1Diff
  uint32_t neg_b = 0, neg_b_ok = 0;        // kL1Only
  uint32_t dyn_e = 0, dyn_e_ok = 0;        // kL1Dyn (R11 real old-vs-new pairs)
  uint32_t l1_kinds = 0;                   // union of the plain pairs' differing kinds
  // Returns true when the pair is a failure (for a first-failure dump).
  bool Add(const TapCompareResult& r, TapExpect expect = TapExpect::kEqual, uint32_t allowed = 0) {
    if (r.skipped) {
      ++skipped;
      return false;
    }
    if (r.degraded) {
      ++degraded;
      // A degraded pair still compares the structure: an L2s difference fails a plain pair -- and a
      // kL1Dyn pair (the dynamic values are in L2s too; an elision error there must not pass as
      // merely "degraded").
      if ((expect == TapExpect::kEqual || expect == TapExpect::kL1Dyn) && r.l2s) {
        ++l2s;
        return true;
      }
      return false;
    }
    switch (expect) {
      case TapExpect::kEqual:
        ++cmp;
        l1 += r.l1;
        l2 += r.l2;
        l2s += r.l2s;
        l1_kinds |= r.l1_kinds;
        return r.l1 || r.l2 || r.l2s;
      case TapExpect::kL1Diff:
        ++neg_a;
        neg_a_detected += r.l1;
        return !r.l1;
      case TapExpect::kL1Only: {
        ++neg_b;
        const bool ok = TapL1DiffOnly(r, allowed);
        neg_b_ok += ok;
        return !ok;
      }
      case TapExpect::kL1Dyn: {
        ++dyn_e;
        const bool ok = TapL1DiffOnly(r, allowed);
        dyn_e_ok += ok;
        return !ok;
      }
    }
    return false;
  }
  TapVerdict Verdict() const {
    if (l1 || l2 || l2s || neg_a_detected != neg_a || neg_b_ok != neg_b || dyn_e_ok != dyn_e) return TapVerdict::kFail;
    if (!cmp || degraded || skipped || !neg_a || !neg_b) return TapVerdict::kInconclusive;
    return TapVerdict::kPass;
  }
  std::string Line() const {
    char buf[352];
    std::snprintf(buf, sizeof(buf),
                  "cmp=%u l1=%u l2=%u l2s=%u l1_kinds=%s degraded=%u skipped=%u dynE=%u/%u negA=%u/%u negB=%u/%u "
                  "verdict=%s",
                  cmp, l1, l2, l2s, TapKindList(l1_kinds).c_str(), degraded, skipped, dyn_e_ok, dyn_e, neg_a_detected,
                  neg_a, neg_b_ok, neg_b, TapVerdictName(Verdict()));
    return buf;
  }
};

}  // namespace quest_oracle
