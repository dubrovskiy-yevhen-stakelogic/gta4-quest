// D2 "xr-hgate": the deterministic host-gate simulator for the hand cases of xr_hgate_tests.cpp and the golden vectors
// quest/xr/tests/hgate_vectors.txt (shared with quest/tools/m51/hgate_sim.py, the trace-driven port of the scratch
// simulator). The D2 companion of xr_dl_sim.h: same conventions (ns, one non-preemptive GPU), but the release decisions
// are the DEVICE's own quest_hg::Decide / Pred / Valve (xr_hgate_logic.h), not a re-implementation.
//
// Model (validated on the D0 dumps by the scratch simulator: hgate_sim.py selftest):
//  * one GPU, non-preemptive, global FIFO by queue entry across the recorder queue and the XR queue: a recorder unit
//    enters at its release (today / sham: at its vkQueueSubmit), an XR-2 at its submit; start = max(entry + idle (+ lat
//    for a host-released unit), previous end + gap[previous kind]);
//  * the recorder frame's submit carries K units (Stage A: K = 1; K > 1: equal shares + cut_gpu on every unit after
//    the first, all in the one vkQueueSubmit; Stage B: a frame's own cut fractions SimRec::frac - the planner's cuts -
//    give K = frac + 1 and the unit shares); g = 1, 2, ... in order; mode 3 (chunks without semaphores) releases every
//    unit at its submit without the host latency;
//  * the hook decides inline at the submit (head only), the pump re-decides on every prog_tl move (its
//    vkWaitSemaphores wake at the GPU end), at a hold's deadline and every poll_ns while an XR hold is on;
//  * the XR thread: wake (WakeClock + wake epoch), XR-2 submit (xr2 + done epochs) or a no-copy decision (nocopy +
//    done epochs). XR times are inputs (the trace's in the port).
// Time is stepped at step_ns (10 us); entries and starts keep exact times (only the decisions are on the grid).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <vector>

#include "xr_hgate_logic.h"

