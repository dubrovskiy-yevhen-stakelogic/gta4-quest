// Plan 4 (gta4_quest_occ_truth_ps, default 0; DIAGNOSTIC only, the picture never changes): the SECOND truth instrument
// - the census on VK_QUERY_TYPE_PIPELINE_STATISTICS instead of occlusion queries. Std only. Used by the stereo layer
// (quest/occ/occ_stereo.inc: the one-shot arm, the subset pick, the ramp cap), the renderer (quest/occ/occ_ps_rec.inc:
// the readback, the window, the line) and the host tests (quest/occ/tests/occ_ps_tests.cpp,
// quest/occ/tests/occ_ps_vk_test.cpp).
//
// Why: the occlusion census' negative controls are nonzero (empty brackets ~3e-5, 0 x 0 scissor twins ~4.5e-4 per
// answer, taped, one eye, absolute counter levels), PRECISE and the Direct G scope do not help. So no occlusion answer
// can be read there. On a PS census frame every census / control bracket is a pipeline- statistics query (own pools);
// the answer of a draw in an eye is FRAGMENT_SHADER_INVOCATIONS (FS = 0 => no fragment was shaded => no sample passed:
// no false zero of a live, honest counter; FS > 0 of a late-Z draw may be occluded - the hidden share is a LOWER bound,
// vz an upper bound). Five more counters ride in the same answer: IA vertices, IA primitives, VS invocations, clipping
// invocations / primitives - the self-check (PsInsane: a lost begin snapshot gives counter LEVELS in every counter, IA
// / VS of a draw are bounded by its indices x the passes) and the calibration sums.
// Controls: the empty bracket must count 0 in ALL counters (e.any), the twin (0 x 0 scissor: no fragment reaches the
// FS) FS 0; positive controls: per whole-eye frame the eye's FS sum > 0 (P1), FS / target px >= kPsFsppxMin in mode 1
// (P2), the in-both draws' FS sums of the two eyes within a factor kPsBalMax (P3).
//
// Mutation hooks (OCC_PS_MUTANT = 1..14, host tests only; 0 in every real build): 1 the answer is IA primitives, not FS;
// 2 availability ignored; 3 the empty check reads FS only; 4 no self-check; 5 the right eye of a taped bracket ignored;
// 6 a multiview bracket not summed; 7 P1 zero sums not counted; 8 P3 not checked; 9 availability read from word 0;
// 10 a mode change inside the window not flagged; 11 mode 2 picks every draw; 12 no ramp cap; 13 the one-shot arm is not
// cleared by its take; 14 the line's e= prints fs twice (any lost).
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

#include "occ_ctl_logic.h"
#include "occ_split_types.h"
#include "occ_truth_logic.h"

#ifndef OCC_PS_MUTANT
#define OCC_PS_MUTANT 0
#endif

