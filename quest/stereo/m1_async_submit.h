// = M1 "async End + Submit on GtaVkPlay". Pure logic, standard library only: the decisions and state machines the
// renderer (quest/cpu/m1_async_submit.inc), the presenter (glue/rexglue-sdk-main/src/ui/presenter.cpp) and the host
// test (quest/stereo/tests/m1_async_submit_tests.cpp) share.
//
// gta4_quest_m1_async_submit (hot, default 1):
//   0  today exactly: the recorder waits for GtaVkPlay to play the frame (quest_stereo::EndFrame Drain = end_wait),
//      then vkEndCommandBuffer + vkQueueSubmit, then the presenter publishes the mailbox image.
//   1  async: the recorder reserves the submission (fence + id, every bookkeeping stamp as today) and hands
//      End + Submit + publication + the title's present slot to a TAIL, the frame's last deferred call on
//      GtaVkPlay (FIFO: after every command of the frame, before any command of the next). The recorder goes idle
//      ~end_wait + submit earlier; the worker hands it the next frame while GtaVkPlay finishes this one.
//   2  oracle: exactly the mode-1 machinery, but the recorder joins the tail at once (timing ~ today): proves the tail
//      path gives the same results (cmd_tap / xr_capture identical to 0).
// Header included at global scope (the test, presenter.cpp) and inside namespace rex::graphics::gta4_native
// (graphics_system.cpp); every function is inline.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>

