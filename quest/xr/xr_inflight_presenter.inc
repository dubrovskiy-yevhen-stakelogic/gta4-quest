// The XR thread's part of the XR-2 in-flight latch, included by quest_xr.cpp inside class Presenter (private), after
// xr_win_presenter.inc. Logic: xr_inflight_logic.h. debug.gta4.xr_inflight (launch): unset / 0 = nothing here runs
// (Xr2Latch() false, xr2_res_.stats false: Frame, CopyToSwapchain and SubmitCopy take today's fence_ path, no line); 1
// = today's gate + the "XR inflight" line; 2 / 3 = the latch (Xr2Latch()): every XR-2 submit gets its own record
// {fence, held slot, P2 pass state, xr_ts pair}. Hooks (one line each): Create -> Xr2Setup (before M29SessionCreated:
// P2 sizes its UBO / queries per slot when the latch is on); Frame -> Xr2FrameReap (instead of the copy_pending_ poll)
// / Xr2SingleSeen (n 1 stats); CopyToSwapchain -> Xr2BeginCopy (instead of the fence_ wait); SubmitCopy ->
// Xr2SubmitFence / Xr2Drain (capture, check, mode 0 / 2, a fallback) / Xr2Submitted; PrerecordedCopy (stale set) /
// AppswP2DropPrerec / AppswP2Destroy -> Xr2Drain; Destroy -> Xr2Destroy (after DeviceWaitIdle); Run -> Xr2Report.

  struct Xr2Rec {
    VkFence fence = VK_NULL_HANDLE;
    bool p2 = false;          // the P2 MV pass rode in this submit (AppswP2HandToRecord)
    int64_t p2_ns = 0;        // its submit time (the 250 ms fence trip)
    int p2_qbase = 0;         // its timestamp pair in a_qp_
    int ts_pair = -1;         // the G0 XR-2 pair (gta4_quest_xr_ts), -1 none
    bool xr2d = false;        // XR2D: this submit drew (its pair feeds the trip; the watchdog)
    bool xr2d_reported = false;  // its watchdog event fired
    // xr_dl_presenter.inc; false without it: this XR-2 waits xr1_tl >= dl_serial (an in-flight pick of slot dl_slot):
    // reaped only when the slot's XR-1 fence is SUCCESS too ("xr1 pending"), its slot given back through the side
    // effects of UpdateFinishedWrites (DlReapSlot); dl_pdt_ns / dl_counted / dl_bucket: gpu_late.
    bool dl = false, dl_tripped = false, dl_lag = false, dl_counted = false;
    int dl_slot = -1, dl_bucket = -1;
    uint64_t dl_serial = 0;
    int64_t dl_xr1_ns = 0, dl_pdt_ns = 0;
    // [R1-1] the first moment its slot's XR-1 fence was seen SUCCESS (0: not yet): the age base of its P2 / XR2D fence
    // trips (quest_dl::DlXr2AgeBase); dl_pace_window: the xr-pace window its take was counted in (gpu_late)
    int64_t dl_xr1_seen_ns = 0;
    uint32_t dl_pace_window = 0;
    // D1 launched; measurement only: the CPU time read before its vkQueueSubmit (0: none) - the lower side of the
    // observation bound of its reap (quest_dl::DlObsBound; no poll time is used).
    int64_t dl_sub_ns = 0;
  };
  quest_xr2::Ring xr2_ring_;
  Xr2Rec xr2_[quest_xr2::kMaxRecords];
  quest_xr2::Resolved xr2_res_;
  quest_xr2::Stats xr2_st_;
  int xr2_wanted_ = 0;
  int xr2_cur_ = -1;           // SubmitCopy: the record of this copy (-1: fence_, today's path)
  int64_t xr2_single_ns_ = 0;  // n 1 with stats: the submit time of the copy under fence_
  // Xr2Destroy's reap after DeviceWaitIdle (nothing of a record can still run: a D1 wait that failed there releases
  // it); xr2_reap_ns_: Xr2ReapAll's poll time (the D1 records' observation base).
  bool xr2_idle_ = false;
  int64_t xr2_reap_ns_ = 0;

  bool Xr2Latch() const { return xr2_res_.records > 1; }

  void Xr2Setup() {
    char text[PROP_VALUE_MAX] = {};
    // default: unset = 2 while AppSW (debug.gta4.xr_appsw != 0) is on (lock_curve L1: new images 27.88 -> 32.81/s,
    // dropped 8.4 -> 2.7/s, full 0), else 0 = today (the 72 Hz path is not A/B-tested with the latch). An explicit
    // value always wins (0 = today's single fence_).
    const bool set = __system_property_get("debug.gta4.xr_inflight", text) > 0;
    xr2_wanted_ = set ? quest_xr2::ParseInflight(text) : (M29L().appsw.mode != 0 ? 2 : 0);
    xr2_res_ = quest_xr2::ResolveInflight(xr2_wanted_, g3_mode_, M29L().appsw.mode, M29L().appsw.topo);
    xr2_st_.Reset();
    xr2_ring_.Init(1);
    if (!xr2_wanted_) return;  // HEAD exactly
    if (Xr2Latch()) {
      State& s = S();
      VkFenceCreateInfo info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
      info.flags = VK_FENCE_CREATE_SIGNALED_BIT;
      for (int r = 0; r < xr2_res_.records; ++r) {
        if (s.vk.CreateFence(s.device, &info, nullptr, &xr2_[r].fence) != VK_SUCCESS) {
          xr2_[r].fence = VK_NULL_HANDLE;
          for (Xr2Rec& rec : xr2_) {
            if (rec.fence) s.vk.DestroyFence(s.device, rec.fence, nullptr);
            rec = Xr2Rec{};
          }
          xr2_res_.records = 1;
          xr2_res_.refused = quest_xr2::kRefuseFence;
          break;
        }
      }
      xr2_ring_.Init(xr2_res_.records);
    }
    QLOG(ANDROID_LOG_WARN, "XR inflight: debug.gta4.xr_inflight %d -> %d XR-2 submit(s) in flight%s%s%s", xr2_wanted_,
         xr2_res_.records, xr2_res_.refused ? " (latch refused: " : "", quest_xr2::RefuseName(xr2_res_.refused),
         xr2_res_.refused ? ")" : "");
  }

  // Every pending record polled once (wait: waited for first, P2's 250 ms trip honoured); signalled ones give their
  // slot back, their P2 timestamps and xr_ts pair are read.
  void Xr2ReapAll(bool wait) {
    State& s = S();
    Device& d = s.vk;
    const int64_t now = M29MonoNs();
    xr2_reap_ns_ = now;
    xr2_ring_.Reap(
        now,
        [&](int r) {
          Xr2Rec& rec = xr2_[r];
          if (rec.dl) [[unlikely]] return DlRecordSignalled(r, wait);  // + the XR-1 fence, bounded
          if (wait) {
            if (rec.p2 && appsw_p2_) {  // AppswP2FenceGate's rule for this record's pass
              const int64_t left = AppswTrip::kFenceLimitNs - (M29MonoNs() - rec.p2_ns);
              if (d.WaitForFences(s.device, 1, &rec.fence, VK_TRUE, uint64_t(std::max<int64_t>(left, 0))) ==
                      VK_TIMEOUT &&
                  AppswP2RecordPending(rec.p2_ns))
                ++xr2_st_.p2_trips;
            }
            if (dt_on_) [[unlikely]] DtBoundedFenceWait(rec.fence, "drain");  // D0 [ADD 7f]: bit 1 live
            // D1 [7f]: with D1 launched a finished pick's record queued behind an in-flight one waits in bounded
            // slices too (never UINT64_MAX). A failed wait (a Vulkan error) is not done - the record stays pending
            // (but at the teardown after DeviceWaitIdle)
            if (dl_launch_) [[unlikely]] return DlBoundedFenceWait(rec.fence, "drain") || xr2_idle_;
            d.WaitForFences(s.device, 1, &rec.fence, VK_TRUE, UINT64_MAX);
            return true;
          }
          const VkResult polled = d.GetFenceStatus(s.device, rec.fence);
          if (polled == VK_SUCCESS) return true;
          if (dl_launch_) [[unlikely]] DlPolled(rec, int(polled), "XR-2 poll");  // (D1 only)
          if (rec.p2 && AppswP2RecordPending(rec.p2_ns)) ++xr2_st_.p2_trips;  // AppswP2Poll(false)'s rule
          return false;
        },
        [&](int r, const quest_xr2::Record& done, int64_t seen_ns) {
          Xr2Rec& rec = xr2_[r];
          if (!wait) {
            xr2_st_.seen.Add(double(seen_ns) * 1e-6);
            ++xr2_st_.reaped;
          }
          uint64_t c479[2]={};
          if (rec.p2) {
            if (dt_on_ && rec.ts_pair >= 0 && Cx479Enabled()) AppswP2ReadPass(rec.p2_qbase,c479);
            else AppswP2RecordDone(rec.p2_qbase);
          }
          rec.p2 = false;
          if (rec.ts_pair >= 0) {
            const double ns = XrTs2().Collect(uint32_t(rec.ts_pair));
            if (dl_launch_) [[unlikely]] DlXr2Collected(rec, wait ? M29MonoNs() : now);  // D1 (before D0 consumes it)
            if (xr2d_launch_) [[unlikely]] Xr2dNoteNs(ns, rec.xr2d);  // A3 XR2D (trip, report)
            if (dt_on_) [[unlikely]] DtXr2Collected(rec.ts_pair, wait ? M29MonoNs() : now,c479);
          } else if (dl_launch_) [[unlikely]] {
            DlMeasureLate(rec, 0, 0.0);  // a copy without an XR-2 pair (counted, not sampled)
          }
          rec.ts_pair = -1;
          rec.xr2d = rec.xr2d_reported = false;
          if (r == xr2d_check_stuck_rec_) [[unlikely]] xr2d_check_stuck_rec_ = -1;  // A3 XR2D: that check is done
          const bool dl_rec = rec.dl;
          rec.dl = false;
          if (dl_rec && done.slot >= 0) [[unlikely]] {
            DlReapSlot(done.slot);  // D1 [7a]: UpdateFinishedWrites' side effects once, then kReady
          } else if (done.slot >= 0) {
            ReturnSlot(done.slot);
          }
        });
  }

  // Frame: false = every record pending (copy busy: no take this frame, as today's pending fence_). also false while
  // D1's hold lasts (a D1 wait failed; dl_hold_ is never set without D1).
  bool Xr2FrameReap() {
    Xr2ReapAll(false);
    if (xr2d_launch_) [[unlikely]] Xr2dWatchRecords();  // A3 XR2D (8.3): pending draws > 500 ms
    if (dl_hold_ && DlHoldStays()) [[unlikely]] return false;
    return !xr2_ring_.Full();
  }

  // Waits for every record (nothing of XR-2 pending afterwards): capture / check copies, modes 0 / 2 (one command
  // buffer reused per copy), a stale plan-A set, a P2 prerec drop, teardown. True = nothing pending afterwards; false
  // only with D1 launched, when a wait failed with a Vulkan error (the record keeps what it holds): a caller that frees
  // or resets what a record may use must not go on (SubmitCopy / PrerecordedCopy / Xr2dEnsureRing / AppswP2DropPrerec /
  // AppswP2Destroy check it). Without D1 every wait is today's UINT64_MAX one: true.
  bool Xr2Drain(int why) {
    if (!Xr2Latch() || xr2_ring_.Pending() == 0) return true;
    ++xr2_st_.drains[std::clamp(why, 0, int(quest_xr2::kDrainCount) - 1)];
    // A3 XR2D (8.4): pending draws first in 250 ms slices (2 s, a fence event on timeout). The copy paths that drain
    // behind draws are gated in CopyToSwapchain (Xr2dLatchGate: a skipped XR frame, no wait); a drain that still
    // meets a draw > 2 s (a set-gen rebuild, a P2 drop, a fallback) must not free what it reads, so the wait below
    // follows.
    if (xr2d_launch_) [[unlikely]]
      if (!Xr2dWaitDraws(false))
        QLOG(ANDROID_LOG_ERROR, "xr2d: drain %d behind a draw not done in 2 s; waiting (objects in flight)", why);
    Xr2ReapAll(true);
    return xr2_ring_.Pending() == 0;
  }

  // n 1 with stats: Frame saw fence_ signalled (copy_pending_ was set by SubmitCopy).
  void Xr2SingleSeen() {
    xr2_st_.seen.Add(double(M29MonoNs() - xr2_single_ns_) * 1e-6);
    ++xr2_st_.reaped;
  }

  // CopyToSwapchain (latch): the record this copy takes. Frame reaped and found one free; none (a failed copy left
  // nothing, so only defensive): wait for the oldest.
  bool Xr2BeginCopy() {
    xr2_cur_ = xr2_ring_.FreeRecord();
    if (xr2_cur_ < 0) {
      Xr2Drain(quest_xr2::kDrainOther);
      xr2_cur_ = xr2_ring_.FreeRecord();
    }
    return xr2_cur_ >= 0;
  }
  VkFence Xr2SubmitFence() const { return xr2_cur_ >= 0 ? xr2_[xr2_cur_].fence : fence_; }

  // SubmitCopy after a successful submit. ts_pair: the XR-2 pair armed for it (-1 none / skipped).
  void Xr2Submitted(int slot, int ts_pair) {
    const int pending = xr2_ring_.Pending();
    ++xr2_st_.submits;
    ++xr2_st_.pending_at_submit[std::clamp(pending, 0, quest_xr2::kMaxRecords - 1)];
    xr2_st_.max_pending = std::max<uint32_t>(xr2_st_.max_pending, uint32_t(pending + 1));
    if (xr2_cur_ < 0) {  // n 1 (stats only): fence_ / copy_slot_ / copy_pending_ as today
      xr2_single_ns_ = M29MonoNs();
      return;
    }
    Xr2Rec& rec = xr2_[xr2_cur_];
    AppswP2HandToRecord(&rec.p2, &rec.p2_ns, &rec.p2_qbase);
    rec.ts_pair = ts_pair;
    rec.xr2d = xr2d_cur_draw_;  // A3 XR2D
    rec.xr2d_reported = false;
    if (dl_launch_) [[unlikely]] DlRecordSubmitted(xr2_cur_, slot);  // In-flight pick -> record
    if (ts_pair >= 0) g_xr_ts2_pending = -1;  // read at this record's reap, not at the next copy (XrTsXr2Finished)
    xr2_ring_.Submit(xr2_cur_, slot, M29MonoNs());
  }

  // Destroy, after DeviceWaitIdle: slots back, fences gone, the latch off.
  void Xr2Destroy() {
    State& s = S();
    xr2_idle_ = true;  // (after DeviceWaitIdle every record is released, a failed D1 wait too)
    if (Xr2Latch()) Xr2ReapAll(true);
    xr2_idle_ = false;
    for (Xr2Rec& rec : xr2_) {
      if (rec.fence && s.device) s.vk.DestroyFence(s.device, rec.fence, nullptr);
      rec = Xr2Rec{};
    }
    xr2_res_.records = 1;
    xr2_ring_.Init(1);
    xr2_cur_ = -1;
  }

  // Run, right after "XR present" (same window).
  void Xr2Report(double seconds, uint32_t presenter_copies) {
    char line[640];
    quest_xr2::FormatReport(line, sizeof(line), xr2_st_, xr2_res_, xr2_wanted_, seconds, frames_, new_images_,
                            presenter_copies, copy_busy_frames_, period_ms_);
    QLOG(ANDROID_LOG_WARN, "%s", line);
    xr2_st_.Reset();
  }