namespace quest_occ {

// gta4_quest_occ_truth_ps
enum : uint32_t { kPsOff = 0, kPsFull = 1, kPsPicked = 2, kPsModeMax = 2 };
// VkQueryPipelineStatisticFlagBits (std-only header: the values): IA vertices 0x1, IA primitives 0x2, VS invocations
// 0x4, clipping invocations 0x20, clipping primitives 0x40, fragment shader invocations 0x80. vkGetQueryPoolResults
// writes the enabled counters in increasing bit order, then the availability word (VK_QUERY_RESULT_WITH_AVAILABILITY).
inline constexpr uint32_t kPsStatBits = 0x1u | 0x2u | 0x4u | 0x20u | 0x40u | 0x80u;
enum : uint32_t { kPcIaV = 0, kPcIaP = 1, kPcVs = 2, kPcClipIn = 3, kPcClipOut = 4, kPcFs = 5, kPsCounters = 6 };
inline constexpr uint32_t kPsWords = kPsCounters + 1;  // + availability: the stride is kPsWords * 8 bytes
inline constexpr uint64_t kPsPassMax = 64;       // passes over a draw's geometry (2 views x (16 bins + binning) < 64)
inline constexpr uint32_t kPsRampFrames = 8;     // the launch's first PS frames ...
inline constexpr uint32_t kPsRampDraws = 128;    // ... bracket at most this many draws
inline constexpr uint32_t kPsPosMinDraws = 32;   // P1 / P3 need this many answered taped draws on the frame
inline constexpr uint64_t kPsBalMinFs = 1000;    // P3 is evaluated when the larger eye sum reaches this
inline constexpr uint64_t kPsBalMax = 2;         // P3: max <= kPsBalMax x min
inline constexpr double kPsFsppxMin = 0.1;       // P2 (mode 1): FS / target px of every whole-eye frame-eye
inline constexpr uint32_t kPsFhBins = 7;         // FS / px bins: <0.05, <0.1, <0.25, <0.5, <1, <2, >=2
inline constexpr double kPsFhEdge[kPsFhBins - 1] = {0.05, 0.1, 0.25, 0.5, 1.0, 2.0};

inline uint32_t PsModeOf(uint32_t cvar) { return cvar <= kPsModeMax ? cvar : kPsOff; }

// One query's result words (VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT, stride kPsWords * 8).
struct PsAnswer {
  uint64_t c[kPsCounters] = {};
  uint64_t avail = 0;
};
static_assert(sizeof(PsAnswer) == kPsWords * sizeof(uint64_t), "PsAnswer is the query's result layout");
inline PsAnswer PsParse(const uint64_t* w) {
  PsAnswer a;
#if OCC_PS_MUTANT == 9
  a.avail = w[0];  // MUTANT 9: availability read from word 0
  for (uint32_t k = 0; k < kPsCounters; ++k) a.c[k] = w[k + 1];
#else
  for (uint32_t k = 0; k < kPsCounters; ++k) a.c[k] = w[k];
  a.avail = w[kPsCounters];
#endif
  return a;
}
// The census' QueryResult of a PS answer: the value the verdicts read is the FS invocations.
inline QueryResult PsToQuery(const PsAnswer& a) {
#if OCC_PS_MUTANT == 1
  return QueryResult{a.c[kPcIaP], a.avail};  // MUTANT 1: IA primitives as the answer
#elif OCC_PS_MUTANT == 2
  return QueryResult{a.c[kPcFs], 1};  // MUTANT 2: availability ignored
#else
  return QueryResult{a.c[kPcFs], a.avail};
#endif
}

// The eye answers of one bracket at left slot 2j (taped: l / r; multiview: one answer, the sum of both queries - Vulkan
// spreads the views' counts over them as it likes; left only: l).
struct PsEye {
  bool asked = false, avail = false;
  uint64_t c[kPsCounters] = {};
};
inline void PsEyes(uint8_t mode, const PsAnswer& l, const PsAnswer& r, PsEye* el, PsEye* er) {
  *el = PsEye{}, *er = PsEye{};
  switch (mode) {
    case kModeTaped:
      el->asked = true, el->avail = l.avail != 0;
#if OCC_PS_MUTANT != 5
      er->asked = true, er->avail = r.avail != 0;  // (MUTANT 5: the right eye ignored)
#endif
      for (uint32_t k = 0; k < kPsCounters; ++k) el->c[k] = l.c[k], er->c[k] = r.c[k];
      break;
    case kModeMultiview:
      el->asked = true, el->avail = l.avail && r.avail;
      for (uint32_t k = 0; k < kPsCounters; ++k)
#if OCC_PS_MUTANT == 6
        el->c[k] = l.c[k];  // MUTANT 6: not summed
#else
        el->c[k] = l.c[k] + r.c[k];
#endif
      break;
    case kModeLeftOnly:
      el->asked = true, el->avail = l.avail != 0;
      for (uint32_t k = 0; k < kPsCounters; ++k) el->c[k] = l.c[k];
      break;
    default:
      break;
  }
}
// The self-check of an answered draw / twin eye: IA vertices, IA primitives or VS invocations above kPsPassMax x the
// draw's indices (x instances) cannot be this draw's work - a counter level.
inline bool PsInsane(const uint64_t* c, uint64_t count) {
#if OCC_PS_MUTANT == 4
  (void)c, (void)count;
  return false;  // MUTANT 4: no self-check
#else
  const uint64_t bound = kPsPassMax * count;
  return c[kPcIaV] > bound || c[kPcIaP] > bound || c[kPcVs] > bound;
#endif
}
inline bool PsAny(const uint64_t* c) {
#if OCC_PS_MUTANT == 3
  return c[kPcFs] != 0;  // MUTANT 3: the empty check reads FS only
#else
  for (uint32_t k = 0; k < kPsCounters; ++k)
    if (c[k]) return true;
  return false;
#endif
}
inline uint32_t PsFhBin(double fsppx) {
  uint32_t b = 0;
  while (b < kPsFhBins - 1 && fsppx >= kPsFhEdge[b]) ++b;
  return b;
}

// Which G draw a mode-2 frame brackets: out in an eye (the split note) or every kCtlEvery-th G draw (g: the frame's
// ordinal of eligible G draws, counted by the stereo layer).
inline bool PsPick(uint32_t mode, uint32_t word, uint32_t g) {
#if OCC_PS_MUTANT == 11
  (void)word, (void)g;
  return mode != kPsOff;  // MUTANT 11: mode 2 picks every draw
#else
  if (mode == kPsFull) return true;
  if (mode != kPsPicked) return false;
  return CtlPick(word, g);
#endif
}
// The frame's bracket cap: the ramp (the launch's first kPsRampFrames PS frames read) or the census cap.
inline uint32_t PsCap(uint64_t ps_frames_read, uint32_t census_cap) {
#if OCC_PS_MUTANT == 12
  (void)ps_frames_read;
  return census_cap;  // MUTANT 12: no ramp
#else
  return ps_frames_read < kPsRampFrames ? std::min<uint32_t>(census_cap, kPsRampDraws) : census_cap;
#endif
}

// The renderer's one-shot to the stereo layer (OccPsNext before OccArm; OccArm takes it at entry, armed or refused):
// the frame's PS pools, mode, bracket cap, or a refusal (the census frame is then not armed: no occlusion data in a PS
// lap).
template <typename Pool>
struct PsNext {
  Pool census{}, ctl{};
  uint32_t mode = 0, cap = 0;
  bool refuse = false;
  PsNext Take() {
    const PsNext out = *this;
#if OCC_PS_MUTANT != 13
    *this = PsNext{};  // (MUTANT 13: never cleared - the next frame would arm with it)
#endif
    return out;
  }
};

// The refusals of a PS frame (counted per sample frame that asked for PS).
enum : uint32_t {
  kPrFeat = 0,     // the device did not enable pipelineStatisticsQuery (launch --gta4_quest_nd_stats_feature=true)
  kPrStats = 1,    // gta4_quest_nd_stats != 0 (its PS queries would nest ours)
  kPrPool = 2,     // a PS pool could not be created
  kPrPrecise = 3,  // gta4_quest_occ_truth_precise asked on a PS frame (not refused: no flag on PS queries; counted)
  kPrCount = 4
};

// The 5-s window of the PS census (the 'occ-truth ps v=1' line).
struct PsWindow {
  uint32_t mode = 0;     // the last PS frame's mode
  bool mix = false;      // the mode changed inside the window (an occlusion frame next to PS ones: f_oq at the line)
  uint64_t f_ps = 0, f_oq = 0, ramp = 0;
  uint64_t ref[kPrCount] = {};
  uint64_t d_n = 0, d_lost = 0, d_insane = 0;
  uint64_t e_n = 0, e_fs = 0, e_any = 0, e_lost = 0;
  uint64_t t_n = 0, t_fs = 0, t_lost = 0, t_insane = 0;
  uint64_t pos_fe = 0, pos_zero = 0, bal_n = 0, bal_imbal = 0;
  uint64_t fh[kPsFhBins] = {}, fhu = 0;
  uint64_t skip = 0, over = 0;
  uint64_t sum[kPsCounters + 1] = {};  // indices, then the six counters (answered taped census eyes)