namespace quest_m1 {

// ---- eligibility (the recorder, at the start of the frame's refresh callback) ------------------------------------
// The first refusal in this order is the frame's reason (counted in the GTA4CPU m1 line). A refused frame takes
// today's synchronous path after the barrier (every handed-off tail done first).
enum Refuse : uint32_t {
  kOk = 0,
  kOff,         // cvar 0
  kSticky,      // async turned itself off (soft trip / tail fault) until the cvar goes 0 and back
  kFlush,       // not a title present (device 0: the flush present of a texture lock, a startup batch)
  kThread,      // not the GtaRecorder thread (no pipelined recording)
  kSlots,       // effective frames in flight != 2 (one slot: the slot of the last frame is reused at once)
  kDiag,        // a diagnostic that records after the drain or needs the frame drained (profiler, counters, traces)
  kTemporal,    // temporal frame / generated frame (paired presentation, its own queue submits)
  kPresenter,   // the presenter cannot defer: frame-rate pacing on, or it paints on the guest-output thread
  kNodrain,     // the nodrain arm (its own early release)
  kRetire,      // gta4_native_async_command_retire off (the retire hold needs the retirer)
  kStereo,      // decided at the frame end: the frame is not deferred to GtaVkPlay, or a stereo diagnostic is on
  kRefuseCount
};
inline const char* RefuseName(uint32_t r) {
  static const char* const kNames[kRefuseCount] = {"ok",   "off",      "sticky",   "flush",   "thread", "slots",
                                                   "diag", "temporal", "presenter", "nodrain", "retire", "stereo"};
  return r < kRefuseCount ? kNames[r] : "?";
}
struct FrameFacts {
  uint32_t mode = 0;
  bool sticky = false;
  bool title_present = false;
  bool recorder_thread = false;
  uint32_t frame_slots = 0;
  bool diagnostics = false;
  bool temporal = false;
  bool presenter_deferrable = false;
  bool nodrain = false;
  bool async_retire = false;
};
constexpr uint32_t Plan(const FrameFacts& f) {
  if (!f.mode) return kOff;
  if (f.sticky) return kSticky;
  if (!f.title_present) return kFlush;
  if (!f.recorder_thread) return kThread;
  if (f.frame_slots != 2) return kSlots;
  if (f.diagnostics) return kDiag;
  if (f.temporal) return kTemporal;
  if (!f.presenter_deferrable) return kPresenter;
  if (f.nodrain) return kNodrain;
  if (!f.async_retire) return kRetire;
  return kOk;
}

// ---- the 3-image guest output mailbox ----------------------------------------------------------------------------
// State word (presenter.cpp): acquired = bits 0-1 (consumers only), ready = bits 2-3 (producer only). Indices 0..2.
// Today's pick after the publication CAS made ready = writable (presenter.cpp, RefreshGuestOutput):
constexpr uint32_t TodayPick(uint32_t last_acquired, uint32_t writable) {
  return last_acquired == writable ? (writable + 1) % 3 : (3 - last_acquired - writable) % 3;
}
// Async: the image just written (`pending`) is parked until its tail submits; the next writable must be none of
// {acquired, ready, pending}. With three images and acquired != ready that set is all three: the unconsumed ready
// image is RETRACTED (ready := acquired, i.e. "nothing new"; the consumer re-acquires what it holds) and becomes
// writable -- a frame the consumer never looked at is dropped one tail earlier than the mailbox would drop it anyway.
// `violation`: pending was found acquired or ready (impossible: pending is never published before its tail).
struct Pick {
  uint32_t writable = 0;
  bool retract = false;
  bool violation = false;
};
constexpr Pick AsyncPick(uint32_t acquired, uint32_t ready, uint32_t pending) {
  Pick p;
  p.violation = acquired == pending || ready == pending;
  for (uint32_t i = 0; i < 3; ++i) {
    if (i != acquired && i != ready && i != pending) {
      p.writable = i;
      return p;
    }
  }
  p.writable = ready;  // {acquired, ready, pending} = {0, 1, 2}: acquired != ready
  p.retract = true;
  return p;
}
// The producer's pick when the image `pending` is parked (under the presenter's producer mutex). Lock-free against
// the consumers' CAS (acquired := ready), like the publication CAS.
template <class Atomic>
uint32_t PickWritableParked(Atomic& state, uint32_t pending, bool* retracted, bool* violation) {
  uint32_t s = state.load(std::memory_order_acquire);
  for (;;) {
    const Pick p = AsyncPick(s & 3u, s >> 2, pending);
    if (violation) *violation = p.violation;
    if (!p.retract) {
      if (retracted) *retracted = false;
      return p.writable;
    }
    const uint32_t acquired = s & 3u;
    if (state.compare_exchange_weak(s, acquired | (acquired << 2), std::memory_order_acq_rel,
                                    std::memory_order_acquire)) {
      if (retracted) *retracted = true;
      return p.writable;
    }
  }
}
// ready := index, acquired kept (the publication CAS of presenter.cpp). Returns the state before.
template <class Atomic>
uint32_t PublishReady(Atomic& state, uint32_t index) {
  uint32_t s = state.load(std::memory_order_relaxed);
  while (!state.compare_exchange_weak(s, (s & 3u) | (index << 2), std::memory_order_acq_rel,
                                      std::memory_order_relaxed)) {
  }
  return s;
}

// ---- the deferred publication (presenter, under its producer mutex) ----------------------------------------------
// Producer thread: Open() inside the refresher (the image of the refresh in progress), OnRefreshDone() when the
// refresher returned. Tail thread: Complete(token, ok) after the image's vkQueueSubmit returned (ok) or failed.
// The tail may complete before the presenter got back from the refresher (early): the presenter then publishes as
// today. A parked image is published by the tail itself.
class DeferredPublication {
 public:
  enum class State : uint8_t { kNone, kOpen, kCompletedEarly, kFailedEarly, kParked };
  enum class AfterRefresh : uint8_t {
    kToday,         // nothing deferred: today's publication (or today's failure)
    kPark,          // park the image (pending), pick the next writable with PickWritableParked, publish nothing now
    kPublishToday,  // the tail already submitted: publish now, as today
    kFailed,        // the tail's submit failed (or the refresh failed): publish nothing
  };
  enum class OnComplete : uint8_t {
    kIgnore,         // stale / cancelled token
    kRecorded,       // early: the producer publishes when it gets back
    kPublishParked,  // publish parked_index() now
    kFreeParked,     // the submit failed: the parked image goes back to the free set, unpublished
  };
  // 0 = refused (one deferral is already open or parked: the caller keeps today's path).
  uint64_t Open(uint32_t index) {
    if (state_ != State::kNone) return 0;
    state_ = State::kOpen;
    index_ = index;
    submission_ = 0;
    return ++token_;
  }
  // The renderer, once the submission is reserved (before the tail can run): the image's submission id (the
  // independent publish-before-submit check). A stale token is ignored.
  void SetSubmission(uint64_t token, uint64_t submission) {
    if (token && token == token_ && (state_ == State::kOpen || state_ == State::kParked)) submission_ = submission;
  }
  // Today's publication (the CAS + TodayPick) must not run while an image is parked: TodayPick may hand the parked
  // image out as the next writable (the producer would render into it before its submit, the tail would publish it
  // while written). Callers (the presenter's blank publication of an inactive refresh, a non-deferred refresh) hold
  // their publication back instead.
  bool BlocksTodayPublication() const { return state_ == State::kParked; }
  AfterRefresh OnRefreshDone(bool refresh_ok) {
    switch (state_) {
      case State::kNone:
      case State::kParked:  // (a parked image of an earlier refresh: not this one's business)
        return AfterRefresh::kToday;
      case State::kOpen:
        if (!refresh_ok) {
          state_ = State::kNone;  // cancelled: the tail's Complete is ignored
          ++cancelled_;
          return AfterRefresh::kFailed;
        }
        state_ = State::kParked;
        return AfterRefresh::kPark;
      case State::kCompletedEarly:
        state_ = State::kNone;
        ++early_;
        return refresh_ok ? AfterRefresh::kPublishToday : AfterRefresh::kFailed;
      case State::kFailedEarly:
        state_ = State::kNone;
        return AfterRefresh::kFailed;
    }
    return AfterRefresh::kToday;
  }
  OnComplete Complete(uint64_t token, bool ok) {
    if (!token || token != token_) {
      ++ignored_;
      return OnComplete::kIgnore;
    }
    switch (state_) {
      case State::kOpen:
        state_ = ok ? State::kCompletedEarly : State::kFailedEarly;
        return OnComplete::kRecorded;
      case State::kParked:
        state_ = State::kNone;
        return ok ? OnComplete::kPublishParked : OnComplete::kFreeParked;
      default:
        ++ignored_;
        return OnComplete::kIgnore;
    }
  }
  State state() const { return state_; }
  uint32_t index() const { return index_; }
  uint64_t submission() const { return submission_; }
  bool parked() const { return state_ == State::kParked; }
  uint64_t token() const { return token_; }
  // Window statistics (taken by the renderer's GTA4CPU m1 line).
  uint64_t early_ = 0, cancelled_ = 0, ignored_ = 0;

