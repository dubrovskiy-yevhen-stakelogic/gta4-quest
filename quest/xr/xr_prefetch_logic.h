// The pure logic of the colour (+ MV / depth) image PREFETCH after xrEndFrame. std only (host test:
// quest/xr/tests/xr_prefetch_tests.cpp, simulator quest/xr/xr_prefetch_sim.h); the XR thread's part is
// quest/xr/xr_prefetch_presenter.inc.
//
// RDR1 (the RDR1 VR kit: StereoMailbox.cpp:875-917 prefetchImages, :730-740 the ticket's use, XrHarness.cpp:962-967,
// default debug.rdrvr.xrprefetch 1): right after xrEndFrame the XR thread acquires and waits the next image of the eye
// swapchains, outside the mutex, so the copy between xrBeginFrame and xrEndFrame does not block in xrWaitSwapchainImage
// (the compositor can hold an image for ~3 frames). Budget = clamp(lastWake + interval - 2 ms - now, 1..20 ms) (5 ms
// before the first interval); a timed-out ticket is resumed after the next xrEndFrame (the waits go in acquire order);
// only READY (waited) tickets are given to a copy; XR_SESSION_LOSS_PENDING counts as waited; refused with alternate
// swapchain sets and fp16 eyes. The interval is FramePacing.h:727-737 observeXrFrame's EMA.
//
// Ours today (quest_xr.cpp CopyToSwapchain): xrAcquireSwapchainImage + xrWaitSwapchainImage (100 ms) INLINE, after
// xrBeginFrame; an image whose wait timed out stays acquired (acquired_index_ >= 0) and is waited again on the next copy.
// D3 keeps that path byte for byte and adds a TICKET, a separate state (none / acquired / waited), never acquired_index_:
//   * after xrEndFrame (PrefetchDecide): no ticket -> acquire + wait within the budget; acquired (a timeout) -> wait
//     again (resume); waited -> nothing (the ticket is held across repeat frames and NEVER waited again); an image
//     today's path left acquired (acquired_index_ >= 0: a timeout while the prop was 0 / the valve was open) is adopted
//     as an acquired ticket (exactly one outstanding image of the swapchain at any time);
//   * CopyToSwapchain (CopyDecide): waited -> the copy uses it, no XR call; acquired -> finish the wait inline with
//     today's 100 ms cap; none -> today's path. The decision does not depend on the mode: a ticket left when the prop
//     goes to 0 (hot) or the valve opens is consumed by the next copy (never released unwritten: the layer would show
//     that image's stale contents).
// Mode 2 also puts the AppSW MV / depth prefetch (xr_m29_presenter.inc M29Prefetch, today 2 ms + 2 ms after the colour)
// on what is left of the same deadline. Overlays (menu / fps quads) stay inline.
//
// Lifecycle (TicketOn): the swapchain is created once per session (CreateSwapchain; no recreate path exists): a ticket
// carries the swapchain generation and is dropped (no XR call: destroying a swapchain releases its images) when the
// generation changed or at Destroy. Session state changes keep it (the swapchain lives with the session; the image
// stays acquired / waited). Capture / check copies keep it (they write the same waited image as any copy; their CPU
// fence wait comes after the submit). Mode changes keep it (consumed by the next copy). G3 (debug.gta4.xr_g3 != 0) and
// xr_appsw_topo 2 (a6: colour per eye on its own chains) are refused at launch, and both are launch-constant (g3_mode_
// can only drop to 0), so no G3 / topo change can meet a ticket.
//
// Valve (the plan's "3 s inline fallback"): an error result, or >= 3 waits in one second that CROSSED the expected next
// wake (LateWait: started with the 2 ms margin still ahead of lastWake + interval and returned after it - the wait,
// not an already-late frame, would make xrWaitFrame return later): no prefetch for 3 s (today's inline path; the
// ticket held is still consumed); 3 trips within 30 s: off for the session. Timeouts are NOT a runtime trigger (a
// timeout costs nothing past the deadline - the ticket is resumed - and 3 timeout trips would turn an A/B arm into the
// inline path for the session); "> 30 % timeouts" stays a kill item of the A/B (d3_summary.py). A hot value change of
// the prop resets the valve (Valve::Reset), so one start's trips never carry into the next start.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace quest_xrpf {

