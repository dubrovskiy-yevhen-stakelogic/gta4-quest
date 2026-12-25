// Spread one sun- atlas redraw's caster draws over two frames, the former "mode 5" of the sun stagger narrowed to what
// is exact with the held basis: an AGE redraw (the held atlas only got too old; the basis, the sun and the view are the
// ones it was drawn with) draws the cascades of subset A on its frame and the rest B on the next frame, which T-hold
// would have held. No single frame then carries the whole +~1880 commands (.5: the recorder / title p90 sit in the
// redraw frames). Pure logic, standard library only (+ m28_thold.h's Record); host test
// quest/m28/tests/sst_spread_tests.cpp.
//
// What is built: the planner below and its DRY RUN on the title (gta4_quest_sun_stagger_spread 1, gta4_sun_stagger.inc):
// it runs on the real T-hold decisions and the real per-cascade caster draws of every redraw frame, and prints what the
// spread would have done (`sstg-spread` line): redraws by cause, spreadable ones, pairs completed / cancelled, the real
// and the would-be caster draws per frame (p50 / p90 / max), the split balance. It changes nothing.
//
// What is NOT built (live spread, value 2 reserved): drawing only subset A needs (1) the atlas depth of A's wedges reset
// while B's are kept -- the two sun clear DLCs clear the whole atlas, and the exact per-wedge reset (U1: a pass with
// stencil EQUAL 7F after mark k, or the mark triangle with depth write, at the depth the host clears to) waits on U3 (the
// value the host actually clears d0 to is not logged yet); the reset is a new GPU draw the recorder executes (C-1's
// files); (2) the continuation frame recorded as a redraw part (a record flag the recorder's RecMachine, hold_leak and
// verify accept) with T-hold's gate and T3 dropping / skipping only A's cascades. Without (1) the B-less wedges would be
// cleared (no shadow there for a frame) or, with the clear's depth flag dropped, keep the old depth (a moved caster's
// shadow stays as a ghost until the next full redraw). Neither is acceptable by default.
//
// Picture effect of the live spread (when built, a look item, never a default): the casters of subset B are drawn one
// frame later than A's (one frame = ~28-36 ms at 28-36 fps) on age redraws only; with the relaxed T-hold (cap 110 / 140
// ms) a wedge of B then shows casters up to cap + 1 frame old (~145-175 ms) instead of cap. Static scenery is identical
// ONLY while the sun-stagger basis is held (FrameIn::basis_held: gta4_quest_sun_stagger on, not refused, a valid
// non-pass-through basis); without it the cascade basis follows the camera, which under the relaxed T-hold (e) may have
// moved metres since the redraw (move_m 1e9), so such an age redraw is drawn in full. Moving cars / peds in B's wedges
// lag their shadow by one more frame on those redraws; a moving caster that spans an A / B cascade boundary shows its
// new shadow in A's wedge and its old one in B's for that one frame (a seam). Cascade 0 (the nearest: the player, the
// player's car) is always in A, so the nearest shadows are never late. Both eyes read the one atlas: no difference
// between the eyes. Re-centre (basis), sun, view-turn, move, force and first redraws are never spread (they redraw in
// full).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "m28/m28_thold.h"