 private:
  State state_ = State::kNone;
  uint32_t index_ = UINT32_MAX;
  uint64_t token_ = 0;
  uint64_t submission_ = 0;
};

// ---- bounded waits (GPU hang safety) ---------------------------------
// The trips measure GtaVkPlay's PROGRESS, not how long a caller has waited (a heavy frame still playing -- loading,
// pipeline creation, a driver stall inside vkQueueSubmit -- makes every waiter wait long without anything stuck):
//   hard  a waiter aborts the process (fail fast) only when the progress counter (chunks played on GtaVkPlay + the
//         tail's own steps) has not moved for `hard` while a tail is outstanding: GtaVkPlay is stuck.
//   soft  the TAIL itself (End + Submit + publication + release, measured on GtaVkPlay from its start, i.e. after the
//         frame's last command played) took longer than `soft`: async turns itself off (sticky) and the first trip
//         is logged with the backlog. Waiters never trip soft.
class ProgressWatch {
 public:
  // How long `progress` has not changed as of now_ns (0 at the first observation and at every change).
  uint64_t Observe(uint64_t progress, uint64_t now_ns) {
    if (!started_ || progress != progress_) {
      started_ = true;
      progress_ = progress;
      since_ns_ = now_ns;
      return 0;
    }
    return now_ns > since_ns_ ? now_ns - since_ns_ : 0;
  }