  bool Any() const {
    uint64_t r = 0;
    for (const uint64_t x : ref) r += x;
    return f_ps || r;
  }
  void NoteOq() { ++f_oq; }
  void NoteRefused(uint32_t why) {
    if (why < kPrCount) ++ref[why];
  }
  // One read PS census frame: draws [n], ans [2n] (the census pool's results), whole-eye, ramp, the stereo counters.
  void AddCensus(uint32_t frame_mode, bool whole, bool ramp_frame, const Draw* draws, uint32_t n, const PsAnswer* ans,
                 uint64_t frame_skip, uint64_t frame_over) {
#if OCC_PS_MUTANT != 10
    if (f_ps && frame_mode != mode) mix = true;  // (MUTANT 10: not flagged)
#endif
    mode = frame_mode;
    ++f_ps;
    if (ramp_frame) ++ramp;
    skip += frame_skip, over += frame_over;
    uint64_t sl = 0, sr = 0, bl = 0, br = 0;
    uint32_t nt = 0, nb = 0, tw = 0, th = 0;
    for (uint32_t k = 0; k < n; ++k) {
      const Draw& d = draws[k];
      PsEye el, er;
      PsEyes(d.mode, ans[2 * k], ans[2 * k + 1], &el, &er);
      const uint64_t count = d.indices;
      for (const PsEye* e : {&el, &er}) {
        if (!e->asked) continue;
        ++d_n;
        if (!e->avail) {
          ++d_lost;
          continue;
        }
        if (PsInsane(e->c, count)) ++d_insane;
      }
      if (d.mode != kModeTaped || !el.avail || !er.avail) continue;
      ++nt;
      sum[0] += 2 * count;
      for (uint32_t c = 0; c < kPsCounters; ++c) sum[c + 1] += el.c[c] + er.c[c];
      sl += el.c[kPcFs], sr += er.c[kPcFs];
      if (!tw && d.sp.tw && d.sp.th) tw = d.sp.tw, th = d.sp.th;
      constexpr uint32_t kOut = kSpFcL | kSpFcR | kSpWinL | kSpWinR | kSpTopL | kSpTopR;
      const bool noted = (d.sp.word & kSpNoted) != 0;
      if (!noted || !(d.sp.word & kOut)) ++nb, bl += el.c[kPcFs], br += er.c[kPcFs];
    }
    if (!whole || nt < kPsPosMinDraws) return;
    // P1 / P2 per eye
    for (const uint64_t s : {sl, sr}) {
      ++pos_fe;
#if OCC_PS_MUTANT != 7
      if (!s) ++pos_zero;  // (MUTANT 7: not counted)
#endif
      if (frame_mode != kPsFull) continue;  // (P2 only where every draw has a bracket)
      if (!tw || !th) {
        ++fhu;
        continue;
      }
      ++fh[PsFhBin(double(s) / (double(tw) * double(th)))];
    }
    // P3
    if (nb >= kPsPosMinDraws && std::max(bl, br) >= kPsBalMinFs) {
      ++bal_n;
#if OCC_PS_MUTANT != 8
      if (std::max(bl, br) > kPsBalMax * std::min(bl, br)) ++bal_imbal;  // (MUTANT 8: not checked)
#endif
    }
  }
  // The frame's controls: recs [count], cans [2 count] (the PS control pool's results), the census draws (twin bounds).
  void AddCtl(const CtlRec* recs, uint32_t count, const PsAnswer* cans, const Draw* draws, uint32_t ndraws) {
    for (uint32_t j = 0; j < count; ++j) {
      const CtlRec& c = recs[j];
      PsEye el, er;
      PsEyes(c.mode, cans[2 * j], cans[2 * j + 1], &el, &er);
      const uint64_t bound_count = c.draw < ndraws ? draws[c.draw].indices : 0;
      for (const PsEye* e : {&el, &er}) {
        if (!e->asked) continue;
        if (c.kind == kCkTwin) {
          ++t_n;
          if (!e->avail) {
            ++t_lost;
            continue;
          }
          if (e->c[kPcFs]) ++t_fs;
          if (PsInsane(e->c, bound_count)) ++t_insane;
        } else {
          ++e_n;
          if (!e->avail) {
            ++e_lost;
            continue;
          }
          if (e->c[kPcFs]) ++e_fs;
          if (PsAny(e->c)) ++e_any;
        }
      }
    }
  }
};

// 'occ-truth ps v=1 mode=M mix=0|1 feat=0|1 f=ps,oq ramp=R ref=feat,stats,pool,precise d=n,lost,insane
//  e=n,fs,any,lost t=n,fs,lost,insane pos=fe,zero,bal,imbal fh=b0,..,b6 fhu=U skip=S over=O sum=idx,iav,iap,vs,cin,cout,fs'
inline std::string FormatPsLine(const PsWindow& w, bool feature) {
  using ull = unsigned long long;
  char b[640];
  const bool mix = w.mix || (w.f_ps && w.f_oq);
  std::snprintf(b, sizeof(b),
                "occ-truth ps v=1 mode=%u mix=%u feat=%u f=%llu,%llu ramp=%llu ref=%llu,%llu,%llu,%llu "
                "d=%llu,%llu,%llu e=%llu,%llu,%llu,%llu t=%llu,%llu,%llu,%llu pos=%llu,%llu,%llu,%llu "
                "fh=%llu,%llu,%llu,%llu,%llu,%llu,%llu fhu=%llu skip=%llu over=%llu "
                "sum=%llu,%llu,%llu,%llu,%llu,%llu,%llu",
                w.mode, mix ? 1u : 0u, feature ? 1u : 0u, ull(w.f_ps), ull(w.f_oq), ull(w.ramp), ull(w.ref[kPrFeat]),
                ull(w.ref[kPrStats]), ull(w.ref[kPrPool]), ull(w.ref[kPrPrecise]), ull(w.d_n), ull(w.d_lost),
                ull(w.d_insane), ull(w.e_n), ull(w.e_fs),
#if OCC_PS_MUTANT == 14
                ull(w.e_fs),  // MUTANT 14: any lost
#else
                ull(w.e_any),
#endif
                ull(w.e_lost), ull(w.t_n), ull(w.t_fs), ull(w.t_lost), ull(w.t_insane), ull(w.pos_fe),
                ull(w.pos_zero), ull(w.bal_n), ull(w.bal_imbal), ull(w.fh[0]), ull(w.fh[1]), ull(w.fh[2]),
                ull(w.fh[3]), ull(w.fh[4]), ull(w.fh[5]), ull(w.fh[6]), ull(w.fhu), ull(w.skip), ull(w.over),
                ull(w.sum[0]), ull(w.sum[1]), ull(w.sum[2]), ull(w.sum[3]), ull(w.sum[4]), ull(w.sum[5]),
                ull(w.sum[6]));
  return b;
}

}  // namespace quest_occ
