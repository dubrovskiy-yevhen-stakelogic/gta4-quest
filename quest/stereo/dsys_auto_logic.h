// DSYS M1 AUTO: the pure online chooser of M1's binning mode for gta4_quest_dsys bit 0x20 (with bit 2). Only std, no
// Vulkan, no allocation, no locks: one Controller lives on the recorder thread (stereo_tape.cpp ndsys::dst). Host test:
// quest/stereo/tests/dsys_auto_tests.cpp (run_dsys_auto_tests.sh).
//
// Why (ABBA /16, dsys 15 vs 13, 6 cycles each, per-region GPU scopes, Quest 3): M1 (the deferred lighting pass, 1 x
// RGBA16F + D32S8, colour CLEAR) in Direct instead of binning costs
//   static night street x97:      -1.294 +- 0.009 ms/frame (M1 6.23; ~80 draws/eye, ~2.8 ms/eye binning)  Direct wins;
//   the turn (driving, worst):    +0.125 +- 0.020 ms/frame (M1 8.34; ~113 draws/eye, ~4.1 ms/eye binning) binning wins.
// Neither fixed choice is right and the draw count alone does not separate them (2 points), so the choice is measured
// online on the M1 lane's own timed samples (the DSYS trip's BOTTOM_OF_PIPE pair around the left M1 scopes).
//
// The controller sees one call per M1 EXECUTION (a recorded frame with >= 1 taken M1 scope; all its M1 scopes of the
// frame use the same mode) and the judged samples, which come back kLag frames later tagged with the mode the
// execution actually used (the left geom draw recorded = Direct, else binning):
//   Pick(sampled) -> Direct?  `sampled`: the trip's guard will time this execution (Guard::WouldSample).
//   Feed(direct, ns)          one judged sample (the left M1 scopes' summed GPU ns of one execution).
//   Lost(direct)              a sampled execution without a judged sum (not ready / invalid / partial).
// FeedJudged (below) applies the tag rule: a scope GeomLeft refused (pick-independent reasons) is neutral; samples of
// an execution before the current explore started are stale (dropped, finding 7 of the).
// Phases:
//   WAIT    re-explore wanted; the incumbent runs until the share budget allows an explore (at once at the start).
//   EXPLORE only the SAMPLED executions probe, strictly alternating challenger / incumbent (so the incumbent's
//           samples keep the trip's M1 lane judged even when the challenger's are all lost: no stall trip caused by
//           the chooser); every unsampled execution keeps the incumbent, so the losing mode runs on at most the probe
//           frames. Done when both modes have k judged samples -> DECIDE. Gives up (abort: incumbent kept, one base
//           hold, drift reference = this explore's incumbent median or none) after probe_budget probes without k + k
//           (lost samples: 50 % loss still completes).
//   DECIDE  medians (robust to one spike in 7); margin = max(rel_margin x binning median, abs_margin); Direct's
//           median counts + direct_outside_ns (its cost outside the timed M1 scope). Binning -> Direct only if Direct's
//           is cheaper by >= margin; an incumbent Direct stays while it is cheaper by >= keep x margin (hysteresis).
//           Ties go to binning (stock, less DRAM traffic). A WEAK verdict against the incumbent is only a CANDIDATE: a
//           second, fresh explore right after it (`confirm`) must give the same verdict before the pick flips (two
//           independent noisy verdicts at the margin rarely agree: no flapping);
//           a rejected candidate holds the incumbent with the base hold. A STRONG verdict flips at once: Direct cheaper
//           by >= strong x margin (from binning), or Direct dearer by >= margin (from Direct) - far from the
//           thresholds, where noise cannot produce it (x97: Direct cheaper by ~0.6 ms = 7 margins).
//   HOLD    hold_execs executions (doubled on each unchanged pick, up to << hold_max_shift); the incumbent's samples
//           keep coming (every trip sample is in the incumbent mode) into a running median of `window`; after
//           drift_min_execs executions a window median that moved by > max(drift_rel x ref, drift_abs) from the
//           decision's median (scene change, either way) ends the hold early (drift: back to WAIT, hold multiplier
//           reset). The hold's end -> WAIT.
// Share bound (a token bucket, tested on every rig frame): + share per execution, - 1 per challenger probe, saved-up
// allowance capped at bank_bursts x burst; an explore starts only with >= burst = probe_budget / 2 tokens (its
// challenger probes at most), so tokens never go negative: other-mode probes <= share x executions + burst overall and
// <= share x W + bank in any window of W executions (a storm after a long stable period cannot explore at 15-20 %).
// Safety: the chooser never decides alone what the GPU may spend - the trip judges both modes' M1 samples, and with
// the chooser on (Guard::mode_lanes) also per mode, so the probed mode's soft strikes count although the modes alternate.
#pragma once