constexpr int64_t kMs = 1000000;
constexpr int64_t kBudgetMinNs = 1 * kMs;       // RDR1: clamp(.., 1 ms, ..)
constexpr int64_t kBudgetMaxNs = 20 * kMs;      // RDR1: clamp(.., .., 20 ms)
constexpr int64_t kWakeMarginNs = 2 * kMs;      // RDR1: next expected wake - 2 ms
constexpr int64_t kNoWakeBudgetNs = 5 * kMs;    // RDR1: before the first wake / interval
constexpr int64_t kInlineCapNs = 100 * kMs;     // today's CopyToSwapchain wait (an acquired ticket finishes with it)
constexpr int64_t kValveHoldNs = 3000 * kMs;    // the plan's 3 s inline fallback
constexpr int64_t kValveWindowNs = 1000 * kMs;  // the valve's counting window
constexpr int kValveLateMax = 3;               // waits across the next wake in one window (timeouts: no trigger, F1)
constexpr int kValveTripsOff = 3;
constexpr int64_t kValveTripsSpanNs = 30000 * kMs;

// debug.gta4.xr_prefetch. At launch (the XR session is created; PfSetup reads the prop this once): unset / "" -> -1 =
// D3 never runs (no further prop read, no line, no clock; HEAD apart from that one read); "0" / not starting with a digit -> 0 (launched, today's inline path, the 5 s
// "XR prefetch" line as the control arm); "1" colour; "2" colour + MV / depth on the same budget; larger -> 2.
// Hot (1 Hz while launched): ParseHot - unset / "" -> 0.
inline int ParsePrefetch(const char* text) {
  if (!text || !text[0]) return -1;
  if (text[0] < '0' || text[0] > '9') return 0;
  const long v = std::strtol(text, nullptr, 10);
  return int(std::clamp<long>(v, 0, 2));
}
inline int ParseHot(const char* text) { return std::max(ParsePrefetch(text), 0); }

enum Refuse : int { kRefuseNone = 0, kRefuseG3, kRefuseTopo2 };
inline const char* RefuseName(int why) {
  switch (why) {
    case kRefuseG3: return "debug.gta4.xr_g3 != 0 (G3 has its own XR-2 targets and image waits)";
    case kRefuseTopo2: return "xr_appsw_topo 2 (a6: colour per eye on its own chains, RDR1 refuses alternate sets)";
    default: return "";
  }
}

struct Resolved {
  bool launch = false;  // the latched bool: false = nothing of D3 runs for the session
  int mode = 0;         // the launch value (0 / 1 / 2); hot afterwards
  int refused = kRefuseNone;
};
// wanted: ParsePrefetch at launch; g3_mode: debug.gta4.xr_g3 (launch); appsw_mode / topo: M29L().appsw after its resolve.
inline Resolved ResolvePrefetch(int wanted, int g3_mode, int appsw_mode, int appsw_topo) {
  Resolved r;
  if (wanted < 0) return r;
  if (g3_mode != 0) {
    r.refused = kRefuseG3;
  } else if (appsw_mode != 0 && appsw_topo == 2) {
    r.refused = kRefuseTopo2;
  } else {
    r.launch = true;
    r.mode = std::clamp(wanted, 0, 2);
  }
  return r;
}

// Mode 2's MV / depth go on the colour deadline only while the AppSW probe is live (m29_appsw_).
inline bool MvOnBudget(int mode, bool appsw_live) { return mode == 2 && appsw_live; }

// RDR1 FramePacing.h observeXrFrame: after every xrWaitFrame. p = the predicted period (2..100 ms, else 13.89 ms);
// interval = EMA (1/8) of the wake-to-wake times shorter than 4 p.
struct WakeClock {
  int64_t last = 0, interval = 0;
  void Observe(int64_t wake_ns, int64_t predicted_period_ns) {
    int64_t p = predicted_period_ns;
    if (p < 2 * kMs || p > 100 * kMs) p = 13888889;
    if (last > 0 && wake_ns > last) {
      const int64_t d = wake_ns - last;
      if (d < 4 * p) interval = interval ? interval + (d - interval) / 8 : d;
    }
    last = wake_ns;
  }
  // The expected next wake (0 = unknown).
  int64_t NextWake() const { return last > 0 && interval > 0 ? last + interval : 0; }
};

