// Vr-sw-live item 4 (xr_sw_live_logic.h): the VR menu row SPACEWARP switched live, like RDR1
// runtime/XrHarness.cpp:528. Included inside Presenter. Hooks (one line each): Create -> SwSessionCreated; Frame
// (after PaceAfterFrame: the frame boundary) -> SwTick; the 5 s report -> SwReport. Gates read elsewhere: sw_gate_
// (M29ChainViews, the prefetch, AppswP2BeforeSubmit, the pacer's PaceBeforePublish -> why "sw-off"). When the props
// govern (M29L().sw_controlled false) nothing here runs and sw_gate_ stays true: today's launch-latched behaviour.
  quest_swl::Ctl sw_ctl_;
  bool sw_gate_ = true;   // the XR-side gates (open: today)
  int sw_row_ = 0;        // the row now (governed) / at launch
  uint32_t sw_pairs_ = 0;  // new pairs in the report window (for the line)
  // AppSW running AND the row's gates open (the yaw fix, the row's state).
  bool SwAppswLive() const { return m29_appsw_ && sw_gate_; }

  void SwSessionCreated() {
    sw_ctl_ = quest_swl::Ctl{};
    sw_gate_ = true;
    sw_row_ = SwSaved();
    const M29Launch& l = M29L();
    sw_ctl_.controlled = l.sw_controlled;
    if (!sw_ctl_.controlled) return;
    if (l.appsw.mode != 0) {  // the row ON at launch: armed by the launch path (M29SessionCreated / PaceSessionCreated)
      if (m29_appsw_) {
        quest_swl::ArmedAtLaunch(sw_ctl_);
      } else {
        sw_ctl_.failed = true;
      }
    }
    sw_gate_ = quest_swl::GateOpen(sw_ctl_);
    QLOG(ANDROID_LOG_WARN, "sw live: row %s at launch, %s; the row is read every XR frame (no restart)",
         quest_sw::RowName(sw_row_), sw_ctl_.active ? "armed at launch" : sw_ctl_.failed ? "launch arm refused"
                                                                         : "nothing armed until the first ON");
  }

  // The game-side recorder hooks (P2's downsample / title hooks, the actor scan) and, at OFF, the slot records of
  // frames recorded while ON (a later ON never reads them).
  void SwHooks(bool on) {
    if (!appsw_p2_) return;  // (P2 tripped / refused: the probe has no game-side hooks)
    g_appsw_p2.store(on, std::memory_order_relaxed);
    g_appsw_rec.store(on, std::memory_order_relaxed);
    g_appsw_actors.store(on && a_act_on_, std::memory_order_relaxed);
    if (on) return;
    AppswShared& a = AppswS();
    std::lock_guard<std::mutex> lock(a.m);
    for (int i = 0; i < kSlots; ++i) a.slot[i] = AppswSlotRec{};
    a.hist = AppswHist{};
    a_last_shown_id_ = 0;
  }

  // The first ON of a session that launched OFF: the launch path's own calls with the row's P2 config, here at the
  // frame boundary. Refused (never retried) under the debug paths that latch AppSW at their own setup.
  bool SwArm(int row) {
    const char* why = dl_launch_ ? "debug.gta4.xr_latch_submit set" : pf_launch_ ? "debug.gta4.xr_prefetch set"
                      : g3_mode_ != 0                                 ? "debug.gta4.xr_g3 set"
                                                                      : nullptr;
    if (why) {
      QLOG(ANDROID_LOG_ERROR, "sw live: arm refused (%s); the SPACEWARP row reads REFUSED until a restart", why);
      return false;
    }
    M29Launch& l = M29L();
    l.appsw = l.sw_cfg;
    l.appsw.skip = quest_sw::RowSkip(row, l.appsw.mode, l.appsw.skip_set, l.appsw.skip);
    AppswReadLaunch();  // the debug.gta4.xr_appsw_* props of mode 2 (AppswL().on)
    if (PaceReadLaunch(g3_mode_, row)) PaceSessionCreated();  // the lock 36 pacer (its gate: sw_gate_)
    l.stages = true;  // (the pacer's stage ring; M29Convert: the extension was enabled at launch)
    g_m29_stages.store(true, std::memory_order_release);
    g_m29_camera.store(true, std::memory_order_release);
    m29_skip_mode_ = l.appsw.skip;
    if (!M29AppswSetup()) {
      M29AppswRefuse("live arm");
      return false;
    }
    AppswP2Setup();  // (refused -> the zero-MV probe, as at launch)
    QLOG(ANDROID_LOG_WARN, "sw live: armed mid-session (row %s, P2 %s, skip %d, pacer %s, XR-2 depth %d kept: restart "
         "for AppSW's 2 records)", quest_sw::RowName(row), appsw_p2_ ? "on" : "refused (probe)", m29_skip_mode_,
         pace_on_ ? "on" : "off", xr2_res_.records);
    return true;
  }

  // Unattended test: setprop debug.gta4.vr_sw_row 0 / 1 / 2 sets the SPACEWARP row like a menu change
  // (menu::SetForTest: not saved to vr_settings.txt), read twice a second; a value left from before this launch is
  // ignored until it changes (quest_test_prop.h LaunchBaseline). Empty / anything else: nothing.
  quest_test_prop::LaunchBaseline sw_row_base_;
  int64_t sw_row_read_ns_ = 0;
  std::string sw_row_applied_;
  void SwTestProp() {
    const int64_t now = M29MonoNs();
    if (now < sw_row_read_ns_) return;
    sw_row_read_ns_ = now + 500000000;
    char text[PROP_VALUE_MAX] = {};
    if (__system_property_get("debug.gta4.vr_sw_row", text) <= 0) text[0] = 0;
    const std::string v = sw_row_base_.Filter(text);
    if (sw_row_base_.IgnoredNow())
      QLOG(ANDROID_LOG_WARN, "baseline: vr_sw_row '%s' was set before this launch - ignored (set a NEW value)", text);
    if (v == sw_row_applied_) return;
    sw_row_applied_ = v;
    if (v.size() != 1 || v[0] < '0' || v[0] > '2') return;
    const bool ok = menu::SetForTest("spacewarp", v[0] - '0');
    QLOG(ANDROID_LOG_WARN, "sw live: debug.gta4.vr_sw_row %s -> SPACEWARP row %s%s", v.c_str(),
         quest_sw::RowName(v[0] - '0'), ok ? "" : " (menu refused)");
  }

  void SwTick(bool new_image) {
    if (!sw_ctl_.controlled) return;
    SwTestProp();
    if (new_image) {
      quest_swl::NoteNewPair(sw_ctl_);
      ++sw_pairs_;
    }
    sw_row_ = SwRowNow();
    const quest_swl::Action a = quest_swl::Step(sw_ctl_, quest_sw::RowLock(sw_row_));
    if (a != quest_swl::kNone) {
      bool ok = true;
      if (a == quest_swl::kArm) ok = SwArm(sw_row_);
      if (ok) SwHooks(a != quest_swl::kDeactivate);
      quest_swl::Applied(sw_ctl_, a, ok);
      QLOG(ANDROID_LOG_WARN, "sw live: %s (row %s; arms %u ons %u offs %u; colour chains %d)",
           a == quest_swl::kArm ? (ok ? "ARM + ON" : "ARM REFUSED") : a == quest_swl::kActivate ? "ON" : "OFF",
           quest_sw::RowName(sw_row_), sw_ctl_.arms, sw_ctl_.ons, sw_ctl_.offs, chains_.chains);
    }
    const bool gate = quest_swl::GateOpen(sw_ctl_);
    if (gate != sw_gate_) {
      sw_gate_ = gate;
      if (gate)
        QLOG(ANDROID_LOG_WARN, "sw live: XR-side gates open after %u new pairs (MV pass, info, lock 36)",
             sw_ctl_.warm);
    }
  }

  void SwReport(double seconds) {
    if (!sw_ctl_.controlled) return;
    QLOG(ANDROID_LOG_WARN, "sw live: row %s (launch %s) armed %d active %d gate %d failed %d; arms %u ons %u offs %u; "
         "new pairs %u in %.1f s; note '%s'; withdraw %s, FRAME_SKIP holds %u, MV passes skipped while withheld %u",
         quest_sw::RowName(sw_row_), quest_sw::RowName(SwSaved()), int(sw_ctl_.armed), int(sw_ctl_.active),
         int(sw_gate_), int(sw_ctl_.failed), sw_ctl_.arms, sw_ctl_.ons, sw_ctl_.offs, sw_pairs_, seconds,
         quest_swl::LatchText(quest_swl::LatchNote(true, SwSaved(), sw_row_)), quest_swl::WithdrawName(a_withdraw_),
         m29_hold_frames_, a_prod_paused_);
    sw_pairs_ = 0;
    m29_hold_frames_ = 0;
    a_prod_paused_ = 0;
  }
