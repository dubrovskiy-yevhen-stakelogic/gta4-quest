// The pure part of the in-flight latch. std only (+ xr_m29_logic.h for M29Window); no OpenXR / Vulkan. Used by
// quest/xr/xr_dl.inc (device / paint-thread side: the XR-1 timeline signal, the serial order), quest/xr/
// xr_dl_presenter.inc (the XR thread: gate, take, XR-2 wait, reap, trip, the 5 s line), quest_xr.cpp
// (UpdateFinishedWrites's per-slot step, so the reap of an in-flight pick runs exactly its side effects) and the host
// test quest/xr/tests/xr_dl_tests.cpp (run_xr_dl_tests.sh); the simulator quest/xr/xr_dl_sim.h uses the same rules.
//
// RDR1 (the RDR1 VR kit: StereoMailbox.cpp:569-640, 794-816; FramePacing.h:510-525): while AppSW synthesizes, the
// consumer takes the NEWEST pair newer than the displayed one, finished OR only submitted; the consumer batch waits
// that slot's ready semaphore at ALL_COMMANDS; no target rule; margin = latch - (capture submit + 2 ms); a latch with
// nothing newer makes the next capture a miss when it comes within 12 ms.
//
// Ours (the plan's items 1-10):
//  1. xr1_tl: one timeline semaphore; XR-1 of ring slot s signals xr1_tl = s.serial (ImageAccessSubmit::Attach's extra
//     signal). Xr1Order: every signalled XR-1 goes to ONE VkQueue and the serials are submitted in increasing order,
//     one copy at a time (Begin / End); a violation latches the session off ("XR dl order refused").
//  2. Eligible (DlEligible): kWriting && fence_pending (EndGuestCopy sets it after the submit returned) && the copy
//     carried the signal && the slot is not pinned (guest_check, R10-post / O-N oracle sample).
//  3. Take: xr_pace_logic.h PaceChooseSlot (in-flight candidates; mode 5 "newest").
//  4. XR-2 waits xr1_tl >= serial at VK_PIPELINE_STAGE_ALL_COMMANDS_BIT (the D1 wait; a finished pick gets none).
//  5. Slot lifetime: FinishSlotWrite = UpdateFinishedWrites's side effects, used by both paths (PollWriting / DlReap);
//     DlRestoreUnsubmitted (an in-flight pick whose XR-2 was never submitted goes back to kWriting, never kReady).
//  6. P2 MV / depth: kDlP2SameWait (below).
//  9. A: the submit chain + a GPU allowance, rounded to the NEAREST pair (xr_pace_logic.h PaceAheadAuto round_up false).
// 10. Counters: margin, nothing-newer + the 12 ms miss, in-flight picks, waits unsatisfied at submit, stall (no XR-1
//     submit for > 150 ms: kReady path), gpu_late (xr_pace_logic.h PaceNoteGpuLate: a MISS in PaceAccount / HELD).
// Trip: the oldest in-flight XR-2 whose pair's XR-1 is not done > X ms after its submit -> 3 s kReady-only (DlValve);
// 3 trips within 10 s -> off for the session. xr1_tl is NEVER host-signalled.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "xr_m29_logic.h"  // M29Window, M29Percentile

