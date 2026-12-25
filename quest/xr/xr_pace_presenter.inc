// The XR thread's part of the lockstep pacer. Included by quest_xr.cpp inside class Presenter (private), after
// xr_m29_presenter.inc. Every function returns at once when the pacer is off (pace_on_ false: debug.gta4.pace unset /
// 0 / refused), so with the props unset nothing here runs but a member test. Hooks in Presenter (one line each):
// Create -> PaceSessionCreated; PollEvents -> PaceSession; Frame -> PaceBeforePublish (before PublishHead),
// TakeSlotForTarget (instead of TakeNewestSlot while live), PaceAfterImages, PaceAfterFrame (after xrEndFrame);
// PublishHead -> PaceAfterPublish (grid frames while live, after head_mutex is released); UpdatePoseLead (lead = A
// while live); M29AfterImages -> PaceChainSample; Run's report -> PaceReport; Destroy -> PaceDestroy.
//
// Per XR frame, while live: the grid frame (PaceGrid: every frame at 36 Hz, every second at 72 Hz, the parity fixed
// at the gate start) publishes a single pose located at PDT + A, with a bounded cadence adjustment in AUTO SW
// (hands keep min(lead, 60 ms)), and wakes the gate (PaceNotify). The mailbox takes the newest ready
// slot whose pose's target is this XR frame or an earlier one, on grid frames only (PaceChooseSlot); the layer shows
// that slot with its own pose (shown_pose_ = the render pose) at displayTime = PDT. Live = pace 2, or pace 1 with the
// AUTO gate open, and the session FOCUSED + shouldRender + no failure for at least 250 ms.
// Between xrBeginFrame and the head locate only the cheap part runs (PDT bookkeeping, the AUTO step on the last cost,
// the live decision, the grid); the cost sampling (kgsl sysfs read, the stage feeds' copy and percentiles), the hot
// prop read, the queue cvar write and the log lines run after xrEndFrame (PaceAfterFrame). The queue cap while live is
// debug.gta4.pace_queue (launch + hot at 1 Hz with pace_ahead_ms; empty = 1 = today, 0 = keep the renderer's
// pipeline); the xr-pace line also says the game fps (guest presents / s), the mean kgsl busy % and the LOCK gate
// verdict of the window.
// debug.gta4.xr_pace_take (launch + hot at 1 Hz with pace_queue, XR thread; unset / 0 = today's take rule exactly, 1 =
// early rescue, 2 = rescue + p_xr from the nominal period, 3 / 4 = 1 / 2 with the near window; PaceParseTake). The
// xr-pace line always ends with the take fields (nothing_ready / ready_refused split of late_why notready, rescued,
// hit_r / verdict_r); a window in which the prop changed says "take A->B" (its counters mix two rules).
// Pace-rules: xr_pace_take 6 / 7 (FIFO, no in-flight candidate), debug.gta4.xr_pace_half (p_xr from the nominal period
// in every take mode) and debug.gta4.pace_gate_hold (the gate waits to the stale limit; unpaced slots held off the
// grid), all hot at 1 Hz, unset = today; their line tails ("; fifo ...", "; half ...", "; gate_hold ...") only when
// set.

  static constexpr int64_t kPaceSessionSettleNs = 250 * kPaceMsNs;  // stable session before live
  bool pace_on_ = false;    // debug.gta4.pace >= 1 at launch (and not refused)
  bool pace_live_ = false;  // lockstep now (gates wait, queue cap = pace_queue, lead = A)
  bool pace_grid_ = false;  // this XR frame is a grid frame (only while live)
  int64_t pace_base_ns_ = kPaceDefaultBaseNs, pace_pair_ns_ = 2 * kPaceDefaultBaseNs;
  double pace_refresh_hz_ = 0.0;
  int64_t pace_ahead_ns_ = 0;  // A (whole pairs)
  int pace_a_src_ = 2;         // 0 prop, 1 auto (chain), 2 lead (seed from the integrator), 3 submit, 4 menu
  double pace_prop_ahead_ms_ = -1.0;
  bool pace_prop_menu_ = false;  // pace_prop_ahead_ms_ is the VR menu's fixed A (empty prop; PaceResolveAheadMs)
  int64_t pace_prop_next_ns_ = 0;
  PaceGrid pace_grid_state_;
  PaceAuto pace_auto_;
  PaceAheadAuto pace_ahead_auto_;
  PacePubRing pace_pubs_;
  PaceStats pace_st_;
  PaceMissRun pace_miss_run_;
  PaceTake pace_take_;
  quest_sw_distance::Controller sw_distance_;
  quest_sw_recover::CruisePressure sw_pressure_;
  quest_sw_recover::StreamPressure sw_stream_;
  quest_sw_script::Driving sw_driving_;
  quest_sw_script::Junction sw_junction_;
  quest_sw_distance::StreetLoad sw_street_;
  unsigned sw_timing_only_ = 0, sw_junction_samples_ = 0;
  quest_sw_script::CameraRun sw_camera_run_;
  quest_sw_distance::GuidedPressure sw_guided_pressure_;
  unsigned sw_rapid_count_ = 0;
  uint32_t sw_recovered_ = 0;
  bool sw_distance_enabled_ = false;
  void ResetSwDistance() {
    sw_distance_ = {};
    sw_pressure_ = {};
    sw_stream_ = {};
    sw_driving_ = {};
    sw_junction_ = {};
    sw_street_ = {};
    sw_camera_run_ = {};
    sw_guided_pressure_ = {};
    quest_sw_distance::guided_ns.store(0, std::memory_order_relaxed);
    quest_sw_distance::snapshot_scene_ns.store(0, std::memory_order_relaxed);
    quest_sw_distance::vehicle_stage_ns.store(0, std::memory_order_relaxed);
    quest_sw_script::rapid_ms.store(0, std::memory_order_relaxed);
    quest_sw_script::cut_pressure_ms.store(0, std::memory_order_relaxed);
    quest_sw_script::cpu_shot_ms.store(0, std::memory_order_relaxed);
    quest_sw_script::driving_ms.store(0, std::memory_order_relaxed);
    quest_sw_distance::percent.store(0, std::memory_order_relaxed);
  }
  PaceCost pace_cost_;
  PaceStageFeed pace_feeds_[3];  // copies of M29S().pace_feed (XR thread)
  int64_t pace_cost_next_ns_ = 0;
  PaceGpuCost pace_gpu_;
  int64_t pace_gpu_last_ns_ = 0;
  uint32_t pace_gpu_pairs_ = 0;
  int64_t pace_last_pdt_ = 0, pace_min_pdp_ = 0, pace_p_xr_ = kPaceDefaultBaseNs;
  double pace_interval_ms_ = 0.0;  // EMA of the PDT step (half rate when > 1.5 base; logged only)
  bool pace_counting_ = false;
  int64_t pace_live_since_ = 0;
  int pace_why_ = kPaceWhyNone;
  int64_t pace_session_since_ = 0;  // since when the session is FOCUSED + shouldRender + no failure (0: not)
  double pace_saved_lead_ns_ = -1.0;  // the integrator's lead when live began (< 0: none)
  // Deferred to PaceAfterFrame / PollEvents: the queue cvar, the transition log lines.
  int pace_queue_want_ = 0;  // PaceQueueWant(pace_queue_cfg_, live): 0 = release
  int pace_queue_cfg_ = kPaceQueueDefault;  // debug.gta4.pace_queue (hot)
  char pace_queue_text_[PROP_VALUE_MAX] = {};  // the last text seen (a change is acted on / logged once)
  int pace_take_mode_ = kPaceTakeExact;  // debug.gta4.xr_pace_take (hot); 0 = today
  char pace_take_text_[PROP_VALUE_MAX] = {};  // the last text seen (the prop's, or the VR menu's "4"; PaceReadTake)
  // VR menu PAIR DELIVERY (xr_pair_rule_logic.h): where pace_take_text_ came from (quest_pair::Src) and the menu row
  // seen with it (the "pair rule:" line on every change)
  int pace_take_src_ = quest_pair::kSrcDefault;
  int pace_take_row_ = quest_pair::kStrict;
  // (a8-pacetake): the mode at the current 5 s window's start once the prop changed inside it (-1: no change);
  // the xr-pace line then says "take A->B" (a mixed window), PaceReport resets it.
  int pace_take_from_ = -1;
  // Pace-rules: debug.gta4.xr_pace_half (b) and debug.gta4.pace_gate_hold (c), launch + hot at 1 Hz with xr_pace_take
  // (unset / 0 = today; a line only when set, refused or changed); the hold is pushed into PaceS().g.hold under the
  // pace mutex. *_from_: the window's first value once the prop changed inside it (-1: no change; "half A->B" /
  // "gate_hold A->B" on the line).
  int pace_half_ = 0, pace_half_from_ = -1;
  char pace_half_text_[PROP_VALUE_MAX] = {};
  bool pace_auto_hold_ = false;
  HeadPose sw_latest_grid_{};
  quest_sw_recover::FixedOrigin sw_origin_;
  bool sw_fixed_ = false;
  unsigned sw_fixed_samples_ = 0, sw_rot_samples_ = 0;
  unsigned sw_quiet_rescue_ = 0, sw_adjacent_ = 0, sw_edge_ = 0;
  bool sw_rot_live_ = false;
  quest_sw_script::LocateCadence sw_locate_;
  quest_sw_script::GapForecast sw_gap_;
  quest_sw_script::GuidedLead sw_guided_lead_;
  unsigned sw_gap_ticks_ = 0, sw_drive_gaps_ = 0;
  unsigned sw_advance_ = 0, sw_delay_ = 0;
  unsigned sw_buffered_ = 0, sw_refused_ready_ = 0;
  unsigned sw_future_write_ = 0, sw_deferred_write_ = 0;
  unsigned sw_retry_ = 0, sw_retry_ready_ = 0;
  quest_sw_recover::ShortTick sw_short_tick_;
  quest_sw_recover::LeadRelease sw_release_;
  bool sw_fourth_live_ = false, sw_guide_order_ = false, sw_guide_start_ = false;
  unsigned sw_guide_picks_ = 0;
  bool sw_cut_single_ = false;
  int64_t sw_last_car_ms_=0;
  unsigned sw_fourth_keep_ = 0, sw_fourth_early_ = 0, sw_reprime_ = 0;
  unsigned sw_submit_attempts_ = 0, sw_submit_picked_ = 0;
  unsigned sw_short_attempts_ = 0, sw_short_picked_ = 0;
  static void SwYieldEarly(int64_t ns) {
    std::this_thread::sleep_for(std::chrono::nanoseconds(ns));
  }
  int pace_hold_ = 0, pace_hold_from_ = -1;
  char pace_hold_text_[PROP_VALUE_MAX] = {};
  bool pace_fifo_dl_logged_ = false;  // take 6 / 7 with the D1 latch on: logged once
  // Window counters (XR thread): guest presents at the last report, kgsl busy samples.
  uint64_t pace_report_presents_ = 0;
  double pace_busy_sum_ = 0.0;
  uint32_t pace_busy_n_ = 0;
  bool pace_log_auto_ = false;
  int pace_log_live_ = 0;  // 1 went live, 2 went idle
  double pace_log_lead_ms_ = 0.0;

  // ---- Create, after the session ----
  void PaceSessionCreated() {
    const PaceLaunch& l = PaceL();
    if (!l.on) return;
    pace_on_ = true;
    float hz = 0.0f;
    if (S().refresh_rate) {
      PFN_xrGetDisplayRefreshRateFB current = nullptr;
      if (XrLoad("xrGetDisplayRefreshRateFB", current) && current && XR_SUCCEEDED(current(session_, &hz)))
        pace_refresh_hz_ = double(hz);
    }
    pace_base_ns_ = PaceBasePeriodNs(pace_refresh_hz_, 0);
    pace_pair_ns_ = 2 * pace_base_ns_;
    pace_prop_ahead_ms_ = l.cfg.ahead_ms;
    pace_prop_menu_ = l.cfg.ahead_menu;
    {  // InitializeXr (PaceReadLaunch) runs before menu::Init, so the launch value took the menu's fallback; the menu
       // is loaded now (Presenter::Create) - resolve the empty prop against the saved row again
      char ahead[PROP_VALUE_MAX] = {};
      __system_property_get("debug.gta4.pace_ahead_ms", ahead);
      bool refused = false;
      pace_prop_ahead_ms_ = PaceResolveAheadMs(ahead, quest_sw::AheadMenuRow(menu::Setting("pace_ahead", kPaceAheadMenuFixed), SwRdr1Live()), &refused,
                                               &pace_prop_menu_);
      if (!ahead[0])
        QLOG(ANDROID_LOG_WARN, "pace: view-ahead A from the VR menu (LOCK PREDICTION): %s",
             pace_prop_menu_ ? "139 MS" : "AUTO");
    }
    pace_queue_cfg_ = l.cfg.queue;
    __system_property_get("debug.gta4.pace_queue", pace_queue_text_);
    PaceReadTake(true);  // debug.gta4.xr_pace_take (its line only when set or refused) + the VR menu's PAIR DELIVERY
                         // row (the "pair rule:" line always, here)
    PaceReadOnOff(true, "debug.gta4.xr_pace_half", pace_half_text_, &pace_half_, &pace_half_from_);  // (b)
    PaceReadOnOff(true, "debug.gta4.pace_gate_hold", pace_hold_text_, &pace_hold_, &pace_hold_from_);  // (c)
    pace_report_presents_ = g_pace_presents.load(std::memory_order_relaxed);
    PaceLaunchFlagsOn();  // the flags / stage feed only once the session exists
    QLOG(ANDROID_LOG_WARN,
         "pace: mode %d (%s) point %s regrid %d; refresh %.1f base %.3f pair %.3f ms; while live: queue cap %s "
         "(debug.gta4.pace_queue %s), pose lead = A (integrator, xr_pose_lead and HEAD PREDICTION not applied), no "
         "fps_cap",
         l.cfg.mode, PaceModeName(l.cfg.mode), l.cfg.point ? "title" : "cam", l.cfg.regrid, pace_refresh_hz_,
         pace_base_ns_ * 1e-6, pace_pair_ns_ * 1e-6, l.cfg.queue == kPaceQueueKeep ? "- (kept)" :
         PaceQueueName(l.cfg.queue), PaceQueueName(l.cfg.queue));
  }

  // debug.gta4.xr_pace_take, at the session (at_launch) and hot at 1 Hz (PaceAfterFrame, a changed text only), so a
  // test can switch it. Unset at launch: no line.
  // VR menu PAIR DELIVERY (xr_pair_rule_logic.h, quest_menu.cpp "pair_rule"): an EMPTY prop takes the row's take text
  // under the lock (rows 1 / 2 -> "4"; row 0 or pace mode 1 -> "" = today), read hot here with the prop (the menu row
  // via menu::Setting, as LOCK PREDICTION); a set prop wins, "0" too. Row 0 with the prop empty: text "" and source
  // default, i.e. today's decisions exactly; the "pair rule:" line at launch and on every change of the active take /
  // its source / the row.
  void PaceReadTake(bool at_launch) {
    char prop[PROP_VALUE_MAX] = {};
    __system_property_get("debug.gta4.xr_pace_take", prop);
    const int row = quest_pair::ClampRow(menu::Setting("pair_rule", quest_pair::kStrict));
    const quest_pair::Resolved r = quest_pair::ResolveTake(prop, row, PaceL().cfg.mode == kPaceLock);
    char text[PROP_VALUE_MAX] = {};
    std::snprintf(text, sizeof(text), "%s", r.text);
    const bool src_changed = r.src != pace_take_src_ || row != pace_take_row_;
    if (!at_launch && std::strcmp(text, pace_take_text_) == 0 && !src_changed) return;
    std::memcpy(pace_take_text_, text, sizeof(pace_take_text_));
    pace_take_src_ = r.src;
    pace_take_row_ = row;
    bool refused = false;
    const int m = PaceParseTake(text, &refused);
    if (refused) {
      QLOG(ANDROID_LOG_ERROR,
           "pace: debug.gta4.xr_pace_take '%s' refused (0 exact, 1..4 rescue modes, 5 newest, 6 / 7 fifo, 8 inorder); stays "
           "%d "
           "(%s)", text, pace_take_mode_, PaceTakeName(pace_take_mode_));
      if (at_launch || src_changed) PaceLogPairRule(at_launch);
      return;
    }
    if (r.src != quest_pair::kSrcMenu && ((at_launch && text[0]) || m != pace_take_mode_))
      QLOG(ANDROID_LOG_WARN, "pace: debug.gta4.xr_pace_take '%s' -> %d (%s)%s", text, m, PaceTakeName(m),
           at_launch ? " at launch" : pace_live_ ? "; live: applied now" : "");
    if (at_launch) {
      pace_take_from_ = -1;
    } else if (m != pace_take_mode_ && pace_take_from_ < 0) {
      pace_take_from_ = pace_take_mode_;  // this window mixes two take rules ("take A->B")
    }
    const bool mode_changed = m != pace_take_mode_;
    pace_take_mode_ = m;
    if (at_launch || mode_changed || src_changed) PaceLogPairRule(at_launch);
  }

  // The "pair rule:" line (tag GTA4XR): the active take (mode + source) and the gate latched at device creation
  // (xr_hgate.inc HgReadLaunch: mode or off + source), so a bench run can prove which rule ran.
  void PaceLogPairRule(bool at_launch) {
    const HgDev& v = HgD();
    char line[384];
    quest_pair::FormatLine(line, sizeof(line), at_launch ? "at launch" : pace_live_ ? "changed, live" : "changed",
                           pace_take_row_, PaceL().cfg.mode == kPaceLock, pace_take_mode_,
                           PaceTakeName(pace_take_mode_), pace_take_src_, HgOn() ? v.launch.mode : -1, v.pair_src,
                           v.pair_row);
    QLOG(ANDROID_LOG_WARN, "%s", line);
  }

  // Pace-rules (b) / (c): a 0 / 1 prop (PaceParseOnOff), at the session and hot at 1 Hz, the same pattern as
  // PaceReadTake: a changed text only; unset at launch: no line. debug.gta4.pace_gate_hold also goes into the gate's
  // shared state (PaceS().g.hold, under the pace mutex: the game threads read it in WaitDeadlineNs).
  void PaceReadOnOff(bool at_launch, const char* prop, char* last_text, int* value, int* from) {
    char text[PROP_VALUE_MAX] = {};
    __system_property_get(prop, text);
    const bool automatic = value == &pace_hold_ && quest_sw_distance::AutoHold(
        menu::Setting("sw_distance", 0) != 0, SwAppswLive(), text);
    if (!at_launch && std::strcmp(text, last_text) == 0 &&
        (value != &pace_hold_ || pace_auto_hold_ == automatic)) return;
    std::memcpy(last_text, text, PROP_VALUE_MAX);
    bool refused = false;
    const int v = automatic ? 1 : PaceParseOnOff(text, &refused);
    if (refused) {
      QLOG(ANDROID_LOG_ERROR, "pace: %s '%s' refused (0 off, 1 on); stays %d", prop, text, *value);
      return;
    }
    if (automatic) QLOG(ANDROID_LOG_WARN, "pace: AUTO SW fresh pose gate, maximum wait 2 pairs (driving 2.5)");
    if ((at_launch && text[0]) || v != *value)
      QLOG(ANDROID_LOG_WARN, "pace: %s '%s' -> %d%s", prop, text, v,
           at_launch ? " at launch" : pace_live_ ? "; live: applied now" : "");
    if (at_launch) {
      *from = -1;
    } else if (v != *value && *from < 0) {
      *from = *value;  // this window mixes two rules ("A->B")
    }
    *value = v;
    if (value == &pace_hold_) {
      PaceShared& p = PaceS();
      std::lock_guard<std::mutex> lock(p.m);
      pace_auto_hold_ = automatic;
      p.auto_hold = automatic;
      p.g.hold = v;
    }
  }

  // A for going live / a prop change: the prop (nearest pair), else the auto value (chain p95, or the lead seed).
  // D1 [CHG 3,10] item 9: while D1 is on, AUTO is the submit chain (locate -> XR-1 submit p95 + the GPU allowance,
  // nearest pair, min 1): xr_dl_presenter.inc dl_ahead_ (src 3 "submit"). The rules: xr_pace_logic.h PaceWantedA /
  // PaceAWindow / PaceADlEdge (no A carries over a hot D1 toggle).
  int64_t PaceWantedAhead() {
    return PaceWantedA(pace_prop_ahead_ms_, DlASubmit(), pace_ahead_auto_, dl_ahead_, int64_t(pose_lead_ns_),
                       pace_pair_ns_, &pace_a_src_, pace_prop_menu_);
  }
  // A DlASubmit() edge (xr_dl_presenter.inc DlAEdge: a hot mode change, D1 off for the session, the session's setup /
  // teardown).
  void PaceOnDlEdge(bool dl_a) {
    if (!pace_on_) return;
    if (PaceADlEdge(pace_on_, pace_live_, pace_prop_ahead_ms_, dl_a, pace_ahead_auto_, dl_ahead_,
                    int64_t(pose_lead_ns_), pace_pair_ns_, &pace_a_src_, &pace_ahead_ns_, &pace_st_.a_changes))
      QLOG(ANDROID_LOG_WARN, "pace: A source -> %s on a D1 edge (latch-submit %s): A %.1f ms%s",
           PaceAheadSrcName(pace_a_src_), dl_a ? "on" : "off", (pace_live_ ? pace_ahead_ns_ : 0) * 1e-6,
           pace_live_ ? "" : " (not live: applied when live)");
  }

  // The state change only (the gate's epoch, the lead); the queue cvar and the log lines are deferred.
  void PaceGoLive(bool on, int64_t now) {
    sw_fourth_live_ = sw_guide_order_ = sw_guide_start_ = false;
    sw_short_tick_ = {};
    sw_last_car_ms_=0;
    if (on == pace_live_) return;
    sw_locate_ = {};
    sw_gap_ = {};
    sw_drive_gaps_=0;
    sw_guided_lead_ = {};
    ResetSwDistance();
    if (on) {
      pace_grid_state_.Reset();
      pace_miss_run_.Reset();
      pace_saved_lead_ns_ = pose_lead_ns_;
      pace_ahead_ns_ = PaceWantedAhead();
      pose_lead_ns_ = double(pace_ahead_ns_);
      pace_counting_ = false;
      pace_live_since_ = now;
      PaceSetLive(true, pace_pair_ns_);
      pace_live_ = true;
      pace_queue_want_ = PaceQueueWant(pace_queue_cfg_, true);
      pace_log_live_ = 1;
    } else {
      pace_live_ = false;
      pace_grid_ = false;
      PaceSetLive(false, pace_pair_ns_);
      // the free-mode integrator restarts from its own lead, not from A (up to 5 pairs).
      if (pace_saved_lead_ns_ >= 0.0) pose_lead_ns_ = pace_saved_lead_ns_;
      pace_saved_lead_ns_ = -1.0;
      pace_queue_want_ = 0;
      pace_log_live_ = 2;
      pace_log_lead_ms_ = pose_lead_ns_ * 1e-6;
    }
  }

  // The queue cvar and the transition lines (after xrEndFrame, PollEvents, Destroy).
  void PaceApplyDeferred() {
    if (pace_log_auto_) {
      pace_log_auto_ = false;
      QLOG(ANDROID_LOG_WARN, "pace auto: gate %s%s%s (cost gpu %.2f upd %.2f title %.2f rec %.2f max %.2f by %s)",
           pace_auto_.open ? "open" : "closed", pace_auto_.open ? "" : " by ",
           pace_auto_.open ? "" : PaceWhyName(pace_auto_.last_close), pace_cost_.part[0], pace_cost_.part[1],
           pace_cost_.part[2], pace_cost_.part[3], pace_cost_.max, PaceCostByName(pace_cost_.by));
    }
    if (pace_log_live_ == 1) {
      QLOG(ANDROID_LOG_WARN, "pace live: A %.1f ms (%lld x pair, src %s), cost max %.2f by %s",
           pace_ahead_ns_ * 1e-6, (long long)(pace_ahead_ns_ / std::max<int64_t>(pace_pair_ns_, 1)),
           PaceAheadSrcName(pace_a_src_), pace_cost_.max, PaceCostByName(pace_cost_.by));
    } else if (pace_log_live_ == 2) {
      QLOG(ANDROID_LOG_WARN, "pace idle: %s (cost max %.2f by %s); free mode, integrator continues from %.1f ms",
           PaceWhyName(pace_why_), pace_cost_.max, PaceCostByName(pace_cost_.by), pace_log_lead_ms_);
    }
    pace_log_live_ = 0;
    if (pace_queue_want_ != PaceQ().cap) PaceQueueCap(pace_queue_want_);
  }

  // ---- Frame, before PublishHead (cheap) ----
  void PaceBeforePublish(const XrFrameState& fs) {
    sw_cut_single_ = false;
    if (!pace_on_) return;
    const int64_t now = M29MonoNs();
    const int64_t pdt = int64_t(fs.predictedDisplayTime), pdp = int64_t(fs.predictedDisplayPeriod);
    if (pdp > 0 && (pace_min_pdp_ == 0 || pdp < pace_min_pdp_)) pace_min_pdp_ = pdp;
    if (pace_refresh_hz_ <= 0.0) {
      pace_base_ns_ = PaceBasePeriodNs(0.0, pace_min_pdp_);
      pace_pair_ns_ = 2 * pace_base_ns_;
    }
    const int64_t step = pace_last_pdt_ && pdt > pace_last_pdt_ ? pdt - pace_last_pdt_ : 0;
    pace_last_pdt_ = pdt;
    if (step > 0 && step < 200 * kPaceMsNs)
      pace_interval_ms_ =
          pace_interval_ms_ > 0.0 ? pace_interval_ms_ + (step * 1e-6 - pace_interval_ms_) / 8.0 : step * 1e-6;
    // max(pdp, the PDT step); debug.gta4.xr_pace_take 2 / 4 (6 / 7, and every take mode with
    // debug.gta4.xr_pace_half 1): the take / hit period from the nominal period, not the irregular step
    pace_p_xr_ = PaceXrPeriodNs(pdp, step, pace_base_ns_, pace_interval_ms_ * 1e6, pace_take_mode_, pace_half_);
    const int mode = PaceL().cfg.mode;
    if (mode == kPaceAuto && pace_auto_.Step(now, pace_cost_, pace_pair_ns_)) pace_log_auto_ = true;
    bool want = mode == kPaceLock || (mode == kPaceAuto && pace_auto_.open);
    int why = want ? kPaceWhyNone : (pace_auto_.last_close ? pace_auto_.last_close : kPaceWhyCost);
    // going idle is immediate, going live again needs the session stable for 250 ms (Guardian / transition frames
    // with shouldRender toggling would flap live / idle and the queue cvar every frame). (Measured in a play session:
    // six ~3 s losses of focus in 8 minutes - XR session state 4 with the game still shown under a system window -
    // each dropped the lock + AppSW and with them 5-12 new pairs/s.) VISIBLE keeps the pacer live: the runtime still
    // asks for frames (shouldRender) and shows them.
    const bool session_ok = PaceSessionShown(session_state_) && fs.shouldRender && !failed_;
    if (!session_ok) {
      pace_session_since_ = 0;
    } else if (!pace_session_since_) {
      pace_session_since_ = now;
    }
    if (want && (!session_ok || now - pace_session_since_ < kPaceSessionSettleNs)) {
      want = false;
      why = kPaceWhySession;
    }
    if (want && (g3_mode_ == 2 || g3_mode_ == 3)) {
      want = false;
      why = kPaceWhyG3;
    }
    if (want && !sw_gate_) {  // vr-sw-live: the lock came from the SPACEWARP row, which is OFF now
      want = false;
      why = kPaceWhySwOff;
    }
    pace_why_ = why;
    if (want != pace_live_) PaceGoLive(want, now);
    pace_grid_ = false;
    sw_guide_start_ = false;
    if (pace_live_) {
      pace_grid_ = pace_grid_state_.Step(pdt, pace_base_ns_, pdp);
      const bool follow = pace_grid_ && sw_distance_enabled_ && pace_auto_hold_ &&
          pace_take_src_ == quest_pair::kSrcMenu && pace_take_mode_ == kPaceTakeNearPdp &&
          pace_prop_ahead_ms_ < 0 && sw_rot_live_ && SwAppswLive() &&
          pace_p_xr_ >= pace_pair_ns_*3/4 && pace_p_xr_ <= pace_pair_ns_*5/4;
      sw_fourth_live_ = false;
      const auto script_since = quest_sw_script::activated_ms.load(std::memory_order_relaxed);
      const bool focused = follow && DlASubmit() && session_state_ == XR_SESSION_STATE_FOCUSED;
      const bool cinematic = quest_cutscene::g_active.load(std::memory_order_relaxed);
      // Only protect XR from a pending GPU submit. The guided pose
      // selector and lead control must stay off during real edits.
      sw_cut_single_ = focused && cinematic;
      const bool scripted = focused && !cinematic && script_since > 0;
      sw_guide_order_ = scripted && quest_sw_distance::guided_ns.load(std::memory_order_relaxed) > 0;
      sw_guide_start_ = scripted && !sw_guide_order_ &&
          quest_sw_script::SingleStart(quest_hud::SteadyMs(), script_since);
      if (follow && DlASubmit() && session_state_ == XR_SESSION_STATE_FOCUSED &&
          pace_pair_ns_ >= 27000000 && pace_pair_ns_ <= 28500000 &&
          !quest_cutscene::g_active.load(std::memory_order_relaxed) &&
          !quest_sw_script::activated_ms.load(std::memory_order_relaxed)) {
        const auto car = quest_hud::ReadCar();
        const int64_t age = quest_hud::SteadyMs() - car.ms;
        sw_fourth_live_ = car.vehicle && age >= 0 && age <= 250;
        if (sw_fourth_live_) sw_last_car_ms_=car.ms;
      }
      const int64_t normal = sw_locate_.Sample(pdt,pace_pair_ns_,pace_ahead_ns_,follow);
      static const bool drive_tail = cx491::exact("ro.product.model","Quest 3") &&
          !cx491::exact("debug.gta4.xr_drive_tail","0");
      const int64_t delta = sw_gap_.Apply(pdt,m29_t_wait_,pace_pair_ns_,pace_ahead_ns_,normal,
          follow && session_state_ == XR_SESSION_STATE_FOCUSED,
          sw_latest_grid_.valid && sw_latest_grid_.position_valid && sw_latest_grid_.position_tracked,
          drive_tail && sw_fourth_live_);
      if (sw_gap_.vehicle_tail == 2) ++sw_drive_gaps_;
      if (sw_gap_.correction < 0 && delta != normal) ++sw_gap_ticks_;
      sw_advance_ += delta < 0;
      sw_delay_ += delta > 0;
      const auto offset = sw_guided_lead_.Offset(pace_pair_ns_, pace_ahead_ns_, pdt,
          sw_latest_grid_.display_time, delta, follow && sw_latest_grid_.valid &&
          sw_latest_grid_.position_valid && sw_latest_grid_.position_tracked);
      pose_lead_ns_ = double(pace_ahead_ns_ + offset);
    }
  }

  // PublishHead, after head_mutex is released (grid frames while live): the serial -> target ring, notifyXrViews.
  void PaceAfterPublish(const HeadPose& head, XrTime display_time, bool rot_tracked) {
    const int64_t now = M29MonoNs();
    sw_fixed_ = sw_origin_.Observe(now, rot_tracked, sw_latest_grid_, head);
    if (sw_fixed_) ++sw_fixed_samples_;
    sw_rot_live_ = rot_tracked;
    if (rot_tracked) ++sw_rot_samples_;
    sw_latest_grid_ = head;
    pace_pubs_.Add(head.serial, head.display_time);
    sw_recovered_ = PaceNotify(head, now, head.display_time - int64_t(display_time) >= 3 * pace_pair_ns_,
        sw_fixed_, sw_fourth_live_ && rot_tracked && pace_ahead_ns_ == 4*pace_pair_ns_ &&
        head.display_time - int64_t(display_time) >= 7*pace_pair_ns_/2);
    if (m29_t_wait_) pace_st_.pdt_wait.Add(double(int64_t(display_time) + m29_offset_ns_ - m29_t_wait_) * 1e-6);
  }

  // The mailbox while live (TakeNewestSlot's twin: ring_mutex, UpdateFinishedWrites first, the slot marked kReading).
  int TakeSlotForTarget(const XrFrameState& fs) {
    State& s = S();
    std::unique_lock<std::mutex> lock(s.ring_mutex);
    PaceSlotView v[kSlots];
    const bool quiet_rule = pace_grid_ && pace_auto_hold_ && pace_take_src_ == quest_pair::kSrcMenu &&
        pace_take_mode_ == kPaceTakeNearPdp && pace_prop_ahead_ms_ < 0 && pace_p_xr_ > 0 &&
        pace_p_xr_ <= pace_pair_ns_ * 5 / 4;
    const auto choose = [&]() {
      UpdateFinishedWrites();
      for (int i = 0; i < kSlots; ++i) {
        const Slot& slot = s.slots[i];
        v[i] = {};
        v[i].state = int(slot.state);
        v[i].serial = slot.serial;
        v[i].paced = slot.pose.valid && pace_pubs_.Has(slot.pose.serial);
        v[i].target = slot.pose.display_time;
        // An in-flight candidate (pace-rules (a): never for take 6 / 7, RDR1's FIFO is !inflight)
        if (dl_allow_ && !PaceTakeReadyOnly(pace_take_mode_)) [[unlikely]] v[i].inflight = DlSlotEligible(i);
      }
      // (pace-rules (c): debug.gta4.pace_gate_hold 1 also holds unpaced slots off the grid, PaceChooseSlot)
      return PaceChooseSlot(v, kSlots, shown_serial_, int64_t(fs.predictedDisplayTime), pace_p_xr_,
                                      &pace_take_, int(kReady), pace_grid_, pace_take_mode_, pace_hold_ == 1);
    };
    int best = choose();
    const bool burst = sw_short_tick_.Observe(int64_t(fs.predictedDisplayTime), m29_t_wait_,
        pace_pair_ns_, quiet_rule && sw_distance_enabled_ && SwAppswLive() &&
        session_state_ == XR_SESSION_STATE_FOCUSED && dl_launch_ && dl_allow_);
    bool short_retry = false;
    // A burst of half-period wakes can drain two ready pairs before
    // the next GPU write completes. Keep the ordinary fourth-pair
    // pose test, with a separate wall-clock budget for this case.
    const bool compressed_car = burst && sw_short_tick_.run >= 2 &&
        sw_fourth_live_ && sw_rot_live_ && pace_ahead_ns_ == 4*pace_pair_ns_ &&
        sw_latest_grid_.serial > shown_pose_.serial &&
        sw_latest_grid_.serial - shown_pose_.serial == 5;
    // A shift from a three- to a four-period lead can leave the next
    // image one period early and still writing. Only rescan. No early
    // in-flight promotion, no persistent slot handles across the unlock.
    if (quiet_rule && best < 0 && dl_launch_ && dl_allow_ && hg_launch_ &&
        HgD().mid_active.load(std::memory_order_relaxed) &&
        session_state_ == XR_SESSION_STATE_FOCUSED && SwAppswLive() &&
        pace_pair_ns_ >= 27000000 && pace_pair_ns_ <= 28500000 &&
        shown_pose_.valid && shown_pose_.serial && sw_latest_grid_.valid &&
        (compressed_car || sw_latest_grid_.serial == shown_pose_.serial + 4) &&
        !pace_take_.ready_newer && pace_take_.inflight_newer > 0 &&
        pace_take_.inflight_newer <= 2 && pace_take_.early_held == pace_take_.inflight_newer) {
      const int64_t begin = dl_take_ns_;
      const int64_t limit = compressed_car
          ? std::min<int64_t>(begin + 6200000, dl_pdt_ns_ - 35000000)
          : std::min<int64_t>(begin + 3900000, dl_pdt_ns_ - 25000000);
      const int64_t pdt = int64_t(fs.predictedDisplayTime);
      bool eligible = false;
      for (int i = 0; i < kSlots; ++i) {
        if (!v[i].inflight || !v[i].paced || v[i].serial != shown_serial_ + 1 ||
            s.slots[i].pose.serial != shown_pose_.serial + 1) continue;
        const int64_t submitted = s.slots[i].dl_xr1_ns;
        eligible = submitted > 0 && submitted <= begin - 4000000 &&
            begin - submitted <= 2 * pace_pair_ns_ &&
            v[i].target >= pdt + pace_p_xr_/2 && v[i].target < pdt + pace_pair_ns_*3/2 &&
            (!compressed_car || quest_sw_recover::FourthPair(pdt,pace_pair_ns_,shown_serial_,
                v[i].serial,shown_pose_,s.slots[i].pose,sw_latest_grid_,
                static_cast<const HeadPose*>(nullptr),true));
        break;
      }
      if (eligible && begin > 0 && dl_pdt_ns_ - begin < (compressed_car ? 50000000 : 40000000)) {
        bool tried = false;
        for (int n = 0; n < (compressed_car ? 16 : 10); ++n) {
          const int64_t left = limit - M29MonoNs();
          if (left < 150000) break;
          lock.unlock();
          SwYieldEarly(std::min<int64_t>(left,400000));
          lock.lock();
          dl_take_ns_ = M29MonoNs();
          best = choose();
          tried = true;
          if (best >= 0 || pace_take_.ready_newer || !pace_take_.inflight_newer) break;
          if (compressed_car) {
            bool pending = false;
            for (int j=0; j<kSlots; ++j) {
              if (v[j].inflight && v[j].paced && v[j].serial == shown_serial_+1 &&
                  s.slots[j].pose.serial == shown_pose_.serial+1) pending = true;
            }
            if (!pending) break;
          }
        }
        if (tried) {
          if (compressed_car) {
            short_retry = true;
            ++sw_short_attempts_;
          }
          ++sw_retry_;
          if (best >= 0 && !pace_take_.inflight) ++sw_retry_ready_;
        }
      }
    }
    // Do not wait for a particular fence or keep a reference across
    // unlock. The full second scan can choose a different slot. A
    // submitted but unfinished pair is never an early rescue.
    const bool retry = !short_retry && quiet_rule && best < 0 && dl_launch_ && dl_allow_ &&
        !pace_take_.ready_newer && pace_take_.inflight_newer == 1 && pace_take_.early_held == 1;
    if (retry) {
      const int64_t pdt = int64_t(fs.predictedDisplayTime);
      for (int i = 0; i < kSlots; ++i) {
        if (!v[i].inflight || !v[i].paced || v[i].serial <= shown_serial_ ||
            v[i].target < pdt + pace_p_xr_/2) continue;
        const bool near_target = v[i].target < PaceTakeRescueEnd(pace_take_mode_,pdt,pace_p_xr_);
        const bool on_grid = sw_fourth_live_ && sw_rot_live_ && pace_ahead_ns_==4*pace_pair_ns_ &&
            quest_sw_recover::FourthPair(pdt,pace_pair_ns_,shown_serial_,v[i].serial,
                shown_pose_,s.slots[i].pose,sw_latest_grid_);
        if (!near_target && !on_grid && !(burst && sw_rot_live_ && quest_sw_recover::Early(pdt,
            std::min(pace_pair_ns_, pace_p_xr_), shown_pose_, s.slots[i].pose,
            sw_latest_grid_, sw_fixed_))) continue;
        const int64_t now = M29MonoNs(), submit = s.slots[i].dl_xr1_ns;
        int64_t budget = (near_target || on_grid) ? quest_sw_recover::RetryBudget(now, dl_pdt_ns_,
            pace_pair_ns_, submit, dl_take_ns_) : 0;
        if (burst) {
          const int64_t extra = quest_sw_recover::ShortRetry(now, dl_pdt_ns_,
              pace_pair_ns_, submit, dl_take_ns_);
          if (extra > budget) {
            short_retry = true;
            budget = extra;
            ++sw_short_attempts_;
          }
        }
        if (!budget) break;
        lock.unlock();
        SwYieldEarly(budget);
        lock.lock();
        dl_take_ns_ = M29MonoNs();
        best = choose();
        ++sw_retry_;
        if (best >= 0 && !pace_take_.inflight) ++sw_retry_ready_;
        break;
      }
    }
    if (!retry && !short_retry && best < 0 && sw_fourth_live_ && quiet_rule && sw_rot_live_ &&
        dl_launch_ && dl_allow_ && pace_ahead_ns_ == 4*pace_pair_ns_ &&
        !pace_take_.ready_newer && !pace_take_.inflight_newer && shown_pose_.valid &&
        shown_pose_.serial && sw_latest_grid_.serial > shown_pose_.serial &&
        sw_latest_grid_.serial-shown_pose_.serial == 5) {
      const auto& stamp = DlD().last_xr1_ns;
      const int64_t last = stamp.load(std::memory_order_relaxed);
      const int64_t now = M29MonoNs();
      const int64_t budget = quest_sw_recover::SubmitBudget(now,dl_pdt_ns_,pace_pair_ns_,
          last,dl_take_ns_,int64_t(fs.predictedDisplayTime)-shown_pose_.display_time);
      if (budget) {
        ++sw_submit_attempts_;
        lock.unlock();
        // The stamp is only a wakeup hint. Revalidate every slot under
        // ring_mutex. No spin, no fence wait or producer-side notification.
        for (int n=0; n<9 && stamp.load(std::memory_order_relaxed)==last; ++n) {
          const int64_t left = now+budget-M29MonoNs();
          if (left < 100000) break;
          SwYieldEarly(std::min<int64_t>(left,400000));
        }
        lock.lock();
        dl_take_ns_ = M29MonoNs();
        best = choose();
        if (best >= 0) ++sw_submit_picked_;
      }
    }
    if (dt_on_) [[unlikely]] DtTakeScan(shown_serial_);
    // On exactly one would-be drop use the existing ordered selector
    // as a second opinion. Keep its counters only if actually selected.
    if (quiet_rule && best >= 0 && pace_take_.paced && pace_take_.dropped == 1 &&
        !pace_take_.rescued && pace_take_.inflight_newer <= 1) {
      PaceTake pair{};
      const int64_t pdt = int64_t(fs.predictedDisplayTime);
      const int alt = PaceChooseSlot(v, kSlots, shown_serial_, pdt, pace_p_xr_, &pair, int(kReady),
                                     true, kPaceTakeInOrder, pace_hold_ == 1);
      // A submit for the next tick need not prevent two already
      // finished neighbours being consumed in order. An older or
      // unrelated write still disqualifies the alternative. If the
      // winner itself is pending, only defer it when it isn't late,
      // the earlier image is ready and all poses are nearly identical.
      bool future = false;
      if (!pace_take_.inflight && pace_take_.inflight_newer == 1) {
        for (const auto& w : v)
          if (w.inflight && w.paced && w.serial > v[best].serial && w.serial - v[best].serial == 1 &&
              w.target >= pdt + pace_p_xr_/2 && w.target > v[best].target) future = true;
      }
      const bool pending = pace_take_.inflight && v[best].target >= pdt && alt >= 0 &&
          v[alt].serial < v[best].serial && pair.ready_newer == 1;
      if (alt >= 0 && pair.paced && !pair.dropped && !pair.rescued &&
          ((pair.fifo_older && (!pace_take_.inflight_newer || future)) || pending) &&
          quest_sw_recover::Adjacent(pdt, std::min(pace_pair_ns_, pace_p_xr_), shown_serial_,
              v[alt].serial, v[best].serial, shown_pose_, s.slots[alt].pose, s.slots[best].pose, sw_latest_grid_, sw_fixed_, pending)) {
        if (future) {
          pair.early_held = pace_take_.early_held;
          ++sw_future_write_;
        }
        if (pending) ++sw_deferred_write_;
        pace_take_ = pair;
        best = alt;
        ++sw_adjacent_;
      }
    }
    // With no eligible image ask the wide rescue for its oldest ready
    // candidate, then check the stricter deadline and head-motion bounds.
    if (quiet_rule && best < 0 && pace_take_.early_held) {
      PaceTake wide{};
      const int64_t pdt = int64_t(fs.predictedDisplayTime);
      const int alt = PaceChooseSlot(v, kSlots, shown_serial_, pdt, pace_p_xr_, &wide, int(kReady),
                                     true, kPaceTakeRescuePdp, pace_hold_ == 1, true);
      if (alt >= 0 && wide.rescued && !wide.inflight) {
        const int64_t period = std::min(pace_pair_ns_, pace_p_xr_);
        const auto& pose = s.slots[alt].pose;
        const bool normal = quest_sw_recover::Early(pdt, period, shown_pose_, pose, sw_latest_grid_, sw_fixed_);
        const bool beyond = pose.display_time - pdt >= period + period/2 + period/4;
        const HeadPose* queued = nullptr;
        if (!normal && beyond && wide.ready_newer >= 2) {
          for (int j=0; j<kSlots; ++j) {
            if (v[j].state == int(kReady) && !v[j].inflight && v[j].paced &&
                v[j].serial > v[alt].serial && v[j].serial - v[alt].serial == 1) {
              queued = &s.slots[j].pose;
              break;
            }
          }
        }
        const bool edge = !normal && sw_rot_live_ &&
            quest_sw_recover::Edge(pdt, period, shown_serial_, v[alt].serial,
                                   shown_pose_, pose, sw_latest_grid_, sw_fixed_, queued);
        if (edge && beyond) ++sw_buffered_;
        if (normal || edge) {
          pace_take_ = wide;
          best = alt;
          if (edge) ++sw_edge_;
          else ++sw_quiet_rescue_;
        }
      }
      if (best < 0 && pace_take_.ready_newer) ++sw_refused_ready_;
    }
    if (sw_fourth_live_ && quiet_rule && sw_rot_live_ && dl_allow_ &&
        session_state_ == XR_SESSION_STATE_FOCUSED && pace_ahead_ns_ == 4*pace_pair_ns_ &&
        best >= 0 && pace_take_.rescued && !pace_take_.inflight &&
        quest_sw_recover::Reprime(int64_t(fs.predictedDisplayTime), pace_pair_ns_,
            shown_pose_, s.slots[best].pose, sw_latest_grid_)) {
      best = PaceChooseSlot(v, kSlots, shown_serial_, int64_t(fs.predictedDisplayTime),
                            pace_p_xr_, &pace_take_, int(kReady), true, kPaceTakeExact, pace_hold_ == 1);
      if (best < 0) {
        ++sw_reprime_;
        ++sw_refused_ready_;
      }
    }
    // Never promote an unfinished write. Only arbitrate a real drop or
    // a refusal. A normal due pair keeps the original take and counters.
    // A scripted camera may inherit a fifth period after loading.
    // Only consider a completed consecutive pair, with stricter
    // tracking bounds at five. Do not enable vehicle prediction,
    // lead control, GPU scheduling or any additional waiting.
    const bool guide_fifth = sw_guide_order_ && pace_ahead_ns_ == 5*pace_pair_ns_;
    if ((((sw_fourth_live_ || sw_guide_order_) && pace_ahead_ns_ == 4*pace_pair_ns_) || guide_fifth) &&
        quiet_rule && sw_rot_live_ && dl_allow_ && session_state_ == XR_SESSION_STATE_FOCUSED &&
        pace_take_.ready_newer && ((best < 0 && pace_take_.early_held) ||
            (best >= 0 && pace_take_.paced && pace_take_.dropped && !pace_take_.rescued))) {
      const int64_t pdt = int64_t(fs.predictedDisplayTime);
      for (int i=0; i<kSlots; ++i) {
        if (v[i].state != int(kReady) || !v[i].paced || i == best ||
            (best >= 0 && v[i].serial >= v[best].serial) ||
            !quest_sw_recover::FourthPair(pdt, pace_pair_ns_, shown_serial_, v[i].serial,
                shown_pose_, s.slots[i].pose, sw_latest_grid_,
                best >= 0 && v[best].serial-v[i].serial == 1 ? &s.slots[best].pose : nullptr,
                !sw_guide_order_ && best < 0 && (sw_short_tick_.run>=2 || sw_short_tick_.tail),
                guide_fifth)) continue;
        const bool rescue = best < 0;
        const int64_t diff = v[i].target - pdt;
        if (rescue && (diff < pace_p_xr_/2 || !pace_take_.early_held)) continue;
        if (rescue) {
          --pace_take_.early_held;
          if (sw_refused_ready_) --sw_refused_ready_;
          ++sw_fourth_early_;
        } else {
          ++sw_fourth_keep_;
        }
        if (sw_guide_order_) ++sw_guide_picks_;
        pace_take_.index = best = i;
        pace_take_.paced = true;
        pace_take_.target = v[i].target;
        pace_take_.inflight = false;
        pace_take_.dropped = 0;
        pace_take_.fifo = !rescue;
        pace_take_.fifo_older = rescue ? 0 : 1;
        pace_take_.rescued = rescue;
        pace_take_.rescue_early_ns = rescue ? diff : 0;
        pace_take_.late = diff < -pace_p_xr_/2;
        pace_take_.late_frames = pace_take_.late ? int((-diff+pace_p_xr_/2)/pace_p_xr_) : 0;
        break;
      }
    }
    if (short_retry && best >= 0 && !pace_take_.inflight) ++sw_short_picked_;
    if (dl_launch_) [[unlikely]] DlAfterTakeLocked(best, &pace_take_);  // before shown_serial_
    if (best >= 0) {
      s.slots[best].state = kReading;
      TakeSelectLocked(best);  // shown_serial_ = the selected pair (quest_xr.cpp CopyRollback)
      ring_width_ = s.width;
      ring_height_ = s.height;
      ring_generation_ = s.ring_generation;
    }
    return best;
  }

  // Frame, after the image decision.
  void PaceAfterImages(bool new_image, bool copy_busy, const XrFrameState& fs) {
    if (!pace_on_) return;
    ++pace_st_.xr_frames;
    if (new_image) ++pace_gpu_pairs_;
    if (pace_live_) {
      const int64_t now = M29MonoNs();
      pace_counting_ = pace_counting_ || PaceCountingStarts(new_image && pace_take_.paced, now - pace_live_since_,
                                                            pace_ahead_ns_);
      PaceFrameIn in;
      in.grid = pace_grid_;
      in.new_image = new_image;
      in.copy_busy = copy_busy;
      in.counting = pace_counting_;
      in.take = pace_take_;
      in.pdt = int64_t(fs.predictedDisplayTime);
      in.p_xr = pace_p_xr_;
      const int r = PaceAccount(pace_st_, pace_miss_run_, in);
      static const bool guide_lead = cx491::exact("ro.product.model","Quest 3") &&
          !cx491::exact("debug.gta4.xr_guide_lead","0");
      if (sw_guided_lead_.Sample(quest_sw_script::activated_ms.load(std::memory_order_relaxed),
          pace_pair_ns_, pace_ahead_ns_, guide_lead && sw_guide_order_ && pace_grid_ &&
          pace_counting_ && sw_latest_grid_.valid && sw_latest_grid_.position_valid &&
          sw_latest_grid_.position_tracked && dl_ahead_.a_ns == pace_ahead_ns_,
          new_image && !copy_busy && pace_take_.paced && !pace_take_.inflight,
          pace_take_.rescued ? pace_take_.rescue_early_ns : 0)) {
        dl_ahead_.a_ns = pace_ahead_ns_ = 4*pace_pair_ns_;
        dl_ahead_.pending_fifth = dl_ahead_.pending_fourth = false;
        dl_ahead_.down_votes = 0;
        ++pace_st_.a_changes;
        QLOG(ANDROID_LOG_WARN, "appsw guided lead: finished early, 5 -> 4");
      }
      if (sw_distance_enabled_ && pace_counting_ && pace_grid_ && SwAppswLive()) {
        auto pulse = quest_sw_script::cut_pressure_ms.load(std::memory_order_relaxed);
        if (pulse && quest_sw_script::cut_pressure_ms.compare_exchange_strong(pulse, 0, std::memory_order_relaxed) &&
            quest_cutscene::g_active.load(std::memory_order_relaxed)) {
          const auto cut = quest_sw_script::relocated_ms.load(std::memory_order_relaxed);
          const int64_t ms = quest_hud::SteadyMs();
          if (cut && pulse>=cut && ms>=pulse && ms-pulse<=100) {
            quest_sw_script::cpu_shot_ms.store(ms, std::memory_order_relaxed);
            QLOG(ANDROID_LOG_WARN, "appsw cut pressure: age=%lldms", (long long)(ms-cut));
          }
        }
        const bool timing_only = !new_image && !copy_busy && quest_sw_script::ReadyAhead(pace_take_);
        if (timing_only) ++sw_timing_only_;
        const bool missed = !new_image && !copy_busy && !timing_only;
        const int misses = sw_distance_.misses + int(missed);
        if (missed) {
          const auto ms = quest_hud::SteadyMs();
          const auto active = quest_sw_script::activated_ms.load(std::memory_order_relaxed);
          constexpr int h = quest_hud::kPartHelp;
          const bool guided = quest_sw_script::Guided(true, ms, active) &&
              quest_sw_distance::SustainedHelp(quest_hud::g_part_on[h].load(std::memory_order_relaxed), ms,
                  quest_hud::g_part_run_ms[h].load(std::memory_order_relaxed),
                  quest_hud::g_part_drawn_ms[h].load(std::memory_order_relaxed));
          if (sw_guided_pressure_.Sample(ms, guided, pace_cost_.Complete(),
                  std::max(pace_cost_.part[1], pace_cost_.part[2]), true)) {
            quest_sw_script::cpu_shot_ms.store(ms, std::memory_order_relaxed);
            QLOG(ANDROID_LOG_WARN, "appsw guided pressure: update=%.2f title=%.2f",
                 pace_cost_.part[1], pace_cost_.part[2]);
          }
        }
        sw_distance_.Tick(now, missed, pace_cost_.max, pace_cost_.Complete());
        if (sw_camera_run_.Sample(now, sw_recovered_, sw_stream_.vehicle, sw_distance_.limit)) {
          const auto fresh = quest_hud::ReadCar();
          const int64_t stamp = quest_hud::SteadyMs();
          if (fresh.vehicle == sw_stream_.vehicle && stamp >= fresh.ms && stamp-fresh.ms <= 250 &&
              !quest_cutscene::g_active.load(std::memory_order_relaxed)) {
            quest_sw_script::rapid_ms.store(stamp, std::memory_order_relaxed);
            ++sw_rapid_count_;
          }
        }
        if (!sw_distance_.ticks) {
          float x = 0, y = 0;
          const auto car = quest_hud::ReadCar(x, y);
          const int64_t ms = quest_hud::SteadyMs();
          constexpr int h = quest_hud::kPartHelp;
          const bool help = quest_sw_distance::SustainedHelp(
              quest_hud::g_part_on[h].load(std::memory_order_relaxed), ms,
              quest_hud::g_part_run_ms[h].load(std::memory_order_relaxed),
              quest_hud::g_part_drawn_ms[h].load(std::memory_order_relaxed));
          const bool moving = sw_distance_.cruise.Sample(ms, car.ms, car.vehicle, x, y);
          const double cpu = std::max(pace_cost_.part[1], pace_cost_.part[2]);
          const bool loaded = sw_pressure_.Sample(ms, sw_recovered_, moving, pace_cost_.Complete(), cpu);
          const bool stream = sw_stream_.Sample(ms, car.ms, car.vehicle,
              quest_sw_recover::unloaded.load(std::memory_order_relaxed), pace_cost_.Complete() ? cpu : 0.0);
          // A brief stop at a busy junction should not expand the
          // visibility set just as a new block of traffic loads.
          const bool busy_car = sw_stream_.vehicle && pace_cost_.Complete() && cpu >= 16.0;
          const bool junction = sw_junction_.Sample(ms, sw_stream_.vehicle,
              pace_cost_.Complete() && !quest_cutscene::g_active.load(std::memory_order_relaxed) &&
              !quest_sw_script::activated_ms.load(std::memory_order_relaxed),
              pace_cost_.part[1], pace_cost_.part[2], pace_cost_.part[3]);
          if (junction) ++sw_junction_samples_;
          const bool driving = sw_driving_.Sample(ms, sw_stream_.vehicle, sw_distance_.limit,
              pace_cost_.Complete() ? cpu : 0.0, misses, loaded, stream, junction);
          if (car.vehicle != sw_camera_run_.vehicle || ms < car.ms || ms-car.ms > 250 || quest_cutscene::g_active.load(std::memory_order_relaxed))
            quest_sw_script::rapid_ms.store(0, std::memory_order_relaxed);
          const bool rapid = quest_sw_script::Rapid(ms, quest_sw_script::rapid_ms.load(std::memory_order_relaxed));
          quest_sw_script::driving_ms.store(driving ? ms : 0, std::memory_order_relaxed);
          const bool scene = quest_cutscene::g_active.load(std::memory_order_relaxed);
          const auto activated = quest_sw_script::activated_ms.load(std::memory_order_relaxed);
          const bool guided = quest_sw_script::Guided(help, ms, activated);
          quest_sw_distance::guided_ns.store(guided ? now : 0, std::memory_order_relaxed);
          quest_sw_distance::snapshot_scene_ns.store(scene || guided ? now : 0, std::memory_order_relaxed);
          const bool in_car = car.vehicle && car.ms > 0 && ms >= car.ms && ms-car.ms <= 250 &&
                              !scene && !activated && !guided;
          quest_sw_distance::vehicle_stage_ns.store(in_car ? now : 0, std::memory_order_relaxed);
          if (quest_sw_script::CpuShot(scene || guided, pace_cost_.Complete(), pace_cost_.part[2],
                                       pace_cost_.part[3], misses))
            quest_sw_script::cpu_shot_ms.store(ms, std::memory_order_relaxed);
          const bool street = sw_street_.Sample(ms, g_pace_presents.load(std::memory_order_relaxed),
              !car.vehicle && !scene && !guided && !activated && pace_pair_ns_ >= 27000000 && pace_pair_ns_ <= 28500000,
              pace_cost_.Complete(), std::max(cpu, pace_cost_.part[3]), misses);
          quest_sw_recover::ShotReserve(sw_distance_, moving || busy_car, help || loaded || stream || driving || rapid || street,
              scene, ms, activated,
              pace_cost_.Complete() ? cpu : 0.0);
        }
        if (quest_sw_distance::percent.load(std::memory_order_relaxed) != quest_sw_distance::kActive)
          quest_sw_distance::percent.store(quest_sw_distance::kActive, std::memory_order_relaxed);
      }
      if (r >= 0) pace_auto_.NoteGrid(now, r == 1);
      if (dl_launch_) [[unlikely]]  // The bucket an in-flight pick was counted in (gpu_late)
        DlNoteAccount(new_image, pace_counting_ && pace_take_.paced,
                      pace_take_.paced ? PaceHitBucket(in.pdt, pace_take_.target, in.p_xr) : -1);
    }
    pace_take_ = PaceTake{};
  }

  // ---- Frame, after xrEndFrame: AUTO inputs, the hot prop, the cvar, the log lines ----
  void PaceAfterFrame() {
    if (!pace_on_) return;
    const int64_t now = M29MonoNs();
    // debug.gta4.pace_ahead_ms is hot (1 Hz); so is the VR menu row LOCK PREDICTION (used while the prop is empty)
    if (now >= pace_prop_next_ns_) {
      pace_prop_next_ns_ = now + kPaceSecNs;
      char text[PROP_VALUE_MAX] = {};
      __system_property_get("debug.gta4.pace_ahead_ms", text);
      bool refused = false, from_menu = false;
      const double v =
          PaceResolveAheadMs(text, quest_sw::AheadMenuRow(menu::Setting("pace_ahead", kPaceAheadMenuFixed), SwRdr1Live()), &refused, &from_menu);
      if (v != pace_prop_ahead_ms_ || from_menu != pace_prop_menu_) {
        QLOG(ANDROID_LOG_WARN, "pace: debug.gta4.pace_ahead_ms '%s'%s -> %s%.1f", text, from_menu ? " (menu)" : "",
             v < 0.0 ? "auto " : "", v < 0.0 ? 0.0 : v);
        pace_prop_ahead_ms_ = v;
        pace_prop_menu_ = from_menu;
        if (v < 0.0) pace_a_src_ = 2;
        if (pace_live_) {
          const int64_t a = PaceWantedAhead();
          if (a != pace_ahead_ns_) {
            pace_ahead_ns_ = a;
            ++pace_st_.a_changes;
          }
        }
      }
      // debug.gta4.pace_queue is hot too (a changed text only; the cvar write is PaceApplyDeferred below)
      char qtext[PROP_VALUE_MAX] = {};
      __system_property_get("debug.gta4.pace_queue", qtext);
      if (std::strcmp(qtext, pace_queue_text_) != 0) {
        std::memcpy(pace_queue_text_, qtext, sizeof(pace_queue_text_));
        bool qrefused = false;
        const int q = PaceParseQueue(qtext, &qrefused);
        if (qrefused) {
          QLOG(ANDROID_LOG_ERROR, "pace: debug.gta4.pace_queue '%s' refused (0 keep, 1..4 cap); stays %s", qtext,
               PaceQueueName(pace_queue_cfg_));
        } else if (q != pace_queue_cfg_) {
          QLOG(ANDROID_LOG_WARN, "pace: debug.gta4.pace_queue '%s' -> %s (was %s)%s", qtext, PaceQueueName(q),
               PaceQueueName(pace_queue_cfg_), pace_live_ ? "; live: applied now" : "");
          pace_queue_cfg_ = q;
          if (pace_live_) pace_queue_want_ = PaceQueueWant(pace_queue_cfg_, true);
        }
      }
      PaceReadTake(false);  // debug.gta4.xr_pace_take is hot too (a changed text only)
      // Pace-rules (b) / (c): hot too (a changed text only)
      PaceReadOnOff(false, "debug.gta4.xr_pace_half", pace_half_text_, &pace_half_, &pace_half_from_);
      PaceReadOnOff(false, "debug.gta4.pace_gate_hold", pace_hold_text_, &pace_hold_, &pace_hold_from_);
      if (PaceTakeFifo(pace_take_mode_) && dl_launch_ && dl_mode_ != quest_dl::kDlOff && !pace_fifo_dl_logged_)
          [[unlikely]] {
        pace_fifo_dl_logged_ = true;
        QLOG(ANDROID_LOG_WARN,
             "pace: debug.gta4.xr_pace_take %d (%s) with the D1 latch on (mode %d): FIFO never takes an in-flight pair "
             "(RDR1's FIFO runs only when !inflight); the latch's picks are off while it is set",
             pace_take_mode_, PaceTakeName(pace_take_mode_), dl_mode_);
      }
    }
    // AUTO inputs every 250 ms: kgsl busy x interval per pair, the CPU stages (copied out of M29S under its leaf lock,
    // percentiles outside it). The next frame's AUTO step uses them.
    if (now >= pace_cost_next_ns_) {
      pace_cost_next_ns_ = now + 250 * kPaceMsNs;
      const bool adaptive = menu::Setting("sw_distance", 0) && SwAppswLive();
      if (sw_distance_enabled_ && !adaptive) ResetSwDistance();
      sw_distance_enabled_ = adaptive;
      if (pace_gpu_last_ns_) {
        const int busy = PaceReadBusyPercent();
        if (busy >= 0 && busy <= 100) {
          pace_gpu_.Add(busy * 0.01, double(now - pace_gpu_last_ns_) * 1e-6, pace_gpu_pairs_);
          pace_busy_sum_ += busy;  // The window's mean busy on the xr-pace line
          swb_.busy_sum += busy;   // SWB: the "appsw budget" line (its own 5 s window)
          ++swb_.busy_n;
          ++pace_busy_n_;
        }
      }
      pace_gpu_last_ns_ = now;
      pace_gpu_pairs_ = 0;
      {
        M29Shared& m = M29S();
        std::lock_guard<std::mutex> lock(m.mutex);
        for (int i = 0; i < 3; ++i) pace_feeds_[i] = m.pace_feed[i];
      }
      pace_cost_ = PaceMakeCost(pace_gpu_, pace_feeds_[kM29StageUpdate], pace_feeds_[kM29StageTitle],
                                pace_feeds_[kM29StageRecorder], now);
    }
    PaceApplyDeferred();
  }

  // M29AfterImages (M0 latch of a pose): the chain "locate -> XR-1 fence seen" (ms), for auto A.
  void PaceChainSample(double chain_ms) {
    if (pace_on_) PaceAChainSample(DlASubmit(), pace_ahead_auto_, chain_ms);  // (D1 F1: not while D1 owns A)
  }

  // PollEvents: leaving FOCUSED drops live at once (wakes the gates); the cvar too (no frame may follow).
  // debug.gta4.xr_pace_visible 0 (read once) = the rule before: live only while FOCUSED.
  static bool PaceSessionShown(XrSessionState state) {
    static const bool visible_too = [] {
      char v[PROP_VALUE_MAX] = {};
      const bool on = !(__system_property_get("debug.gta4.xr_pace_visible", v) > 0 && v[0] == '0');
      QLOG(ANDROID_LOG_WARN, "xr-pace: live while the session is VISIBLE (focus lost, frames still shown): %d", int(on));
      return on;
    }();
    return state == XR_SESSION_STATE_FOCUSED || (visible_too && state == XR_SESSION_STATE_VISIBLE);
  }

  void PaceSession(XrSessionState state) {
    if (!pace_on_ || PaceSessionShown(state)) return;
    pace_session_since_ = 0;
    if (pace_live_) {
      pace_why_ = kPaceWhySession;
      PaceGoLive(false, M29MonoNs());
    }
    PaceApplyDeferred();
  }

  // Run's 5 s report (after M29Report).
  void PaceReport(double seconds) {
    if (!pace_on_) return;
    // The submit-chain AUTO replaces today's while D1 is on (F1: today's is not windowed then)
    const bool dl_a = DlASubmit();
    const bool supplied = sw_distance_enabled_ && pace_st_.grid >= 160 && !pace_st_.transition &&
        !pace_st_.nothing_ready && !pace_st_.why_xr2busy && !pace_st_.gpu_late && !pace_st_.unpaced_shown;
    bool cruising = false, scripted = false;
    if (pace_live_ && pace_prop_ahead_ms_ < 0 && pace_auto_hold_ &&
        pace_take_mode_ == kPaceTakeNearPdp && SwAppswLive()) {
      auto& owner = dl_a ? dl_ahead_ : pace_ahead_auto_;
      const auto car = quest_hud::ReadCar();
      const int64_t tick_ms = quest_hud::SteadyMs();
      const int64_t age = tick_ms - car.ms;
      const bool cut = quest_cutscene::g_active.load(std::memory_order_relaxed);
      cruising = car.vehicle && age >= 0 && age < 500 && !cut;
      const bool keep = quest_sw_recover::KeepLead(owner.a_ns, pace_pair_ns_, car.vehicle, age);
      const bool check = keep && !sw_fourth_live_ && cruising && dl_a && supplied && !pace_st_.a_changes &&
          pace_take_src_ == quest_pair::kSrcMenu && session_state_ == XR_SESSION_STATE_FOCUSED &&
          sw_refused_ready_ >= 2 && sw_refused_ready_ == pace_st_.ready_refused;
      // Only reorders the finished sample window, also used by PaceAWindow.
      const bool release = sw_release_.Sample(tick_ms, car.vehicle, pace_pair_ns_, check,
          pace_st_.repeats, sw_refused_ready_, owner.chain.kept,
          check ? M29Percentile(owner.chain, 95) : 0.);
      const bool stalled = dl_a && !cut && !cruising && owner.a_ns==4*pace_pair_ns_ &&
          session_state_==XR_SESSION_STATE_FOCUSED && !quest_sw_script::activated_ms.load(std::memory_order_relaxed) &&
          quest_sw_recover::KeepThroughStall(tick_ms,sw_last_car_ms_,pace_st_.nothing_ready);
      if ((keep && !release) || stalled) owner.down_votes = 0;
      if (release && owner.down_votes)
        QLOG(ANDROID_LOG_WARN, "appsw lead: release fourth refused=%u", sw_refused_ready_);
      if (dl_a && owner.a_ns == 3 * pace_pair_ns_ && pace_take_src_ == quest_pair::kSrcMenu) {
        const int64_t ms = quest_hud::SteadyMs();
        constexpr int h = quest_hud::kPartHelp;
        const bool help = quest_sw_distance::SustainedHelp(
            quest_hud::g_part_on[h].load(std::memory_order_relaxed), ms,
            quest_hud::g_part_run_ms[h].load(std::memory_order_relaxed),
            quest_hud::g_part_drawn_ms[h].load(std::memory_order_relaxed));
        scripted = cut || quest_sw_script::Guided(help, ms,
            quest_sw_script::activated_ms.load(std::memory_order_relaxed));
      }
    } else {
      sw_release_ = {};
    }
    // A previous jump to five followed by a fast reduction can otherwise
    // be repeated every report. Require confirmation only while the camera
    // is still delivering, with 18 ready, tracked takes at the end. A lost
    // image or a recent inflight take immediately restores normal AUTO.
    static const bool guide_confirm = !cx491::exact("debug.gta4.xr_guide_confirm","0");
    const bool guided_ready = guide_confirm && sw_guide_order_ && sw_guided_lead_.ready_fourth == 18 &&
        sw_guided_lead_.session == quest_sw_script::activated_ms.load(std::memory_order_relaxed) &&
        pace_st_.grid >= 160 && !pace_st_.transition && !pace_st_.repeats && !pace_st_.unpaced_shown;
    PaceAWindow(pace_live_, pace_prop_ahead_ms_, dl_a, pace_ahead_auto_, dl_ahead_, pace_pair_ns_, &pace_a_src_,
                &pace_ahead_ns_, &pace_st_.a_changes, cruising, supplied, scripted, guided_ready);
    if (guided_ready && dl_a && dl_ahead_.pending_fifth)
      QLOG(ANDROID_LOG_WARN, "appsw guided lead: confirm fifth after ready window");
    // Establish one period of extra producer reserve while driving,
    // using the normal AUTO locate mechanism. Never alter a manual lead.
    if (sw_fourth_live_ && cruising && dl_a && pace_live_ && sw_distance_enabled_ &&
        pace_prop_ahead_ms_ < 0 && session_state_ == XR_SESSION_STATE_FOCUSED &&
        dl_ahead_.a_ns > 0 && dl_ahead_.a_ns < 4 * pace_pair_ns_) {
      dl_ahead_.a_ns = pace_ahead_ns_ = 4 * pace_pair_ns_;
      dl_ahead_.down_votes = 0;
      dl_ahead_.pending_fourth = false;
      ++pace_st_.a_changes;
    }
    if (sw_submit_attempts_) {
      QLOG(ANDROID_LOG_WARN, "appsw fourth: submit=%u picked=%u", sw_submit_attempts_, sw_submit_picked_);
      sw_submit_attempts_ = sw_submit_picked_ = 0;
    }
    if (sw_reprime_) {
      QLOG(ANDROID_LOG_WARN, "appsw fourth: restart=%u", sw_reprime_);
      sw_reprime_ = 0;
    }
    if (sw_guide_picks_) {
      QLOG(ANDROID_LOG_WARN, "appsw guided order: picks=%u", sw_guide_picks_);
      sw_guide_picks_ = 0;
    }
    if (sw_fourth_live_ || sw_fourth_keep_ || sw_fourth_early_) {
      QLOG(ANDROID_LOG_WARN, "appsw fourth: live=%d ordered=%u early=%u",
           int(sw_fourth_live_), sw_fourth_keep_, sw_fourth_early_);
      sw_fourth_keep_ = sw_fourth_early_ = 0;
    }
    if (scripted && dl_ahead_.a_ns == 3 * pace_pair_ns_)
      QLOG(ANDROID_LOG_WARN, "appsw shot lead: p95=%.2f supplied=%d votes=%d",
           dl_ahead_.last_p95, int(supplied), dl_ahead_.down_votes);
    if (dl_a && dl_ahead_.pending_fourth)
      QLOG(ANDROID_LOG_WARN, "appsw lead: confirming 3->4 p95=%.2f", dl_ahead_.last_p95);
    static PaceGateStats gate;  // XR thread only (two windows: not on the stack)
    bool quiet = false;
    uint32_t recovered = 0;
    {
      PaceShared& p = PaceS();
      std::lock_guard<std::mutex> lock(p.m);
      p.g.st.MoveTo(gate);
      recovered = p.recoveries;
      p.recoveries = 0;
      quiet = p.g.fuse.Quiet(M29MonoNs());
    }
    if (recovered) QLOG(ANDROID_LOG_WARN, "appsw camera: recovered=%u", recovered);
    if (sw_distance_enabled_)
      QLOG(ANDROID_LOG_WARN, "appsw pose: fixed=%u tracked=%d valid=%d rotation=%u",
           sw_fixed_samples_, int(sw_latest_grid_.position_tracked), int(sw_latest_grid_.position_valid), sw_rot_samples_);
    sw_fixed_samples_ = sw_rot_samples_ = 0;
    if (sw_short_attempts_) {
      QLOG(ANDROID_LOG_WARN, "appsw short retry: attempts=%u picked=%u", sw_short_attempts_, sw_short_picked_);
      sw_short_attempts_ = sw_short_picked_ = 0;
    }
    if (sw_retry_) {
      QLOG(ANDROID_LOG_WARN, "appsw retry: attempts=%u ready=%u", sw_retry_, sw_retry_ready_);
      sw_retry_ = sw_retry_ready_ = 0;
    }
    if (sw_adjacent_) {
      QLOG(ANDROID_LOG_WARN, "appsw adjacent: selections=%u future=%u deferred=%u", sw_adjacent_,
           sw_future_write_, sw_deferred_write_);
      sw_future_write_ = sw_deferred_write_ = 0;
      sw_adjacent_ = 0;
    }
    if (sw_timing_only_ || sw_junction_samples_) {
      QLOG(ANDROID_LOG_WARN, "appsw load: ready_ahead=%u junction_samples=%u",
           sw_timing_only_, sw_junction_samples_);
      sw_timing_only_ = sw_junction_samples_ = 0;
    }
    if (sw_rapid_count_) {
      QLOG(ANDROID_LOG_WARN, "appsw rapid: events=%u", sw_rapid_count_);
      sw_rapid_count_ = 0;
    }
    if (sw_drive_gaps_) {
      QLOG(ANDROID_LOG_WARN, "appsw vehicle gap: recoveries=%u", sw_drive_gaps_);
      sw_drive_gaps_=0;
    }
    if (sw_advance_ || sw_delay_ || sw_gap_ticks_) {
      QLOG(ANDROID_LOG_WARN, "appsw locate: earlier=%u later=%u gap_ticks=%u",
           sw_advance_, sw_delay_, sw_gap_ticks_);
      sw_advance_ = sw_delay_ = sw_gap_ticks_ = 0;
    }
    if (sw_buffered_ || sw_refused_ready_) {
      QLOG(ANDROID_LOG_WARN, "appsw buffer: selected=%u refused=%u", sw_buffered_, sw_refused_ready_);
      sw_buffered_ = sw_refused_ready_ = 0;
    }
    if (sw_edge_) {
      QLOG(ANDROID_LOG_WARN, "appsw edge: selections=%u", sw_edge_);
      sw_edge_ = 0;
    }
    if (sw_quiet_rescue_) {
      QLOG(ANDROID_LOG_WARN, "appsw quiet: rescue selections=%u", sw_quiet_rescue_);
      sw_quiet_rescue_ = 0;
    }
    PaceLineIn in;
    in.mode = PaceL().cfg.mode;
    in.point = PaceL().cfg.point;
    in.regrid = PaceL().cfg.regrid;
    in.open = pace_auto_.open;
    in.live = pace_live_;
    in.why_not_live = pace_why_;
    in.opens = pace_auto_.opens;
    in.closes = pace_auto_.closes;
    in.last_close = pace_auto_.last_close;
    in.cost = pace_cost_;
    in.t_pair_ms = pace_pair_ns_ * 1e-6;
    in.open_thr_ms = (pace_pair_ns_ - PaceAuto::kOpenMarginNs) * 1e-6;
    in.close_thr_ms = (pace_pair_ns_ - PaceAuto::kCloseMarginNs) * 1e-6;
    in.a_ms = (pace_live_ ? pace_ahead_ns_ : dl_a ? dl_ahead_.a_ns : pace_ahead_auto_.a_ns) * 1e-6;
    in.pair_ms = pace_pair_ns_ * 1e-6;
    in.chain_p95 = dl_a ? dl_ahead_.last_p95 : pace_ahead_auto_.last_p95;
    in.dl = dl_launch_;  // "; dl gpu_late N" at the end of the line (prop set only)
    in.a_src = pace_a_src_;
    in.xr_period_ms = pace_interval_ms_;
    in.half = pace_interval_ms_ > 1.5 * pace_base_ns_ * 1e-6;
    in.seconds = seconds;
    in.queue_cap = PaceQ().cap;
    in.queue_prev = PaceQ().prev;
    in.queue_cfg = pace_queue_cfg_;
    in.fuse_quiet = quiet;
    in.take_mode = pace_take_mode_;
    in.take_from = pace_take_from_;  // >= 0 = the prop changed inside this window ("take A->B")
    pace_take_from_ = -1;
    in.pace_half = pace_half_;  // Pace-rules (b) / (c): a tail only when set / changed in the window
    in.pace_half_from = pace_half_from_;
    pace_half_from_ = -1;
    in.gate_hold = pace_hold_;
    in.gate_hold_from = pace_hold_from_;
    pace_hold_from_ = -1;
    {  // Game fps (guest presents of the window; pace forces m29_stages, whose FramePresented counts them) + busy
      const uint64_t presents = g_pace_presents.load(std::memory_order_relaxed);
      in.game_fps = seconds > 0.0 ? double(presents - pace_report_presents_) / seconds : -1.0;
      pace_report_presents_ = presents;
      in.busy_pct = pace_busy_n_ ? pace_busy_sum_ / pace_busy_n_ : -1.0;
      pace_busy_sum_ = 0.0;
      pace_busy_n_ = 0;
    }
    const std::string line = PaceFormatLine(in, pace_st_, gate);
    QLOG(ANDROID_LOG_WARN, "%s", line.c_str());
    pace_st_.Reset();
    ++dl_pace_window_;  // A later gpu_late of a take counted in this window only adds the miss
  }

  // Destroy (XR thread, before DeviceWaitIdle): nothing stays live (wakes the gates). The queue cvar is restored here
  // only for a session exit while the game keeps running; at the device teardown (s.stop set, BeforeDestroyDevice
  // joining this thread) PaceShutdown restores it after the join, so the XR thread never takes the cvar registry mutex
  // while another thread joins it.
  void PaceDestroy() {
    if (!pace_on_) return;
    pace_why_ = kPaceWhySession;
    pace_session_since_ = 0;
    if (pace_live_) PaceGoLive(false, M29MonoNs());
    if (S().stop.load(std::memory_order_acquire)) {
      pace_log_live_ = 0;
      return;
    }
    PaceApplyDeferred();
  }