namespace quest_ssp {

inline constexpr uint32_t kCascades = 4;  // the sun pass's loop 0..4 (U2), cascade k = mark wedge k
inline constexpr uint32_t kAll = (1u << kCascades) - 1u;
enum Mode : uint32_t { kModeOff = 0, kModeDry = 1 };  // (2: live spread, not built -- see above)

// Why T-hold redrew (classified from this redraw record against the previous redraw record, in the order).
enum Cause : uint8_t {
  kCauseFirst = 0,  // no previous redraw known (or the owner's state was reset: kFlagFresh)
  kCauseForce,      // the recorder's force serial (kFlagForce)
  kCauseBasis,      // the held basis changed (sun stagger (c): Record::drive_bits & kDriveBitSst)
  kCauseSun,        // the sun turned more than the record's sun_deg
  kCauseTurn,       // the view turned more than turn_deg
  kCauseMove,       // the camera moved more than move_m (1e9 = off under the relaxed T-hold (e))
  kCauseAge,        // only the age: t - last redraw >= max_ms -> the only SPREADABLE cause
  kCauseOther,      // none of the above (the drive cap, a negative control, ...)
  kCauses,
};
inline const char* CauseName(uint32_t c) {
  static const char* const kNames[] = {"first", "force", "basis", "sun", "turn", "move", "age", "other"};
  return c < kCauses ? kNames[c] : "?";
}

inline float AngleDeg(const float* a, const float* b) {
  const double la = std::sqrt(double(a[0]) * a[0] + double(a[1]) * a[1] + double(a[2]) * a[2]);
  const double lb = std::sqrt(double(b[0]) * b[0] + double(b[1]) * b[1] + double(b[2]) * b[2]);
  if (la < 1e-9 || lb < 1e-9) return 180.0f;  // (M12AngleDeg's rule: a degenerate vector always counts as turned)
  const double c = (double(a[0]) * b[0] + double(a[1]) * b[1] + double(a[2]) * b[2]) / (la * lb);
  return float(std::acos(std::clamp(c, -1.0, 1.0)) * 57.29577951308232);
}

// The previous redraw (the last_* state as the records carry it: position vi[12..14], forward vi[8..10], sun).
struct Ref {
  bool have = false;
  float pos[3] = {}, fwd[3] = {}, sun[3] = {};
  int64_t t_ns = 0;
  void Take(const quest_thold::Record& r) {
    have = true;
    for (int i = 0; i < 3; ++i) {
      pos[i] = r.vi[12 + i];
      fwd[i] = r.vi[8 + i];
      sun[i] = r.sun[i];
    }
    t_ns = r.t_ns;
  }
};
inline Cause ClassifyRedraw(const Ref& prev, const quest_thold::Record& r) {
  if (!prev.have || (r.flags & quest_thold::kFlagFresh)) return kCauseFirst;
  if (r.flags & quest_thold::kFlagForce) return kCauseForce;
  if (r.drive_bits & quest_thold::kDriveBitSst) return kCauseBasis;
  const float sun[3] = {r.sun[0], r.sun[1], r.sun[2]};
  if (AngleDeg(sun, prev.sun) > float(r.sun_deg)) return kCauseSun;
  const float fwd[3] = {r.vi[8], r.vi[9], r.vi[10]};
  if (AngleDeg(fwd, prev.fwd) > float(r.turn_deg)) return kCauseTurn;
  const double dx = double(r.vi[12]) - prev.pos[0], dy = double(r.vi[13]) - prev.pos[1],
               dz = double(r.vi[14]) - prev.pos[2];
  if (std::sqrt(dx * dx + dy * dy + dz * dz) > r.move_m) return kCauseMove;
  if (r.t_ns - prev.t_ns >= int64_t(r.max_ms) * 1000000) return kCauseAge;
  return kCauseOther;
}

inline uint32_t MaskSum(uint32_t mask, const std::array<uint32_t, kCascades>& w) {
  uint32_t s = 0;
  for (uint32_t i = 0; i < kCascades; ++i)
    if (mask & (1u << i)) s += w[i];
  return s;
}
inline uint32_t Popcount(uint32_t m) {
  uint32_t n = 0;
  for (; m; m &= m - 1) ++n;
  return n;
}
// Subset A (always holding cascade 0, B = the rest, both non-empty) that minimises the heavier frame
// max(sum A, sum B) of the weights; ties: the more even cascade count, then the smaller mask. All-zero weights: {0, 1}.
inline uint32_t BalancedSplit(const std::array<uint32_t, kCascades>& w) {
  uint32_t best = 0x3u, best_load = UINT32_MAX, best_even = UINT32_MAX;
  for (uint32_t a = 1; a < kAll; ++a) {
    if (!(a & 1u)) continue;  // (A holds cascade 0: each split once)
    const uint32_t sa = MaskSum(a, w), sb = MaskSum(kAll & ~a, w);
    const uint32_t load = std::max(sa, sb);
    const uint32_t pa = Popcount(a), even = pa > 2 ? pa - 2 : 2 - pa;
    if (load < best_load || (load == best_load && (even < best_even || (even == best_even && a < best)))) {
      best = a;
      best_load = load;
      best_even = even;
    }
  }
  return best;
}

// One title frame as the dry run sees it at the Present (after T-hold's decision).
struct FrameIn {
  uint8_t verdict = 0;  // quest_thold::Verdict of the frame's decision (0: none)
  bool drawn = false;   // a redraw whose casters ran this frame (Decision::drop == kRedraw, not decided late)
  bool neg = false;     // a T-hold / stagger negative control acted on the decision: never spread
  bool late = false;    // the decision was taken at the Present (TholdDecide(true)): no shadow command reached the hooks,
                        // the sun pass did not run this frame -- a hold cannot carry B
  bool basis_held = false;  // the sun-stagger basis is held this frame (SstgT1Before: mode on, not refused, a valid
                            // non-pass-through basis): only then is an age redraw basis-exact and spreadable
  Cause cause = kCauseOther;
  std::array<uint32_t, kCascades> casters{};  // caster draws per cascade that reached the D3D hooks this frame
};
enum Kind : uint8_t {
  kKindNone = 0,     // a plain hold (no casters) or nothing to plan
  kKindFull,         // a redraw drawn in full (not spreadable)
  kKindFirst,        // a spread pair's first frame (draws A)
  kKindCont,         // a spread pair's second frame (draws B; T-hold held it)
  kKindCancelRedraw, // the frame after a first frame redraws itself: the pair is superseded by a full redraw
  kKindCancelOther,  // the frame after a first frame is night / no data / not owned: the live spread would have to
                     // force a full redraw at the next owned decision (a half-new atlas)
  kKindOther,        // not owned / night / no data / no decision: no load known
  kKinds,
};
struct Plan {
  Kind kind = kKindNone;
  uint32_t mask = 0;    // cascades this frame would draw (first: A, cont: B, full: all)
  uint32_t real = 0;    // caster draws this frame really carried (redraw: the sum; hold: 0)
  uint32_t would = 0;   // caster draws this frame would carry with the spread
  bool load_known = false;
  bool age_unheld = false;  // an age redraw drawn in full because the basis was not held (not basis-exact)
};

struct Planner {
  Ref ref;
  bool pending = false;
  uint32_t pending_mask = 0;
  std::array<uint32_t, kCascades> pending_w{};  // B's caster draws as the first frame measured them
  std::array<uint32_t, kCascades> ref_w{};      // the last full redraw's caster draws per cascade (the split's input)
  bool have_ref_w = false;
  // Every decision record of the frame, before Step: a redraw moves the reference (returns its cause); night / no
  // data / not owned forget it (the map is gone or the recorder's own rule decides: the next owned redraw is "first").
  Cause NoteDecision(const quest_thold::Record& r) {
    if (r.verdict == uint8_t(quest_thold::Verdict::kRedraw)) {
      const Cause c = ClassifyRedraw(ref, r);
      ref.Take(r);
      return c;
    }
    if (r.verdict != uint8_t(quest_thold::Verdict::kHold)) ref.have = false;
    return kCauseOther;
  }
  Plan Step(const FrameIn& f) {
    Plan p;
    uint32_t sum = 0;
    for (uint32_t c : f.casters) sum += c;
    const bool redraw = f.verdict == uint8_t(quest_thold::Verdict::kRedraw);
    const bool hold = f.verdict == uint8_t(quest_thold::Verdict::kHold);
    if (redraw && f.drawn) {
      p.load_known = true;
      p.real = sum;
      if (pending) {
        pending = false;
        p.kind = kKindCancelRedraw;
        p.mask = kAll;
        p.would = sum;
      } else if (f.cause == kCauseAge && !f.neg && f.basis_held && have_ref_w) {
        p.kind = kKindFirst;
        p.mask = BalancedSplit(ref_w);
        p.would = MaskSum(p.mask, f.casters);
        pending = true;
        pending_mask = kAll & ~p.mask;
        pending_w = f.casters;
      } else {
        p.kind = kKindFull;
        p.mask = kAll;
        p.would = sum;
        p.age_unheld = f.cause == kCauseAge && !f.basis_held;
      }
      if (sum) {
        ref_w = f.casters;
        have_ref_w = true;
      }
      return p;
    }
    if (hold) {
      p.load_known = true;
      p.real = 0;
      if (pending && !f.neg && !f.late && f.basis_held) {
        pending = false;
        p.kind = kKindCont;
        p.mask = pending_mask;
        p.would = MaskSum(pending_mask, pending_w);
      } else {
        if (pending) {  // (a negative control on the hold, a hold decided late (the sun pass did not run) or a basis no
                        // longer held: the live spread could not draw B here)
          pending = false;
          p.kind = kKindCancelOther;
        }
        p.would = 0;
      }
      return p;
    }
    // night / no data / not owned / no decision / a redraw decided late (no casters ran)
    if (pending) {
      pending = false;
      p.kind = kKindCancelOther;
    } else {
      p.kind = kKindOther;
    }
    return p;
  }
};

// The dry run's window (one `sstg-spread` line).
struct Stats {
  uint64_t frames = 0;
  std::array<uint64_t, kCauses> cause{};
  std::array<uint64_t, kKinds> kind{};
  std::vector<uint32_t> real, would;  // per frame with a known load
  uint64_t redraw_frames = 0, redraw_sum = 0, redraw_max = 0;
  uint64_t first_sum = 0, cont_sum = 0;
  uint64_t age_unheld = 0;  // age redraws drawn in full: the basis was not held
  double balance_sum = 0.0;  // max(A, B) / (A + B) of the first frames (by their own measured draws)
  uint32_t last_split = 0;
  void Note(const FrameIn& f, const Plan& p) {
    ++frames;
    ++kind[p.kind];
    if (f.verdict == uint8_t(quest_thold::Verdict::kRedraw) && f.drawn) ++cause[f.cause < kCauses ? f.cause : kCauseOther];
    if (p.load_known) {
      real.push_back(p.real);
      would.push_back(p.would);
    }
    if (p.real) {
      ++redraw_frames;
      redraw_sum += p.real;
      redraw_max = std::max<uint64_t>(redraw_max, p.real);
    }
    if (p.kind == kKindFirst) {
      first_sum += p.would;
      last_split = p.mask;
      const uint32_t a = p.would, b = p.real - p.would;
      if (a + b) balance_sum += double(std::max(a, b)) / double(a + b);
    }
    if (p.kind == kKindCont) cont_sum += p.would;
    if (p.age_unheld) ++age_unheld;
  }
  static uint32_t Pct(std::vector<uint32_t> v, double q) {  // nearest rank; 0 when empty
    if (v.empty()) return 0;
    size_t rank = size_t((double(v.size()) * q + 99.999999) / 100.0);
    rank = std::clamp<size_t>(rank, 1, v.size());
    std::nth_element(v.begin(), v.begin() + std::ptrdiff_t(rank - 1), v.end());
    return v[rank - 1];
  }
  std::string Line(uint64_t window, uint32_t mode, const std::array<uint32_t, kCascades>& ref_w) const {
    char buf[1024];
    const uint64_t firsts = kind[kKindFirst];
    const uint32_t rmax = real.empty() ? 0 : *std::max_element(real.begin(), real.end());
    const uint32_t wmax = would.empty() ? 0 : *std::max_element(would.begin(), would.end());
    std::snprintf(
        buf, sizeof(buf),
        "w=%llu mode=%u frames=%llu | redraw cause first/force/basis/sun/turn/move/age/other=%llu/%llu/%llu/%llu/%llu/"
        "%llu/%llu/%llu | spread first/cont=%llu/%llu cancel redraw/other=%llu/%llu full=%llu other=%llu | casters/f "
        "real p50/p90/max=%u/%u/%u would p50/p90/max=%u/%u/%u | redraw mean/max=%.0f/%llu first mean=%.0f cont "
        "mean=%.0f balance=%.3f split=0x%X ref_w=%u/%u/%u/%u age_unheld=%llu",
        static_cast<unsigned long long>(window), mode, static_cast<unsigned long long>(frames),
        static_cast<unsigned long long>(cause[kCauseFirst]), static_cast<unsigned long long>(cause[kCauseForce]),
        static_cast<unsigned long long>(cause[kCauseBasis]), static_cast<unsigned long long>(cause[kCauseSun]),
        static_cast<unsigned long long>(cause[kCauseTurn]), static_cast<unsigned long long>(cause[kCauseMove]),
        static_cast<unsigned long long>(cause[kCauseAge]), static_cast<unsigned long long>(cause[kCauseOther]),
        static_cast<unsigned long long>(firsts), static_cast<unsigned long long>(kind[kKindCont]),
        static_cast<unsigned long long>(kind[kKindCancelRedraw]), static_cast<unsigned long long>(kind[kKindCancelOther]),
        static_cast<unsigned long long>(kind[kKindFull]), static_cast<unsigned long long>(kind[kKindOther]),
        Pct(real, 50), Pct(real, 90), rmax, Pct(would, 50), Pct(would, 90), wmax,
        redraw_frames ? double(redraw_sum) / double(redraw_frames) : 0.0, static_cast<unsigned long long>(redraw_max),
        firsts ? double(first_sum) / double(firsts) : 0.0,
        kind[kKindCont] ? double(cont_sum) / double(kind[kKindCont]) : 0.0,
        firsts ? balance_sum / double(firsts) : 0.0, last_split, ref_w[0], ref_w[1], ref_w[2], ref_w[3],
        static_cast<unsigned long long>(age_unheld));
    return buf;
  }
};

}  // namespace quest_ssp