namespace quest_dl {

constexpr int64_t kDlMsNs = 1000000;
constexpr int64_t kDlSecNs = 1000000000;

// ------------------------------------------------------------------------------------------------- switch --

// debug.gta4.xr_latch_submit: latched at the XR session (set = D1's hooks live for the session; unset = nothing runs but
// a member test) and its VALUE read hot at 1 Hz after xrEndFrame (a change goes through Xr2Drain, one line):
//   "" (unset)  nothing: no prop read after the session's one, no Vulkan object, no submit / wait, no line (HEAD);
//   "0"         launched, today's kReady path (the control arm: the 5 s "XR dl" line, no XR-1 signal);
//   "1"         the in-flight latch while AppSW synthesizes (SpaceWarpInfo chained within the last 72 XR frames);
//   "2"         always (test; also without AppSW).
// Anything else: refused (logged), 0 kept.
enum DlMode : int { kDlOff = 0, kDlSynth = 1, kDlAlways = 2 };
inline int ParseLatchSubmit(const char* text, bool* refused) {
  if (refused) *refused = false;
  if (!text || !text[0]) return kDlOff;
  if (text[1] == 0 && text[0] >= '0' && text[0] <= '2') return int(text[0] - '0');
  if (refused) *refused = true;
  return kDlOff;
}
inline const char* DlModeName(int m) {
  return m == kDlSynth ? "while appsw" : m == kDlAlways ? "always (test)" : "off";
}

// debug.gta4.xr_latch_trip_ms (hot, 1 Hz): the per-frame trip's limit X (XR-1 submit -> its fence, for a pair an XR-2
// already waits). [CHG] the plan derives X from D0's S distribution (XR-1 submit -> GPU end p99.9 + a margin); until
// D0's S trace exists the default is 150 ms (D0 bit 1's bound: a healthy GPU-bound lap reaches a value within ~1
// recorder frame + 2 GPU frames, ~105 ms). 50..1000 ms; anything else -> the default.
constexpr int64_t kDlTripDefaultNs = 150 * kDlMsNs;
inline int64_t ParseTripMs(const char* text) {
  if (!text || !text[0]) return kDlTripDefaultNs;
  char* end = nullptr;
  const long v = std::strtol(text, &end, 10);
  if (end == text || *end || v < 50 || v > 1000) return kDlTripDefaultNs;
  return int64_t(v) * kDlMsNs;
}
// debug.gta4.xr_latch_gpu_ms (hot): the GPU allowance of the submit-chain A (XR-1 submit -> GPU end), 0..60 ms; unset /
// other -> -1 (the live p90 of the measured allowance, else kDlAllowDefaultMs). debug.gta4.xr_latch_comp_ms (hot): the
// compositor margin of gpu_late (XR-2 GPU end after PDT - margin), 0..30 ms; unset / other -> 0 (dtrace.py's default).
constexpr double kDlAllowDefaultMs = 20.0;
inline double ParseMs(const char* text, double lo, double hi, double def) {
  if (!text || !text[0]) return def;
  char* end = nullptr;
  const double v = std::strtod(text, &end);
  if (end == text || *end || !(v >= lo && v <= hi)) return def;
  return v;
}

// ---------------------------------------------------------------------------------------------- refusals --

enum DlRefuse : int {
  kDlRefNone = 0,
  kDlRefInflight,      // debug.gta4.xr_inflight < 2 (D1 rides on the latch records)
  kDlRefG3,            // debug.gta4.xr_g3 != 0 (G3 has its own XR-2 wait; exclusive)
  kDlRefTopo2,         // xr_appsw_topo 2 (the a6 colour copy shares the fence)
  kDlRefXr2Skip,       // debug.gta4.xr2_skip 1 (an empty XR-2 would wait for nothing it reads)
  kDlRefTimeline,      // the device has no timelineSemaphore feature enabled
  kDlRefTimelineFns,   // vkCreateSemaphore / vkGetSemaphoreCounterValue missing
  kDlRefTimelineCreate,  // vkCreateSemaphore failed
  kDlRefQueueIndex,    // the binding's (family, queueIndex) is not the XR-2 queue of the active layout [7k]
  kDlRefOrder,         // runtime: XR-1 on another queue / out of serial order / two copies at once [7e] (device life)
  kDlRefCount
};
inline const char* DlRefuseName(int why) {
  switch (why) {
    case kDlRefInflight: return "debug.gta4.xr_inflight < 2 (no XR-2 latch records)";
    case kDlRefG3: return "debug.gta4.xr_g3 != 0 (G3's XR-2 wait is exclusive)";
    case kDlRefTopo2: return "xr_appsw_topo 2 (the a6 colour copy)";
    case kDlRefXr2Skip: return "debug.gta4.xr2_skip 1";
    case kDlRefTimeline: return "no timelineSemaphore feature on the device";
    case kDlRefTimelineFns: return "timeline semaphore functions missing";
    case kDlRefTimelineCreate: return "vkCreateSemaphore (timeline) failed";
    case kDlRefQueueIndex: return "binding queueIndex != the XR-2 queue of the active layout";
    case kDlRefOrder: return "XR-1 queue not unique / serial order violated";
    default: return "";
  }
}

struct DlLaunchIn {
  int records = 1;  // Latch records (xr2_res_.records)
  int g3_mode = 0, appsw_mode = 0, appsw_topo = 0;
  bool xr2_skip = false;
  bool timeline_feature = false, timeline_fns = false;
  bool binding_queue_ok = true;  // vkGetDeviceQueue(family, xr_queue_index) == the queue XR-2 submits on
};
struct DlResolved {
  bool launched = false;  // the prop was set at the session (whatever its value)
  int refused = kDlRefNone;
};
// set: debug.gta4.xr_latch_submit had a value at the session. The refusals are checked for ANY value (a launch at 0 can
// go to 1 hot; a refused launch stays off for the session, its line says why). The timeline is created after this
// resolve (kDlRefTimelineCreate is the caller's).
inline DlResolved ResolveLatch(bool set, const DlLaunchIn& in) {
  DlResolved r;
  r.launched = set;
  if (!set) return r;
  if (in.records < 2) {
    r.refused = kDlRefInflight;
  } else if (in.g3_mode != 0) {
    r.refused = kDlRefG3;
  } else if (in.appsw_mode != 0 && in.appsw_topo == 2) {
    r.refused = kDlRefTopo2;
  } else if (in.xr2_skip) {
    r.refused = kDlRefXr2Skip;
  } else if (!in.timeline_feature) {
    r.refused = kDlRefTimeline;
  } else if (!in.timeline_fns) {
    r.refused = kDlRefTimelineFns;
  } else if (!in.binding_queue_ok) {
    r.refused = kDlRefQueueIndex;
  }
  return r;
}

// --------------------------------------------------------------------------------------------- frame gate --

// Per XR frame (before the take): may in-flight pairs be candidates? kDlGateOn = yes; anything else = the kReady path.
enum DlGateWhy : int {
  kDlGateOn = 0,
  kDlGateOff,       // mode 0 (or not launched)
  kDlGateSession,   // refused / order violated / 3 trips in 10 s: off for the session
  kDlGateNoSynth,   // mode 1 and AppSW not synthesizing (no SpaceWarpInfo in the last 72 XR frames)
  kDlGateValve,     // the 3 s kReady-only fallback after a trip
  kDlGateStall,     // no XR-1 submit for > 150 ms (the stall rule, [CHG 7i])
  kDlGateCapture,   // xr_capture / xr_check requested (their copies wait the fence on the CPU)
  kDlGateXr2Skip,   // debug.gta4.xr2_skip 1 now
  kDlGateLate,      // the optional gpu_late-rate valve (debug.gta4.xr_latch_late_valve 1): 3 s kReady-only
  kDlGateCount
};
inline const char* DlGateName(int g) {
  static const char* const kNames[kDlGateCount] = {"on", "off", "session", "nosynth", "valve", "stall", "capture",
                                                   "xr2skip", "late"};
  return g >= 0 && g < kDlGateCount ? kNames[g] : "?";
}
struct DlGateIn {
  int mode = kDlOff;
  bool session_off = false, synth = false, valve_open = false, stall = false, capture = false, xr2_skip = false;
  bool late_open = false;
};
inline int DlGate(const DlGateIn& in) {
  if (in.mode == kDlOff) return kDlGateOff;
  if (in.session_off) return kDlGateSession;
  if (in.mode == kDlSynth && !in.synth) return kDlGateNoSynth;
  if (in.valve_open) return kDlGateValve;
  if (in.stall) return kDlGateStall;
  if (in.capture) return kDlGateCapture;
  if (in.xr2_skip) return kDlGateXr2Skip;
  if (in.late_open) return kDlGateLate;
  return kDlGateOn;
}
// RDR1 SpaceWarp.h:164-167: synthesizing = a SpaceWarpInfo within the last 72 XR frames. `frame` / `last_info_frame`
// are D1's OWN monotonic XR frame counter (xr_dl_presenter.inc dl_frame_, ++ in DlFrameGate, never reset in a session;
// the presenter's frames_ is the 5 s report's counter and goes back to 0 every 5 s).
constexpr uint64_t kDlSynthFrames = 72;
inline bool DlSynthesizing(bool p2_live, uint64_t frame, uint64_t last_info_frame) {
  return p2_live && last_info_frame != 0 && frame >= last_info_frame && frame - last_info_frame <= kDlSynthFrames;
}
// [CHG 7i] the stall rule: no XR-1 submit for > 150 ms (RDR1's maxAgeNs is a mailbox stall rule on the latest
// publication, not an in-flight age reject; our pose ages are 170-210 ms, so no age reject exists here).
constexpr int64_t kDlStallNs = 150 * kDlMsNs;
inline bool DlStall(int64_t last_xr1_submit_ns, int64_t now) {
  return last_xr1_submit_ns <= 0 || now - last_xr1_submit_ns > kDlStallNs;
}

// ----------------------------------------------------------------------------------------- ring slot rules --

// quest_xr.cpp's SlotState (static_assert there).
constexpr int kDlSlotFree = 0, kDlSlotWriting = 1, kDlSlotReady = 2, kDlSlotReading = 3;

// [2] in-flight eligible: XR-1 submitted (fence_pending is set by EndGuestCopy only after the submit returned, under
// ring_mutex), its submit carried the xr1_tl signal (`signals`), the slot not pinned by a guest_check / an R10-post or
// O-N oracle sample (their CPU compare reads the slot after ITS fence; [7c]). Transitive invariant [7e]: XR-1's own waits
// (the image access ticket) were already submitted when it was (Lease::Commit, image_access.h:42-50), so the value
// XR-2 waits for is always already queued: the wait can be late, never wait-before-signal.
struct DlSlotIn {
  int state = kDlSlotFree;
  bool fence_pending = false, signals = false, pinned = false;
};
inline bool DlEligible(const DlSlotIn& s) {
  return s.state == kDlSlotWriting && s.fence_pending && s.signals && !s.pinned;
}

// [7a] UpdateFinishedWrites' side effects of ONE finished XR-1 write, in its order. Ops (quest_xr.cpp SlotWriteOps; the
// host test's recorder): StampGpu(slot) -> the kM29TGpu time (0 when the earlier version is off), TsGuestFinished(index),
// DlXr1Finished(slot, index) (D1: the XR-1 end ticks for the allowance; nothing when off), DtXr1Gpu(slot, index,
// gpu_seen), TsXr1Latency(xr1_submit_ns), TicketMax(ticket). (Today's order with D1's read inserted before D0's.) The slot's xr1_submit_ns is cleared (as today).
template <class SlotT, class Ops>
inline void FinishSlotWrite(SlotT& slot, int index, Ops& ops) {
  const int64_t gpu_seen = ops.StampGpu(slot);
  ops.TsGuestFinished(index);
  ops.DlXr1Finished(slot, index);  // (reads the XR-1 pair before D0's DtXr1Gpu consumes it)
  ops.DtXr1Gpu(slot, index, gpu_seen);
  ops.TsXr1Latency(slot.xr1_submit_ns);
  slot.xr1_submit_ns = 0;
  ops.TicketMax(slot.ticket);
}
// UpdateFinishedWrites' step of one slot (ring_mutex held): a kWriting slot whose submitted fence signalled becomes
// kReady with FinishSlotWrite. `fence_ok` is called only for kWriting && fence_pending (today's short-circuit).
template <class SlotT, class FenceOk, class Ops>
inline bool PollWriting(SlotT& slot, int index, FenceOk&& fence_ok, Ops& ops) {
  if (slot.state == kDlSlotWriting && slot.fence_pending && fence_ok()) {
    slot.state = static_cast<decltype(slot.state)>(kDlSlotReady);
    FinishSlotWrite(slot, index, ops);
    return true;
  }
  return false;
}
// [5] the reap of an in-flight pick (its XR-2 record fence signalled; ring_mutex held): only when the slot's own XR-1
// fence is SUCCESS too ("xr1 fence lag" otherwise: the record stays) the write's side effects run exactly once
// (FinishSlotWrite: the slot never passed PollWriting, it left kWriting at the take) and the slot is given back as
// ReturnSlot does (kReading -> kReady). false: lag (nothing changed).
template <class SlotT, class Ops>
inline bool DlReapInflight(SlotT& slot, int index, bool slot_fence_ok, Ops& ops) {
  if (!slot_fence_ok) return false;
  FinishSlotWrite(slot, index, ops);
  if (slot.state == kDlSlotReading) slot.state = static_cast<decltype(slot.state)>(kDlSlotReady);
  return true;
}
// [7b] an in-flight pick whose XR-2 was never submitted (CopyToSwapchain false: acquire fail, image wait timeout, the
// latch gate, a failed submit) goes back to kWriting with fence_pending (never kReady: XR-1 may still write it, and
// UpdateFinishedWrites must still see and finish it). The caller restores shown_serial_ too (the pair is not lost).
template <class SlotT>
inline bool DlRestoreUnsubmitted(SlotT& slot) {
  if (slot.state != kDlSlotReading || !slot.fence_pending) return false;
  slot.state = static_cast<decltype(slot.state)>(kDlSlotWriting);
  return true;
}

// [6] P2 MV / depth (decided in code): the slot's depth is copied by XR-1 itself (AppswGuestCopyPlan in BeginGuestCopy
// records the depth copy into the same command buffer / submit as the colour), and the P2 MV pass rides in the SAME
// XR-2 vkQueueSubmit as the colour copy (AppswP2BeforeSubmit appends it to `commands`), so the one xr1_tl >= serial
// wait at ALL_COMMANDS covers the depth read too: no second wait. AppswP2FenceGate is a CPU gate on the previous P2
// submit (not on XR-1) and stays as it is. The AppSW record of the pair (AppswGuestCopyCommit, CPU, under ring_mutex in
// BeginGuestCopy) exists before XR-1 is submitted, so the delta prev -> cur stays pair-to-pair [7].
constexpr bool kDlP2SameWait = true;

// [7e] the serial-order invariant of the xr1_tl signals (ring_mutex held by both calls). One XR-1 at a time: Begin when
// BeginGuestCopy hands out a ring copy that carries the signal, End in EndGuestCopy. A second Begin before End (two
// paint threads), another VkQueue than the first one seen, or a serial not above the last signalled one latches Bad:
// the caller stops attaching signals (no further value is ever submitted) and turns D1 off for the session.
class Xr1Order {
 public:
  enum Why : int { kOk = 0, kConcurrent, kQueue, kSerial };
  // false: another copy is open (latched kConcurrent; this copy gets no signal).
  bool Begin() {
    if (open_) {
      Latch(kConcurrent);
      return false;
    }
    open_ = true;
    return true;
  }
  // End of the open copy: `signalled` = it carried the signal, `submitted` = vkQueueSubmit returned VK_SUCCESS.
  int End(bool signalled, bool submitted, uint64_t queue, uint64_t serial) {
    open_ = false;
    if (!signalled || !submitted) return kOk;  // an unsubmitted value is never waited for (not eligible)
    if (!queue_) {
      queue_ = queue;
    } else if (queue != queue_) {
      return Latch(kQueue);
    }
    if (serial <= last_) return Latch(kSerial);
    last_ = serial;
    ++signalled_;
    return kOk;
  }
  bool Bad() const { return why_ != kOk; }
  int Why() const { return why_; }
  uint64_t Queue() const { return queue_; }
  uint64_t Last() const { return last_; }
  uint64_t Signalled() const { return signalled_; }
  static const char* Name(int w) {
    return w == kConcurrent ? "two XR-1 copies at once" : w == kQueue ? "XR-1 on a second VkQueue"
                                                    : w == kSerial ? "serial not above the last signalled" : "ok";
  }