// A prefetch wait that crossed the expected next wake: it started while the 2 ms margin was still ahead (t0 < next -
// margin: the budget then ends before the wake) and returned after the wake. A wait that started inside the margin
// (the 1 ms floor) or after the wake was not what made the frame late; next = 0 (unknown): never.
inline bool LateWait(int64_t t0_ns, int64_t t1_ns, int64_t next_wake_ns) {
  return next_wake_ns > 0 && t0_ns < next_wake_ns - kWakeMarginNs && t1_ns > next_wake_ns;
}

// mode 1 frames whose colour prefetch waited - M29AfterEndFrame's MV / depth budget ends at min(now + own,
// next wake - 2 ms) (no MV / depth wait reaches the wake; past it: polls). next = 0: now + own.
inline int64_t MvBudgetEnd(int64_t now_ns, int64_t own_budget_ns, int64_t next_wake_ns) {
  const int64_t own = now_ns + std::max<int64_t>(own_budget_ns, 0);
  return next_wake_ns > 0 ? std::min(own, next_wake_ns - kWakeMarginNs) : own;
}

// RDR1 prefetchImages: the wait must not push xrWaitFrame past the next wake.
inline int64_t Budget(int64_t last_wake_ns, int64_t interval_ns, int64_t now_ns) {
  const int64_t b = last_wake_ns > 0 && interval_ns > 0 ? last_wake_ns + interval_ns - kWakeMarginNs - now_ns
                                                        : kNoWakeBudgetNs;
  return std::clamp<int64_t>(b, kBudgetMinNs, kBudgetMaxNs);
}

// xrWaitSwapchainImage's result, as the presenter maps it: XR_SUCCESS, XR_TIMEOUT_EXPIRED, XR_SESSION_LOSS_PENDING,
// anything else.
enum WaitResult : int { kWaitOk = 0, kWaitTimeout = 1, kWaitLossPending = 2, kWaitError = 3 };
inline bool CountsAsWaited(int r) { return r == kWaitOk || r == kWaitLossPending; }

// The ticket: one image of swapchain_ outside today's acquired_index_.
enum TicketState : int { kTkNone = 0, kTkAcquired = 1, kTkWaited = 2 };
struct Ticket {
  int state = kTkNone;
  uint32_t index = 0;
  uint64_t gen = 0;  // swapchain generation at the acquire
  // After xrEndFrame: 0 nothing (waited: held), 1 acquire, 2 wait.
  int NextCall() const { return state == kTkNone ? 1 : state == kTkAcquired ? 2 : 0; }
  bool Acquired(bool ok, uint32_t image, uint64_t generation) {
    if (state != kTkNone || !ok) return false;
    state = kTkAcquired;
    index = image;
    gen = generation;
    return true;
  }
  // An image today's path left acquired (its wait timed out): it becomes this ticket (only when none is held).
  bool Adopt(uint32_t image, uint64_t generation) { return Acquired(true, image, generation); }
  // true: the ticket is now waited (or already was). A timeout / error leaves it acquired (waited again later).
  bool Waited(int result) {
    if (state == kTkWaited) return true;
    if (state != kTkAcquired) return false;
    if (CountsAsWaited(result)) state = kTkWaited;
    return state == kTkWaited;
  }
  // A copy takes the waited image (its index); the copy's SubmitCopy releases it.
  bool Take(uint32_t* image) {
    if (state != kTkWaited) return false;
    *image = index;
    state = kTkNone;
    return true;
  }
  // The swapchain is gone (destroying a swapchain releases its images): no XR call.
  void Drop() { state = kTkNone; }
  bool Stale(uint64_t generation) const { return state != kTkNone && gen != generation; }
};

// CopyToSwapchain's decision (launch: the latched bool; ticket_state after a stale ticket was dropped).
enum CopyPath : int { kCopyToday = 0, kCopyWaited = 1, kCopyFinish = 2 };
inline int CopyDecide(bool launch, int ticket_state) {
  if (!launch) return kCopyToday;
  return ticket_state == kTkWaited ? kCopyWaited : ticket_state == kTkAcquired ? kCopyFinish : kCopyToday;
}