#include <cstdint>
#include <cstdio>

#include "dsys_logic.h"

namespace quest_dsys_auto {

struct Params {
  uint32_t k = 7;                     // judged samples of EACH mode before a decision (odd: a true median)
  uint32_t probe_budget = 42;         // probe executions of one explore (both modes) before it aborts (6 k)
  uint64_t hold_execs = 144;          // M1 executions held after a decision (~4 s at 36 fps)
  uint32_t hold_max_shift = 2;        // each unchanged pick doubles the hold, up to x4 (~16 s)
  uint32_t rel_margin_permille = 30;  // Direct must be cheaper by >= 3 % of the binning median ...
  uint64_t abs_margin_ns = 50000;     // ... and by >= 0.05 ms (per eye: the left M1 scopes of one execution) ...
  uint64_t direct_outside_ns = 90000;  // ... ON TOP of Direct's cost outside the M1 scope (ABBA TOTAL - M1 = +0.237
                                       // ms/frame at x97, +0.113 at the turn = 0.06-0.12 per eye; the timed M1 scopes
                                       // cannot see it): Direct's median counts + 0.09 ms
  uint32_t keep_permille = 500;       // an incumbent Direct stays while it is cheaper by >= half that margin
  uint32_t window = 5;                // HOLD: running median over the incumbent's latest 5 samples
  uint64_t drift_min_execs = 36;      // HOLD: no drift exit in the first ~1 s after a decision
  uint32_t drift_rel_permille = 200;  // HOLD: drift = the window median moved by > 20 % of the decision's median ...
  uint64_t drift_abs_ns = 300000;     // ... and by > 0.3 ms
  uint32_t share_permille = 50;       // "other"-mode probe executions <= 5 % of all executions + burst
  uint32_t bank_bursts = 2;           // the unused allowance saved up is capped at 2 bursts (finding 6)
  bool confirm = true;                // a weak flip needs a second agreeing explore
  uint32_t strong_permille = 2000;    // binning -> Direct at once when Direct is cheaper by >= 2 margins
};

constexpr uint32_t kMaxKeep = 16;    // explore samples kept per mode (later ones are counted, not stored)
constexpr uint32_t kMaxWindow = 16;  // the HOLD window's capacity (Params::window is clamped to it)

enum class Phase : uint32_t { kWait = 0, kExplore, kHold };
inline const char* PhaseName(Phase p) {
  return p == Phase::kExplore ? "explore" : p == Phase::kHold ? "hold" : "wait";
}

// The median of n (<= kMaxKeep) values without touching them (even n: the mean of the two middle ones); 0 for n = 0.
inline uint64_t Median(const uint64_t* v, uint32_t n) {
  if (!n) return 0;
  if (n > kMaxKeep) n = kMaxKeep;
  uint64_t t[kMaxKeep];
  for (uint32_t i = 0; i < n; ++i) {
    uint64_t x = v[i];
    uint32_t j = i;
    for (; j > 0 && t[j - 1] > x; --j) t[j] = t[j - 1];
    t[j] = x;
  }
  return (n & 1u) ? t[n / 2] : (t[n / 2 - 1] + t[n / 2]) / 2;
}

struct Controller {
  Params p;
  Phase phase = Phase::kWait;
  bool pick_direct = false;  // the incumbent (stock binning at the start)
  // EXPLORE ([0] binning, [1] Direct)
  uint64_t ex_ns[2][kMaxKeep] = {};
  uint32_t ex_n[2] = {};      // judged samples of this explore (stored up to kMaxKeep)
  uint32_t probes = 0;        // probe executions of this explore
  uint32_t ch_probes = 0;     // of them in the challenger (non-incumbent) mode
  // HOLD
  uint64_t hold_left = 0, since_decision = 0;
  uint64_t ref_ns = 0;  // the incumbent's median at the decision / abort (0: none known - no drift exit)
  uint64_t win[kMaxWindow] = {};
  uint32_t win_n = 0, win_pos = 0;
  uint32_t stable = 0;  // unchanged picks in a row (the hold multiplier's exponent, capped)
  bool candidate = false;  // the latest verdict went against the incumbent: the next explore confirms or rejects it
  // one Pick per execution (PickFrame caches the frame's pick for its later M1 scopes)
  uint64_t frame_tag = ~0ull;
  bool frame_pick = false;
  uint64_t explore_frame = 0;  // the frame this explore started (samples of earlier frames are stale for it)
  // the exploration allowance in 1/1000 probes: + share_permille per execution, - 1000 per challenger probe, capped
  // at bank_bursts x burst; an explore starts with >= one burst. INT64_MIN: not yet filled (one burst at the start).
  int64_t tokens_milli = INT64_MIN;
  // stats (since the reset)
  uint64_t execs = 0;          // M1 executions (Pick calls)
  uint64_t mode_execs[2] = {};  // executions per mode
  uint64_t other_execs = 0;    // probe executions in the non-incumbent mode (the exploration overhead)
  uint64_t fed[2] = {}, lost[2] = {}, late = 0, lost_untagged = 0;
  uint64_t refused = 0;  // samples whose every timed scope asked for Direct and was refused by GeomLeft (not fed)
  uint64_t stale = 0;    // samples of an execution before the explore started (not fed to it)
  uint64_t explores = 0, decisions = 0, flips = 0, drifts = 0, aborts = 0, candidates = 0, rejected = 0;
  uint64_t med_ns[2] = {};  // the medians of the latest decision
  uint64_t cur_ns = 0;      // the latest HOLD window median (0: window not full)