 private:
  int Latch(int w) {
    if (why_ == kOk) why_ = w;
    return w;
  }
  bool open_ = false;
  int why_ = kOk;
  uint64_t queue_ = 0, last_ = 0, signalled_ = 0;
};

// --------------------------------------------------------------------------------------------- the valve --

// The per-frame trip ([CHG] X from D0's S data; default kDlTripDefaultNs): the oldest in-flight XR-2 record whose pair's
// XR-1 was submitted at xr1_ns and is not done at now.
inline bool DlTripDue(int64_t xr1_ns, int64_t now, int64_t limit_ns) {
  return xr1_ns > 0 && limit_ns > 0 && now - xr1_ns > limit_ns;
}
// A trip -> 3 s kReady-only; 3 trips within 10 s -> off for the session. A hot mode change resets the trips (D3's
// lesson F1: a per-start A/B must not carry one start's trips into the next) but never a session refusal / order
// violation (those are not the valve's).
class DlValve {
 public:
  static constexpr int64_t kFallbackNs = 3 * kDlSecNs;
  static constexpr int64_t kWindowNs = 10 * kDlSecNs;
  static constexpr int kTripsOff = 3;
  // true: this trip turned it off for the session
  bool Trip(int64_t now) {
    ++trips_;
    open_until_ = now + kFallbackNs;
    t_[n_ % kTripsOff] = now;
    ++n_;
    if (n_ >= uint32_t(kTripsOff)) {
      const int64_t oldest = t_[n_ % kTripsOff];  // the trip kTripsOff - 1 before this one
      if (now - oldest <= kWindowNs) off_ = true;
    }
    return off_;
  }
  bool Open(int64_t now) const { return now < open_until_; }
  bool Off() const { return off_; }
  uint32_t Trips() const { return trips_; }
  void Reset() { *this = DlValve{}; }

