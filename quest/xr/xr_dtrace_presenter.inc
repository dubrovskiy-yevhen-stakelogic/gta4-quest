// The XR thread's part of the delivery trace, included by quest_xr.cpp inside class Presenter (private), after
// xr_inflight_presenter.inc. Logic: xr_dtrace_logic.h; the rings and the device pieces: xr_dtrace.inc /
// xr_dtrace_dev.inc.
// dt_on_ (latched at session create from debug.gta4.xr_dtrace 1) is tested first at every hook: off = nothing here runs.
// Hooks (one line each): Create -> DtSessionCreated; Frame -> DtFrameStart (top: the 1 Hz inject props, the pulse, the
// SHAM sleep of bit 4), DtAfterWait, DtAfterPublish (+ the copy-phase sleep of bit 2), DtXr2FenceSeen (the fence_
// poll), DtAfterTake, DtFrameEnd (end of Frame: cause, flags, stage / commit); TakeNewestSlot / TakeSlotForTarget ->
// DtTakeScan (ring_mutex held: ready / in-flight / writing newer, eligibility events); CopyToSwapchain -> DtAcqBegin /
// DtAcqEnd / DtImageSleep (bit 8) / DtImgWaitEnd, DtXr2Collected after XrTsXr2Finished; SubmitCopy -> DtInjValue (bit 1:
// the injection timeline wait) / DtXr2Submitted; Xr2ReapAll -> DtXr2Collected; Destroy -> DtDestroy; Run -> DtReport.
// The frame record is staged until its XR-2 GPU pair was read (at most kStageFrames frames, then written without it).

  bool dt_on_ = false;
  quest_dt::FrameRec dt_cur_;
  quest_dt::FrameRec dt_stage_[quest_dt::kStageFrames];
  bool dt_staged_[quest_dt::kStageFrames] = {};
  uint64_t dt_pair_frame_[4] = {UINT64_MAX, UINT64_MAX, UINT64_MAX, UINT64_MAX};  // XR-2 ts pair -> its frame
  int64_t dt_fence_seen_ns_ = 0;  // fence_ path: the fence seen signalled by Frame's poll
  int dt_cur_pair_ = -1;          // the XR-2 pair this frame submitted (-1 none)
  int64_t dt_next_prop_ns_ = 0;
  char dt_inj_text_[PROP_VALUE_MAX] = {}, dt_pulse_text_[PROP_VALUE_MAX] = {};
  bool dt_props_read_ = false;
  bool dt_pulsed_ = false;
  quest_dt::InjResolved dt_inj_;
  int64_t dt_inj_start_ns_ = 0;
  uint32_t dt_frame_bits_ = 0, dt_delay_us_ = 0;
  bool dt_pulse_on_ = false;
  uint64_t dt_elig_ready_[kSlots] = {}, dt_elig_flight_[kSlots] = {};  // ring serials already noted per slot
  quest_dt::TakeScan dt_scan_;
  // the 5 s window
  uint32_t dt_win_frames_ = 0, dt_win_collected_ = 0, dt_win_inj_frames_ = 0, dt_win_inj1_ = 0, dt_win_inj1_skip_ = 0;
  uint32_t dt_win_cause_[quest_dt::kCauseCount] = {};

  static int64_t DtNs(std::chrono::steady_clock::time_point t) {  // steady_clock = CLOCK_MONOTONIC (libc++ / bionic)
    return int64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count());
  }

  void DtSessionCreated() {
    dt_on_ = DtOn();
    if (!dt_on_) return;
    DtStart();
    for (bool& b : dt_staged_) b = false;
    for (uint64_t& f : dt_pair_frame_) f = UINT64_MAX;
    for (int i = 0; i < kSlots; ++i) dt_elig_ready_[i] = dt_elig_flight_[i] = 0;
    dt_cur_pair_ = -1;
  }

  // The 1 Hz re-read of debug.gta4.xr_dt_inject / xr_dt_pulse (a change logs one line; bit 1 makes the timeline once).
  // force: re-resolve unchanged props (bit 1 tripped: DtFrameStart).
  void DtReadInject(int64_t now, bool force = false) {
    char inj[PROP_VALUE_MAX] = {}, pulse[PROP_VALUE_MAX] = {};
    __system_property_get("debug.gta4.xr_dt_inject", inj);
    __system_property_get("debug.gta4.xr_dt_pulse", pulse);
    if (!force && dt_props_read_ && !std::strcmp(inj, dt_inj_text_) && !std::strcmp(pulse, dt_pulse_text_)) return;
    dt_props_read_ = true;
    std::memcpy(dt_inj_text_, inj, sizeof(inj));
    std::memcpy(dt_pulse_text_, pulse, sizeof(pulse));
    uint32_t unknown = 0;
    const uint32_t wanted = quest_dt::ParseInject(inj, &unknown);
    const uint32_t trip = DtD().inj_trip.load(std::memory_order_acquire);  // (latched for the session)
    const bool timeline =
        (wanted & quest_dt::kInjBehind) && g3_mode_ == 0 && trip == quest_dt::kInjOk ? DtEnsureInjTimeline() : true;
    const uint32_t before = dt_inj_.bits;
    dt_inj_ = quest_dt::ResolveInject(true, wanted, timeline, g3_mode_, trip);
    dt_pulsed_ = quest_dt::ParsePulse(pulse);
    if (dt_inj_.bits && !before) dt_inj_start_ns_ = now;  // the pulse epoch (25 s of base before the first pulse)
    g_dt_inject_now.store(dt_inj_.bits, std::memory_order_relaxed);
    g_dt_pulse_now.store(dt_pulsed_ ? 1u : 0u, std::memory_order_relaxed);
    if (!inj[0] && !pulse[0] && !before) return;  // nothing set, nothing was running: no line
    QLOG(ANDROID_LOG_WARN, "XR dtrace inject: debug.gta4.xr_dt_inject '%s' -> bits %u (1 behind-gpu 2 copy-sleep 4 SHAM "
         "8 image-wait)%s%s%s%s, %s", inj, dt_inj_.bits, dt_inj_.refused ? "; refused " : "",
         dt_inj_.refused ? std::to_string(dt_inj_.refused).c_str() : "", dt_inj_.refused ? ": " : "",
         quest_dt::InjRefuseName(dt_inj_.why), dt_pulsed_ ? "pulsed 5 s on / 25 s off" : "continuous");
    if (unknown) QLOG(ANDROID_LOG_ERROR, "XR dtrace inject: unknown bits %u ignored", unknown);
  }

  // Frame, first statement.
  void DtFrameStart() {
    dt_cur_ = quest_dt::FrameRec{};
    dt_scan_ = quest_dt::TakeScan{};
    dt_cur_pair_ = -1;
    const int64_t now = DtMonoNs();
    if (now >= dt_next_prop_ns_) {
      dt_next_prop_ns_ = now + quest_dt::kSecNs;
      DtReadInject(now);
    }
    // bit 1 tripped (watchdog stall / failure, same queue): off from this frame on, one "XR dtrace inject:" line
    if ((dt_inj_.bits & quest_dt::kInjBehind) && DtD().inj_trip.load(std::memory_order_acquire)) [[unlikely]]
      DtReadInject(now, true);
    dt_frame_bits_ = 0;
    dt_pulse_on_ = false;
    if (dt_inj_.bits) {
      const quest_dt::PulseState p = quest_dt::PulseAt(now, dt_inj_start_ns_, dt_pulsed_);
      dt_pulse_on_ = p.on;
      if (p.on) dt_frame_bits_ = dt_inj_.bits;
    }
    dt_delay_us_ = dt_frame_bits_ & (quest_dt::kInjCopySleep | quest_dt::kInjSham | quest_dt::kInjImageWait)
                       ? quest_dt::InjDelayUs(frames_, dt_frame_bits_)
                       : 0;
    if (dt_frame_bits_ & quest_dt::kInjSham) [[unlikely]]
      std::this_thread::sleep_for(std::chrono::microseconds(dt_delay_us_));  // SHAM: before xrWaitFrame
  }

  void DtAfterWait(const XrFrameState& fs, std::chrono::steady_clock::time_point wait_start) {
    dt_cur_.t_wait_call = DtNs(wait_start);
    dt_cur_.t_wait_ret = m29_t_wait_;  // (M29AfterWaitFrame: dtrace forces the stamps on)
    dt_cur_.pdt = int64_t(fs.predictedDisplayTime) + m29_offset_ns_;
    dt_cur_.period_ns = int64_t(fs.predictedDisplayPeriod);
    if (fs.shouldRender) dt_cur_.flags |= quest_dt::kFfShouldRender;
  }

  // Frame after PublishHead (t0 after xrBeginFrame, t1 after the publication); the copy phase starts here.
  void DtAfterPublish(std::chrono::steady_clock::time_point t0, std::chrono::steady_clock::time_point t1) {
    dt_cur_.frame = frames_;
    dt_cur_.t_begin_ret = DtNs(t0);
    dt_cur_.t_publish = DtNs(t1);
    dt_cur_.published_serial = S().head.serial;  // (XR thread: the only writer of s.head)
    if (dt_frame_bits_ & quest_dt::kInjCopySleep) [[unlikely]]
      std::this_thread::sleep_for(std::chrono::microseconds(dt_delay_us_));
  }

  // TakeNewestSlot / TakeSlotForTarget, ring_mutex held, after UpdateFinishedWrites: the ring as the take sees it.
  void DtTakeScan(uint64_t min_serial) {
    State& s = S();
    const int64_t now = DtMonoNs();
    dt_cur_.t_take = now;
    for (int i = 0; i < kSlots; ++i) {
      const Slot& slot = s.slots[i];
      if (slot.serial <= min_serial) continue;
      int kind = 0;
      if (slot.state == kReady) {
        ++dt_scan_.ready_newer;
        if (dt_elig_ready_[i] != slot.serial) {
          dt_elig_ready_[i] = slot.serial;
          kind = 1;
        }
      } else if (slot.state == kWriting && slot.fence_pending) {
        ++dt_scan_.inflight_newer;
        if (dt_elig_flight_[i] != slot.serial) {
          dt_elig_flight_[i] = slot.serial;
          kind = 2;
        }
      } else if (slot.state == kWriting) {
        ++dt_scan_.writing_newer;
      }
      if (kind) {  // the first XR frame this pair was a candidate of the RDR1 newest rule (ready / submitted)
        quest_dt::PairEv e = DtEv(slot.pose.serial, quest_dt::kEvElig, now, uint16_t(kind));
        e.a = frames_;
        e.b = slot.serial;
        e.c = uint64_t(int64_t(slot.pose.display_time) + m29_offset_ns_);
        DtPair(quest_dt::kRingXr, e);
      }
    }
  }

  // Frame, right after the take (slot -1: none). pace_take_ still holds this take (PaceAfterImages resets it).
  void DtAfterTake(int slot) {
    if (slot >= 0) {
      const Slot& s = S().slots[slot];  // (kReading: ours)
      dt_cur_.flags |= quest_dt::kFfTaken;
      dt_cur_.ring_serial = uint32_t(s.serial);
      dt_cur_.target = s.pose.display_time ? int64_t(s.pose.display_time) + m29_offset_ns_ : 0;
    }
    if (pace_live_) {
      dt_cur_.flags |= quest_dt::kFfPaceLive;
      if (pace_grid_) dt_cur_.flags |= quest_dt::kFfGrid;
      if (pace_take_.late) dt_cur_.flags |= quest_dt::kFfLate;
      if (pace_take_.rescued) dt_cur_.flags |= quest_dt::kFfRescued;
      if (pace_take_.fifo) dt_cur_.flags |= quest_dt::kFfFifo;  // pace-rules (a): a take 6 / 7 FIFO pick
      dt_cur_.early_held = pace_take_.early_held;
      dt_cur_.off_grid_held = pace_take_.off_grid_held;
      dt_cur_.dropped = pace_take_.dropped;
    }
    dt_cur_.ready_newer = dt_scan_.ready_newer;
    dt_cur_.inflight_newer = dt_scan_.inflight_newer;
    dt_cur_.writing_newer = dt_scan_.writing_newer;
  }

  // CopyToSwapchain: the acquire / image-wait split (+ bit 8: the sleep between them).
  void DtAcqBegin() { dt_cur_.t_acq_begin = DtMonoNs(); }
  void DtAcqEnd() { dt_cur_.t_acq_end = DtMonoNs(); }
  void DtImageSleep() {
    if (dt_frame_bits_ & quest_dt::kInjImageWait) [[unlikely]]
      std::this_thread::sleep_for(std::chrono::microseconds(dt_delay_us_));
  }
  void DtImgWaitEnd() { dt_cur_.t_img_wait_end = DtMonoNs(); }

  // SubmitCopy, before vkQueueSubmit: bit 1 - the injection timeline value this XR-2 waits (0: none). plain: an
  // ordinary copy (no capture / check / G3 wait / xr2_skip), the only kind that carries the wait. Refused (a skip) while
  // the recorder's queue is unknown, and latched off when it is XR-2's own queue (the wait would sit ahead of its
  // signal on one queue) or bit 1 tripped.
  uint64_t DtInjValue(bool plain, VkSemaphore* sem) {
    if (!(dt_frame_bits_ & quest_dt::kInjBehind)) return 0;
    const uint64_t rec_queue = DtS().rec_queue.load(std::memory_order_acquire);
    if (rec_queue && rec_queue == uint64_t(reinterpret_cast<uintptr_t>(S().xr_queue))) [[unlikely]]
      DtInjTripLatch(quest_dt::kInjSameQueue, 0);
    if (!plain || !rec_queue || DtD().inj_trip.load(std::memory_order_acquire)) {
      dt_cur_.flags |= quest_dt::kFfInj1Skip;
      ++dt_win_inj1_skip_;
      return 0;
    }
    const uint64_t value = DtInjRequest();
    if (!value) return 0;
    *sem = DtD().inj_sem;
    dt_cur_.inj1_value = value;
    dt_cur_.flags |= quest_dt::kFfInj1Wait;
    ++dt_win_inj1_;
    quest_dt::PairEv e = DtEv(0, quest_dt::kEvInj, DtMonoNs(), 1);
    e.a = value;
    e.d = frames_;
    DtPair(quest_dt::kRingXr, e);
    return value;
  }

  // SubmitCopy, right after vkQueueSubmit (pending: XR-2 records still in flight before this one).
  void DtXr2Submitted(int ts_pair, int pending, bool ok, bool capture_check, bool skipped) {
    if (!ok) return;
    dt_cur_.t_xr2_submit = DtMonoNs();
    dt_cur_.pending_at_submit = uint32_t(std::max(pending, 0));
    if (capture_check) dt_cur_.flags |= quest_dt::kFfCaptureCheck;
    if (skipped) dt_cur_.flags |= quest_dt::kFfXr2Skip;
    if (ts_pair >= 0 && ts_pair < 4) {
      dt_pair_frame_[ts_pair] = frames_;
      dt_cur_pair_ = ts_pair;
    }
  }

  // [ADD 7f] While the injection timeline is live (bit 1 was ever wanted), an XR-2 CPU wait (latch drain, capture /
  // check) goes in 250 ms slices up to 2 s first; on a timeout one event line and bit 1 is latched off (the trip) --
  // then the caller's own wait (UINT64_MAX) follows. DEVIATION from 7f: 7f asks for the XR2D bounded wait with a
  // failure path; here there is none after 2 s (the watchdog host-signals every value it may within 30 ms, the trip
  // stops new waits after 150 ms, so only a GPU hang keeps this thread waiting, as without dtrace). Off / no
  // timeline: nothing.
  void DtBoundedFenceWait(VkFence fence, const char* what) {
    DtDev& v = DtD();
    if (!v.inj_ready.load(std::memory_order_acquire) || fence == VK_NULL_HANDLE) return;
    State& s = S();
    for (int i = 0; i < 8; ++i)
      if (s.vk.WaitForFences(s.device, 1, &fence, VK_TRUE, 250000000ull) != VK_TIMEOUT) return;
    uint64_t counter = 0;
    if (v.GetCounter) v.GetCounter(s.device, v.inj_sem, &counter);
    DtInjTripLatch(quest_dt::kInjTripStall, counter);  // (no-op when the watchdog tripped it already)
    QLOG(ANDROID_LOG_ERROR,
         "XR dtrace: %s wait > 2 s under the injection timeline (requested %llu claimed %llu gpu %llu counter %llu); "
         "waiting on", what, (unsigned long long)v.inj.Requested(), (unsigned long long)v.inj.Claimed(),
         (unsigned long long)v.inj.GpuLast(), (unsigned long long)counter);
  }

  // Frame: fence_ seen signalled (the previous XR-2 copy finished).
  void DtXr2FenceSeen() { dt_fence_seen_ns_ = DtMonoNs(); }

  // After XrTs2().Collect of `pair` (seen_ns: when its fence was seen signalled): the frame record gets its XR-2 GPU
  // interval and is written.
  static bool Cx479Enabled() {
    static const bool on=[]{
      char prop[PROP_VALUE_MAX]{};
      return __system_property_get("debug.gta4.cx479",prop)==1 && prop[0]=='1';
    }();
    return on;
  }
  // CPU-only mirror. Exactly the result pair of the same completed record.
  // No new queries, waits, commands, D0 fields or timestamp conversions.
  char cx479_buf_[832]{};
  unsigned cx479_len_=0, cx479_rows_=0, cx479_seq_=0;
  void Cx479Note(const quest_dt::FrameRec& r, const uint64_t* t) {
    if (!t || !t[0] || !t[1] || !r.xr2_tick_end ||
        (r.flags & (quest_dt::kFfCaptureCheck|quest_dt::kFfXr2Skip|quest_dt::kFfG3))) return;
    const size_t left=sizeof(cx479_buf_)-cx479_len_;
    const int n=std::snprintf(cx479_buf_+cx479_len_,left," %llx,%llx,%llx,%llx",
             (unsigned long long)r.frame,(unsigned long long)r.xr2_tick_end,
             (unsigned long long)t[0],(unsigned long long)t[1]);
    if (n<=0 || size_t(n)>=left) {
      QLOG(ANDROID_LOG_WARN,"CX479 overflow");
      cx479_len_=cx479_rows_=0;
      ++cx479_seq_;
      return;
    }
    cx479_len_+=unsigned(n);
    if (++cx479_rows_==12) {
      QLOG(ANDROID_LOG_WARN,"CX479 k=%u mask=%llx period=%.9g%s",cx479_seq_++,
           (unsigned long long)a_tick_mask_,a_tick_ns_,cx479_buf_);
      cx479_len_=cx479_rows_=0;
    }
  }
  void DtXr2Collected(int pair, int64_t seen_ns, const uint64_t* c479 = nullptr) {
    if (pair < 0 || pair >= 4) return;
    const uint64_t frame = dt_pair_frame_[pair];
    dt_pair_frame_[pair] = UINT64_MAX;
    dt_fence_seen_ns_ = 0;  // (fence_ path: used once)
    XrTsPairs& pairs = XrTs2();
    if (frame == UINT64_MAX || !pairs.last_ok || pairs.last_index != pair) return;
    pairs.last_ok = false;  // (consumed)
    DtMinNote(seen_ns, pairs.last_end);
    quest_dt::FrameRec* r = nullptr;
    int at = -1;
    for (int i = 0; i < quest_dt::kStageFrames; ++i)
      if (dt_staged_[i] && dt_stage_[i].frame == frame) at = i;
    if (at >= 0) {
      r = &dt_stage_[at];
    } else if (dt_cur_.frame == frame && dt_cur_pair_ == pair) {
      r = &dt_cur_;  // (read within its own frame: a drain)
    }
    if (!r) return;
    r->xr2_tick_begin = pairs.last_begin;
    r->xr2_tick_end = pairs.last_end;
    r->xr2_gpu_begin = DtMapTicks(pairs.last_begin);
    r->xr2_gpu_end = DtMapTicks(pairs.last_end);
    r->t_xr2_seen = seen_ns;
    if (r->xr2_gpu_end && r->pdt) r->xr2_end_to_pdt = r->pdt - r->xr2_gpu_end;
    r->flags |= quest_dt::kFfXr2Collected;
    if (c479 && c479[1]) Cx479Note(*r,c479);
    ++dt_win_collected_;
    if (at >= 0) {
      DtCommit(dt_stage_[at]);
      dt_staged_[at] = false;
    } else {
      dt_cur_pair_ = -1;  // complete: DtFrameEnd writes it at once
    }
  }

  void DtCommit(const quest_dt::FrameRec& r) {
    DtS().frames.Write(r);
    ++dt_win_frames_;
    ++dt_win_cause_[std::min<uint32_t>(r.cause, quest_dt::kCauseCount - 1)];
    if (r.inj_bits) ++dt_win_inj_frames_;
  }

  // Frame, the last statement (after the after-EndFrame block). t3 / t4: around xrEndFrame.
  void DtFrameEnd(std::chrono::steady_clock::time_point t3, std::chrono::steady_clock::time_point t4,
                  uint32_t layer_count, bool new_image, bool copy_busy, bool g3_live) {
    quest_dt::FrameRec& r = dt_cur_;
    r.t_end_call = DtNs(t3);
    r.t_end_ret = DtNs(t4);
    r.t_after_end = DtMonoNs();
    r.layer_count = layer_count;
    r.session_state = uint32_t(session_state_);
    r.shown_serial = shown_pose_.serial;
    if (new_image) r.flags |= quest_dt::kFfNewImage;
    if (copy_busy) r.flags |= quest_dt::kFfCopyBusy;
    if (Xr2Latch()) r.flags |= quest_dt::kFfLatch;
    if (g3_live) r.flags |= quest_dt::kFfG3;
    if (dt_pulse_on_) r.flags |= quest_dt::kFfPulseOn;
    r.inj_bits = dt_frame_bits_;
    r.inj_delay_us = dt_frame_bits_ & (quest_dt::kInjCopySleep | quest_dt::kInjSham | quest_dt::kInjImageWait)
                         ? dt_delay_us_
                         : 0;
    quest_dt::AttributeIn in;
    in.g3_live = g3_live;
    in.failed = failed_;
    in.copy_busy = copy_busy;
    in.taken = (r.flags & quest_dt::kFfTaken) != 0;
    in.new_image = new_image;
    in.scan = dt_scan_;
    in.early_held = r.early_held;
    in.off_grid_held = r.off_grid_held;
    r.cause = quest_dt::Attribute(in);
    // older staged records whose pair never came: written without it
    for (int i = 0; i < quest_dt::kStageFrames; ++i) {
      if (dt_staged_[i] && dt_stage_[i].frame + quest_dt::kStageFrames <= r.frame) {
        DtCommit(dt_stage_[i]);
        dt_staged_[i] = false;
      }
    }
    if (dt_cur_pair_ >= 0) {  // wait for its XR-2 pair
      int at = -1;
      for (int i = 0; i < quest_dt::kStageFrames && at < 0; ++i)
        if (!dt_staged_[i]) at = i;
      if (at < 0) {  // (full: the oldest goes now)
        at = 0;
        for (int i = 1; i < quest_dt::kStageFrames; ++i)
          if (dt_stage_[i].frame < dt_stage_[at].frame) at = i;
        DtCommit(dt_stage_[at]);
      }
      dt_stage_[at] = r;
      dt_staged_[at] = true;
    } else {
      DtCommit(r);
    }
  }

  // Destroy: the staged records are written.
  void DtDestroy() {
    if (!dt_on_) return;
    for (int i = 0; i < quest_dt::kStageFrames; ++i)
      if (dt_staged_[i]) {
        DtCommit(dt_stage_[i]);
        dt_staged_[i] = false;
      }
  }

  // Run, the 5 s window: "XR dtrace: ..." (mono_ns: a sync point for logcat).
  void DtReport(double seconds) {
    DtShared& d = DtS();
    char causes[256];
    int n = 0;
    for (uint32_t c = 0; c < quest_dt::kCauseCount && n < int(sizeof(causes)); ++c)
      n += std::snprintf(causes + n, sizeof(causes) - size_t(n), "%s%s %u", c ? " " : "", quest_dt::CauseName(c),
                         dt_win_cause_[c]);
    uint64_t lost = 0, torn = 0;
    for (int i = 0; i < quest_dt::kSections; ++i) {
      lost += d.lost[i].load();
      torn += d.torn[i].load();
    }
    QLOG(ANDROID_LOG_WARN,
         "XR dtrace: %.1f frames/s written (xr2 gpu %u); causes %s; inject bits %u%s frames %u inj1 waits %u skips %u "
         "(requests %llu gpu %llu host %llu fail %llu claim_miss %llu trip %u); rec ts ok %llu skipped %llu refused %llu "
         "(%s); minf miss "
         "%llu; dumps %llu (%s) lost %llu torn %llu; clock %s offset_ns %lld; mono_ns=%lld",
         seconds > 0.0 ? dt_win_frames_ / seconds : 0.0, dt_win_collected_, causes, dt_inj_.bits,
         dt_pulsed_ ? " pulsed" : "", dt_win_inj_frames_, dt_win_inj1_, dt_win_inj1_skip_,
         (unsigned long long)d.inj_requests.load(), (unsigned long long)d.inj_gpu.load(),
         (unsigned long long)d.inj_host.load(), (unsigned long long)d.inj_fail.load(),
         (unsigned long long)d.inj_claim_miss.load(), DtD().inj_trip.load(),
         (unsigned long long)d.rec_ts_ok.load(), (unsigned long long)d.rec_ts_skipped.load(),
         (unsigned long long)d.rec_ts_refused.load(),
         d.rec_ts_refused.load() ? quest_dt::RecArmName(d.rec_ts_refused_why.load()) : "-",
         (unsigned long long)d.minf_miss.load(),
         (unsigned long long)d.dumps.load(), d.last_dump[0] ? d.last_dump : "none", (unsigned long long)lost,
         (unsigned long long)torn, quest_dt::ClockSourceName(d.source.load()), (long long)d.offset_ns.load(),
         (long long)DtMonoNs());
    dt_win_frames_ = dt_win_collected_ = dt_win_inj_frames_ = dt_win_inj1_ = dt_win_inj1_skip_ = 0;
    for (uint32_t& c : dt_win_cause_) c = 0;
  }