// After xrEndFrame.
enum PfAction : int {
  kPfOff = 0,        // mode 0 (hot) or not launched
  kPfValve,          // the valve is open (today's inline path)
  kPfNoSwapchain,    // no swapchain yet / presentation failed / G3 live (defensive)
  kPfHeld,           // a waited ticket is held (a repeat frame): no XR call, never waited again
  kPfResume,         // an acquired ticket (timed out): wait again
  kPfAdopt,          // today's acquired image becomes the ticket, then wait
  kPfAcquire,        // no ticket: acquire + wait
  kPfActionCount
};
inline const char* PfActionName(int a) {
  static const char* const kNames[kPfActionCount] = {"off", "valve", "nosc", "held", "resume", "adopt", "acquire"};
  return a >= 0 && a < kPfActionCount ? kNames[a] : "?";
}
struct PfIn {
  bool launch = false;
  int mode = 0;
  bool valve = false;
  bool swapchain = false;     // swapchain_ exists, !failed_, !G3 live
  int ticket_state = kTkNone;
  bool today_acquired = false;  // acquired_index_ >= 0
};
inline int PrefetchDecide(const PfIn& in) {
  if (!in.launch || in.mode == 0) return kPfOff;
  if (in.valve) return kPfValve;
  if (!in.swapchain) return kPfNoSwapchain;
  if (in.ticket_state == kTkWaited) return kPfHeld;
  if (in.ticket_state == kTkAcquired) return kPfResume;
  if (in.today_acquired) return kPfAdopt;
  return kPfAcquire;
}
// The actions that call xrWaitSwapchainImage.
inline bool PfWaits(int a) { return a == kPfResume || a == kPfAdopt || a == kPfAcquire; }

// The 3 s inline fallback.
class Valve {
 public:
  enum Note : int { kNoteNone = 0, kNoteTrip = 1, kNoteOff = 2 };
  // One prefetch wait (after xrEndFrame). late: LateWait (it crossed the expected next wake). A timeout is counted for
  // nothing here (not a runtime trigger).
  int NoteWait(int64_t now_ns, int result, bool late) {
    if (off_) return kNoteNone;
    if (win_start_ == 0 || now_ns - win_start_ >= kValveWindowNs) {
      win_start_ = now_ns;
      late_ = 0;
    }
    if (late) ++late_;
    const bool trip = result == kWaitError || late_ >= kValveLateMax;
    if (!trip) return kNoteNone;
    why_ = result == kWaitError ? 1 : 2;
    ++trips_;
    until_ = now_ns + kValveHoldNs;
    win_start_ = 0;
    for (int i = kValveTripsOff - 1; i > 0; --i) trip_ns_[i] = trip_ns_[i - 1];
    trip_ns_[0] = now_ns;
    if (trip_ns_[kValveTripsOff - 1] > 0 && now_ns - trip_ns_[kValveTripsOff - 1] <= kValveTripsSpanNs) {
      off_ = true;
      return kNoteOff;
    }
    return kNoteTrip;
  }
  bool Active(int64_t now_ns) const { return off_ || now_ns < until_; }
  // A hot value change of debug.gta4.xr_prefetch: closed, no trips, not off.
  void Reset() { *this = Valve{}; }
  bool Off() const { return off_; }
  uint32_t Trips() const { return trips_; }
  // 1 error, 2 waits that crossed the next wake (the last trip).
  int Why() const { return why_; }
  static const char* WhyName(int why) {
    return why == 1 ? "wait error" : why == 2 ? "waits across the next wake" : "-";
  }

 private:
  int64_t win_start_ = 0, until_ = 0;
  int late_ = 0, why_ = 0;
  uint32_t trips_ = 0;
  int64_t trip_ns_[kValveTripsOff] = {};
  bool off_ = false;
};

// Up to kMax samples of one 5 s window (72 Hz x 5 s = 360), percentiles by sorting a copy.
class Samples {
 public:
  static constexpr int kMax = 512;
  void Add(double v) {
    if (n_ < kMax) v_[n_++] = v;
    ++total_;
    max_ = std::max(max_, v);
  }
  uint32_t Total() const { return total_; }
  double Max() const { return total_ ? max_ : 0.0; }
  // Nearest-rank percentile (0 when empty).
  double Pct(double p) const {
    if (!n_) return 0.0;
    double tmp[kMax];
    std::copy(v_, v_ + n_, tmp);
    std::sort(tmp, tmp + n_);
    const double rank = std::clamp(p, 0.0, 100.0) * 0.01 * double(n_);
    int k = int(rank + 0.999999) - 1;
    k = std::clamp(k, 0, n_ - 1);
    return tmp[k];
  }
  void Reset() { *this = Samples{}; }