 private:
  int64_t t_[kTripsOff] = {};
  uint32_t n_ = 0, trips_ = 0;
  int64_t open_until_ = 0;
  bool off_ = false;
};

// ------------------------------------------------------------------------------------------ deadline port --

// margin = take - (XR-1 submit + 2 ms bias) (RDR1 debug.rdrvr.latchinflight.biasus 2000).
constexpr int64_t kDlBiasNs = 2 * kDlMsNs;
inline int64_t DlMarginNs(int64_t take_ns, int64_t xr1_submit_ns) { return take_ns - (xr1_submit_ns + kDlBiasNs); }
// RDR1 DeadlineTracker nothingNewer / captured (FramePacing.h:510-525): a latch with nothing newer than the shown pair
// (no finished, no in-flight-eligible slot) makes the NEXT XR-1 submit a miss when it comes within 12 ms of that latch
// (a phase miss); a later one is "dropped" (an overrun / hitch: not a phase miss). due_ns: the latch time (0: none).
// Returns 1 miss, 0 dropped, -1 nothing due.
constexpr int64_t kDlMaxNothingNs = 12 * kDlMsNs;
inline int DlNothingVerdict(int64_t due_ns, int64_t submit_ns) {
  if (due_ns <= 0) return -1;
  return submit_ns >= due_ns && submit_ns - due_ns <= kDlMaxNothingNs ? 1 : 0;
}
// [7j] gpu_late: an in-flight pick whose XR-2 GPU end (xr_ts end tick mapped to CLOCK_MONOTONIC, read at reap) is after
// PDT - the compositor margin. Counted as a MISS in PaceAccount / HELD (xr_pace_logic.h PaceNoteGpuLate).
inline bool DlGpuLate(int64_t xr2_end_ns, int64_t pdt_ns, int64_t comp_margin_ns) {
  return xr2_end_ns > pdt_ns - comp_margin_ns;
}
// [F2 d] the provisional compositor margin the line reports gpu_late at besides margin 0: half an XR frame (the frame's
// predictedDisplayPeriod / 2; 6.94 ms at 72 Hz). Counted only (PaceNoteGpuLate uses debug.gta4.xr_latch_comp_ms).
inline int64_t DlHalfFrameNs(int64_t xr_period_ns) { return xr_period_ns > 0 ? xr_period_ns / 2 : 6944444; }

// (measurement only, no pacing decision reads it) +. The clock mapping above is quest_dt::MinFilter: offset = min over
// a 1 s window of hi_j = seen_j - end_j * period. An XR-2 fence signals only after every command of its submit
// completed, so the true offset T <= hi_j: a mapped GPU end is never early (an upper bound). The other side: the GPU
// cannot execute the pair's ts_begin before the CPU called vkQueueSubmit, so T >= lo_j = presub_j - begin_j * period
// (presub_j: CLOCK_MONOTONIC read BEFORE that vkQueueSubmit). DlObsBound mirrors MinFilter's window rule exactly and
// keeps U = min_j hi_j - max_j lo_j of the window whose offset MinFilter returns: the observation uncertainty of every
// end mapped with that offset (true end in [mapped - U, mapped]). F6: a poll that saw the fence NOT signalled bounds
// nothing about the EARLIER ts_end - the submit's tail after it (colour copy, the AppSW P2 MV / depth pass) and the
// fence-signal latency lie between ts_end and the signal (the old U = seen - last unsignalled poll made a false "sure
// late"); no poll time is used. A window without a lower side, or an inconsistent one (lo > hi: the linear tick model
// broke), is unknown (1 s: never "sure").
constexpr int64_t kDlObsUnknownNs = kDlSecNs;  // no useful bound
class DlObsBound {
 public:
  // seen_ns / end_ticks / period_ns: MinFilter's own sample (its refusal); begin_ticks / presub_ns: the same pair's
  // begin tick and the CPU time before its vkQueueSubmit (0: unknown - this sample gives no lower side).
  void Note(int64_t seen_ns, uint64_t end_ticks, double period_ns, uint64_t begin_ticks, int64_t presub_ns) {
    if (!seen_ns || !end_ticks || period_ns <= 0.0) return;  // (MinFilter's own refusal)
    const int64_t hi = seen_ns - int64_t(double(end_ticks) * period_ns);  // (MinFilter's candidate, same arithmetic)
    const bool has_lo = begin_ticks != 0 && begin_ticks <= end_ticks && presub_ns > 0;
    const int64_t lo = has_lo ? presub_ns - int64_t(double(begin_ticks) * period_ns) : 0;
    if (window_start_ == 0) window_start_ = seen_ns;
    if (seen_ns - window_start_ >= kDlSecNs) {
      if (n_) {
        last_ = Span(hi_, lo_have_, lo_);
        have_ = true;
      }
      window_start_ = seen_ns;
      n_ = 0;
    }
    if (n_ == 0) {
      hi_ = hi;
      lo_have_ = false;
    } else if (hi < hi_) {
      hi_ = hi;
    }
    if (has_lo && (!lo_have_ || lo > lo_)) {
      lo_ = lo;
      lo_have_ = true;
    }
    ++n_;
  }
  bool Have() const { return have_ || n_ > 0; }
  int64_t Bound() const { return have_ ? last_ : n_ ? Span(hi_, lo_have_, lo_) : kDlObsUnknownNs; }

