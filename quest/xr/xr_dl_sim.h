// The deterministic delivery simulator. D0 part: the mechanics D0's host tests check against hand-computed cases
// (xr_dtrace_tests.cpp TestSim); D1 part ("D1 - built"): per-stage jitter, the runtime's PDT phase slips, the in-flight
// latch (an XR-2 that waits its pair's XR-1 on the GPU), the XR-2 latch records (copy busy), take mode 5, the
// submit-chain A, gpu_late, and the summary the 0622 calibration and the D1 predictions read (xr_dl_tests.cpp). std
// only + xr_pace_logic.h (the pacer's take rule PaceChooseSlot, A's rounding PaceRoundAheadNs, PaceHitBucket /
// PaceLockGate are imported, not re-implemented) + xr_dtrace_logic.h (the repeat attribution and BehindNs the parser
// uses) + xr_dl_logic.h (DlGpuLate).
//
// Model ([CHG 2, 5]; times ns, the XR wake of frame j is j * p_xr (+ the PDT phase / noise of D1), its PDT = wake + lead):
//  * one publication per XR frame (lockstep: pair k is located at XR frame k's wake, target = PDT_k + A);
//  * CPU stages per pair (fixed costs; D1: + U[0, jit) each): cam, title, present (the title present waits until the
//    recorder STARTED pair k - title_queue_cap: pace_queue = MaxQueuedTitlePresents, a CPU cap, not GPU frames in
//    flight [F13]); the recorder is serial (start = max(present, previous submit)), submits after rec_cpu; XR-1 is
//    submitted tag_xr1 later (the paint hop);
//  * one GPU, non-preemptive, dispatching at submit boundaries: the game class (recorder frames, XR-1 copies) in ready
//    order; XR-2 (the xr queue, in its submission order) in ready order too, or first at a boundary with xr_priority
//    (SPLIT_HIGH honoured); D1: an XR-2 of an in-flight pick cannot start before its pair's XR-1 ended (the xr1_tl wait);
//  * the take at the wake of XR frame j: a pair is ready when its XR-1 GPU end <= the wake (the fence poll); D1 (dl 1):
//    a pair whose XR-1 was submitted by the wake and is not finished is an in-flight candidate; the take rule is
//    PaceChooseSlot (take_mode); an XR-2 is submitted at the wake when a pair is taken; D1 records > 0: no take while
//    every XR-2 record is pending (copy busy).
//  * the runtime lead is an INPUT (35 or 80 ms) - the simulator never predicts it ([ADD]).
// It does not model the 6-slot ring's overwrite, AppSW or the compositor (gpu_late = XR-2 GPU end > PDT - comp margin).
#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

#include "xr_dl_logic.h"
#include "xr_dtrace_logic.h"
#include "xr_pace_logic.h"