namespace quest_hg {

struct SimRec {
  int64_t submit_ns = 0;  // vkQueueSubmit returned
  int64_t gpu_ns = 0;     // the frame's GPU time (uncut)
  std::vector<double> frac;  // Stage B: the cumulative fractions of the frame's cuts (ascending, in (0, 1)); empty: K
};
struct SimXr {
  int64_t wake_ns = 0;
  int64_t submit_ns = 0;  // XR-2 submit (0: no copy, decided at decide_ns)
  int64_t decide_ns = 0;
  int64_t gpu_ns = 230 * kUs;
};
struct SimCfg {
  int mode = -1;  // -1 today (no gate), 0 sham, 1 Stage A, 2 chunks + trickle + XR gate, 3 chunks only, 4 chunks + trickle
  int K = 1;
  int depth = 2;
  int64_t cap_ns = 8 * kMs, lead_ns = 0, poll_ns = 250 * kUs;
  int64_t lat_ns = 0;          // host signal -> dispatch (a released unit's extra start latency)
  int64_t pred_lat_ns = 0;     // the predictor's assumed latency (Pred::lat_ns)
  int64_t cut_gpu_ns = 50 * kUs;
  int64_t idle_ns = 10 * kUs;  // submit -> start on an idle GPU (sim.py L_NS)
  int64_t gap_r_ns = 10 * kUs, gap_2_ns = 172 * kUs;  // back-to-back gap after a recorder / an XR-2 job (sim.py)
  int64_t step_ns = 10 * kUs;
  int64_t end_ns = 0;  // 0: last event + 200 ms
  // >= 0: the recorder loop (sim.py run()'s closed loop): frame i is submitted no earlier than frame i - 2's GPU end +
  // loop_ns (the recording of N starts when N - 2 ended on the GPU); recs[i].submit_ns is then the earliest time.
  int64_t loop_ns = -1;
  int64_t q_ns = 0;  // J2 P2: the Q trickle (debug.gta4.xr_hgate_q_us; 0 = the depth rule, today's decisions)
};
struct SimOut {
  std::vector<int64_t> xr2_start, xr2_delay;  // per XR-2 submit, in input order
  std::vector<int64_t> rec_start, rec_end;    // per recorder frame: its first unit's start, its last unit's end
  int64_t busy_ns = 0;    // GPU work done
  int64_t bubble_ns = 0;  // GPU idle while a gated unit was held
  uint32_t holds = 0;     // units held at least one decision
  uint32_t reasons[kReasonCount] = {};
  uint32_t q_rel = 0, q_cascade = 0;  // J2 P2: releases that passed the Q rule / came with a cascade
  uint32_t max_outstanding = 0;       // the most released units not yet ended (J2: the depth bound check)
  // releases that broke the depth rule (a trickle mode, not idle / sham: g - depth neither seen nor PredEnd(g -
  // depth) - lead reached at the decision) - must stay 0 with any Q (a cascade never passes depth)
  uint32_t depth_violations = 0;
  std::vector<int64_t> hold_ns;  // per held unit
};

namespace sim_detail {
struct Job {
  int64_t entry = 0, lat = 0, dur = 0;
  char kind = 'r';
  int ref = -1;      // rec: frame index; '2': XR index
  uint64_t g = 0;    // rec unit g (0 ungated)
  bool last = false;  // the frame's last unit
  bool held = false;  // released after its submit (a hold)
};
struct Pending {
  Head h;
  int frame = 0;
  int64_t dur = 0;
  bool last = false;
};
}  // namespace sim_detail

inline SimOut Simulate(const SimCfg& c, const std::vector<SimRec>& recs, const std::vector<SimXr>& xrs) {
  using sim_detail::Job;
  using sim_detail::Pending;
  SimOut o;
  o.xr2_start.assign(xrs.size(), 0);
  o.xr2_delay.assign(xrs.size(), 0);
  o.rec_start.assign(recs.size(), 0);
  o.rec_end.assign(recs.size(), 0);
  int64_t last_event = 0;
  for (const SimRec& r : recs) last_event = std::max(last_event, r.submit_ns);
  if (c.loop_ns >= 0) {
    int64_t gpu = 0;
    for (const SimRec& r : recs)
      gpu += r.gpu_ns + c.cut_gpu_ns * (r.frac.empty() ? c.K - 1 : int64_t(r.frac.size())) + 2 * kMs;
    last_event = std::max(last_event, gpu + int64_t(recs.size()) * c.loop_ns / 2);
  }
  for (const SimXr& x : xrs) last_event = std::max({last_event, x.wake_ns, x.submit_ns, x.decide_ns});
  const int64_t end = c.end_ns ? c.end_ns : last_event + 200 * kMs;
  const bool gated = c.mode >= 0;
  const int K = std::clamp(c.K, 1, kKMax);
  std::deque<Job> fifo;
  bool running = false;
  Job run;
  int64_t run_start = 0, run_end = 0, free_at = -1;
  char last_kind = 'r';
  std::deque<Pending> pend;
  SignalSeq seq;
  Pred pred;
  pred.lat_ns = c.pred_lat_ns;
  XrView xv;
  quest_xrpf::WakeClock clock;
  Valve valve;
  uint64_t prog = 0;
  size_t ri = 0;
  size_t wi = 0, si = 0, di = 0;
  std::vector<size_t> by_wake(xrs.size()), by_sub, by_dec;
  for (size_t i = 0; i < xrs.size(); ++i) {
    by_wake[i] = i;
    if (xrs[i].submit_ns) by_sub.push_back(i);
    else if (xrs[i].decide_ns) by_dec.push_back(i);
  }
  std::sort(by_wake.begin(), by_wake.end(), [&](size_t a, size_t b) { return xrs[a].wake_ns < xrs[b].wake_ns; });
  std::sort(by_sub.begin(), by_sub.end(), [&](size_t a, size_t b) { return xrs[a].submit_ns < xrs[b].submit_ns; });
  std::sort(by_dec.begin(), by_dec.end(), [&](size_t a, size_t b) { return xrs[a].decide_ns < xrs[b].decide_ns; });
  int64_t next_poll = kNever, next_deadline = kNever;
  // (FIFO by queue entry; equal entries keep their order)
  const auto enter = [&](const Job& j) {
    auto at = std::upper_bound(fifo.begin(), fifo.end(), j.entry, [](int64_t e, const Job& x) { return e < x.entry; });
    fifo.insert(at, j);
  };
  // the pump / hook: release heads while the rules allow (now = t)
  const auto decide = [&](int64_t t) {
    next_poll = next_deadline = kNever;
    int64_t cascade = 0;  // (J2 P2: Decision::cascade_left of the previous head of this step)
    while (!pend.empty()) {
      Pending& p = pend.front();
      DecideIn in;
      in.now = t;
      in.mode = c.mode;
      in.depth = EffectiveDepth(c.mode, c.depth);
      in.cap_ns = c.cap_ns;
      in.lead_ns = c.lead_ns;
      in.xr_gate_open = valve.Open(t);
      in.prog = prog;
      in.q_ns = c.q_ns;
      in.cascade_ns = cascade;
      const bool was_xr = p.h.xr_hold;
      bool depth_ok = true;
      if (in.depth > 0 && p.h.g > uint64_t(in.depth) && prog < p.h.g - uint64_t(in.depth)) {
        const int64_t pe = pred.PredEnd(p.h.g - uint64_t(in.depth));
        depth_ok = pe && pe - in.lead_ns <= t;
      }
      const Decision d = Decide(in, p.h, xv, pred);
      if (!d.release) {
        if (d.poll) next_poll = t + c.poll_ns;
        next_deadline = d.deadline_ns;
        return;
      }
      cascade = d.cascade_left;
      if (!depth_ok && d.reason != kRSham) ++o.depth_violations;
      if (d.trickle == kTrQ) ++o.q_rel;
      if (d.trickle == kTrCascade) ++o.q_cascade;
      seq.ReleaseUpTo(p.h.g);
      pred.Released(p.h.g, t);
      ++o.reasons[d.reason];
      o.max_outstanding = std::max<uint32_t>(o.max_outstanding, uint32_t(p.h.g - prog));
      if (p.h.hold_ns) {
        ++o.holds;
        o.hold_ns.push_back(t - p.h.hold_ns);
      }
      if (was_xr || p.h.xr_hold) valve.Note(d.reason, t);
      Job j;
      j.entry = t;
      j.lat = c.idle_ns + (HasSemaphores(c.mode) ? c.lat_ns : 0);  // (mode 3: no host signal)
      j.dur = p.dur;
      j.kind = 'r';
      j.ref = p.frame;
      j.g = p.h.g;
      j.last = p.last;
      j.held = p.h.hold_ns != 0;
      enter(j);
      pend.pop_front();
    }
  };
  for (int64_t t = 0; t <= end; t += c.step_ns) {
    bool evaluate = false;
    // XR thread events
    while (wi < by_wake.size() && xrs[by_wake[wi]].wake_ns <= t) {
      const SimXr& x = xrs[by_wake[wi]];
      clock.Observe(x.wake_ns, 27777778);
      xv.wake_ns = x.wake_ns;
      xv.interval_ns = clock.interval;
      ++xv.wake_epoch;
      ++wi;
    }
    while (si < by_sub.size() && xrs[by_sub[si]].submit_ns <= t) {
      const size_t i = by_sub[si];
      ++xv.xr2_epoch;
      xv.done_epoch = xv.wake_epoch;
      Job j;
      j.entry = xrs[i].submit_ns;
      j.lat = c.idle_ns;
      j.dur = xrs[i].gpu_ns;
      j.kind = '2';
      j.ref = int(i);
      enter(j);
      ++si;
    }
    while (di < by_dec.size() && xrs[by_dec[di]].decide_ns <= t) {
      ++xv.nocopy_epoch;
      xv.done_epoch = xv.wake_epoch;
      ++di;
    }
    // recorder submits (the hook)
    while (ri < recs.size() && recs[ri].submit_ns <= t &&
           (c.loop_ns < 0 || ri < 2 || (o.rec_end[ri - 2] && o.rec_end[ri - 2] + c.loop_ns <= t))) {
      const SimRec& r = recs[ri];
      const int64_t submit = std::max(r.submit_ns, c.loop_ns >= 0 && ri >= 2 ? o.rec_end[ri - 2] + c.loop_ns : 0);
      if (!gated) {
        Job j;
        j.entry = submit;
        j.lat = c.idle_ns;
        j.dur = r.gpu_ns;
        j.ref = int(ri);
        j.last = true;
        enter(j);
      } else {
        const int Kf = r.frac.empty() ? K : std::clamp(int(r.frac.size()) + 1, 1, kKMax);
        const uint64_t g0 = seq.Reserve(uint32_t(Kf));
        for (int k = 1; k <= Kf; ++k) {
          Pending p;
          p.h.g = g0 + uint64_t(k - 1);
          p.h.k = k;
          p.h.K = Kf;
          p.h.push_ns = t;
          p.frame = int(ri);
          if (r.frac.empty()) {
            p.dur = r.gpu_ns / Kf;
          } else {  // (rounded cumulative positions: the units sum to the frame exactly)
            const double a = k > 1 ? r.frac[size_t(k - 2)] : 0.0, b = k < Kf ? r.frac[size_t(k - 1)] : 1.0;
            p.dur = std::llround(double(r.gpu_ns) * b) - std::llround(double(r.gpu_ns) * a);
          }
          p.dur += k > 1 ? c.cut_gpu_ns : 0;
          p.last = k == Kf;
          pred.Pushed(p.h.g, k, Kf, t);  // (the frame's own K, as the hook's plan.n)
          pend.push_back(p);
        }
        evaluate = true;
      }
      ++ri;
    }
    // the GPU: completions (prog moves: the pump's wait returns at the end), then starts
    for (;;) {
      if (running && run_end <= t) {
        running = false;
        free_at = run_end;
        last_kind = run.kind;
        o.busy_ns += run.dur;
        if (run.kind == '2') {
          o.xr2_start[size_t(run.ref)] = run_start;
          o.xr2_delay[size_t(run.ref)] = run_start - xrs[size_t(run.ref)].submit_ns;
        } else {
          if (run.last) o.rec_end[size_t(run.ref)] = run_end;
          if (run.g) {
            prog = std::max(prog, run.g);
            pred.Seen(run.g, run_end);
            evaluate = true;
          }
        }
      }
      if (!running && !fifo.empty()) {
        run = fifo.front();
        fifo.pop_front();
        const int64_t gap = last_kind == '2' ? c.gap_2_ns : c.gap_r_ns;
        run_start = std::max(run.entry + run.lat, free_at >= 0 ? free_at + gap : run.entry + run.lat);
        run_end = run_start + run.dur;
        running = true;
        if (run.kind == 'r' && !o.rec_start[size_t(run.ref)]) o.rec_start[size_t(run.ref)] = run_start;
        continue;
      }
      break;
    }
    if (!pend.empty() && (evaluate || t >= next_poll || t >= next_deadline)) decide(t);
    // bubble: the GPU idle because of a hold (a held unit pending, or a held unit's release latency); the host
    // latency of a unit released at its submit is not a hold's
    if ((!running && fifo.empty() && !pend.empty() && pend.front().h.hold_ns) || (running && run_start > t && run.held))
      o.bubble_ns += c.step_ns;
  }
  return o;
}

}  // namespace quest_hg
