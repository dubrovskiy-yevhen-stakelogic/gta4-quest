// The XR thread's part of the submit-time in-flight latch, included by quest_xr.cpp inside class Presenter (private),
// after xr_inflight_presenter.inc. Logic: xr_dl_logic.h; the device / paint-thread side: xr_dl.inc.
// debug.gta4.xr_latch_submit unset at the session: dl_launch_ false, every hook is `if (dl_launch_) [[unlikely]]` (or
// reads dl_allow_ / dl_pick_.inflight, which stay false): no prop read after the session's one, no Vulkan object, no
// submit, no wait, no line. Set (any value): the hooks run, "0" = today's kReady path with the 5 s "XR dl" line.
// Hooks (one line each): Create -> DlSetup (after PfSetup); Frame -> DlFrameGate (before the copy block), DlAfterImages
// (after it), DlRestore (a failed copy of an in-flight pick instead of ReturnSlot); TakeSlotForTarget / TakeNewestSlot
// -> DlSlotEligible + DlAfterTakeLocked; SubmitCopy -> capture / check refused for an in-flight pick, DlAddWait (the
// xr1_tl wait at ALL_COMMANDS), the bounded capture / check wait; Xr2Submitted -> DlRecordSubmitted; Xr2ReapAll ->
// DlRecordSignalled / DlXr2Collected / DlReapSlot; PaceAfterImages -> DlNoteAccount; M29AfterImages -> DlChainSample;
// PaceWantedAhead / PaceReport -> DlASubmit (the submit-chain A); after xrEndFrame -> DlAfterEndFrame (1 Hz props,
// the hot switch through Xr2Drain, synthesizing); Run -> DlReport; Destroy -> DlDestroy.
// audit: B - a wait error is never a completion (DlBoundedFenceWait / DlRecordSignalled / DlAddWait return it;
// DlVkError: D1 off + the hold, Xr2FrameReap -> DlHoldStays); C - DlMeasureLate classifies every reaped XR-2 copy
// (ready and in flight) late / uncertain / on time.

  bool dl_launch_ = false;       // debug.gta4.xr_latch_submit had a value at the session
  int dl_refused_ = quest_dl::kDlRefNone;
  bool dl_session_off_ = false;  // refused / XR-1 order violated / 3 trips in 10 s / a drain over 2 s
  int dl_mode_ = quest_dl::kDlOff;
  char dl_text_[PROP_VALUE_MAX] = {};
  bool dl_allow_ = false;  // this frame: in-flight pairs are take candidates
  int dl_gate_ = quest_dl::kDlGateOff;
  quest_dl::DlValve dl_valve_;
  quest_dl::DlLateValve dl_late_valve_;  // the optional gpu_late-rate valve (debug.gta4.xr_latch_late_valve 1)
  bool dl_late_valve_on_ = false;
  // debug.gta4.xr_latch_late_class (quest_dl::ParseLateClass; 0 = today's upper-bound verdict)
  int dl_late_class_ = quest_dl::kDlLateCtlBound;
  // D1's own monotonic XR frame counter (++ in DlFrameGate; frames_ is the 5 s report's and resets)
  uint64_t dl_frame_ = 0;
  uint64_t dl_last_info_frame_ = 0;  // the last dl_frame_ that chained a SpaceWarpInfo (P2 live)
  int64_t dl_xr_period_ns_ = 0;      // this frame's predictedDisplayPeriod (gpu_late_half's margin)
  bool dl_a_prev_ = false;           // DlASubmit() at the last edge check (DlAEdge)
  uint32_t dl_pace_window_ = 0;      // ++ per xr-pace report (PaceReport): a take's hit window (PaceNoteGpuLate)
  int64_t dl_next_prop_ns_ = 0;
  bool dl_capture_req_ = false;  // 1 Hz: an xr_capture / xr_check request exists
  int64_t dl_trip_ns_ = quest_dl::kDlTripDefaultNs;
  double dl_allow_prop_ms_ = -1.0, dl_allow_live_ms_ = -1.0, dl_comp_ms_ = 0.0;
  int64_t dl_take_ns_ = 0, dl_pdt_ns_ = 0;  // this frame's take time / PDT (CLOCK_MONOTONIC)
  struct DlPick {
    bool inflight = false;
    int slot = -1;
    uint64_t serial = 0, prev_shown = 0;
    int64_t xr1_ns = 0;
    bool taken = false;
    uint32_t ready_newer = 0, inflight_newer = 0, other_newer = 0, early_held = 0, off_grid_held = 0;
  };
  DlPick dl_pick_;
  int dl_last_rec_ = -1;  // the latch record this frame's in-flight copy went to
  // A D1 wait failed with a Vulkan error (DlVkError): nothing is taken as done; no XR-2 copy (Xr2FrameReap: copy busy)
  // while any latch record is still pending; cleared once none is (DlHoldStays).
  bool dl_hold_ = false;
  quest_dl::DlStats dl_st_;
  // Same first-show cohort as before. Read only once per D1 setup.
  // 0: legacy, 1: observe only, 2: opt-in use the selected slot for D1.
  int cm326_mode_ = 0;
  M29Window cm326_first_, cm326_shown_;
  uint32_t cm326_shifted_ = 0, cm326_missing_ = 0;
  void Cm326Reset() {
    cm326_first_ = {}; cm326_shown_ = {};
    cm326_shifted_ = cm326_missing_ = 0;
  }
  double Cm326Pick(double first, int64_t locate, int64_t stamp, int64_t latch) {
    cm326_first_.Add(first);
    if (locate <= 0 || stamp <= locate || stamp > latch) {
      ++cm326_missing_;
      return cm326_mode_ == 2 ? -1.0 : first;
    }
    const double shown = double(stamp - locate) * 1e-6;
    cm326_shown_.Add(shown);
    if (shown != first) ++cm326_shifted_;
    return cm326_mode_ == 2 ? shown : first;
  }
  quest_dt::MinFilter dl_minf_;  // XR-2 fence seen (reap) vs its xr_ts end tick: GPU ticks -> CLOCK_MONOTONIC
  quest_dl::DlObsBound dl_obs_;  // dl_minf_'s twin window, the observation bound U of its offset
  int64_t dl_presub_ns_ = 0;     // SubmitCopy's CLOCK_MONOTONIC right BEFORE the XR-2 vkQueueSubmit
  PaceAheadAuto dl_ahead_;       // the submit-chain AUTO (round_up false)
  uint32_t dl_miss_prev_ = 0, dl_miss_dropped_prev_ = 0;
  // the XR-2 wait (storage lives until vkQueueSubmit returned): the submit's own waits + the D1 wait
  VkTimelineSemaphoreSubmitInfo dl_tsi_{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
  VkSemaphore dl_sems_[quest_dl::kDlMaxWaits] = {};
  uint64_t dl_vals_[quest_dl::kDlMaxWaits] = {};
  VkPipelineStageFlags dl_stages_[quest_dl::kDlMaxWaits] = {};

  bool DlASubmit() const { return dl_launch_ && !dl_session_off_ && dl_mode_ != quest_dl::kDlOff; }
  double DlAllowMs() const {
    return dl_allow_prop_ms_ >= 0.0 ? dl_allow_prop_ms_ : dl_allow_live_ms_ >= 0.0 ? dl_allow_live_ms_
                                                                                     : quest_dl::kDlAllowDefaultMs;
  }
  const char* DlAllowSrc() const {
    return dl_allow_prop_ms_ >= 0.0 ? "prop" : dl_allow_live_ms_ >= 0.0 ? "live p90" : "default";
  }

  // XR-1 signals on while the mode is on and the session is not off (ring_mutex for the device side).
  void DlApplyArm() {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.ring_mutex);
    DlD().arm = DlD().tl && !dl_session_off_ && dl_mode_ != quest_dl::kDlOff && !DlOrderBad();
  }
  void DlSessionOff(const char* why) {
    if (dl_session_off_) return;
    dl_session_off_ = true;
    dl_allow_ = false;
    DlApplyArm();
    QLOG(ANDROID_LOG_ERROR, "XR latch-submit OFF for the session: %s; today's kReady path", why);
    DlAEdge();
  }
  // a DlASubmit() edge hands A back (or over) at once: xr_pace_presenter.inc PaceOnDlEdge.
  void DlAEdge() {
    const bool now = DlASubmit();
    if (now == dl_a_prev_) return;
    dl_a_prev_ = now;
    PaceOnDlEdge(now);
  }
  void DlReadTuning() {
    char text[PROP_VALUE_MAX] = {};
    __system_property_get("debug.gta4.xr_latch_trip_ms", text);
    dl_trip_ns_ = quest_dl::ParseTripMs(text);
    text[0] = 0;
    __system_property_get("debug.gta4.xr_latch_gpu_ms", text);
    dl_allow_prop_ms_ = quest_dl::ParseMs(text, 0.0, 60.0, -1.0);
    text[0] = 0;
    __system_property_get("debug.gta4.xr_latch_comp_ms", text);
    dl_comp_ms_ = quest_dl::ParseMs(text, 0.0, 30.0, 0.0);
    text[0] = 0;
    __system_property_get("debug.gta4.xr_latch_late_valve", text);
    const bool late_valve = text[0] == '1' && text[1] == 0;
    if (late_valve != dl_late_valve_on_) dl_late_valve_.Reset();
    dl_late_valve_on_ = late_valve;
    text[0] = 0;
    __system_property_get("debug.gta4.xr_latch_late_class", text);
    const int late_class = quest_dl::ParseLateClass(text);
    // (a change of the verdict rule: the valve's window of the old rule's verdicts is not carried into the new one; an
    // open fallback runs to its end)
    if (late_class != dl_late_class_) dl_late_valve_.ClearWindow();
    dl_late_class_ = late_class;
    dl_capture_req_ = CaptureRequested() || (check_swapchain_ && CheckRequested());
  }

  // ---- Create, after Xr2Setup / PfSetup ----
  void DlSetup() {
    char text[PROP_VALUE_MAX] = {};
    // (C6: SPACEWARP ON RDR1 with the prop empty = "1", SwProp; row OFF / ON and the prop empty: HEAD exactly)
    if (SwProp("debug.gta4.xr_latch_submit", quest_sw::kLatchSubmit, text) <= 0) return;  // HEAD exactly
    State& s = S();
    dl_launch_ = true;
    std::memcpy(dl_text_, text, sizeof(dl_text_));
    bool bad = false;
    const int mode = quest_dl::ParseLatchSubmit(text, &bad);
    if (bad) QLOG(ANDROID_LOG_ERROR, "XR latch-submit: debug.gta4.xr_latch_submit '%s' refused (0 / 1 / 2); 0", text);
    quest_dl::DlLaunchIn in;
    in.records = xr2_res_.records;
    in.g3_mode = g3_mode_;
    in.appsw_mode = M29L().appsw.mode;
    in.appsw_topo = M29L().appsw.topo;
    in.xr2_skip = Xr2Skip();
    in.timeline_feature = DlD().timeline_feature.load(std::memory_order_acquire);
    {
      std::lock_guard<std::mutex> lock(s.ring_mutex);
      in.timeline_fns = DlLoadFnsLocked();
    }
    // [7k] (what this checks, exactly) the release with GPU work pending is legal only on the binding queue. Create
    // passes (s.family, s.xr_queue_index) in XrGraphicsBindingVulkan2KHR and the runtime resolves that pair with a
    // plain vkGetDeviceQueue (flags 0: under the split the XR queue is index 0 of its own flags-0 create-info; the
    // game's protected queues are not reachable that way). So the check below - that the pair still resolves to
    // s.xr_queue, the VkQueue XR-2 submits on - is the same resolution the runtime makes; it guards a later
    // re-assignment of s.xr_queue / xr_queue_index (redirect), it is not an independent proof of the runtime's
    // internal queue (none is observable through OpenXR).
    VkQueue binding = VK_NULL_HANDLE;
    if (s.vk.GetDeviceQueue) s.vk.GetDeviceQueue(s.device, s.family, s.xr_queue_index, &binding);
    in.binding_queue_ok = binding != VK_NULL_HANDLE && binding == s.xr_queue;
    quest_dl::DlResolved r = quest_dl::ResolveLatch(true, in);
    if (!r.refused) {
      std::lock_guard<std::mutex> lock(s.ring_mutex);
      if (!DlEnsureTimelineLocked()) {
        r.refused = quest_dl::kDlRefTimelineCreate;
      } else {
        DlD().launched = true;
      }
    }
    dl_refused_ = r.refused;
    dl_mode_ = mode;
    dl_ahead_ = PaceAheadAuto{};
    dl_ahead_.round_up = false;
    dl_st_.Reset();
    char opt326[PROP_VALUE_MAX] = {};
    cm326_mode_ = __system_property_get("debug.gta4.cx326", opt326) == 1 &&
                  (opt326[0] == '1' || opt326[0] == '2') ? opt326[0] - '0' : 0;
    if (cm326_mode_) Cm326Reset();
    dl_valve_.Reset();
    dl_late_valve_.Reset();
    dl_frame_ = dl_last_info_frame_ = 0;
    DlReadTuning();
    if (r.refused) {
      dl_session_off_ = true;
      QLOG(ANDROID_LOG_ERROR,
           "XR latch-submit refused: %s (debug.gta4.xr_latch_submit '%s'); today's kReady path for the session",
           quest_dl::DlRefuseName(r.refused), text);
      return;
    }
    g_dl_ts.store(true, std::memory_order_relaxed);  // XR-1 / XR-2 timestamps (gpu_late, the allowance)
    DlApplyArm();
    QLOG(ANDROID_LOG_WARN,
         "XR latch-submit %d (%s; tl ok; records %d; xr1 queue unique (checked per copy); A src submit-chain; XR-2 waits "
         "xr1_tl >= serial at ALL_COMMANDS; trip %lld ms -> 3 s kReady, 3 in 10 s -> off; comp %.1f ms; hot at 1 Hz "
         "through Xr2Drain)",
         mode, quest_dl::DlModeName(mode), xr2_res_.records, (long long)(dl_trip_ns_ / quest_dl::kDlMsNs), dl_comp_ms_);
    DlAEdge();
  }

  // ---- Frame, before the copy block ----
  void DlFrameGate(const XrFrameState& fs) {
    const int64_t now = M29MonoNs();
    dl_take_ns_ = now;
    dl_pdt_ns_ = int64_t(fs.predictedDisplayTime) + m29_offset_ns_;
    dl_pick_ = DlPick{};
    dl_last_rec_ = -1;
    ++dl_frame_;
    dl_xr_period_ns_ = int64_t(fs.predictedDisplayPeriod);
    ++dl_st_.frames;
    if (!dl_session_off_ && DlOrderBad())  // (order_bad lives as long as the VkDevice: every later session too)
      DlSessionOff("XR-1 order (queue / serial / concurrency) violated on this device");
    DlTripCheck(now);
    const bool synth = quest_dl::DlSynthesizing(appsw_p2_, dl_frame_, dl_last_info_frame_);
    if (synth) ++dl_st_.synth_frames;
    quest_dl::DlGateIn g;
    g.mode = dl_mode_;
    g.session_off = dl_session_off_ || dl_valve_.Off();
    g.synth = synth;
    g.valve_open = dl_valve_.Open(now);
    g.stall = quest_dl::DlStall(DlD().last_xr1_ns.load(std::memory_order_relaxed), now);
    g.capture = dl_capture_req_;
    g.xr2_skip = Xr2Skip();
    g.late_open = dl_late_valve_on_ && dl_late_valve_.Open(now);
    dl_gate_ = quest_dl::DlGate(g);
    ++dl_st_.gate[dl_gate_];
    dl_allow_ = dl_gate_ == quest_dl::kDlGateOn;
  }

  // The per-frame trip: the oldest in-flight XR-2 record whose pair's XR-1 is not done > X ms after its submit.
  void DlTripCheck(int64_t now) {
    if (!Xr2Latch()) return;
    State& s = S();
    int oldest = -1;
    for (int r = 0; r < xr2_res_.records; ++r) {
      const Xr2Rec& rec = xr2_[r];
      if (!rec.dl || rec.dl_tripped || !xr2_ring_.At(r).pending) continue;
      if (oldest < 0 || rec.dl_xr1_ns < xr2_[oldest].dl_xr1_ns) oldest = r;
    }
    if (oldest < 0 || !quest_dl::DlTripDue(xr2_[oldest].dl_xr1_ns, now, dl_trip_ns_)) return;
    const int slot = xr2_[oldest].dl_slot;
    if (slot >= 0 && s.vk.GetFenceStatus(s.device, s.slots[slot].fence) == VK_SUCCESS) return;  // XR-1 done: no trip
    xr2_[oldest].dl_tripped = true;
    const bool off = dl_valve_.Trip(now);
    ++dl_st_.trips;
    QLOG(ANDROID_LOG_ERROR,
         "XR dl trip: XR-1 of serial %llu not done %.1f ms after its submit (limit %lld ms) -> %s (trip %u)",
         (unsigned long long)xr2_[oldest].dl_serial, double(now - xr2_[oldest].dl_xr1_ns) * 1e-6,
         (long long)(dl_trip_ns_ / quest_dl::kDlMsNs), off ? "OFF for the session (3 trips in 10 s)" : "3 s kReady-only",
         dl_valve_.Trips());
    if (off) DlSessionOff("3 trips within 10 s");
  }

  // ring_mutex held (the takes): slot i may be taken in flight now.
  bool DlSlotEligible(int i) const {
    const State& s = S();
    const Slot& sl = s.slots[i];
    quest_dl::DlSlotIn in;
    in.state = int(sl.state);
    in.fence_pending = sl.fence_pending;
    in.signals = sl.dl_signal;
    in.pinned = i == s.check_slot || (s.post.pending && (i == s.post.fence_slot || i == s.post.read_slot));
    return quest_dl::DlEligible(in);
  }

  // ring_mutex held, right after the take decision (`best`; before shown_serial_ moves): the pick, the scan for the
  // reasons, the margin, the nothing-newer latch (RDR1, in-flight mode only), the allowance samples.
  void DlAfterTakeLocked(int best, const PaceTake* take) {
    State& s = S();
    DlPick& p = dl_pick_;
    p.prev_shown = shown_serial_;
    p.taken = best >= 0;
    for (int i = 0; i < kSlots; ++i) {
      const Slot& sl = s.slots[i];
      if (sl.serial <= shown_serial_ || sl.state == kFree || sl.state == kReading) continue;
      if (sl.state == kReady) {
        ++p.ready_newer;
      } else if (dl_allow_ && DlSlotEligible(i)) {
        ++p.inflight_newer;
      } else {
        ++p.other_newer;
      }
    }
    if (take) {
      p.early_held = take->early_held;
      p.off_grid_held = take->off_grid_held;
    }
    if (best >= 0 && s.slots[best].state != kReady && dl_allow_ && DlSlotEligible(best)) {
      p.inflight = true;
      p.slot = best;
      p.serial = s.slots[best].serial;
      p.xr1_ns = s.slots[best].dl_xr1_ns;
      if (p.xr1_ns) dl_st_.margin_ms.Add(double(quest_dl::DlMarginNs(dl_take_ns_, p.xr1_ns)) * 1e-6);
    }
    if (dl_allow_ && best < 0 && p.ready_newer + p.inflight_newer == 0) {  // nothing newer (RDR1 nothingNewer)
      ++dl_st_.nothing_newer;
      int64_t expect = 0;
      DlD().nothing_due.compare_exchange_strong(expect, dl_take_ns_, std::memory_order_acq_rel);
    }
    // the allowance: XR-1 GPU end (mapped) - XR-1 submit of the writes finished since
    if (dl_minf_.Have() && XrTsDev().period_ns > 0.0) {
      for (int i = 0; i < kSlots; ++i) {
        Slot& sl = s.slots[i];
        if (sl.dl_allow_done || !sl.dl_end_ticks || !sl.dl_xr1_ns) continue;
        sl.dl_allow_done = true;
        const int64_t end = quest_dt::MapTicks(sl.dl_end_ticks, XrTsDev().period_ns, dl_minf_.Offset());
        const double ms = double(end - sl.dl_xr1_ns) * 1e-6;
        if (ms > 0.0 && ms < 200.0) dl_st_.allow_ms.Add(ms);
      }
    }
  }

  // Frame: CopyToSwapchain failed for an in-flight pick: back to kWriting (never kReady), the pair not lost.
  void DlRestore(int slot) {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.ring_mutex);
    if (quest_dl::DlRestoreUnsubmitted(s.slots[slot])) ++dl_st_.restores;
    shown_serial_ = dl_pick_.prev_shown;
    dl_pick_.inflight = false;
  }

  // Frame, after the copy block: the reason code of this frame.
  void DlAfterImages(bool new_image, bool copy_busy) {
    quest_dl::DlReasonIn r;
    r.copy_busy = copy_busy;
    r.taken = dl_pick_.taken;
    r.new_image = new_image;
    r.inflight_pick = new_image && dl_pick_.inflight;
    r.ready_newer = dl_pick_.ready_newer;
    r.inflight_newer = dl_pick_.inflight_newer;
    r.other_newer = dl_pick_.other_newer;
    r.early_held = dl_pick_.early_held;
    r.off_grid_held = dl_pick_.off_grid_held;
    const int why = quest_dl::DlClassify(r);
    ++dl_st_.reasons[why];
    if (why == quest_dl::kDlEarlyRefused) ++dl_st_.early_refused;
    if (new_image) ++dl_st_.new_images;
  }

  // SubmitCopy, after the other waits were chained: the XR-2 of an in-flight pick waits xr1_tl >= its serial at
  // ALL_COMMANDS ([CHG 7d]: the xr_ts begin buffer at commands[0] and the copy's barriers are in the second scope; G3
  // fix 5). The value is already submitted (eligibility): late, never wait-before-signal. Every wait already chained
  // (today: D0's injection wait, or none) is carried over - binary or timeline, the VkTimelineSemaphoreSubmitInfo found
  // by its sType (its signal values and its own pNext kept) - into one timeline info that replaces it at the head of
  // the chain; a chain it cannot merge (quest_dl::DlWaitMergeCheck: > 3 waits, a timeline info behind another struct, a
  // value-count mismatch) is refused: the pick's XR-1 fence is waited on the CPU (bounded) and the XR-2 goes out with
  // its own waits only (wait_refused; the record stays an in-flight one).
  // False = that CPU wait failed (a Vulkan error: the dependency is not proven): SubmitCopy does not submit this XR-2
  // (a repeat; dep_skip), the in-flight pick goes back to kWriting (CopyRollback).
  bool DlAddWait(VkSubmitInfo& submit) {
    State& s = S();
    const auto* first = static_cast<const VkBaseInStructure*>(submit.pNext);
    const VkTimelineSemaphoreSubmitInfo* t = nullptr;
    if (first && first->sType == VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO)
      t = reinterpret_cast<const VkTimelineSemaphoreSubmitInfo*>(first);
    const void* rest = t ? t->pNext : submit.pNext;  // what follows our timeline info in the chain
    bool deeper = false;
    for (auto* n = static_cast<const VkBaseInStructure*>(rest); n; n = n->pNext)
      deeper = deeper || n->sType == VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO;
    const uint32_t have = submit.waitSemaphoreCount;
    const int why = quest_dl::DlWaitMergeCheck(have, t != nullptr, deeper, t ? t->waitSemaphoreValueCount : 0u);
    if (why != quest_dl::kDlWaitOk) [[unlikely]] {
      if (dl_st_.wait_refused++ == 0)
        QLOG(ANDROID_LOG_ERROR, "XR dl: wait merge refused (%s; %u waits): XR-1 of serial %llu waited on the CPU",
             quest_dl::DlWaitMergeName(why), have, (unsigned long long)dl_pick_.serial);
      if (dl_pick_.slot >= 0 && !DlBoundedFenceWait(s.slots[dl_pick_.slot].fence, "XR-1 (wait merge refused)")) {
        ++dl_st_.dep_skips;
        return false;
      }
      return true;
    }
    for (uint32_t i = 0; i < have; ++i) {
      dl_sems_[i] = submit.pWaitSemaphores[i];
      dl_vals_[i] = t && t->waitSemaphoreValueCount ? t->pWaitSemaphoreValues[i] : 0;  // (binary: ignored)
      dl_stages_[i] = submit.pWaitDstStageMask[i];
    }
    dl_sems_[have] = DlD().tl;
    dl_vals_[have] = dl_pick_.serial;
    dl_stages_[have] = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    const uint32_t n = have + 1;
    dl_tsi_ = VkTimelineSemaphoreSubmitInfo{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    dl_tsi_.pNext = rest;
    dl_tsi_.waitSemaphoreValueCount = n;
    dl_tsi_.pWaitSemaphoreValues = dl_vals_;
    dl_tsi_.signalSemaphoreValueCount = t ? t->signalSemaphoreValueCount : 0;
    dl_tsi_.pSignalSemaphoreValues = t ? t->pSignalSemaphoreValues : nullptr;
    submit.pNext = &dl_tsi_;
    submit.waitSemaphoreCount = n;
    submit.pWaitSemaphores = dl_sems_;
    submit.pWaitDstStageMask = dl_stages_;
    uint64_t counter = 0;
    if (DlD().GetCounter && DlD().GetCounter(s.device, DlD().tl, &counter) == VK_SUCCESS && counter < dl_pick_.serial)
      ++dl_st_.wait_unsat;
    return true;
  }

  // Xr2Submitted (latch record `r` took this copy of `slot`).
  void DlRecordSubmitted(int r, int slot) {
    Xr2Rec& rec = xr2_[r];
    rec.dl = dl_pick_.inflight && dl_pick_.slot == slot;
    rec.dl_tripped = rec.dl_lag = false;
    rec.dl_counted = false;
    rec.dl_bucket = -1;
    rec.dl_xr1_seen_ns = 0;
    rec.dl_pace_window = dl_pace_window_;
    // The deadline (this frame's PDT) and the observation base of EVERY copy (the time read BEFORE its vkQueueSubmit -
    // the lower side of the clock mapping; not this post-submit clock)
    rec.dl_pdt_ns = dl_pdt_ns_;
    rec.dl_sub_ns = dl_presub_ns_;
    if (!rec.dl) return;
    rec.dl_slot = slot;
    rec.dl_serial = dl_pick_.serial;
    rec.dl_xr1_ns = dl_pick_.xr1_ns;
    dl_last_rec_ = r;
    ++dl_st_.inflight_picks;
  }

  // PaceAfterImages, after PaceAccount: the hit bucket this frame's in-flight pick was counted in (for gpu_late).
  void DlNoteAccount(bool new_image, bool counted, int bucket) {
    if (!new_image || dl_last_rec_ < 0) return;
    xr2_[dl_last_rec_].dl_counted = counted;
    xr2_[dl_last_rec_].dl_bucket = bucket;
  }

  // [7f] bounded: 250 ms slices up to 2 s (one line, D1 off for the session), then 1 s slices with a line every 5 s
  // until signalled or an error (device lost). Never UINT64_MAX. true: signalled. False (a Vulkan error:
  // VK_ERROR_OUT_OF_HOST / DEVICE_MEMORY, VK_ERROR_DEVICE_LOST) goes through DlVkError: every caller treats it as NOT
  // done (nothing freed / reused / submitted on it).
  bool DlBoundedFenceWait(VkFence fence, const char* what) {
    State& s = S();
    for (int i = 0; i < 8; ++i) {
      const VkResult r = s.vk.WaitForFences(s.device, 1, &fence, VK_TRUE, 250000000ull);
      if (r == VK_SUCCESS) return true;
      if (r != VK_TIMEOUT) {
        DlVkError(what, int(r));
        return false;
      }
    }
    ++dl_st_.drain_slow;
    QLOG(ANDROID_LOG_ERROR, "XR dl: %s wait > 2 s behind an in-flight XR-1 (xr1_tl never host-signalled)", what);
    DlSessionOff("a wait over 2 s");
    for (int i = 1;; ++i) {
      const VkResult r = s.vk.WaitForFences(s.device, 1, &fence, VK_TRUE, 1000000000ull);
      if (r == VK_SUCCESS) return true;
      if (r != VK_TIMEOUT) {
        DlVkError(what, int(r));
        return false;
      }
      if (i % 5 == 0) QLOG(ANDROID_LOG_ERROR, "XR dl: %s still waiting (%d s)", what, i + 2);
    }
  }
  // A D1 wait / poll returned a Vulkan error. Unrecoverable for D1: off for the session (DlSessionOff, the existing
  // path: today's kReady path from the next take); the record / slot / command buffers stay owned (not reaped) and the
  // hold keeps every XR-2 copy back while a latch record is pending; the teardown (after DeviceWaitIdle, xr2_idle_)
  // releases them. A GPU signal already submitted is never replaced by a CPU signal.
  void DlVkError(const char* what, int result) {
    ++dl_st_.vk_errors;
    if (!dl_hold_) {
      dl_hold_ = true;
      ++dl_st_.holds;
      QLOG(ANDROID_LOG_ERROR,
           "XR dl: %s wait failed (VkResult %d): not taken as done; its record keeps the slot and command buffers, no "
           "XR-2 copy until no latch record is pending (or the teardown)", what, result);
    }
    DlSessionOff("a Vulkan error on a D1 wait");
  }
  // Xr2FrameReap (dl_hold_ only): true = still held (this XR frame is copy busy); false = no record pending: released.
  bool DlHoldStays() {
    if (xr2_ring_.Pending() > 0) {
      ++dl_st_.hold_frames;
      return true;
    }
    dl_hold_ = false;
    QLOG(ANDROID_LOG_WARN, "XR dl: hold over (no latch record pending); XR-2 copies resume on today's kReady path");
    return false;
  }

  // [R1-1] the slot's XR-1 fence of an in-flight record seen SUCCESS: the first such moment is stamped (the age base of
  // the record's P2 / XR2D fence trips, quest_dl::DlXr2AgeBase). true: XR-1 is done.
  bool DlXr1Seen(Xr2Rec& rec) {
    if (rec.dl_xr1_seen_ns) return true;
    State& s = S();
    if (rec.dl_slot >= 0 && s.vk.GetFenceStatus(s.device, s.slots[rec.dl_slot].fence) != VK_SUCCESS) return false;
    rec.dl_xr1_seen_ns = M29MonoNs();
    return true;
  }

  // Xr2ReapAll's poll of an in-flight record: its XR-2 fence AND its slot's XR-1 fence (else "xr1 fence lag": kept).
  // wait (a drain): both bounded ([7f]), XR-1 first (the XR-2 waits it on the GPU). [R1-1] the P2 record trip (250 ms,
  // AppswP2Poll(false) / AppswP2FenceGate's rule) ages from max(the P2 submit, XR-1 seen done), never through the XR-1
  // wait (that is D1's own trip): before XR-1 is seen done there is no P2 age at all. The drain keeps today's P2 rule
  // (the bounded P2 wait, its trip counted in p2_trips) on that base too.
  // A failed bounded wait (a Vulkan error) is not done: false, the record stays pending (Xr2Drain then returns false)
  // - except at the teardown after DeviceWaitIdle (xr2_idle_: nothing of it can run).
  bool DlRecordSignalled(int r, bool wait) {
    State& s = S();
    Xr2Rec& rec = xr2_[r];
    const VkFence slot_fence = rec.dl_slot >= 0 ? s.slots[rec.dl_slot].fence : VK_NULL_HANDLE;
    if (wait) {
      if (slot_fence && !DlBoundedFenceWait(slot_fence, "drain (XR-1)")) return xr2_idle_;
      DlXr1Seen(rec);
      const int64_t base = quest_dl::DlXr2AgeBase(true, rec.p2_ns, rec.dl_xr1_seen_ns);
      if (rec.p2 && appsw_p2_ && base > 0) {
        const int64_t left = AppswTrip::kFenceLimitNs - (M29MonoNs() - base);
        if (s.vk.WaitForFences(s.device, 1, &rec.fence, VK_TRUE, uint64_t(std::max<int64_t>(left, 0))) ==
                VK_TIMEOUT &&
            AppswP2RecordPending(base))
          ++xr2_st_.p2_trips;
      }
      return DlBoundedFenceWait(rec.fence, "drain") || xr2_idle_;
    }
    const VkResult xr2 = s.vk.GetFenceStatus(s.device, rec.fence);
    if (xr2 != VK_SUCCESS) {
      DlPolled(rec, int(xr2), "XR-2 poll");
      if (rec.p2 && DlXr1Seen(rec) &&
          AppswP2RecordPending(quest_dl::DlXr2AgeBase(true, rec.p2_ns, rec.dl_xr1_seen_ns)))
        ++xr2_st_.p2_trips;  // AppswP2Poll(false)'s rule, aged from XR-1 seen done [R1-1]
      return false;
    }
    if (slot_fence && s.vk.GetFenceStatus(s.device, slot_fence) != VK_SUCCESS) {
      if (!rec.dl_lag) {
        rec.dl_lag = true;
        ++dl_st_.lag;
      }
      return false;
    }
    return true;
  }

  // Xr2ReapAll's poll of a pending record (D1 launched): a Vulkan error of the poll (VK_ERROR_DEVICE_LOST) is DlVkError
  // . The poll time is NOT an observation base (an unsignalled fence after ts_end is no lower bound of ts_end: the
  // submit's tail and the signal latency follow it).
  void DlPolled(Xr2Rec& rec, int result, const char* what) {
    (void)rec;
    if (result < 0) [[unlikely]] DlVkError(what, result);
  }
  // Xr2ReapAll, right after the record's XR-2 pair was read (before D0 consumes it): the clock mapping sample, and for an
  // in-flight record gpu_late ([7j]: a MISS in PaceAccount / HELD).
  void DlXr2Collected(Xr2Rec& rec, int64_t seen_ns) {
    XrTsPairs& pairs = XrTs2();
    const double period = XrTsDev().period_ns;
    const bool ok = pairs.last_ok && pairs.last_index == rec.ts_pair && period > 0.0;
    if (ok) {
      dl_minf_.Note(seen_ns, pairs.last_end, period);
      dl_obs_.Note(seen_ns, pairs.last_end, period, pairs.last_begin, rec.dl_sub_ns);
    }
    // every copy, ready or in flight; its class is the one verdict
    const int cls = DlMeasureLate(rec, ok ? pairs.last_end : 0, period);
    if (!rec.dl) return;
    if (!ok || !dl_minf_.Have()) {
      ++dl_st_.gpu_late_na;
      return;
    }
    const int64_t end = quest_dt::MapTicks(pairs.last_end, period, dl_minf_.Offset());
    // [F2 d] the same end at margin 0 and at the provisional half-XR-frame margin (counted only)
    if (quest_dl::DlGpuLate(end, rec.dl_pdt_ns, 0)) ++dl_st_.gpu_late_c0;
    if (quest_dl::DlGpuLate(end, rec.dl_pdt_ns, quest_dl::DlHalfFrameNs(dl_xr_period_ns_))) ++dl_st_.gpu_late_half;
    // kDlLateCtlBound = today's upper-bound verdict; kDlLateCtlClass = the class (sure only); an unknown observation
    // bound (the same Bound() DlMeasureLate classified with: dl_obs_ is not touched in between) cannot give a SURE
    // verdict - mode 1 takes today's bound verdict for that pick
    const bool u_known = quest_dl::DlObsKnown(dl_obs_.Bound());
    const quest_dl::DlLateCtl ctl = quest_dl::DlLateControl(
        dl_late_class_, quest_dl::DlGpuLate(end, rec.dl_pdt_ns, int64_t(dl_comp_ms_ * 1e6)), cls, u_known);
    ++(cls == quest_dl::kDlOnTime ? dl_st_.lc_on : cls == quest_dl::kDlLateSure ? dl_st_.lc_sure
                                                 : cls == quest_dl::kDlLateUncertain ? dl_st_.lc_unc : dl_st_.lc_none);
    if (cls >= 0 && !u_known) ++dl_st_.lc_uunk;
    if (ctl.na) {
      ++dl_st_.gpu_late_na;
      return;
    }
    const bool late = ctl.late;
    if (late) ++dl_st_.lc_ctl_late;
    if (dl_late_valve_on_ && !ctl.valve) ++dl_st_.lc_vskip;  // (an unproven verdict: not in the valve's window)
    if (dl_late_valve_on_ && ctl.valve && dl_late_valve_.Note(late, seen_ns)) {
      ++dl_st_.late_opens;
      QLOG(ANDROID_LOG_WARN, "XR dl late valve: >= %d gpu_late in the last %d in-flight picks -> %lld s kReady-only",
           quest_dl::DlLateValve::kLateMax, quest_dl::DlLateValve::kWindow,
           (long long)(quest_dl::DlLateValve::kFallbackNs / quest_dl::kDlSecNs));
    }
    if (!late) return;
    ++dl_st_.gpu_late;
    // (the take's hit is moved only when it was counted in THIS xr-pace window: dl_pace_window_)
    if (pace_on_) PaceNoteGpuLate(pace_st_, rec.dl_counted && rec.dl_pace_window == dl_pace_window_, rec.dl_bucket);
  }
  // The late measurement of one reaped XR-2 copy (both kinds; end_ticks 0 = no pair / no mapping), counted in the "XR
  // dl" tail (FormatReapTail). Returns the class (quest_dl::DlLateClass; -1 = not sampled). DlXr2Collected's control
  // verdict reads it under debug.gta4.xr_latch_late_class 1 (under 0, today's, pacing / the valve / gpu_late / HELD
  // keep the upper-bound verdict and only the counters read it).
  int DlMeasureLate(const Xr2Rec& rec, uint64_t end_ticks, double period) {
    const int k = rec.dl ? 1 : 0;
    ++dl_st_.m_xr2[k];
    if (!end_ticks || !dl_minf_.Have() || !rec.dl_pdt_ns) return -1;
    ++dl_st_.m_sampled[k];
    const int64_t end = quest_dt::MapTicks(end_ticks, period, dl_minf_.Offset());
    const int64_t unc = dl_obs_.Bound();
    dl_st_.m_unc_ms.Add(double(unc) * 1e-6);
    const int c = quest_dl::DlClassifyLate(end, rec.dl_pdt_ns - int64_t(dl_comp_ms_ * 1e6), unc);
    if (c == quest_dl::kDlLateSure) {
      ++dl_st_.m_late[k];
    } else if (c == quest_dl::kDlLateUncertain) {
      ++dl_st_.m_unc[k];
    }
    return c;
  }

  // Xr2ReapAll's give-back of an in-flight record's slot (both fences signalled): UpdateFinishedWrites' side effects
  // exactly once (quest_dl::DlReapInflight -> FinishSlotWrite), then kReading -> kReady as ReturnSlot.
  void DlReapSlot(int slot) {
    State& s = S();
    std::lock_guard<std::mutex> lock(s.ring_mutex);
    Slot& sl = s.slots[slot];
    if (sl.state != kReading) return;
    SlotWriteOps ops;
    const bool ok = s.vk.GetFenceStatus(s.device, sl.fence) == VK_SUCCESS;
    if (!quest_dl::DlReapInflight(sl, slot, ok, ops)) quest_dl::DlRestoreUnsubmitted(sl);  // (not reached: polled)
  }

  // M29AfterImages: the shown pair's "locate -> XR-1 submit" (ms): the submit-chain A's sample (+ the allowance).
  void DlChainSample(double submit_ms) {
    dl_st_.chain_ms.Add(submit_ms);
    if (DlASubmit()) dl_ahead_.Add(submit_ms + DlAllowMs());
  }

  // ---- after xrEndFrame ----
  void DlAfterEndFrame() {
    if (appsw_p2_ && m29_chained_this_frame_) dl_last_info_frame_ = dl_frame_;  // a SpaceWarpInfo went out this frame
    const int64_t now = M29MonoNs();
    if (now < dl_next_prop_ns_) return;
    dl_next_prop_ns_ = now + quest_dl::kDlSecNs;
    DlReadTuning();
    char text[PROP_VALUE_MAX] = {};
    SwProp("debug.gta4.xr_latch_submit", quest_sw::kLatchSubmit, text);  // (C6: the same text DlSetup latched)
    if (std::strcmp(text, dl_text_) == 0) return;
    std::memcpy(dl_text_, text, sizeof(dl_text_));
    bool bad = false;
    const int mode = quest_dl::ParseLatchSubmit(text, &bad);
    if (bad) {
      QLOG(ANDROID_LOG_ERROR, "XR latch-submit: debug.gta4.xr_latch_submit '%s' refused (0 / 1 / 2); stays %d", text,
           dl_mode_);
      return;
    }
    if (mode == dl_mode_) return;
    // [CHG 7f] every mode change through the (bounded) drain: no in-flight XR-2 survives a switch
    Xr2Drain(quest_xr2::kDrainMode);
    const int was = dl_mode_;
    dl_mode_ = mode;
    const uint32_t trips = dl_valve_.Trips();
    dl_valve_.Reset();  // (D3 F1: one start's trips never carry into the next; a session refusal / order stays)
    dl_late_valve_.Reset();
    DlApplyArm();
    QLOG(ANDROID_LOG_WARN, "XR latch-submit %d (was %d, %s)%s; valve reset (trips %u)", mode, was,
         quest_dl::DlModeName(mode), dl_session_off_ ? "; OFF for the session (stays)" : "", trips);
    DlAEdge();  // A goes back to (or over from) today's AUTO now, not at the next window
  }

  // ---- Run's 5 s report (after Xr2Report) ----
  void DlReport(double seconds, uint32_t copy_skips) {
    quest_dl::DlLineIn in;
    in.mode = dl_mode_;
    in.prop = dl_text_[0] >= '0' && dl_text_[0] <= '9' ? dl_text_[0] - '0' : -1;
    in.seconds = seconds;
    in.copy_skips = copy_skips;
    const uint32_t miss = DlD().miss.load(std::memory_order_relaxed);
    const uint32_t dropped = DlD().miss_dropped.load(std::memory_order_relaxed);
    in.miss = miss - dl_miss_prev_;
    in.miss_dropped = dropped - dl_miss_dropped_prev_;
    dl_miss_prev_ = miss;
    dl_miss_dropped_prev_ = dropped;
    in.trips = dl_st_.trips;
    in.valve_open = dl_valve_.Open(M29MonoNs());
    in.off = dl_session_off_;
    in.a_submit = DlASubmit() && pace_on_ && pace_prop_ahead_ms_ < 0.0;
    in.a_ms = pace_on_ ? pace_ahead_ns_ * 1e-6 : 0.0;
    in.chain_p95 = dl_st_.chain_ms.kept ? M29Percentile(dl_st_.chain_ms, 95) : 0.0;
    if (dl_st_.allow_ms.kept >= 30) dl_allow_live_ms_ = M29Percentile(dl_st_.allow_ms, 90);
    in.allow_ms = DlAllowMs();
    in.allow_src = DlAllowSrc();
    in.trip_ms = double(dl_trip_ns_) * 1e-6;
    in.comp_ms = dl_comp_ms_;
    in.half_ms = double(quest_dl::DlHalfFrameNs(dl_xr_period_ns_)) * 1e-6;
    in.late_valve = dl_late_valve_on_;
    uint64_t signalled = 0;
    {
      std::lock_guard<std::mutex> lock(S().ring_mutex);
      signalled = DlD().order.Signalled();
    }
    char line[1400];
    quest_dl::FormatLine(line, sizeof(line), dl_st_, in);
    char tail[400];  // appended: every earlier field and its order unchanged
    quest_dl::FormatReapTail(tail, sizeof(tail), dl_st_, dl_comp_ms_);
    char lc[192];  // (appended last: earlier fields unchanged)
    quest_dl::FormatLateClassTail(lc, sizeof(lc), dl_st_, dl_late_class_);
    QLOG(ANDROID_LOG_WARN, "%s; xr1 queue 0x%llx signalled %llu%s%s", line,
         (unsigned long long)DlD().queue.load(std::memory_order_relaxed), (unsigned long long)signalled, tail, lc);
    if (cm326_mode_) {
      QLOG(ANDROID_LOG_WARN, "first-show mode=%d count=%u samples=%u shifted=%u missing=%u first95=%.6f shown95=%.6f",
           cm326_mode_, cm326_first_.n, cm326_shown_.n, cm326_shifted_, cm326_missing_,
           cm326_first_.kept ? M29Percentile(cm326_first_, 95) : 0.0,
           cm326_shown_.kept ? M29Percentile(cm326_shown_, 95) : 0.0);
      Cm326Reset();
    }
    dl_st_.Reset();
  }

  // ---- Destroy, after Xr2Destroy (records reaped after DeviceWaitIdle) ----
  void DlDestroy() {
    if (!dl_launch_) return;
    State& s = S();
    {
      std::lock_guard<std::mutex> lock(s.ring_mutex);
      DlD().arm = false;
      DlD().launched = false;
    }
    g_dl_ts.store(false, std::memory_order_relaxed);
    dl_launch_ = false;
    dl_allow_ = false;
    dl_hold_ = false;  // (Xr2Destroy released every record after DeviceWaitIdle)
    dl_pick_ = DlPick{};
    DlAEdge();
  }
