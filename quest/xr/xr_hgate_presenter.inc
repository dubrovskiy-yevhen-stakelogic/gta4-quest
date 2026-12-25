// D2 "xr-hgate" Stage A: the XR thread's part, included inside class Presenter (quest_xr.cpp, beside
// xr_dl_presenter.inc). Every hook is behind `if (hg_launch_) [[unlikely]]` and does stores (+ notify_one) only: never
// HgDev::m, a queue lock or the tape. With debug.gta4.xr_hgate unset (g_hg_on false) hg_launch_ stays false for the
// session: nothing here runs.
//  * HgAfterWaitFrame (beside PfAfterWaitFrame): the wake (CLOCK_MONOTONIC), the RDR1 wake EMA, the wake epoch;
//  * HgXr2Submitted (after the XR-2 submit of CopyToSwapchain and its empty fallback; the overlay uploads are counted
//    only): the XR-2 epoch, the frame decided; the jump counters (a batch held / gated work outstanding at the submit,
//    a D1 in-flight XR-2 behind a held batch);
//  * HgFrameDecided (after PaceAfterImages): a frame without a new image decided "no copy";
//  * HgSessionEnd (Destroy): no XR frame pending any more (the gate sees "far": no hold without an XR thread).

  bool hg_launch_ = false;  // debug.gta4.xr_hgate latched and the gate installed at this session's start
  quest_xrpf::WakeClock hg_clock_;

  void HgSetup() {
    hg_launch_ = HgOn() && HgD().installed.load(std::memory_order_acquire);
    hg_clock_ = quest_xrpf::WakeClock{};
  }

  void HgAfterWaitFrame(const XrFrameState& frame_state) {
    HgDev& v = HgD();
    const int64_t now = HgNow();
    hg_clock_.Observe(now, int64_t(frame_state.predictedDisplayPeriod));
    v.xr_interval_ns.store(hg_clock_.interval, std::memory_order_relaxed);
    v.xr_wake_ns.store(now, std::memory_order_relaxed);
    v.xr_wake_epoch.fetch_add(1, std::memory_order_release);
  }

  // kind 0: the frame's XR-2 (or the empty fallback of a failed one); 1: an overlay upload on the XR queue (counted).
  void HgXr2Submitted(int kind, bool dl_inflight) {
    HgDev& v = HgD();
    if (kind != 0) {
      v.overlay_submits.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    const bool held = v.held_now.load(std::memory_order_relaxed);
    if (held || v.inflight_now.load(std::memory_order_relaxed)) v.xr2_opp.fetch_add(1, std::memory_order_relaxed);
    if (held) v.xr2_jump.fetch_add(1, std::memory_order_relaxed);
    if (held && dl_inflight) v.d1_behind.fetch_add(1, std::memory_order_relaxed);
    v.xr2_epoch.fetch_add(1, std::memory_order_release);
    v.xr_done_epoch.store(v.xr_wake_epoch.load(std::memory_order_acquire), std::memory_order_release);
    v.cv.notify_one();
  }

  void HgFrameDecided(bool new_image) {
    HgDev& v = HgD();
    const uint64_t wake = v.xr_wake_epoch.load(std::memory_order_acquire);
    if (v.xr_done_epoch.load(std::memory_order_acquire) >= wake) return;  // (its XR-2 was submitted)
    if (!new_image) v.xr_nocopy_epoch.fetch_add(1, std::memory_order_release);
    v.xr_done_epoch.store(wake, std::memory_order_release);
    v.cv.notify_one();
  }

  void HgSessionEnd() {
    if (!hg_launch_) return;
    HgDev& v = HgD();
    v.xr_done_epoch.store(v.xr_wake_epoch.load(std::memory_order_acquire), std::memory_order_release);
    v.xr_wake_ns.store(0, std::memory_order_release);
    hg_launch_ = false;
  }
