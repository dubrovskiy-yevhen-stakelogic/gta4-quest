// The XR thread's part of the colour (+ MV / depth) image prefetch after xrEndFrame, included by quest_xr.cpp inside
// class Presenter (private), after xr2d_presenter.inc.
// Logic: xr_prefetch_logic.h. debug.gta4.xr_prefetch at launch (PfSetup, the XR session is created; the prop is read
// there once in every case): unset / "" = pf_launch_ false for the session - every hook below is behind
// `if (pf_launch_) [[unlikely]]`, so no further prop read, no clock, no OpenXR / Vulkan call, no line (HEAD apart from
// that one read at session create). Set: one launch line ("XR prefetch: ..." or "XR prefetch
// refused: ..."), the value re-read at 1 Hz after xrEndFrame (hot: 0 = today's inline path, 1 colour, 2 colour + MV /
// depth on the same budget; one line per change, and the change resets the valve), the 5 s "XR prefetch" line. No
// Vulkan object, submit or GPU wait is added in any mode (the only new waits are xrWaitSwapchainImage with a bounded
// timeout).
// Hooks (one line each): Create -> PfSetup (after Xr2Setup); Frame -> PfAfterWaitFrame (after xrWaitFrame) /
// PfAfterEndFrame (before M29AfterEndFrame); CopyToSwapchain -> PfCopyImage / PfTodayWaited; M29AfterEndFrame /
// M29PrefetchOne -> pf_mv_frame_ / pf_deadline_ns_ (mode 2), pf_mv_wake_ns_ (mode 1) and PfMvDone; PollEvents ->
// PfSessionState; Run -> PfReport; Destroy -> PfDestroy (before xrDestroySwapchain).

  quest_xrpf::Resolved pf_res_;
  bool pf_launch_ = false;       // the latched bool (prop set at launch, not refused)
  int pf_wanted_ = -1;           // ParsePrefetch at launch (-1 unset)
  int pf_mode_ = 0, pf_prop_ = 0;
  int64_t pf_read_ns_ = 0;       // the next hot re-read
  int64_t pf_copy_t0_ = 0;       // CopyToSwapchain: the start of today's acquire + wait (its copy wait sample)
  int64_t pf_deadline_ns_ = 0;   // this frame's prefetch deadline (now + budget)
  int64_t pf_block_t0_ = 0;      // this frame's prefetch start (block sample)
  bool pf_mv_frame_ = false;     // mode 2, this frame: M29AfterEndFrame's MV / depth waits run to pf_deadline_ns_
  // Mode 1, this frame, the colour prefetch waited: M29AfterEndFrame's MV / depth budget ends no later than the next
  // wake - 2 ms (quest_xrpf::MvBudgetEnd); 0 = today's 2 ms.
  int64_t pf_mv_wake_ns_ = 0;
  quest_xrpf::WakeClock pf_clock_;
  quest_xrpf::Ticket pf_tk_;
  quest_xrpf::Valve pf_valve_;
  quest_xrpf::Stats pf_st_;

  void PfSetup() {
    char text[PROP_VALUE_MAX] = {};
    pf_wanted_ = __system_property_get("debug.gta4.xr_prefetch", text) > 0 ? quest_xrpf::ParsePrefetch(text) : -1;
    pf_res_ = quest_xrpf::ResolvePrefetch(pf_wanted_, g3_mode_, M29L().appsw.mode, M29L().appsw.topo);
    if (pf_wanted_ < 0) return;  // HEAD exactly
    if (pf_res_.refused) {
      QLOG(ANDROID_LOG_ERROR, "XR prefetch refused: %s (debug.gta4.xr_prefetch %d); today's inline image wait",
           quest_xrpf::RefuseName(pf_res_.refused), pf_wanted_);
      return;
    }
    pf_launch_ = true;
    pf_mode_ = pf_prop_ = pf_res_.mode;
    pf_st_.Reset();
    QLOG(ANDROID_LOG_WARN,
         "XR prefetch: debug.gta4.xr_prefetch %d -> mode %d (%s); budget clamp(wake + interval - 2 ms - now, 1..20 ms), "
         "acquired ticket finished inline with 100 ms, valve 3 s; hot at 1 Hz",
         pf_wanted_, pf_mode_,
         pf_mode_ == 0   ? "off: today's inline path, line only"
         : pf_mode_ == 1 ? "colour"
                         : (M29L().appsw.mode ? "colour + MV / depth" : "colour + MV / depth (no AppSW probe: colour)"));
  }

  // Frame, right after xrWaitFrame returned.
  void PfAfterWaitFrame(const XrFrameState& fs) {
    const int64_t now = M29MonoNs();
    const int64_t prev = pf_clock_.last;
    pf_clock_.Observe(now, int64_t(fs.predictedDisplayPeriod));
    if (prev > 0 && now > prev) pf_st_.wake_ms.Add(double(now - prev) * 1e-6);
    pf_mv_frame_ = false;
    pf_mv_wake_ns_ = 0;
  }

  // Frame, after xrEndFrame (before M29AfterEndFrame): the hot prop, then the colour prefetch.
  void PfAfterEndFrame() {
    const int64_t now = M29MonoNs();
    pf_mv_frame_ = false;
    pf_mv_wake_ns_ = 0;
    if (now >= pf_read_ns_) {
      pf_read_ns_ = now + 1000000000;
      char text[PROP_VALUE_MAX] = {};
      __system_property_get("debug.gta4.xr_prefetch", text);
      const int v = quest_xrpf::ParseHot(text);
      if (v != pf_prop_) {
        QLOG(ANDROID_LOG_WARN, "XR prefetch %d (was %d); valve reset (trips %u%s)%s", v, pf_prop_, pf_valve_.Trips(),
             pf_valve_.Off() ? ", was OFF" : pf_valve_.Active(now) ? ", was OPEN" : "",
             pf_tk_.state != quest_xrpf::kTkNone ? "; the ticket held goes to the next copy" : "");
        pf_prop_ = pf_mode_ = v;
        pf_valve_.Reset();  // one start's trips (per-start hot A/B) never carry into the next value
      }
    }
    ++pf_st_.frames;
    if (pf_tk_.Stale(swapchain_generation_)) {
      pf_tk_.Drop();
      ++pf_st_.dropped;
    }
    quest_xrpf::PfIn in;
    in.launch = pf_launch_;
    in.mode = pf_mode_;
    in.valve = pf_valve_.Active(now);
    in.swapchain = swapchain_ != XR_NULL_HANDLE && !failed_ && !G3XrLive();
    in.ticket_state = pf_tk_.state;
    in.today_acquired = acquired_index_ >= 0;
    const int act = quest_xrpf::PrefetchDecide(in);
    ++pf_st_.act[act];
    if (!quest_xrpf::PfWaits(act)) return;
    Xr& x = X();
    pf_block_t0_ = now;
    const int64_t budget = quest_xrpf::Budget(pf_clock_.last, pf_clock_.interval, now);
    pf_deadline_ns_ = now + budget;
    pf_st_.budget_ms.Add(double(budget) * 1e-6);
    if (act == quest_xrpf::kPfAdopt) {
      pf_tk_.Adopt(uint32_t(acquired_index_), swapchain_generation_);
      acquired_index_ = -1;
    }
    if (pf_tk_.NextCall() == 1) {
      uint32_t image = 0;
      XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
      const XrResult a = x.AcquireSwapchainImage(swapchain_, &acquire, &image);
      ++pf_st_.acquires;
      if (!pf_tk_.Acquired(XR_SUCCEEDED(a), image, swapchain_generation_)) {
        ++pf_st_.acquire_fail;
        ++acquire_failures_;  // (the XR present line's "acquire fail", as today's path counts it)
        last_failure_ = a;
        return;  // (no ticket: the next copy acquires on today's path)
      }
    }
    if (pf_tk_.NextCall() == 2) {
      const int64_t t0 = M29MonoNs();
      XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
      wait.timeout = XrDuration(std::max<int64_t>(pf_deadline_ns_ - t0, 0));
      const int r = PfClassify(x.WaitSwapchainImage(swapchain_, &wait));
      const int64_t t1 = M29MonoNs();
      ++pf_st_.waits;
      pf_st_.wait_ms.Add(double(t1 - t0) * 1e-6);
      if (pf_tk_.Waited(r)) ++pf_st_.done;
      if (r == quest_xrpf::kWaitTimeout) ++pf_st_.timeouts;
      if (r == quest_xrpf::kWaitError) ++pf_st_.errors;
      if (r == quest_xrpf::kWaitLossPending) ++pf_st_.loss_pending;
      // late only when the wait crossed the wake (started before next - 2 ms, returned after next); a frame that was
      // already inside the margin / past the wake is not this wait's doing (the wake p50 / p99 of both arms judge
      // "xrWaitFrame later").
      const bool late = quest_xrpf::LateWait(t0, t1, pf_clock_.NextWake());
      if (late) ++pf_st_.late;
      const int note = pf_valve_.NoteWait(t1, r, late);
      if (note != quest_xrpf::Valve::kNoteNone)
        QLOG(ANDROID_LOG_ERROR, "XR prefetch valve: %s -> today's inline path for %s (trip %u)",
             quest_xrpf::Valve::WhyName(pf_valve_.Why()), note == quest_xrpf::Valve::kNoteOff ? "the session" : "3 s",
             pf_valve_.Trips());
    } else if (act == quest_xrpf::kPfResume || act == quest_xrpf::kPfAdopt || act == quest_xrpf::kPfAcquire) {
      ++pf_st_.rewait;  // (unreachable: a waited ticket is kPfHeld; counted, never waited)
    }
    if (quest_xrpf::MvOnBudget(pf_mode_, m29_appsw_)) {
      pf_mv_frame_ = true;  // M29AfterEndFrame: the MV / depth waits on what is left of pf_deadline_ns_
      ++pf_st_.mv_frames;
    } else {
      pf_mv_wake_ns_ = pf_clock_.NextWake();  // mode 1: M29AfterEndFrame caps the MV / depth at wake - 2 ms
      pf_st_.block_ms.Add(double(M29MonoNs() - pf_block_t0_) * 1e-6);
    }
  }

  // M29AfterEndFrame, mode 2 frames, after the MV / depth prefetch.
  void PfMvDone() {
    pf_mv_frame_ = false;
    pf_st_.block_ms.Add(double(M29MonoNs() - pf_block_t0_) * 1e-6);
  }

  static int PfClassify(XrResult r) {
    return r == XR_SUCCESS               ? quest_xrpf::kWaitOk
           : r == XR_TIMEOUT_EXPIRED     ? quest_xrpf::kWaitTimeout
           : r == XR_SESSION_LOSS_PENDING ? quest_xrpf::kWaitLossPending
                                          : quest_xrpf::kWaitError;
  }

  // CopyToSwapchain, before today's acquire: 1 = *image is waited (the ticket's; SubmitCopy releases it), 0 = no image
  // this frame (an acquired ticket's inline wait did not complete: it stays acquired), -1 = today's path.
  int PfCopyImage(uint32_t* image) {
    const int64_t t0 = M29MonoNs();
    pf_copy_t0_ = t0;
    if (pf_tk_.Stale(swapchain_generation_)) {
      pf_tk_.Drop();
      ++pf_st_.dropped;
    }
    const int path = quest_xrpf::CopyDecide(pf_launch_, pf_tk_.state);
    if (path == quest_xrpf::kCopyWaited) {
      pf_tk_.Take(image);
      ++pf_st_.used;
      pf_st_.copy_ms.Add(double(M29MonoNs() - t0) * 1e-6);
      return 1;
    }
    if (path == quest_xrpf::kCopyFinish) {
      XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
      // today's cap; C6: 2 ms with AppSW live (ColorWaitNs, the 8 Hz lock of the earlier version)
      wait.timeout = XrDuration(std::min<int64_t>(quest_xrpf::kInlineCapNs, ColorWaitNs()));
      const XrResult waited = X().WaitSwapchainImage(swapchain_, &wait);
      ++pf_st_.finish;
      if (!pf_tk_.Waited(PfClassify(waited))) {
        ++pf_st_.finish_fail;
        ++wait_failures_;
        last_failure_ = waited;
        return 0;
      }
      if (waited == XR_SESSION_LOSS_PENDING) ++pf_st_.loss_pending;
      pf_tk_.Take(image);
      pf_st_.copy_ms.Add(double(M29MonoNs() - t0) * 1e-6);
      return 1;
    }
    return -1;
  }
  // CopyToSwapchain, today's path, after its wait succeeded.
  void PfTodayWaited() {
    ++pf_st_.today;
    pf_st_.copy_ms.Add(double(M29MonoNs() - pf_copy_t0_) * 1e-6);
  }

  // PollEvents: a session state change keeps the ticket (the swapchain lives with the session).
  void PfSessionState() {
    if (pf_tk_.state != quest_xrpf::kTkNone) ++pf_st_.session_kept;
  }

  void PfReport(double seconds) {
    char line[1400];
    quest_xrpf::FormatReport(line, sizeof(line), pf_st_, pf_mode_, pf_prop_, seconds, pf_valve_.Active(M29MonoNs()),
                             pf_valve_.Off(), pf_valve_.Trips(), pf_valve_.Why());
    QLOG(ANDROID_LOG_WARN, "%s", line);
    pf_st_.Reset();
  }

  // Destroy, before xrDestroySwapchain: destroying the swapchain releases the ticket's image.
  void PfDestroy() {
    pf_tk_.Drop();
    pf_mv_frame_ = false;
  }