 private:
  bool started_ = false;
  uint64_t progress_ = 0, since_ns_ = 0;
};
constexpr bool StallFatal(uint64_t stalled_ns, uint64_t hard_ns) { return stalled_ns >= hard_ns; }
constexpr bool TailSlow(uint64_t tail_ns, uint64_t soft_ns) { return tail_ns >= soft_ns; }

// ---- the independent publication check (presenter side) -----------------------------------------------------------
// The deferred image carries its reserved submission id; the tail sets the presenter's "submitted" marker right after
// its vkQueueSubmit returned. Every publication of a deferred image (the parked one by the tail, or the early one by
// the presenter as today) checks the marker: an id above it (or no id at all) is a publication before its submit.
constexpr bool PublishBeforeSubmit(uint64_t image_submission, uint64_t submitted_marker) {
  return !image_submission || submitted_marker < image_submission;
}

// ---- the tail's own order check (the oracle of mode 1 / 2) --------------------------------------------------------
// Steps numbered in execution order (0 = not done). Required: the submit happened; the publication and the title's
// present-slot release follow it; the "submitted" marker that releases every waiter is the very last step.
struct TailOrder {
  uint32_t submit = 0, publish = 0, release = 0, marker = 0;
};
constexpr bool OrderOk(const TailOrder& o) {
  if (!o.submit || !o.marker) return false;
  if (o.publish && o.publish < o.submit) return false;
  if (o.release && o.release < o.submit) return false;
  return o.marker > std::max(o.submit, std::max(o.publish, o.release));
}

// ---- counters of the GTA4CPU m1 line ------------------------------------------------------------------------------
enum Counter : uint32_t {
  kFrames,        // title frames seen by the callback while the line is on
  kAsync,         // ... handed to a tail
  kJoin,          // ... of which joined at once (mode 2)
  kRecEndNs,      // recorder wall from the stereo end to "submitted" (sync) / the tail handed off (+ join)
  kRecEndMaxNs,
  kRecDrainNs,    // sync frames: quest_stereo::EndFrame (the GtaVkPlay drain = end_wait)
  kRecCbEndNs,    // sync frames: vkEndCommandBuffer
  kRecSubmitNs,   // sync frames: queue lock + vkQueueSubmit
  kSyncFrames,    // title frames on the sync path (the three above are per sync frame)
  kTailNs,        // GtaVkPlay: the whole tail
  kTailEndNs,     // GtaVkPlay: vkEndCommandBuffer
  kTailSubmitNs,  // GtaVkPlay: queue lock + vkQueueSubmit
  kTailPostNs,    // GtaVkPlay: publication + title release
  kLagNs,         // hand-off -> the tail starts (GtaVkPlay still playing the frame: the old end_wait, now off-path)
  kLagMaxNs,
  kBacklog,       // GtaVkPlay chunks not yet played at the hand-off (sum; / async = mean queue depth)
  kDepthWaits, kDepthWaitNs,      // the recorder waited for the previous tail before reserving (depth 1)
  kBarrierWaits, kBarrierNs,      // W2: a sync frame / flush / readback / teardown waited for a tail
  kGateWaits, kGateNs,            // W1: a fence wait on a reserved id waited for its submit
  kW3Drains,      // stereo BeginFrame drained GtaVkPlay before an eye-size change
  kW3Slow,        // ... of which waited longer than trip_ms (a stall of abort_ms without progress aborts)
  kRetracts,      // presenter: an unconsumed ready image retracted for the next writable
  kEarly,         // presenter: the tail finished before the refresher returned (published as today)
  kTodayHeld,     // presenter: today's publication held back while an image was parked (a blank / inactive refresh)
  kSoftTrips,     // a tail took longer than trip_ms (async sticky-off; the first one logged with the backlog)
  kFaults, kOrderBad, kIdBad, kRetireBad, kViolations,
  kPubBeforeSubmit,  // presenter: a deferred image published before its submission's vkQueueSubmit (independent)
  kNcFired,
  kCounterCount
};

constexpr uint64_t kLineFrames = 300;  // as the GTA4CPU rec line

inline std::string Line(uint64_t window, uint32_t mode, uint32_t nc, bool sticky, const uint64_t* c,
                        const uint64_t* refused) {
  const double frames = double(c[kFrames] ? c[kFrames] : 1);
  const double async = double(c[kAsync] ? c[kAsync] : 1);
  const double sync = double(c[kSyncFrames] ? c[kSyncFrames] : 1);
  const auto ms = [](uint64_t ns, double n) { return double(ns) / 1e6 / n; };
  char text[2048];
  int n = std::snprintf(
      text, sizeof(text),
      "GTA4CPU m1 w=%llu mode=%u nc=%u sticky=%d frames=%llu async=%llu join=%llu sync=%llu "
      "rec_end_ms/f=%.3f rec_end_max=%.3f drain_ms/sf=%.3f cb_end_ms/sf=%.3f submit_ms/sf=%.3f "
      "tail_ms/af=%.3f tail_end/af=%.3f tail_sub/af=%.3f tail_post/af=%.3f lag_ms/af=%.3f lag_max=%.3f "
      "backlog/af=%.1f depth_waits=%llu depth_ms=%.3f barriers=%llu barrier_ms=%.3f gates=%llu gate_ms=%.3f "
      "w3=%llu w3_slow=%llu retracts=%llu early=%llu today_held=%llu soft_trips=%llu faults=%llu order_bad=%llu "
      "id_bad=%llu retire_bad=%llu violations=%llu pub_before_submit=%llu nc_fired=%llu refused=",
      (unsigned long long)window, mode, nc, int(sticky), (unsigned long long)c[kFrames],
      (unsigned long long)c[kAsync], (unsigned long long)c[kJoin], (unsigned long long)c[kSyncFrames],
      ms(c[kRecEndNs], frames), ms(c[kRecEndMaxNs], 1.0), ms(c[kRecDrainNs], sync), ms(c[kRecCbEndNs], sync),
      ms(c[kRecSubmitNs], sync), ms(c[kTailNs], async), ms(c[kTailEndNs], async), ms(c[kTailSubmitNs], async),
      ms(c[kTailPostNs], async), ms(c[kLagNs], async), ms(c[kLagMaxNs], 1.0), double(c[kBacklog]) / async,
      (unsigned long long)c[kDepthWaits], ms(c[kDepthWaitNs], 1.0), (unsigned long long)c[kBarrierWaits],
      ms(c[kBarrierNs], 1.0), (unsigned long long)c[kGateWaits], ms(c[kGateNs], 1.0),
      (unsigned long long)c[kW3Drains], (unsigned long long)c[kW3Slow], (unsigned long long)c[kRetracts],
      (unsigned long long)c[kEarly], (unsigned long long)c[kTodayHeld], (unsigned long long)c[kSoftTrips],
      (unsigned long long)c[kFaults], (unsigned long long)c[kOrderBad], (unsigned long long)c[kIdBad],
      (unsigned long long)c[kRetireBad], (unsigned long long)c[kViolations], (unsigned long long)c[kPubBeforeSubmit],
      (unsigned long long)c[kNcFired]);
  std::string line(text, n > 0 ? std::min<size_t>(size_t(n), sizeof(text) - 1) : 0);
  bool any = false;
  for (uint32_t r = 1; r < kRefuseCount; ++r) {
    if (!refused[r]) continue;
    char part[48];
    const int m = std::snprintf(part, sizeof(part), "%s%s:%llu", any ? "," : "", RefuseName(r),
                                (unsigned long long)refused[r]);
    if (m > 0) line.append(part, std::min<size_t>(size_t(m), sizeof(part) - 1));
    any = true;
  }
  if (!any) line += "0";
  return line;
}

}  // namespace quest_m1