 private:
  double v_[kMax] = {};
  int n_ = 0;
  uint32_t total_ = 0;
  double max_ = 0.0;
};

struct Stats {
  uint32_t frames = 0;                     // after-EndFrame calls
  uint32_t act[kPfActionCount] = {};       // PrefetchDecide results
  uint32_t acquires = 0, acquire_fail = 0;
  uint32_t waits = 0, done = 0, timeouts = 0, errors = 0, loss_pending = 0;
  uint32_t used = 0;                       // copies that took a waited ticket (no XR call)
  uint32_t finish = 0, finish_fail = 0;    // copies that finished an acquired ticket inline (100 ms)
  uint32_t today = 0;                      // copies on today's path (no ticket)
  uint32_t rewait = 0;                     // waits issued on a waited ticket: 0 by construction (checked)
  uint32_t dropped = 0;                    // stale tickets dropped (swapchain generation changed)
  uint32_t late = 0;                       // prefetch waits that crossed the expected next wake (LateWait)
  uint32_t mv_frames = 0;                  // mode 2 frames whose MV / depth used the deadline
  uint32_t session_kept = 0;               // session state changes that met a ticket (kept)
  Samples budget_ms, wait_ms, copy_ms, block_ms, wake_ms;
  void Reset() { *this = Stats{}; }
};

// The 5 s "XR prefetch" line (after "XR present"; launched only). copy = the image part of the copy phase (acquire +
// wait inside CopyToSwapchain, 0 for a waited ticket); block = the whole after-EndFrame prefetch (colour + mode 2's MV /
// depth); wake = xrWaitFrame return to return.
inline int FormatReport(char* out, size_t size, const Stats& st, int mode, int prop, double seconds, bool valve_now,
                        bool valve_off, uint32_t trips, int why) {
  const double sec = seconds > 0.0 ? seconds : 1.0;
  const double tpct = st.waits ? 100.0 * st.timeouts / st.waits : 0.0;
  return std::snprintf(
      out, size,
      "XR prefetch: mode %d (prop %d), frames %u (%.1f Hz), act off %u valve %u nosc %u held %u resume %u adopt %u "
      "acquire %u, acquires %u fail %u, waits %u done %u timeout %u (%.1f %%) err %u loss %u, copies waited %u finish %u "
      "(fail %u) today %u, rewait %u dropped %u, budget p50 %.2f min %.2f ms, wait p50 %.2f p99 %.2f max %.2f ms, "
      "copy wait p50 %.3f p99 %.3f max %.3f ms (n %u), block p99 %.2f max %.2f ms, wake p50 %.2f p99 %.2f max %.2f ms, "
      "late %u, valve trips %u%s%s%s, mv frames %u, session kept %u",
      mode, prop, st.frames, st.frames / sec, st.act[kPfOff], st.act[kPfValve], st.act[kPfNoSwapchain],
      st.act[kPfHeld], st.act[kPfResume], st.act[kPfAdopt], st.act[kPfAcquire], st.acquires, st.acquire_fail, st.waits,
      st.done, st.timeouts, tpct, st.errors, st.loss_pending, st.used, st.finish, st.finish_fail, st.today, st.rewait,
      st.dropped, st.budget_ms.Pct(50.0), st.budget_ms.Total() ? st.budget_ms.Pct(0.0) : 0.0, st.wait_ms.Pct(50.0),
      st.wait_ms.Pct(99.0), st.wait_ms.Max(), st.copy_ms.Pct(50.0), st.copy_ms.Pct(99.0), st.copy_ms.Max(),
      st.copy_ms.Total(), st.block_ms.Pct(99.0), st.block_ms.Max(), st.wake_ms.Pct(50.0), st.wake_ms.Pct(99.0),
      st.wake_ms.Max(), st.late, trips, valve_off ? " OFF (session)" : valve_now ? " OPEN" : "",
      trips ? " last " : "", trips ? Valve::WhyName(why) : "", st.mv_frames, st.session_kept);
}

}  // namespace quest_xrpf