 private:
  static int64_t Span(int64_t hi, bool lo_have, int64_t lo) {
    return lo_have && hi >= lo ? hi - lo : kDlObsUnknownNs;
  }
  int64_t window_start_ = 0, hi_ = 0, lo_ = 0, last_ = 0;
  uint32_t n_ = 0;
  bool lo_have_ = false, have_ = false;
};
// One XR-2 copy's verdict against its deadline (PDT - the compositor margin, as gpu_late): on time when the mapped end
// (the latest the true end can be) is not after it; LATE only when even the earliest possible end (mapped - U) is after
// it; else UNCERTAIN (the mapping cannot tell: the upper bound alone is no proof of a missed show).
enum DlLateClass : int { kDlOnTime = 0, kDlLateSure = 1, kDlLateUncertain = 2 };
inline int DlClassifyLate(int64_t mapped_end_ns, int64_t deadline_ns, int64_t obs_unc_ns) {
  if (mapped_end_ns <= deadline_ns) return kDlOnTime;
  return mapped_end_ns - std::max<int64_t>(obs_unc_ns, 0) > deadline_ns ? kDlLateSure : kDlLateUncertain;
}

// The controlling gpu_late of an in-flight pick (PaceNoteGpuLate's MISS / the hit move, HELD; the optional late valve)
// took the mapped end - an UPPER bound of the true GPU end - as exact (DlGpuLate), while DlClassifyLate's three-valued
// verdict fed only the counters. debug.gta4.xr_latch_late_class (hot, 1 Hz; read with the other xr_latch tuning props):
//   unset / anything but "1" = kDlLateCtlBound (today, byte for byte: control late = DlGpuLate = the class is not
//     on-time; an UNCERTAIN copy is a MISS and a valve "late");
//   "1" = kDlLateCtlClass: ONE verdict (DlMeasureLate's DlClassifyLate, the same mapped end / deadline / U) drives
//     control and the counters. Only a SURE late is a MISS (gpu_late, PaceNoteGpuLate) and a valve "late"; an UNCERTAIN
//     copy is counted on its own (DlStats::lc_unc, the "late_class" tail) and is neither a MISS nor a valve "late" (the
//     valve's job is to react to a measured gpu_late rate; an unproven one must not throw the delivery into kReady-only).
//     No class (no deadline at the record, -1): no verdict, counted in gpu_late_na and lc_none - the same as a copy
//     without a clock mapping today (neither a miss nor a counted on-time).
//     (fail closed): with the observation bound UNKNOWN (DlObsBound::Bound() = kDlObsUnknownNs: no lower side in the
//     window, or lo > hi - the linear tick model broke) the class can never be SURE, so mode 1 would count no copy late
//     exactly when the clock mapping is least trustworthy. Such a copy takes today's upper-bound verdict (bound_late)
//     for control and the valve (counted lc_uunk). An UNCERTAIN copy under a known U is kept OUT of the valve window
//     (neither "late" nor "on time": the window holds proven verdicts only; lc_vskip).
// The two policies bound the truth: HELD with 0 counts every uncertain copy as a miss (pessimistic), with 1 none of
// them (optimistic); the tail shows how many copies lie between.
enum DlLateCtlMode : int { kDlLateCtlBound = 0, kDlLateCtlClass = 1 };
inline int ParseLateClass(const char* text) {
  return text && text[0] == '1' && text[1] == 0 ? kDlLateCtlClass : kDlLateCtlBound;
}
inline const char* DlLateCtlName(int mode) { return mode == kDlLateCtlClass ? "class" : "bound"; }
// The observation bound U is usable for a class verdict (DlObsBound::Bound(): kDlObsUnknownNs = no useful bound).
inline bool DlObsKnown(int64_t obs_unc_ns) { return obs_unc_ns >= 0 && obs_unc_ns < kDlObsUnknownNs; }
// The control verdict of one in-flight pick: bound_late = DlGpuLate(mapped end, PDT, comp) (today's), cls =
// DlClassifyLate at the same deadline (-1: not classified), u_known = DlObsKnown(the U that class was made with).
// late: a MISS + a valve "late"; na: no verdict at all; valve: the verdict goes into the late valve's window (false:
// left out of it); fallback: mode 1 took today's bound verdict because U was unknown.
struct DlLateCtl {
  bool late = false, na = false, valve = true, fallback = false;
};
inline DlLateCtl DlLateControl(int mode, bool bound_late, int cls, bool u_known) {
  DlLateCtl v;
  if (mode != kDlLateCtlClass) {
    v.late = bound_late;
    return v;
  }
  if (cls < 0) {
    v.na = true;
    v.valve = false;
    return v;
  }
  if (!u_known) {  // (no SURE verdict is possible: today's upper bound, fail closed)
    v.late = bound_late;
    v.fallback = true;
    return v;
  }
  v.late = cls == kDlLateSure;
  v.valve = cls != kDlLateUncertain;
  return v;
}

// [R1-1] the age base of an in-flight record's XR-2 fence trips (AppSW P2's 250 ms AppswTrip::Fence, XR2D's 500 ms
// watchdog): the XR-2 of an in-flight pick waits its pair's XR-1 on the GPU, so its own fence age counts from
// max(its submit, the moment the slot's XR-1 fence was first seen SUCCESS). XR-1 not seen done yet (xr1_seen_ns 0): 0 =
// no XR-2 age at all (that wait is D1's own trip, DlTripCheck, never P2's / XR2D's). Not in flight: submit_ns.
inline int64_t DlXr2AgeBase(bool inflight, int64_t submit_ns, int64_t xr1_seen_ns) {
  if (!inflight) return submit_ns;
  if (xr1_seen_ns <= 0) return 0;
  return std::max(submit_ns, xr1_seen_ns);
}

// [nit, optional] the gpu_late-rate valve (debug.gta4.xr_latch_late_valve 1, hot; default off): >= kLateMax gpu_late
// among the last kWindow reaped in-flight picks -> kFallbackNs kReady-only (gate "late"; not a trip, never off for the
// session). The window is cleared when it opens (one burst, one fallback) and by Reset (a hot mode change).
class DlLateValve {
 public:
  static constexpr int kWindow = 36;
  static constexpr int kLateMax = 2;
  static constexpr int64_t kFallbackNs = 3 * kDlSecNs;
  // one reaped in-flight pick; true: the valve opened now
  bool Note(bool late, int64_t now) {
    bits_[n_ % uint32_t(kWindow)] = late;
    ++n_;
    int c = 0;
    for (int i = 0; i < kWindow; ++i) c += bits_[i] ? 1 : 0;
    if (c < kLateMax) return false;
    open_until_ = now + kFallbackNs;
    ++opens_;
    for (bool& b : bits_) b = false;
    return true;
  }
  bool Open(int64_t now) const { return now < open_until_; }
  uint32_t Opens() const { return opens_; }
  void Reset() { *this = DlLateValve{}; }
  // a change of the verdict rule (debug.gta4.xr_latch_late_class) drops the window of the old rule's verdicts
  // only; a fallback already open runs to its end (a rule change is no proof of recovery).
  void ClearWindow() {
    for (bool& b : bits_) b = false;
    n_ = 0;
  }