namespace quest_dl {

struct SimConfig {
  int64_t p_xr = 27777778;     // XR period (36 Hz)
  int64_t lead_ns = 35000000;  // runtime lead (input): PDT - wake
  int64_t ahead_ns = 0;        // A; 0 = PaceRoundAheadNs(ahead_req_ns, p_xr, round_up)
  int64_t ahead_req_ns = 0;
  bool ahead_round_up = true;
  int64_t cam_ns = 200000, title_ns = 9000000, present_ns = 17000000;
  int64_t rec_cpu_ns = 20000000;  // recorder: start -> frame submit
  int64_t tag_xr1_ns = 5000000;   // recorder submit -> XR-1 submit
  int64_t rec_gpu_ns = 10000000, xr1_gpu_ns = 1000000, xr2_gpu_ns = 1000000;
  int title_queue_cap = 4;
  bool xr_priority = false;
  int take_mode = kPaceTakeExact;
  int frames = 40;
  // ---- D1 (all 0 / false = D0's model exactly) ----
  uint64_t seed = 1;
  int64_t title_jit_ns = 0, present_jit_ns = 0, rec_cpu_jit_ns = 0, tag_xr1_jit_ns = 0, rec_gpu_jit_ns = 0;  // + U[0, jit)
  double tail_p = 0.0;   // a recorder frame's GPU + U[0, tail_ns) with this probability (the trough)
  int64_t tail_ns = 0;
  double hitch_p = 0.0;  // a recorder frame's CPU + U[0, hitch_ns) with this probability (a CPU hitch: nothing ready)
  int64_t hitch_ns = 0;
  double slip_p = 0.0;   // per XR frame: the runtime's PDT phase toggles between 0 and slip_ns (a 13.9 / 41.7 ms step)
  int64_t slip_ns = 0;
  int64_t pdt_noise_ns = 0;  // + U[-noise, noise] on every wake / PDT (the PDT step jitter)
  // the share of 5 s windows without slips and recorder tails (0622: HELD windows exist, the repeats cluster by scene)
  double quiet_windows = 0.0;
  // the recorder may not start pair k before the game GPU finished pair k - gpu_depth (frames in flight; estimated on
  // the game queue alone, the XR-2 copies' 1 ms ignored); 0: no backpressure (D0)
  int gpu_depth = 0;
  // the lockstep gate (GPU-bound negative control W = 30): the update of pair k waits for the first publication (XR wake)
  // at or after the recorder STARTED pair k - gate_depth, so pairs are game frames and a slow game skips publications
  // (no unbounded backlog); 0: one pair per XR frame (D0)
  int gate_depth = 0;
  int dl = 0;               // 1: the in-flight latch (xr_dl_logic.h DlEligible: submitted, not finished, signalled)
  int records = 0;           // XR-2 latch records (0: unlimited, D0)
  int64_t comp_margin_ns = 0;  // gpu_late: XR-2 GPU end > PDT - comp_margin
};

struct PairTimes {  // CPU + GPU times of pair k
  int64_t pub = 0, target = 0, cam = 0, title = 0, present = 0, rec_start = 0, rec_submit = 0, xr1_submit = 0;
  int64_t rec_gpu_begin = 0, rec_gpu_end = 0, xr1_gpu_begin = 0, xr1_gpu_end = 0;
};

struct FrameOut {
  int64_t wake = 0, pdt = 0;
  int shown = -1;          // pair index shown this frame (-1: repeat)
  uint32_t cause = 0;      // quest_dt::Cause
  int64_t xr2_end_minus_wake = -1;  // -1: no XR-2 this frame
  int64_t behind_ns = 0;   // quest_dt::BehindNs against the recorder interval running at the wake
  int64_t lateness_ns = 0; // PDT - target of the shown pair (> 0: late)
  int64_t pose_to_show_ns = 0;  // PDT - publication of the shown pair
  int pending_at_submit = 0;    // earlier XR-2 not finished at this submit
  bool late = false;
  bool inflight_pick = false;  // the shown pair's XR-1 was not finished at the take (its XR-2 waits it)
  bool gpu_late = false;       // XR-2 GPU end > PDT - comp_margin (any pick; the in-flight ones are the D1 misses)
  bool busy = false;           // every XR-2 record pending: no take
  int hit_bucket = -1;         // PaceHitBucket of the shown pair (-1: none)
  int64_t latch_ns = 0;        // wake - XR-1 GPU end of the shown pair (gpu>latch; < 0: in flight)
  // pace-rules (a): the take's dropped (ready pairs it jumped over, never shown) and a take 6 / 7 FIFO pick
  uint32_t dropped = 0;
  bool fifo = false;
};

struct SimOut {
  int64_t ahead_ns = 0;
  std::vector<PairTimes> pairs;
  std::vector<FrameOut> frames;
};

namespace detail {
struct Job {
  int64_t ready = 0, dur = 0;
  bool xr = false;
  int64_t* begin = nullptr;
  int64_t* end = nullptr;
  bool done = false;
  int dep = -1;  // A job that must END before this one starts (the xr1_tl wait; -1 none)
  int seq = -1;  // A job that must have STARTED before this one (the xr queue's submission order; -1 none)
};
inline bool Startable(const std::vector<Job>& jobs, const Job& j, int64_t* eff) {
  int64_t r = j.ready;
  if (j.dep >= 0) {
    const Job& d = jobs[size_t(j.dep)];
    if (!d.done) return false;
    r = std::max(r, *d.end);
  }
  if (j.seq >= 0) {
    const Job& q = jobs[size_t(j.seq)];
    if (!q.done) return false;
    r = std::max(r, *q.begin);
  }
  *eff = r;
  return true;
}
// The scan window (D1: long runs). Jobs [0, game_n) are pairs {recorder k, XR-1 k} pushed up front: the recorder
// submits are increasing and XR-1 k is submitted after recorder k, so from the first recorder job whose ready time is
// >= limit on, no game job can start before limit. lo / xr_lo: the first not dispatched game / XR-2 job. Index order
// (the tie-break) is kept: the window holds exactly the jobs the full scan could pick.
struct Window {
  size_t game_n = 0, lo = 0, xr_lo = 0;
};
// Dispatch every job whose start would be < limit (non-preemptive, at boundaries).
inline void Advance(std::vector<Job>& jobs, int64_t& gpu_free, int64_t limit, bool xr_priority, Window& w) {
  std::vector<int> cand;
  for (;;) {
    while (w.lo < w.game_n && jobs[w.lo].done) ++w.lo;
    if (w.xr_lo < w.game_n) w.xr_lo = w.game_n;
    while (w.xr_lo < jobs.size() && jobs[w.xr_lo].done) ++w.xr_lo;
    cand.clear();
    for (size_t i = w.lo; i < w.game_n; ++i) {
      if (i % 2 == 0 && jobs[i].ready >= limit) break;  // a recorder job: nothing from here on starts in time
      if (!jobs[i].done) cand.push_back(int(i));
    }
    for (size_t i = w.xr_lo; i < jobs.size(); ++i)
      if (!jobs[i].done) cand.push_back(int(i));
    int64_t earliest = INT64_MAX;
    for (int i : cand) {
      int64_t eff = 0;
      if (Startable(jobs, jobs[size_t(i)], &eff)) earliest = std::min(earliest, eff);
    }
    if (earliest == INT64_MAX) return;
    const int64_t start = std::max(gpu_free, earliest);
    if (start >= limit) return;
    int pick = -1;
    int64_t pick_eff = 0;
    for (int i : cand) {
      const Job& j = jobs[size_t(i)];
      int64_t eff = 0;
      if (j.done || !Startable(jobs, j, &eff) || eff > start) continue;
      if (pick < 0) {
        pick = i;
        pick_eff = eff;
        continue;
      }
      const Job& p = jobs[size_t(pick)];
      if (xr_priority && j.xr != p.xr) {
        if (j.xr) {
          pick = i;
          pick_eff = eff;
        }
        continue;
      }
      if (eff < pick_eff) {
        pick = i;
        pick_eff = eff;
      }
    }
    Job& j = jobs[size_t(pick)];
    *j.begin = start;
    *j.end = start + j.dur;
    gpu_free = *j.end;
    j.done = true;
  }
}
// splitmix64: deterministic per seed, the same draws on every compiler / standard library.
struct Rng {
  uint64_t x;
  uint64_t Next() {
    uint64_t z = (x += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  double U() { return double(Next() >> 11) * (1.0 / 9007199254740992.0); }  // [0, 1)
  int64_t Jit(int64_t span) { return span > 0 ? int64_t(U() * double(span)) : 0; }
};
}  // namespace detail

inline SimOut Simulate(const SimConfig& c) {
  SimOut out;
  out.ahead_ns = c.ahead_ns > 0 ? c.ahead_ns : PaceRoundAheadNs(c.ahead_req_ns, c.p_xr, c.ahead_round_up);
  const int n = c.frames;
  out.pairs.resize(size_t(n));
  out.frames.resize(size_t(n));
  std::vector<int64_t> xr2_begin(size_t(n), 0), xr2_end(size_t(n), 0);
  std::vector<char> has_xr2(size_t(n), 0);
  std::vector<int> xr2_job(size_t(n), -1);
  detail::Rng rng{c.seed};
  // XR wakes (D1: the runtime's PDT phase slips + noise; D0: j * p exactly)
  std::vector<int64_t> wake(size_t(n), 0);
  std::vector<char> quiet(size_t(n), 0);  // the frame lies in a quiet 5 s window (no slip, no recorder tail)
  const int per_window = int((5 * kDlSecNs + c.p_xr / 2) / c.p_xr);
  int64_t phase = 0;
  bool quiet_now = false;
  for (int j = 0; j < n; ++j) {
    if (c.quiet_windows > 0.0 && j % per_window == 0) quiet_now = rng.U() < c.quiet_windows;
    quiet[size_t(j)] = quiet_now ? 1 : 0;
    if (c.slip_p > 0.0 && j > 0 && !quiet_now && rng.U() < c.slip_p) phase = phase ? 0 : c.slip_ns;
    const int64_t noise = c.pdt_noise_ns > 0 ? rng.Jit(2 * c.pdt_noise_ns + 1) - c.pdt_noise_ns : 0;
    wake[size_t(j)] = int64_t(j) * c.p_xr + phase + noise;
  }
  // CPU pipeline (independent of the GPU in this model).
  std::vector<int64_t> rec_gpu(size_t(n), c.rec_gpu_ns);
  std::vector<int64_t> rec_end_est(size_t(n), 0);
  int64_t game_gpu = 0;  // the game queue's GPU clock (backpressure estimate)
  std::vector<int> pub_frame(size_t(n), 0);  // the XR frame that published pair k
  int npairs = n;
  for (int k = 0; k < n; ++k) {
    PairTimes& p = out.pairs[size_t(k)];
    int pf = k;
    if (c.gate_depth > 0) {
      pf = k ? pub_frame[size_t(k - 1)] + 1 : 0;
      const int64_t gate = k >= c.gate_depth ? out.pairs[size_t(k - c.gate_depth)].rec_start : 0;
      while (pf < n && wake[size_t(pf)] < gate) ++pf;
      if (pf >= n) {
        npairs = k;
        break;
      }
    }
    pub_frame[size_t(k)] = pf;
    p.pub = wake[size_t(pf)];
    p.target = p.pub + c.lead_ns + out.ahead_ns;
    p.cam = p.pub + c.cam_ns;
    p.title = p.cam + c.title_ns + rng.Jit(c.title_jit_ns);
    p.present = p.title + c.present_ns + rng.Jit(c.present_jit_ns);
    if (c.title_queue_cap > 0 && k >= c.title_queue_cap)
      p.present = std::max(p.present, out.pairs[size_t(k - c.title_queue_cap)].rec_start);
    p.rec_start = k ? std::max(p.present, out.pairs[size_t(k - 1)].rec_submit) : p.present;
    if (c.gpu_depth > 0 && k >= c.gpu_depth) p.rec_start = std::max(p.rec_start, rec_end_est[size_t(k - c.gpu_depth)]);
    p.rec_submit = p.rec_start + c.rec_cpu_ns + rng.Jit(c.rec_cpu_jit_ns);
    if (c.hitch_p > 0.0 && !quiet[size_t(pf)] && rng.U() < c.hitch_p) p.rec_submit += rng.Jit(c.hitch_ns);
    p.xr1_submit = p.rec_submit + c.tag_xr1_ns + rng.Jit(c.tag_xr1_jit_ns);
    rec_gpu[size_t(k)] += rng.Jit(c.rec_gpu_jit_ns);
    if (c.tail_p > 0.0 && !quiet[size_t(pf)] && rng.U() < c.tail_p) rec_gpu[size_t(k)] += rng.Jit(c.tail_ns);
    game_gpu = std::max(game_gpu, p.rec_submit) + rec_gpu[size_t(k)];
    rec_end_est[size_t(k)] = game_gpu;
    game_gpu = std::max(game_gpu, p.xr1_submit) + c.xr1_gpu_ns;
    if (c.gate_depth > 0) game_gpu += c.xr2_gpu_ns;  // (gated runs: one XR-2 per shown pair shares the GPU)
  }
  out.pairs.resize(size_t(npairs));
  std::vector<detail::Job> jobs;
  jobs.reserve(size_t(3 * n));
  for (int k = 0; k < npairs; ++k) {
    PairTimes& p = out.pairs[size_t(k)];
    jobs.push_back({p.rec_submit, rec_gpu[size_t(k)], false, &p.rec_gpu_begin, &p.rec_gpu_end, false, -1, -1});
    jobs.push_back({p.xr1_submit, c.xr1_gpu_ns, false, &p.xr1_gpu_begin, &p.xr1_gpu_end, false, -1, -1});
  }
  const auto xr1_job = [](int k) { return 2 * k + 1; };
  detail::Window win;
  win.game_n = jobs.size();
  // (long runs: the per-frame scans look back kBack frames at most; an XR-2 / recorder frame pending ~0.9 s is outside
  // every model here)
  constexpr int kBack = 32;
  int64_t gpu_free = 0;
  int shown = -1;
  int last_xr2 = -1;
  for (int j = 0; j < n; ++j) {
    FrameOut& f = out.frames[size_t(j)];
    f.wake = wake[size_t(j)];
    f.pdt = f.wake + c.lead_ns;
    detail::Advance(jobs, gpu_free, f.wake, c.xr_priority, win);
    // D1 records: every XR-2 record still pending at the wake (its job not dispatched or not ended) -> copy busy
    if (c.records > 0) {
      int pending = 0;
      for (int q = std::max(0, j - kBack); q <= last_xr2; ++q) {
        if (!has_xr2[size_t(q)]) continue;
        const detail::Job& xj = jobs[size_t(xr2_job[size_t(q)])];
        if (!xj.done || *xj.end > f.wake) ++pending;
      }
      f.busy = pending >= c.records;
    }
    // the ring at the take (pairs published so far, newer than the shown one)
    std::vector<PaceSlotView> v;
    std::vector<int> idx;
    quest_dt::TakeScan scan;
    for (int k = shown + 1; k < npairs && pub_frame[size_t(k)] <= j; ++k) {
      const PairTimes& p = out.pairs[size_t(k)];
      const bool ready = p.xr1_gpu_end && p.xr1_gpu_end <= f.wake;
      const bool submitted = p.xr1_submit <= f.wake;
      PaceSlotView s;
      s.state = ready ? 1 : 0;
      s.serial = uint64_t(k + 1);
      s.paced = true;
      s.target = p.target;
      s.inflight = c.dl != 0 && !ready && submitted;
      v.push_back(s);
      idx.push_back(k);
      if (ready) {
        ++scan.ready_newer;
      } else if (submitted) {
        ++scan.inflight_newer;
      } else {
        ++scan.writing_newer;
      }
    }
    PaceTake take;
    const int best = v.empty() || f.busy
                         ? -1
                         : PaceChooseSlot(v.data(), int(v.size()), uint64_t(shown + 1), f.pdt, c.p_xr, &take, 1, true,
                                          c.take_mode);
    quest_dt::AttributeIn in;
    in.scan = scan;
    in.copy_busy = f.busy;
    in.early_held = take.early_held;
    in.off_grid_held = take.off_grid_held;
    // the recorder interval running at the wake
    for (int k = std::max(0, j - kBack); k < npairs && out.pairs[size_t(k)].rec_submit <= f.wake; ++k) {
      const PairTimes& p = out.pairs[size_t(k)];
      if (p.rec_gpu_begin && p.rec_gpu_begin <= f.wake && f.wake < p.rec_gpu_end) {
        f.behind_ns = p.rec_gpu_end - f.wake;  // provisional (confirmed by the XR-2 begin below)
        break;
      }
    }
    f.dropped = take.dropped;  // (pace-rules (a))
    f.fifo = take.fifo;
    if (best >= 0) {
      const int k = idx[size_t(best)];
      shown = k;
      f.shown = k;
      in.new_image = true;
      const PairTimes& p = out.pairs[size_t(k)];
      f.lateness_ns = f.pdt - p.target;
      f.late = take.late;
      f.pose_to_show_ns = f.pdt - p.pub;
      f.inflight_pick = take.inflight;
      f.hit_bucket = PaceHitBucket(f.pdt, p.target, c.p_xr);
      f.latch_ns = p.xr1_gpu_end ? f.wake - p.xr1_gpu_end : INT64_MIN;  // (filled below once it ran)
      for (int q = std::max(0, j - kBack); q <= last_xr2; ++q)
        if (has_xr2[size_t(q)] && (xr2_end[size_t(q)] == 0 || xr2_end[size_t(q)] > f.wake)) ++f.pending_at_submit;
      detail::Job xj{f.wake, c.xr2_gpu_ns, true, &xr2_begin[size_t(j)], &xr2_end[size_t(j)], false, -1, -1};
      if (take.inflight) xj.dep = xr1_job(k);              // D1: the XR-2 waits xr1_tl >= serial
      if (c.dl != 0 && last_xr2 >= 0) xj.seq = xr2_job[size_t(last_xr2)];  // the xr queue's order behind a wait
      jobs.push_back(xj);
      xr2_job[size_t(j)] = int(jobs.size()) - 1;
      has_xr2[size_t(j)] = 1;
      last_xr2 = j;
    }
    f.cause = quest_dt::Attribute(in);
  }
  detail::Advance(jobs, gpu_free, INT64_MAX, c.xr_priority, win);
  for (int j = 0; j < n; ++j) {
    FrameOut& f = out.frames[size_t(j)];
    if (f.shown >= 0) {
      f.xr2_end_minus_wake = xr2_end[size_t(j)] - f.wake;
      f.gpu_late = DlGpuLate(xr2_end[size_t(j)], f.pdt, c.comp_margin_ns);
      if (f.latch_ns == INT64_MIN) f.latch_ns = f.wake - out.pairs[size_t(f.shown)].xr1_gpu_end;  // (ended after the take)
      int64_t rb = 0, re = 0;
      for (int k = std::max(0, j - kBack); k < npairs && out.pairs[size_t(k)].rec_submit <= f.wake; ++k)
        if (const PairTimes& p = out.pairs[size_t(k)];
            p.rec_gpu_begin && p.rec_gpu_begin <= f.wake && f.wake < p.rec_gpu_end) {
          rb = p.rec_gpu_begin;
          re = p.rec_gpu_end;
        }
      f.behind_ns = quest_dt::BehindNs(f.wake, xr2_begin[size_t(j)], rb, re);
    } else {
      f.behind_ns = 0;
    }
  }
  return out;
}

// ------------------------------------------------------------------------------------- D1: A and summary --

// The chains the AUTO rules read, over pairs [from, to): p95 of "locate -> XR-1 fence seen" (D0's AUTO: kM29TGpu, the
// first take poll at or after the XR-1 GPU end) and of "locate -> XR-1 submit" (D1's submit chain, kM29TXr1), ns.
struct SimChains {
  int64_t fence_p95 = 0, submit_p95 = 0, gpu_p90 = 0;  // gpu: XR-1 GPU end - XR-1 submit (the allowance's measure)
};
inline int64_t SimPct(std::vector<int64_t> v, int pct) {
  if (v.empty()) return 0;
  std::sort(v.begin(), v.end());
  size_t rank = (v.size() * size_t(pct) + 99) / 100;
  if (rank < 1) rank = 1;
  return v[rank - 1];
}
inline SimChains Chains(const SimOut& o, const SimConfig& c, int from) {
  std::vector<int64_t> fence, submit, gpu;
  for (int k = std::max(from, 0); k < int(o.pairs.size()); ++k) {
    const PairTimes& p = o.pairs[size_t(k)];
    if (!p.xr1_gpu_end) continue;
    // the poll that sees it: the first wake at or after the GPU end (wakes ~ j * p)
    const int64_t seen = ((p.xr1_gpu_end + c.p_xr - 1) / c.p_xr) * c.p_xr;
    fence.push_back(seen - p.pub);
    submit.push_back(p.xr1_submit - p.pub);
    gpu.push_back(p.xr1_gpu_end - p.xr1_submit);
  }
  SimChains r;
  r.fence_p95 = SimPct(fence, 95);
  r.submit_p95 = SimPct(submit, 95);
  r.gpu_p90 = SimPct(gpu, 90);
  return r;
}
// A source of a run: 0 = the config's own (ahead_ns / ahead_req_ns), 1 = D0's AUTO (fence chain p95, rounded UP),
// 2 = D1's submit chain (submit p95 + allow_ns; allow_ns < 0: the measured XR-1 GPU p90), rounded to the NEAREST pair.
// Two passes: the chains do not depend on A (only the XR-2 submits do, and they barely move the game GPU), so pass 1
// measures them at the config's A and pass 2 runs at the A they give.
inline SimOut SimulateA(SimConfig c, int a_src, int64_t allow_ns, int warmup, SimChains* chains_out = nullptr) {
  if (a_src == 0) {
    SimOut o = Simulate(c);
    if (chains_out) *chains_out = Chains(o, c, warmup);
    return o;
  }
  if (c.ahead_ns <= 0 && c.ahead_req_ns <= 0) c.ahead_ns = 4 * c.p_xr;
  const SimOut first = Simulate(c);
  const SimChains ch = Chains(first, c, warmup);
  if (chains_out) *chains_out = ch;
  c.ahead_ns = a_src == 1 ? PaceRoundAheadNs(ch.fence_p95, c.p_xr, true)
                          : PaceRoundAheadNs(ch.submit_p95 + (allow_ns >= 0 ? allow_ns : ch.gpu_p90), c.p_xr, false);
  return Simulate(c);
}

// The 0622 calibration: stage costs from its m29 lat p50 segments (cam>title 8-10 ms, title>present 14-21, tag>XR-1
// submit 17-26 i.e. recorder + paint hop, pair GPU p50 ~18.4 / p90 22-24), the PDT phase slips that make the
// early-refused repeats (PDT steps off the 27.78 ms grid), recorder CPU hitches for the nothing-ready ones, and quiet 5
// s windows (the repeats cluster: HELD windows exist). Tuned by hand on 600 s runs (seed 7, lead 35) to the route row:
// shown 34.4/s, repeats 1.6/s (refused 1.3, nothing 0.3), HELD 26 %, A 4-5 pairs, gpu>latch 21-76 ms. (this is a FIT to
// one route row - the slips, hitches, quiet windows and jitters were tuned until these numbers matched - not a
// validation; the D1 rows it prints are the model's predictions, never device evidence.)
inline SimConfig Calib0622C() {
  constexpr int64_t ms = kDlMsNs;
  SimConfig c;
  c.frames = 36 * 600;
  c.lead_ns = 35 * ms;
  c.cam_ns = ms / 5;
  c.title_ns = 8 * ms;
  c.title_jit_ns = 3 * ms;
  c.present_ns = 13 * ms;
  c.present_jit_ns = 8 * ms;
  c.rec_cpu_ns = 15 * ms;
  c.rec_cpu_jit_ns = 6 * ms;
  c.tag_xr1_ns = 3 * ms;
  c.tag_xr1_jit_ns = 3 * ms;
  c.rec_gpu_ns = 17 * ms;
  c.rec_gpu_jit_ns = 6 * ms;
  c.xr1_gpu_ns = 1 * ms;
  c.xr2_gpu_ns = 1 * ms;
  c.slip_p = 0.09;
  c.slip_ns = 13888889;
  c.pdt_noise_ns = 1 * ms;
  c.quiet_windows = 0.45;
  c.hitch_p = 0.022;
  c.hitch_ns = 80 * ms;
  c.records = 2;
  c.gpu_depth = 2;
  c.seed = 7;
  return c;
}

struct SimSummary {
  double seconds = 0.0;
  uint32_t frames = 0, shown = 0, repeats = 0, inflight_picks = 0, gpu_late = 0, ready_late = 0;
  uint32_t cause[quest_dt::kCauseCount] = {};  // of the repeats
  double shown_s = 0.0, repeats_s = 0.0;
  double pts_p50_ms = 0.0, pts_p90_ms = 0.0;        // pose-to-show = PDT - locate of the shown pair
  double latch_p10_ms = 0.0, latch_p50_ms = 0.0, latch_p90_ms = 0.0;  // gpu>latch (wake - XR-1 GPU end) of finished picks
  double gpu_late_pct = 0.0;                        // of the shown pairs
  double held_pct = 0.0;                            // LOCK HELD share of the 5 s windows (gpu_late = a miss: +1 frame)
  uint32_t windows = 0;
  // pace-rules (a): dropped ready pairs (never shown), and HELD with the FIFO picks shown before their target
  // counted on target (the presenter's verdict_r: PaceFormatLine counts fifo_early as rescued_counted); == held_pct
  // without take 6 / 7
  uint32_t dropped = 0, early_shown = 0, late_shown = 0;
  double dropped_s = 0.0, held_r_pct = 0.0;
  int64_t ahead_ns = 0;
};
// From frame `warmup` on (the start-up's unsubmitted frames are not a steady state). 36 Hz windows of 5 s.
inline SimSummary Summarize(const SimOut& o, const SimConfig& c, int warmup) {
  SimSummary s;
  s.ahead_ns = o.ahead_ns;
  std::vector<int64_t> pts, latch;
  const int n = int(o.frames.size());
  const int per_window = int((5 * kDlSecNs + c.p_xr / 2) / c.p_xr);
  uint32_t w_frames = 0, w_shown = 0, w_rep = 0, w_hit = 0, w_counted = 0, w_hit_r = 0;
  for (int j = std::max(warmup, 0); j < n; ++j) {
    const FrameOut& f = o.frames[size_t(j)];
    ++s.frames;
    ++w_frames;
    s.dropped += f.dropped;
    if (f.shown >= 0) {
      ++s.shown;
      ++w_shown;
      pts.push_back(f.pose_to_show_ns);
      if (f.inflight_pick) ++s.inflight_picks;
      if (!f.inflight_pick && f.latch_ns >= 0) latch.push_back(f.latch_ns);
      int bucket = f.hit_bucket;
      if (f.gpu_late) {
        if (f.inflight_pick) {
          ++s.gpu_late;
          if (bucket >= 0 && bucket <= 1) bucket = 2;  // PaceNoteGpuLate: a miss, shown a frame late
        } else {
          ++s.ready_late;
        }
      }
      ++w_counted;
      if (bucket == 1) ++w_hit;
      if (bucket == 1 || (bucket == 0 && f.fifo)) ++w_hit_r;
      s.early_shown += bucket == 0 ? 1u : 0u;
      s.late_shown += bucket >= 2 ? 1u : 0u;
    } else {
      ++s.repeats;
      ++w_rep;
      if (f.cause < quest_dt::kCauseCount) ++s.cause[f.cause];
    }
    if (int(w_frames) == per_window) {
      const double ws = double(w_frames) * double(c.p_xr) * 1e-9;
      const PaceLockVerdict v = PaceLockGate(w_shown / ws, w_rep / ws, w_counted, w_hit, double(2 * kPaceDefaultBaseNs) * 1e-6);
      ++s.windows;
      if (v.held) s.held_pct += 1.0;
      const PaceLockVerdict vr =
          PaceLockGate(w_shown / ws, w_rep / ws, w_counted, w_hit_r, double(2 * kPaceDefaultBaseNs) * 1e-6);
      if (vr.held) s.held_r_pct += 1.0;
      w_frames = w_shown = w_rep = w_hit = w_counted = w_hit_r = 0;
    }
  }
  s.seconds = double(s.frames) * double(c.p_xr) * 1e-9;
  if (s.seconds > 0.0) {
    s.shown_s = s.shown / s.seconds;
    s.repeats_s = s.repeats / s.seconds;
    s.dropped_s = s.dropped / s.seconds;
  }
  s.pts_p50_ms = double(SimPct(pts, 50)) * 1e-6;
  s.pts_p90_ms = double(SimPct(pts, 90)) * 1e-6;
  s.latch_p10_ms = double(SimPct(latch, 10)) * 1e-6;
  s.latch_p50_ms = double(SimPct(latch, 50)) * 1e-6;
  s.latch_p90_ms = double(SimPct(latch, 90)) * 1e-6;
  s.gpu_late_pct = s.shown ? 100.0 * s.gpu_late / s.shown : 0.0;
  s.held_pct = s.windows ? 100.0 * s.held_pct / s.windows : 0.0;
  s.held_r_pct = s.windows ? 100.0 * s.held_r_pct / s.windows : 0.0;
  return s;
}

}  // namespace quest_dl