  void Reset() {
    Controller fresh;
    fresh.p = p;
    *this = fresh;
  }
  uint32_t Window() const { return p.window < 1 ? 1u : p.window > kMaxWindow ? kMaxWindow : p.window; }
  // The challenger probes of one explore at most (strict alternation, challenger first) = the share bound's burst.
  uint64_t Burst() const { return (uint64_t(p.probe_budget) + 1) / 2; }
  // The saved-up allowance's cap (probes).
  uint64_t Bank() const { return uint64_t(p.bank_bursts < 1 ? 1 : p.bank_bursts) * Burst(); }
  // The exploration allowance now (whole probes).
  int64_t Credit() const { return tokens_milli == INT64_MIN ? int64_t(Burst()) : tokens_milli / 1000; }

  // One M1 execution (its first taken scope). True: Direct (the geom draw), false: binning (stock).
  bool Pick(bool sampled) {
    ++execs;
    if (tokens_milli == INT64_MIN) tokens_milli = int64_t(Burst()) * 1000;
    tokens_milli += p.share_permille;
    if (tokens_milli > int64_t(Bank()) * 1000) tokens_milli = int64_t(Bank()) * 1000;
    if (phase == Phase::kHold) {
      ++since_decision;
      if (hold_left) --hold_left;
      if (!hold_left) phase = Phase::kWait;
    }
    if (phase == Phase::kWait && tokens_milli >= int64_t(Burst()) * 1000) StartExplore();
    bool d = pick_direct;
    if (phase == Phase::kExplore && sampled) {
      if (probes >= p.probe_budget) {
        Abort();
      } else {
        d = (probes & 1u) ? pick_direct : !pick_direct;  // alternate, challenger first
        ++probes;
        if (d != pick_direct) {
          ++ch_probes;
          ++other_execs;
          tokens_milli -= 1000;
        }
      }
    }
    ++mode_execs[d ? 1 : 0];
    return d;
  }
  // The begin gate's form: one Pick per recorded frame `frame`, its later M1 scopes repeat it.
  bool PickFrame(uint64_t frame, bool sampled) {
    if (frame == frame_tag) return frame_pick;
    frame_tag = frame;
    frame_pick = Pick(sampled);
    return frame_pick;
  }

  // One judged sample of an execution that ran `direct`; `frame` its recorded frame (~0: unknown, taken as fresh).
  void Feed(bool direct, uint64_t ns, uint64_t frame = ~0ull) {
    const uint32_t m = direct ? 1u : 0u;
    if (!ns) {  // (a 0 ns M1 is no measurement)
      ++lost[m];
      return;
    }
    if (phase == Phase::kExplore && frame != ~0ull && frame < explore_frame) {  // (finding 7: older than the explore)
      ++stale;
      return;
    }
    ++fed[m];
    if (phase == Phase::kExplore) {
      if (ex_n[m] < kMaxKeep) ex_ns[m][ex_n[m]] = ns;
      if (ex_n[m] < ~0u) ++ex_n[m];
      if (ex_n[0] >= p.k && ex_n[1] >= p.k) Decide();
      return;
    }
    if (direct != pick_direct) {  // a probe's result after the decision / abort: not the incumbent's
      ++late;
      return;
    }
    if (phase != Phase::kHold) return;
    const uint32_t w = Window();
    win[win_pos] = ns;
    win_pos = (win_pos + 1) % w;
    if (win_n < w) ++win_n;
    if (win_n < w) return;
    cur_ns = Median(win, w);
    if (since_decision < p.drift_min_execs || !ref_ns) return;  // (no reference after an abort without samples)
    const uint64_t diff = cur_ns > ref_ns ? cur_ns - ref_ns : ref_ns - cur_ns;
    const uint64_t rel = ref_ns * p.drift_rel_permille / 1000;
    if (diff > rel && diff > p.drift_abs_ns) {
      ++drifts;
      stable = 0;
      phase = Phase::kWait;
      hold_left = 0;
    }
  }
  void Lost(bool direct) { ++lost[direct ? 1 : 0]; }
  void LostUntagged() { ++lost_untagged; }  // (a mixed sample: scopes of both modes in one execution)
  void Refused() { ++refused; }