 private:
  bool bits_[kWindow] = {};
  uint32_t n_ = 0, opens_ = 0;
  int64_t open_until_ = 0;
};

// [nit] DlAddWait's merge of the waits already chained into this XR-2 submit (today: none, or D0's one injection wait)
// with the D1 wait. `wait_count`: submit.waitSemaphoreCount; `timeline_first`: submit.pNext is a
// VkTimelineSemaphoreSubmitInfo (sType checked); `timeline_deeper`: one sits further down the pNext chain (behind
// another struct: not replaceable without editing someone else's struct); `value_count`: the first one's
// waitSemaphoreValueCount. A refusal: the pick's XR-1 fence is waited on the CPU (bounded, DlBoundedFenceWait) before
// the submit instead, and the XR-2 goes out with its own waits only (counted: wait_refused).
enum DlWaitMerge : int { kDlWaitOk = 0, kDlWaitTooMany, kDlWaitChain, kDlWaitValues };
constexpr uint32_t kDlMaxWaits = 4;  // the D1 wait included
inline int DlWaitMergeCheck(uint32_t wait_count, bool timeline_first, bool timeline_deeper, uint32_t value_count) {
  if (wait_count + 1 > kDlMaxWaits) return kDlWaitTooMany;
  if (timeline_deeper) return kDlWaitChain;
  if (timeline_first && value_count != 0 && value_count != wait_count) return kDlWaitValues;
  return kDlWaitOk;
}
inline const char* DlWaitMergeName(int w) {
  return w == kDlWaitTooMany ? "too many waits" : w == kDlWaitChain ? "timeline info not first in pNext"
                                                : w == kDlWaitValues ? "wait value count mismatch" : "ok";
}

// ------------------------------------------------------------------------------------------- reason codes --

enum DlReason : int {
  kDlNew = 0,            // a finished (kReady) pair shown
  kDlNewInFlight,        // NewNewerInFlight: an in-flight pair (newer than every finished one) shown, XR-2 waits it
  kDlRepeatNotReady,     // RepeatNewerNotReady: a newer pair exists, neither finished nor in-flight eligible
  kDlRepeatNothing,      // RepeatNothingNewer: nothing newer than the shown pair at all
  kDlRepeatBusy,         // RepeatConsumerBusy: every XR-2 record pending (no take)
  kDlEarlyRefused,       // [ADD] modes 0-4: a newer candidate held by the target rule (early)
  kDlOffGrid,            // a 72 Hz frame between grid frames held a paced candidate (not a repeat)
  kDlCopyFail,           // taken, CopyToSwapchain failed (restored)
  kDlReasonCount
};
inline const char* DlReasonName(int r) {
  static const char* const kNames[kDlReasonCount] = {"new",   "inflight", "notready", "nothing",
                                                     "busy",  "early",    "offgrid",  "copyfail"};
  return r >= 0 && r < kDlReasonCount ? kNames[r] : "?";
}
struct DlReasonIn {
  bool copy_busy = false, taken = false, new_image = false, inflight_pick = false;
  uint32_t ready_newer = 0, inflight_newer = 0, other_newer = 0, early_held = 0, off_grid_held = 0;
};
inline int DlClassify(const DlReasonIn& in) {
  if (in.new_image) return in.inflight_pick ? kDlNewInFlight : kDlNew;
  if (in.copy_busy) return kDlRepeatBusy;
  if (in.taken) return kDlCopyFail;
  if (in.early_held > 0) return kDlEarlyRefused;
  if (in.off_grid_held > 0) return kDlOffGrid;
  if (in.ready_newer + in.inflight_newer + in.other_newer > 0) return kDlRepeatNotReady;
  return kDlRepeatNothing;
}

// ---------------------------------------------------------------------------------------------- the line --

struct DlStats {
  uint32_t frames = 0, synth_frames = 0;
  uint32_t gate[kDlGateCount] = {};
  uint32_t reasons[kDlReasonCount] = {};
  uint32_t new_images = 0, inflight_picks = 0, wait_unsat = 0, gpu_late = 0, gpu_late_na = 0, ready_late = 0;
  uint32_t nothing_newer = 0, restores = 0, lag = 0, early_refused = 0, drain_slow = 0, trips = 0;
  uint32_t gpu_late_c0 = 0, gpu_late_half = 0;  // [F2 d] gpu_late at margin 0 / half an XR frame (counted only)
  uint32_t wait_refused = 0, overlay_skips = 0, late_opens = 0;
  // Every reaped XR-2 copy, [0] a ready (kReady) pick, [1] an in-flight pick: xr2 copies reaped, sampled (mapped),
  // on-time / late (sure) / uncertain (DlClassifyLate at the gpu_late margin); the bound U.
  uint32_t m_xr2[2] = {}, m_sampled[2] = {}, m_late[2] = {}, m_unc[2] = {};
  M29Window m_unc_ms;  // U of the sampled copies (ms)
  // Vulkan errors of D1's waits (never taken as done), the hold (no XR-2 copy while a record whose wait failed is still
  // pending) and its XR frames, XR-2 copies not submitted because the D1 dependency could not be proven.
  uint32_t vk_errors = 0, holds = 0, hold_frames = 0, dep_skips = 0;
  // the in-flight picks that reached the control verdict (mapped), by DlClassifyLate's class (none: no deadline), and
  // how many of them control took as late (= gpu_late; under kDlLateCtlBound it also holds the uncertain ones)
  uint32_t lc_on = 0, lc_sure = 0, lc_unc = 0, lc_none = 0, lc_ctl_late = 0;
  // classified picks whose U was unknown (mode 1 took the bound verdict for them; counted in both modes), and
  // uncertain picks mode 1 kept out of the late valve's window (valve on)
  uint32_t lc_uunk = 0, lc_vskip = 0;
  M29Window margin_ms; // take - (XR-1 submit + 2 ms) of the in-flight picks
  M29Window chain_ms;   // locate -> XR-1 submit of the shown pairs (the submit-chain A)
  M29Window allow_ms;   // XR-1 GPU end (mapped) - XR-1 submit (the allowance's live samples)
  void Reset() { *this = DlStats{}; }
};
struct DlLineIn {
  int mode = 0, prop = 0;
  double seconds = 5.0;
  uint32_t copy_skips = 0;  // the presenter's copy_skips of the window (6 slots; in-flight picks hold kReading longer)
  uint32_t miss = 0, miss_dropped = 0, trips = 0;  // miss: the 12 ms rule (cumulative deltas of the window)
  bool valve_open = false, off = false;
  double a_ms = 0.0, chain_p95 = 0.0, allow_ms = 0.0;
  const char* allow_src = "default";
  bool a_submit = false;  // the pacer's A comes from the submit chain now
  double trip_ms = 150.0, comp_ms = 0.0;
  double half_ms = 6.94;    // [F2 d] the half-XR-frame margin of gpu_late_half
  bool late_valve = false;  // debug.gta4.xr_latch_late_valve 1
};
// "XR dl: new N/s inflight_picks I wait_unsat U gpu_late G nothing_newer R miss M stall S margin p10/p50 ms early_refused
// E copy_skips K trip T; ..." (the plan's device-proof field order first; the rest after the ';'). Reorders the windows.
inline int FormatLine(char* out, size_t size, DlStats& st, const DlLineIn& in) {
  const double s = in.seconds > 0.0 ? in.seconds : 1.0;
  const double m10 = M29Percentile(st.margin_ms, 10), m50 = M29Percentile(st.margin_ms, 50);
  return std::snprintf(
      out, size,
      "XR dl: new %.2f/s inflight_picks %u wait_unsat %u gpu_late %u nothing_newer %u miss %u stall %u margin p10/p50 "
      "%.1f/%.1f ms early_refused %u copy_skips %u trip %u; mode %d (prop %d, %s)%s%s, frames %u synth %u, gate on %u "
      "off %u session %u nosynth %u valve %u stall %u capture %u xr2skip %u late %u; reasons new %u inflight %u "
      "notready %u nothing %u busy %u early %u offgrid %u copyfail %u; restores %u lag %u gpu_late_na %u ready_late %u "
      "miss_dropped %u drain_slow %u; gpu_late_c0 %u gpu_late_half %u (%.2f ms); wait_refused %u overlay_skips %u "
      "late_valve %s opens %u; A %.1f ms (%s) chain p95 %.1f + allow %.1f ms (%s); trip %.0f ms comp %.1f ms",
      st.new_images / s, st.inflight_picks, st.wait_unsat, st.gpu_late, st.nothing_newer, in.miss,
      st.gate[kDlGateStall], st.margin_ms.kept ? m10 : 0.0, st.margin_ms.kept ? m50 : 0.0, st.early_refused,
      in.copy_skips, in.trips, in.mode, in.prop, DlModeName(in.mode), in.valve_open ? " VALVE" : "",
      in.off ? " OFF (session)" : "", st.frames, st.synth_frames, st.gate[kDlGateOn], st.gate[kDlGateOff],
      st.gate[kDlGateSession], st.gate[kDlGateNoSynth], st.gate[kDlGateValve], st.gate[kDlGateStall],
      st.gate[kDlGateCapture], st.gate[kDlGateXr2Skip], st.gate[kDlGateLate], st.reasons[kDlNew],
      st.reasons[kDlNewInFlight],
      st.reasons[kDlRepeatNotReady], st.reasons[kDlRepeatNothing], st.reasons[kDlRepeatBusy], st.reasons[kDlEarlyRefused],
      st.reasons[kDlOffGrid], st.reasons[kDlCopyFail], st.restores, st.lag, st.gpu_late_na, st.ready_late,
      in.miss_dropped, st.drain_slow, st.gpu_late_c0, st.gpu_late_half, in.half_ms, st.wait_refused,
      st.overlay_skips, in.late_valve ? "on" : "off", st.late_opens, in.a_ms,
      in.a_submit ? "src submit" : "src not submit", in.chain_p95, in.allow_ms, in.allow_src, in.trip_ms, in.comp_ms);
}

// The tail appended to the "XR dl" line (after "signalled N"; old fields untouched):
// "; xr2 late n S/X (ready s/x inflight s/x) late L (ready l inflight l) uncertain U (ready u inflight u) unc p50/max
// a/b ms comp c ms; vk_err E hold H frames F dep_skip D". late = DlClassifyLate's sure verdict over EVERY XR-2 copy of
// both pick kinds (arm a's ready copies too), at the gpu_late margin (comp); S / X = the coverage (copies mapped / reaped).
inline int FormatReapTail(char* out, size_t size, DlStats& st, double comp_ms) {
  const bool u = st.m_unc_ms.kept > 0;
  return std::snprintf(
      out, size,
      "; xr2 late n %u/%u (ready %u/%u inflight %u/%u) late %u (ready %u inflight %u) uncertain %u (ready %u inflight "
      "%u) unc p50/max %.1f/%.1f ms comp %.1f ms; vk_err %u hold %u frames %u dep_skip %u",
      st.m_sampled[0] + st.m_sampled[1], st.m_xr2[0] + st.m_xr2[1], st.m_sampled[0], st.m_xr2[0], st.m_sampled[1],
      st.m_xr2[1], st.m_late[0] + st.m_late[1], st.m_late[0], st.m_late[1], st.m_unc[0] + st.m_unc[1], st.m_unc[0],
      st.m_unc[1], u ? M29Percentile(st.m_unc_ms, 50) : 0.0, u ? st.m_unc_ms.max : 0.0, comp_ms,
      st.vk_errors, st.holds, st.hold_frames, st.dep_skips);
}

// the tail appended after FormatReapTail's (every earlier field and its order unchanged): "; late_class M
// (bound|class) ctl on O sure S unc U none N late L uunk K vskip V" - the in-flight picks that reached the control
// verdict, by class, and how many control took as late (L = gpu_late; class: L = S + the unknown-U picks whose bound
// said late; bound: today's upper-bound verdict, L = S + U + the unclassified ones whose bound said late);
// K: classified picks with an unknown observation bound; V: uncertain picks kept out of the valve window (class, valve
// on). Per 5 s window.
inline int FormatLateClassTail(char* out, size_t size, const DlStats& st, int mode) {
  return std::snprintf(out, size, "; late_class %d (%s) ctl on %u sure %u unc %u none %u late %u uunk %u vskip %u",
                       mode, DlLateCtlName(mode), st.lc_on, st.lc_sure, st.lc_unc, st.lc_none, st.lc_ctl_late,
                       st.lc_uunk, st.lc_vskip);
}

}  // namespace quest_dl