  // The decision rule alone (pure; Decide applies it): Direct?
  // Direct's median counts + direct_outside_ns (its cost outside the timed M1 scopes).
  static uint64_t Margin(const Params& p, uint64_t bin_ns) {
    uint64_t margin = bin_ns * p.rel_margin_permille / 1000;
    return margin < p.abs_margin_ns ? p.abs_margin_ns : margin;
  }
  static bool Rule(const Params& p, bool incumbent_direct, uint64_t bin_ns, uint64_t dir_ns) {
    uint64_t margin = Margin(p, bin_ns);
    if (incumbent_direct) margin = margin * p.keep_permille / 1000;
    return bin_ns >= dir_ns + p.direct_outside_ns + margin;
  }

  // A verdict far enough from the thresholds to flip without a confirming explore.
  static bool Strong(const Params& p, bool incumbent_direct, uint64_t bin_ns, uint64_t dir_ns) {
    const uint64_t margin = Margin(p, bin_ns), eff = dir_ns + p.direct_outside_ns;
    if (incumbent_direct) return eff >= bin_ns + margin;  // Direct (with its outside cost) dearer by a full margin
    return bin_ns >= eff + margin * p.strong_permille / 1000;
  }

  // The explore share so far (other-mode probe executions / executions).
  double ExploreShare() const { return execs ? double(other_execs) / double(execs) : 0.0; }

  // The 5 s log body: "state=... pick=... direct_ms=... bin_ms=... cur_ms=... flips=... explore_share=...".
  int Format(char* buf, unsigned long n) const { return FormatTrip(buf, n, nullptr); }
  // After the DSYS trip AtBeginDsys returns at kDsTripped before AutoM1Direct: Pick is never called again, every M1
  // scope runs stock binning and the chooser's state is frozen. With `trip` set the line says so - "state=tripped
  // pick=bin reason=<lane>/<why>/<ms>ms[/<mode>][/lower] frozen=<phase>/<pick> " - followed by the frozen statistics
  // (the same fields as Format from direct_ms= on); one state= / pick= per line.
  struct TripNote {
    const char* lane = "-";   // quest_dsys::LaneName of the tripping lane ("-": no lane, e.g. no timestamp support)
    const char* why = "none";  // quest_dsys::Guard::WhyName (hard / soft / stall / partial) or "no_timestamps"
    double ms = 0.0;           // the tripping sample (0: stall / none)
    uint32_t mode = 2;         // 0 binning / 1 Direct samples (a per-mode trip of M1 AUTO), 2 the lane's combined trip
    bool lower = false;        // the sample was the lower bound of an incomplete sum
  };
  int FormatTrip(char* buf, unsigned long n, const TripNote* trip) const {
    int k;
    if (trip)
      k = std::snprintf(buf, n, "state=tripped pick=bin reason=%s/%s/%.2fms%s%s frozen=%s/%s ", trip->lane, trip->why,
                        trip->ms, trip->mode == 1 ? "/direct" : trip->mode == 0 ? "/binning" : "",
                        trip->lower ? "/lower" : "", PhaseName(phase), pick_direct ? "direct" : "bin");
    else
      k = std::snprintf(buf, n, "state=%s pick=%s ", PhaseName(phase), pick_direct ? "direct" : "bin");
    if (k < 0 || (unsigned long)k >= n) return k;
    const int rest = FormatStats(buf + k, n - (unsigned long)k);
    return rest < 0 ? rest : k + rest;
  }
  // The statistics part of the 5 s line (from direct_ms= on).
  int FormatStats(char* buf, unsigned long n) const {
    return std::snprintf(
        buf, n,
        "direct_ms=%.3f bin_ms=%.3f cur_ms=%.3f flips=%llu explore_share=%.4f decisions=%llu "
        "explores=%llu candidates=%llu rejected=%llu drifts=%llu aborts=%llu execs=%llu direct_execs=%llu "
        "fed=%llu/%llu lost=%llu/%llu mixed=%llu refused=%llu stale=%llu late=%llu hold_left=%llu ex=%u/%u "
        "credit=%lld",
        med_ns[1] * 1e-6, med_ns[0] * 1e-6, cur_ns * 1e-6,
        (unsigned long long)flips, ExploreShare(), (unsigned long long)decisions, (unsigned long long)explores,
        (unsigned long long)candidates, (unsigned long long)rejected, (unsigned long long)drifts,
        (unsigned long long)aborts, (unsigned long long)execs,
        (unsigned long long)mode_execs[1], (unsigned long long)fed[1], (unsigned long long)fed[0],
        (unsigned long long)lost[1], (unsigned long long)lost[0], (unsigned long long)lost_untagged,
        (unsigned long long)refused, (unsigned long long)stale, (unsigned long long)late,
        (unsigned long long)hold_left, ex_n[1], ex_n[0], (long long)Credit());
  }

 private:
  void StartExplore() {
    phase = Phase::kExplore;
    explore_frame = frame_tag == ~0ull ? 0 : frame_tag;
    ex_n[0] = ex_n[1] = 0;
    probes = ch_probes = 0;
    ++explores;
  }
  void EnterHold(uint64_t execs_to_hold) {
    phase = Phase::kHold;
    hold_left = execs_to_hold ? execs_to_hold : 1;
    since_decision = 0;
    win_n = win_pos = 0;
    cur_ns = 0;
  }
  void Abort() {
    ++aborts;
    stable = 0;
    candidate = false;
    const uint32_t m = pick_direct ? 1u : 0u;  // (finding 3: the drift reference = this explore's incumbent median,
    const uint64_t ref = Median(ex_ns[m], ex_n[m]);  // or none - never a stale or 0 one)
    EnterHold(p.hold_execs);
    ref_ns = ref;
  }
  void Decide() {
    const uint64_t mb = Median(ex_ns[0], ex_n[0]), md = Median(ex_ns[1], ex_n[1]);
    const bool d = Rule(p, pick_direct, mb, md);
    med_ns[0] = mb;
    med_ns[1] = md;
    ++decisions;
    if (d != pick_direct && p.confirm && !candidate && !Strong(p, pick_direct, mb, md)) {  // weak: confirm first
      candidate = true;
      ++candidates;
      phase = Phase::kWait;
      hold_left = 0;
      return;
    }
    const bool was_candidate = candidate;
    candidate = false;
    if (d != pick_direct) {
      ++flips;
      stable = 0;
    } else if (was_candidate) {
      ++rejected;
      stable = 0;
    } else if (stable < p.hold_max_shift) {
      ++stable;
    }
    pick_direct = d;
    ref_ns = d ? md : mb;
    const uint32_t sh = stable < 16 ? stable : 16;
    EnterHold(p.hold_execs << sh);
  }
};

// The M1 lane of one collected trip slot into the chooser, right after guard.Judge(rec, ...) (its judged_mask /
// judged_ns are that call's), tagged by how its timed scopes ran (set at each closing stamp):
//   direct (>= 1 scope took the geom draw; refused scopes beside it are neutral)  -> a Direct sample;
//   binned (binning by the pick)                                                  -> a binning sample;
//   refused only (Direct asked, every scope refused: it all ran binning, but not by the pick) -> Refused, not fed;
//   direct + binned / binned + refused / none (never closed)                     -> LostUntagged, not fed.
// Rule: GeomLeft refuses for reasons independent of the pick (< kMinDraws draws, no viewport, unbound pipeline,
// hold), so such a scope runs binning under either pick and costs the same in both modes' sums: it is neutral and
// must not turn a Direct execution into a "mixed" one (else a frame with one small M1 scope could keep Direct from
// ever getting k samples). Judged -> Feed (with the sample's frame: stale ones are dropped); sampled but not judged
// -> Lost. stereo_tape.cpp ndsys::dst::Collect calls it (via FeedAuto).
inline void FeedJudged(Controller& c, const quest_dsys::Sample& rec, const quest_dsys::Guard& g) {
  const uint32_t bit = 1u << quest_dsys::kLaneM1;
  if (!(rec.mask & bit)) return;
  const bool dir = (rec.direct & bit) != 0, bin = (rec.binned & bit) != 0, ref = (rec.refused & bit) != 0;
  if (!dir && !bin && ref) {
    c.Refused();
    return;
  }
  if (dir == bin || (bin && ref)) {
    c.LostUntagged();
  } else if (g.judged_mask & bit) {
    c.Feed(dir, g.judged_ns[quest_dsys::kLaneM1], rec.frame);
  } else {
    c.Lost(dir);
  }
}

}  // namespace quest_dsys_auto
