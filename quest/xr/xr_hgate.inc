// D2 "xr-hgate" Stage A + B:
// the host gate's device part. Included by quest_xr.cpp inside namespace quest_xr { namespace { right after xr_dl.inc
// (it uses D0's DtD() / DtRecFindLocked / DtPair and D1's DlD().timeline_feature). Logic: xr_hgate_logic.h; the XR
// thread's
// hooks: xr_hgate_presenter.inc; the recorder's registration: xr_dtrace_exports.inc (DtRecFrameBegin, DtWrapDevice).
//
// debug.gta4.xr_hgate unset / empty: g_hg_on stays false (HgReadLaunch, CreateVulkanDevice); nothing is installed, the
// SDK's vkQueueSubmit slot is untouched, no thread, no semaphore, no line; every hook is one acquire load.
//
// Stage B (modes 2 / 3 / 4): the tape cuts the recorder frame into chunks (quest/stereo/hg_split.inc, HgTapeConfig once
// the queues resolve; a Stage A mode at the launch leaves the tape unlatched: modes 0 / 1 are Stage A's exactly); the hook
// takes L's chunk list (quest_stereo::HgTakeChunks) and gates K batches; a cut frame it cannot gate (not armed, tripped,
// disarmed, hot unset, early, refused queues, foreign) is still submitted with its chunks (HgSubmitPlain). Mode 3
// submits the K batches without semaphores. The trickle (depth) and the lead are quest_hg::Decide's rules 2 / 4.
// Set (0 sham / 1 Stage A / 2..4 Stage B): at the SDK's device creation (DtWrapDevice) the vkQueueSubmit
// slot gets HgQueueSubmitHook as the INNERMOST wrapper (D0's, when xr_dtrace 1, goes around it and still sees the
// original submit), three timeline semaphores are made (gate_tl: host-signalled releases; prog_tl: signalled by every
// gated batch = its g; kick_tl: the hook wakes the pump out of its vkWaitSemaphores) and the pump GtaVkGate starts.
//  * HgQueueSubmitHook (any thread that submits through the SDK table, the caller's queue lock held): passes everything
//    through but a recorder frame (the last command buffer of the submit is a frame DtRecFrameBegin registered: the
//    last 4 handles) on the recorder queue. That submit is rebuilt by quest_hg::BuildBatches (Stage A: K = 1, B1 =
//    {pre?, L}; the builder already takes Stage B's chunk list) with wait gate_tl >= g at ALL_COMMANDS and signal
//    prog_tl = g, submitted with the caller's fence in ONE vkQueueSubmit (W1 / the fence contract unchanged), then the
//    gate is pushed under the leaf mutex and the head decided inline (an idle / far / sham release is signalled right
//    there, no thread hop). It never waits.
//  * The pump (normal priority; its own leaf mutex HgDev::m, nothing taken under it): vkWaitSemaphores(prog_tl >= the
//    oldest released unseen OR kick_tl >= next, timeout = poll_us while an XR hold is on, else the hold's deadline / the
//    watchdog), the seen ends (the duration EMA, kEvHgChunk), the release rules (quest_hg::Decide), the watchdog (rule
//    6: TRIPPED = everything signalled, sticky pass-through), the valve (rule 7), the 1 Hz prop re-read (a mode change
//    flushes), the 5 s "XR hgate:" line. It only calls vkWaitSemaphores / vkGetSemaphoreCounterValue / vkSignalSemaphore.
//  * J2 (hot, unset = today's decisions byte for byte): the waiter GtaVkGateW (debug.gta4.xr_hgate_wait 1, P1: 200 ms
//    prog_tl waits only, stamps the seen ends with its wake time and wakes the pump, which then waits in its cv only;
//    any wait error but device lost turns it off for the device, never a trip), the Q trickle
//    (debug.gta4.xr_hgate_q_us, P2: quest_hg::Decide rule 2', latched per frame at its push), the 5 s suffix "wait /
//    q_us / bubble-gpu", and debug.gta4.xr_hgate_b2 (0x1 the tape's B2 diagnostics, passed with HgTapeConfig; the J3
//    bits refused).
//  * The XR thread (xr_hgate_presenter.inc): stores + notify only (never the leaf mutex, a queue lock or the tape).
//  * Refusals (one "XR hgate refused: <why>" line, then as unset): at launch (bad value, modes 2..4, xr_g3 != 0,
//    xr_dt_inject bit 1), at the wrap (not the XR device, no timelineSemaphore, missing functions, semaphore create), at
//    the first recorder frame submit once XR-1's queue is known (recorder queue != XR-1 queue: the image-access timeline
//    is active; the XR queue == the recorder queue). Before XR-1's queue is known frames pass through (counted early).
//  * Teardown (quest_xr::BeforeDestroyDevice): HgDisarm before the device idle wait (every reserved gate signalled, the
//    pump joined; later submits pass through), HgDeviceDestroyed after it (the semaphores destroyed). No vulkan_device.cpp
//    edit: the wrapper stays in the table of a device that is going away.
// Lock order: the caller's queue mutex -> DtDev::m (the D0 token lookup, released) -> HgDev::m (inside the hook only).

constexpr uint32_t kHgPending = 64;  // pending (unsignalled) batches; the watchdog trips long before (50 ms)
static_assert(quest_hg::kAllCommandsStage == uint32_t(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT), "ALL_COMMANDS");

struct HgDev {
  // launch (CreateVulkanDevice, InitMutex)
  quest_hg::Launch launch;
  char text[PROP_VALUE_MAX] = {};
  // the VR menu row PAIR DELIVERY (xr_pair_rule_logic.h): where the launch text came from (quest_pair::Src) and
  // whether the gate was latched from the menu (EARLY PAIR + GATE, debug.gta4.xr_hgate empty): the pump's hot re-read
  // then keeps mode 2 while the prop stays empty (quest_pair::GateHotText). Written at the latch, before the pump
  // thread exists.
  int pair_src = quest_pair::kSrcDefault;
  int pair_row = quest_pair::kStrict;  // the row the latch read (kStrict when the prop was set)
  bool menu_gate = false;
  // install (DtWrapDevice, the SDK's device creation)
  std::atomic<bool> installed{false};
  std::atomic<bool> armed{false};  // installed, not tripped, not disarmed (the hook's first relaxed test)
  VkDevice device = VK_NULL_HANDLE;
  PFN_vkQueueSubmit real_submit = nullptr;
  PFN_vkCreateSemaphore CreateSemaphore = nullptr;
  PFN_vkDestroySemaphore DestroySemaphore = nullptr;
  PFN_vkSignalSemaphore SignalSemaphore = nullptr;
  PFN_vkWaitSemaphores WaitSemaphores = nullptr;
  PFN_vkGetSemaphoreCounterValue GetCounter = nullptr;
  VkSemaphore gate_tl = VK_NULL_HANDLE, prog_tl = VK_NULL_HANDLE, kick_tl = VK_NULL_HANDLE;
  bool d0_outer = false;
  // queues: the recorder's (its first frame submit), XR-1's (EndGuestCopy), the XR queue (S().xr_queue)
  std::atomic<uint64_t> rec_queue{0}, xr1_queue{0};
  std::atomic<int> queues{-1};  // quest_hg::ResolveQueues (-1 not known yet)
  std::atomic<uint64_t> early{0}, foreign{0};
  std::atomic<uint32_t> pass_chunked{0};  // Stage B: cut frames submitted ungated (HgSubmitPlain)
  quest_hg::FrameCbs frames;
  // the XR thread's stores (xr_hgate_presenter.inc; acquire / release pairs)
  std::atomic<int64_t> xr_wake_ns{0}, xr_interval_ns{0};
  std::atomic<uint64_t> xr_wake_epoch{0}, xr_done_epoch{0}, xr2_epoch{0}, xr_nocopy_epoch{0};
  std::atomic<uint32_t> xr2_jump{0}, xr2_opp{0}, d1_behind{0}, overlay_submits{0};
  std::atomic<bool> held_now{false}, inflight_now{false};  // for the XR thread's jump counters
  // the leaf mutex: everything below (the hook and the pump)
  std::mutex m;
  std::condition_variable cv;
  quest_hg::SignalSeq seq;
  quest_hg::Cfg cfg;
  int mode_now = -1;  // -1: pass-through (hot unset)
  struct Entry {
    quest_hg::Head h;
    uint32_t token = 0, serial = 0;
    int64_t submit_ns = 0;
    int64_t q_ns = 0;  // J2 P2: the Q trickle latched at the frame's push (debug.gta4.xr_hgate_q_us; 0: the depth rule)
  };
  Entry pend[kHgPending];
  uint32_t pend_head = 0, pend_count = 0;
  quest_hg::Pred pred;
  uint32_t tok[quest_hg::Pred::kN] = {};  // per g % kN: the D0 token (chunk events)
  uint64_t seen_upto = 0;                 // the highest g seen done (prog_tl read)
  uint64_t prog_last = 0;
  int64_t prog_change_ns = 0;
  quest_hg::Valve valve;
  quest_hg::Window win;
  bool pump_in_vk = false, pump_in_cv = false, stop = false, disarmed = false, tripped = false;
  uint64_t kick_seq = 0;
  bool tape_latched = false;  // Stage B: HgTapeConfig called (the tape's chunk path latched for the process)
  int tape_mode = -2;         // the mode the tape was given last
  uint64_t sham_g = 0;        // mode 3: the kEvHgGate g of its batches (a per-process counter; no gate_tl value)
  uint64_t host_ok = 0;
  bool vk_wait_off = false;  // (probe fix 2) the driver's vkWaitSemaphores failed once: cv polls from then on  // the highest gate_tl value whose host signal succeeded (a failed signal is retried by the trip)
  int64_t deadline_ns = quest_hg::kNever;
  bool poll = false;
  // the one-shot "first gate" line
  std::atomic<bool> first_logged{false};
  std::atomic<uint32_t> first_token{0};
  std::atomic<uint64_t> first_g{0};
  std::atomic<int64_t> first_submit_ns{0}, first_release_ns{0};
  std::thread pump;
  // J2 P1 (debug.gta4.xr_hgate_wait 1): the waiter thread GtaVkGateW (started by the pump the first time the switch is
  // seen on, joined by HgDisarm), its cv, its stamps of the seen ends (per g % kN: the wake time of the wait that saw g
  // done), sticky off after a wait error (HgDev::m for all of it)
  std::thread waiter;
  std::condition_variable wcv;
  bool waiter_started = false, waiter_in_cv = false, waiter_off = false;
  uint64_t w_seen = 0;
  uint64_t w_g[quest_hg::Pred::kN] = {};
  int64_t w_ns[quest_hg::Pred::kN] = {};
  char b2_refused[PROP_VALUE_MAX] = {};  // B2: the last refused debug.gta4.xr_hgate_b2 text (one line per text)
};
HgDev& HgD() {
  static HgDev* d = new HgDev();  // never freed (the pump may outlive a presenter; the table may hold the hook)
  return *d;
}

inline int64_t HgNow() { return M29MonoNs(); }

// a copy of HgDev::cfg taken under v.m: the pump rewrites the whole struct under v.m (HgPumpLoop, hot props at 1 Hz),
// so a reader on another thread (the submit hook's one-shot line) formats this snapshot. v.m not held.
quest_hg::Cfg HgCfgSnapshot() {
  HgDev& v = HgD();
  std::lock_guard<std::mutex> lock(v.m);
  return v.cfg;
}

// CreateVulkanDevice (InitMutex held), before DlEnableTimeline: the prop's presence latched here (unset: false, nothing
// logged; refused: one line, false).
// (VR menu row PAIR DELIVERY, xr_pair_rule_logic.h): an EMPTY prop takes the saved row's gate (row 2 EARLY PAIR + GATE
// -> mode 2) under the lock only (PaceL(): InitializeXr's PaceReadLaunch ran before this; menu::Init runs later in
// Presenter::Create, so the row is read straight from vr_settings.txt by SavedAtLaunch, as SPACEWARP). A set prop wins
// ("0" too); row 0 / 1 or the lock off: "" = today (nothing installed; a line only for a non-zero row).
void HgReadLaunch() {
  g_hg_on.store(false, std::memory_order_release);  // a re-created device re-latches
  HgDev& v = HgD();
  v.menu_gate = false;
  char prop[PROP_VALUE_MAX] = {};
  __system_property_get("debug.gta4.xr_hgate", prop);
  const bool lock = PaceL().on && PaceL().cfg.mode == kPaceLock;
  const int row = prop[0] ? quest_pair::kStrict : menu::SavedAtLaunch("pair_rule", quest_pair::kStrict);
  const quest_pair::Resolved pr = quest_pair::ResolveGate(prop, row, lock);
  v.pair_src = pr.src;
  v.pair_row = quest_pair::ClampRow(row);
  std::snprintf(v.text, sizeof(v.text), "%s", pr.text);
  if (!lock && quest_pair::ClampRow(row) != quest_pair::kStrict)  // (rows 1 / 2: neither part applies unlocked)
    QLOG(ANDROID_LOG_WARN,
         "pair rule: VR menu PAIR DELIVERY %d (%s) ignored: the lock is off (SPACEWARP OFF and debug.gta4.pace not 2); "
         "take and gate stay today's",
         quest_pair::ClampRow(row), quest_pair::RowName(row));
  if (!v.text[0]) return;
  if (pr.src == quest_pair::kSrcMenu)
    QLOG(ANDROID_LOG_WARN,
         "XR hgate: VR menu PAIR DELIVERY %d (%s) -> debug.gta4.xr_hgate '%s' (prop empty; latched at device creation, "
         "a menu change needs a restart)",
         quest_pair::ClampRow(row), quest_pair::RowName(row), v.text);
  char g3[PROP_VALUE_MAX] = {}, inj[PROP_VALUE_MAX] = {}, defer[PROP_VALUE_MAX] = {};
  __system_property_get("debug.gta4.xr_g3", g3);
  __system_property_get("debug.gta4.xr_dt_inject", inj);
  __system_property_get("debug.gta4.stereo_defer", defer);  // (Stage B: the tape cuts only while deferring)
  uint32_t unknown = 0;
  v.launch = quest_hg::ResolveLaunch(v.text, int(std::strtol(g3, nullptr, 10)), quest_dt::ParseInject(inj, &unknown),
                                     defer[0] == '0');
  if (!v.launch.set) return;
  if (!v.launch.launch) {
    char line[192];
    quest_hg::FormatRefused(line, sizeof(line), v.launch.refused, v.launch.mode, v.text);
    QLOG(ANDROID_LOG_ERROR, "%s", line);
    return;
  }
  v.cfg.mode = v.launch.mode;
  v.mode_now = v.launch.mode;
  v.menu_gate = pr.src == quest_pair::kSrcMenu;  // (the pump keeps mode 2 while the prop stays empty)
  g_hg_on.store(true, std::memory_order_release);
}

// ---- the leaf-mutex helpers (HgDev::m held) ----

// gate_tl = value (0: nothing). false: the host signal failed (the caller trips; the trip signals seq again).
bool HgSignalLocked(uint64_t value) {
  HgDev& v = HgD();
  if (!value || !v.gate_tl) return true;
  VkSemaphoreSignalInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
  info.semaphore = v.gate_tl;
  info.value = value;
  if (v.SignalSemaphore(v.device, &info) != VK_SUCCESS) return false;
  if (value > v.host_ok) v.host_ok = value;
  return true;
}

void HgEmitGate(const HgDev::Entry& e, int reason, int64_t now) {
  if (!DtOn()) return;
  quest_dt::PairEv ev = DtEv(e.serial, quest_dt::kEvHgGate, now, quest_hg::GateAux(reason, e.h.k, e.h.K));
  ev.a = e.h.g;
  ev.b = e.token;
  ev.c = uint64_t(e.submit_ns);
  ev.d = uint64_t(now);
  ev.e = HgD().prog_last;
  DtPair(quest_dt::kRingRec, ev);
}

// Every reserved gate signalled, the pending ring emptied (reason `why`).
void HgReleaseAllLocked(int why, int64_t now) {
  HgDev& v = HgD();
  HgSignalLocked(v.seq.All());
  // a release whose host signal failed marked `signalled` already: All() is then 0 and the batch would wait forever
  // (DeviceWaitIdle at teardown too); signal seq again when the host never reached it.
  if (v.seq.seq > v.host_ok) HgSignalLocked(v.seq.seq);
  while (v.pend_count) {
    HgDev::Entry& e = v.pend[v.pend_head];
    v.pred.Released(e.h.g, now);
    ++v.win.reasons[why];
    ++v.win.gates;
    HgEmitGate(e, why, now);
    v.pend_head = (v.pend_head + 1) % kHgPending;
    --v.pend_count;
  }
  v.held_now.store(false, std::memory_order_relaxed);
  if (v.waiter_in_cv) v.wcv.notify_one();  // (J2 P1: the flushed batches' ends; a trip parks it)
}

// Stage B: the tape's config from the gate's state (HgDev::m held): cuts in modes 2 / 3 / 4 while armed; latched the
// first time a Stage B mode is wanted (a launch in mode 0 / 1 never latches the tape: Stage A's path exactly).
void HgTapeConfigLocked() {
  HgDev& v = HgD();
  const bool ok = v.armed.load(std::memory_order_relaxed) && !v.tripped && !v.disarmed &&
                  v.queues.load(std::memory_order_relaxed) == quest_hg::kRefNone;
  const int mode = ok && quest_hg::ChunksForMode(v.mode_now) ? v.mode_now : 0;
  if (!v.tape_latched && mode == 0) return;
  if (v.tape_latched && mode == v.tape_mode) {
    // (the companions may have changed; B2: the b2 diagnostics bits, applied at the tape's next frame begin)
    quest_stereo::HgTapeConfig(mode, v.cfg.chunk_us, v.cfg.kmax, v.cfg.b2);
    return;
  }
  v.tape_latched = true;
  v.tape_mode = mode;
  quest_stereo::HgTapeConfig(mode, v.cfg.chunk_us, v.cfg.kmax, v.cfg.b2);
  QLOG(ANDROID_LOG_WARN, "XR hgate tape: %s (mode %d, chunk target %lld us, kmax %d, b2 0x%x)",
       mode ? "cutting the recorder frames" : "no cuts", v.mode_now, (long long)v.cfg.chunk_us, v.cfg.kmax,
       unsigned(v.cfg.b2));
}

void HgTripLocked(int why, int64_t now) {
  HgDev& v = HgD();
  if (v.tripped && !v.armed.load(std::memory_order_relaxed)) return;
  v.tripped = true;
  v.armed.store(false, std::memory_order_release);
  if (v.tape_latched) HgTapeConfigLocked();  // (Stage B: no cuts from the next frame; cut frames still go plain)
  HgReleaseAllLocked(quest_hg::kRWatchdog, now);
  // the tripped pump reads no seen ends any more (PumpWaitFor parks it in the cv): nothing gated is in flight for the
  // XR thread's counters from here on
  v.inflight_now.store(false, std::memory_order_relaxed);
  QLOG(ANDROID_LOG_ERROR,
       "XR hgate TRIPPED: %s (seq %llu signalled %llu prog %llu pending %u); sticky pass-through for the device",
       quest_hg::TripName(why), (unsigned long long)v.seq.seq, (unsigned long long)v.seq.signalled,
       (unsigned long long)v.prog_last, v.pend_count);
}

// The seen ends (prog_tl), then the release rules for the head(s). The hook (inline, at its push) and the pump call it.
void HgStepLocked(int64_t now) {
  HgDev& v = HgD();
  uint64_t prog = v.prog_last;
  if (v.GetCounter(v.device, v.prog_tl, &prog) != VK_SUCCESS) {
    HgTripLocked(quest_hg::kTripSignal, now);
    return;
  }
  if (prog != v.prog_last) {
    v.prog_last = prog;
    v.prog_change_ns = now;
  }
  const uint64_t released = v.seq.signalled;
  while (v.seen_upto < prog && v.seen_upto < released) {
    const uint64_t g = ++v.seen_upto;
    const quest_hg::Track* t = v.pred.Find(g);
    const int64_t pred = t ? t->pred_ns : 0;
    const int64_t rel = t ? t->release_ns : 0;
    // J2 P1: the seen end is the waiter's wake time when it saw g (never later than this step); else this step's time
    const uint32_t wi = uint32_t(g % quest_hg::Pred::kN);
    const int64_t seen = v.w_g[wi] == g && v.w_ns[wi] && v.w_ns[wi] <= now ? v.w_ns[wi] : now;
    // J2: the gate-made GPU idle before g (its push before g - 1's seen end, its release after it)
    if (t && g > 1)
      if (const quest_hg::Track* pv = v.pred.Find(g - 1); pv && pv->seen)
        v.win.bubble_gpu_ns += quest_hg::GateBubbleNs(pv->seen_ns, t->push_ns, t->release_ns, v.pred.lat_ns);
    const int64_t dur = v.pred.Seen(g, seen);
    if (dur > 0) v.win.chunk_us.Add(dur / 1000);
    if (pred) v.win.pred_err_us.Add(std::abs(seen - pred) / 1000);
    if (DtOn()) {
      quest_dt::PairEv ev = DtEv(0, quest_dt::kEvHgChunk, seen, quest_hg::ChunkAux(t ? t->k : 1, t ? t->K : 1));
      ev.a = g;
      ev.b = v.tok[g % quest_hg::Pred::kN];
      ev.c = uint64_t(rel);
      ev.d = uint64_t(pred);
      ev.e = uint64_t(std::max<int64_t>(0, dur));
      DtPair(quest_dt::kRingRec, ev);
    }
  }
  v.inflight_now.store(v.seen_upto < released, std::memory_order_relaxed);
  quest_hg::XrView xv;
  xv.done_epoch = v.xr_done_epoch.load(std::memory_order_acquire);
  xv.xr2_epoch = v.xr2_epoch.load(std::memory_order_acquire);
  xv.nocopy_epoch = v.xr_nocopy_epoch.load(std::memory_order_acquire);
  xv.wake_epoch = v.xr_wake_epoch.load(std::memory_order_acquire);
  xv.wake_ns = v.xr_wake_ns.load(std::memory_order_acquire);
  xv.interval_ns = v.xr_interval_ns.load(std::memory_order_relaxed);
  v.poll = false;
  v.deadline_ns = quest_hg::kNever;
  int64_t cascade = 0;  // J2 P2: the budget the previous head of this step left (Decision::cascade_left)
  while (v.pend_count) {
    HgDev::Entry& e = v.pend[v.pend_head];
    quest_hg::DecideIn in;
    in.now = now;
    in.mode = v.mode_now;
    in.depth = quest_hg::EffectiveDepth(v.mode_now, v.cfg.depth);
    in.cap_ns = v.cfg.cap_us * quest_hg::kUs;
    in.lead_ns = v.cfg.lead_us * quest_hg::kUs;
    in.xr_gate_open = v.valve.Open(now);
    in.prog = prog;
    in.q_ns = e.q_ns;
    in.cascade_ns = cascade;
    const quest_hg::Decision d = quest_hg::Decide(in, e.h, xv, v.pred);
    if (!d.release) {
      v.poll = d.poll;
      v.deadline_ns = d.deadline_ns;
      v.held_now.store(true, std::memory_order_relaxed);
      if (v.waiter_in_cv && v.w_seen < v.seq.signalled) v.wcv.notify_one();  // (J2 P1: a release to wait for)
      return;
    }
    cascade = d.cascade_left;
    if (d.trickle == quest_hg::kTrQ) ++v.win.q_rel;
    else if (d.trickle == quest_hg::kTrCascade) ++v.win.q_cascade;
    if (v.seen_upto >= v.seq.signalled) v.prog_change_ns = now;  // (the stall clock starts with the first outstanding)
    if (!HgSignalLocked(v.seq.ReleaseUpTo(e.h.g))) {
      HgTripLocked(quest_hg::kTripSignal, now);
      return;
    }
    v.pred.Released(e.h.g, now);
    ++v.win.reasons[d.reason];
    ++v.win.gates;
    if (e.h.hold_ns) {
      v.win.hold_us.Add((now - e.h.hold_ns) / 1000);
      // (a host-side bubble estimate: the hold outlived the previous batch's seen end)
      const quest_hg::Track* p = v.pred.Find(e.h.g - 1);
      if (p && p->seen && p->seen_ns < now) v.win.bubble_ns += now - std::max(p->seen_ns, e.h.hold_ns);
    }
    if (e.h.xr_hold) {  // (an XR hold, also one begun and ended in this decision: the valve counts every one)
      const int vr = v.valve.Note(d.reason, now);
      if (vr) {
        QLOG(ANDROID_LOG_WARN, "XR hgate valve: cap releases > 50 %% of XR holds in 2 s; XR gate off %s",
             vr == 2 ? "for the session (3 trips in 30 s; trickle continues)" : "for 3 s");
      }
    }
    if (v.first_g.load(std::memory_order_relaxed) == 0) {
      v.first_g.store(e.h.g, std::memory_order_relaxed);
      v.first_token.store(e.token, std::memory_order_relaxed);
      v.first_submit_ns.store(e.submit_ns, std::memory_order_relaxed);
      v.first_release_ns.store(now, std::memory_order_release);
    }
    HgEmitGate(e, d.reason, now);
    v.pend_head = (v.pend_head + 1) % kHgPending;
    --v.pend_count;
  }
  v.held_now.store(false, std::memory_order_relaxed);
  v.inflight_now.store(v.seen_upto < v.seq.signalled, std::memory_order_relaxed);
  if (v.waiter_in_cv && v.w_seen < v.seq.signalled) v.wcv.notify_one();  // (J2 P1: a release to wait for)
}

// ---- the submit hook (innermost dfn wrapper; the caller's queue lock held) ----

// Stage B: a submit info whose command buffers hold a cut frame L, submitted with L's chunks in front of it: {pre...,
// a1 .. a(K-1), L} in one VkSubmitInfo, everything else of the call as the caller made it (the plain expansion: every
// path that does not gate a cut frame - not armed, tripped, disarmed, hot unset, early, refused queues, foreign).
VkResult HgSubmitPlain(VkQueue queue, uint32_t count, const VkSubmitInfo* submits, VkFence fence, uint32_t si,
                       const uint64_t* aux, uint32_t naux) {
  HgDev& v = HgD();
  if (!naux) return v.real_submit(queue, count, submits, fence);
  std::vector<VkSubmitInfo> infos(submits, submits + count);
  const VkSubmitInfo& s = submits[si];
  std::vector<uint64_t> in(s.commandBufferCount), mat(size_t(s.commandBufferCount) + naux);
  for (uint32_t i = 0; i < s.commandBufferCount; ++i) in[i] = uint64_t(reinterpret_cast<uintptr_t>(s.pCommandBuffers[i]));
  const uint32_t m = quest_hg::Materialize(in.data(), s.commandBufferCount, aux, naux, mat.data(), uint32_t(mat.size()));
  std::vector<VkCommandBuffer> cbs(m);
  for (uint32_t i = 0; i < m; ++i) cbs[i] = reinterpret_cast<VkCommandBuffer>(static_cast<uintptr_t>(mat[i]));
  infos[si].commandBufferCount = uint32_t(cbs.size());
  infos[si].pCommandBuffers = cbs.data();
  v.pass_chunked.fetch_add(1, std::memory_order_relaxed);
  return v.real_submit(queue, count, infos.data(), fence);
}

VKAPI_ATTR VkResult VKAPI_CALL HgQueueSubmitHook(VkQueue queue, uint32_t count, const VkSubmitInfo* submits,
                                                  VkFence fence) {
  HgDev& v = HgD();
  const bool armed = v.armed.load(std::memory_order_relaxed);
  // (Stage B: a cut frame is submitted with its chunks whatever the gate's state; HgChunksPending is one relaxed load)
  const bool chunks = quest_stereo::HgChunksPending();
  if ((!armed && !chunks) || !count || !submits) return v.real_submit(queue, count, submits, fence);
  // a recorder frame: the last command buffer of a submit info is a registered frame (or, Stage B, a cut L)
  bool frame = false;
  uint32_t si = 0, naux = 0;
  uint64_t aux[quest_hg::kKMax] = {};
  for (uint32_t i = 0; i < count && !frame; ++i) {
    const VkSubmitInfo& s = submits[i];
    if (!s.commandBufferCount || !s.pCommandBuffers) continue;
    const uint64_t last = uint64_t(reinterpret_cast<uintptr_t>(s.pCommandBuffers[s.commandBufferCount - 1]));
    const bool reg = armed && v.frames.Has(last);
    if (!reg && !chunks) continue;
    naux = chunks ? quest_stereo::HgTakeChunks(last, aux, uint32_t(quest_hg::kKMax)) : 0;
    if (reg || naux) {
      frame = true;
      si = i;
    }
  }
  if (!frame) return v.real_submit(queue, count, submits, fence);
  if (!armed) return HgSubmitPlain(queue, count, submits, fence, si, aux, naux);
  const uint64_t q = uint64_t(reinterpret_cast<uintptr_t>(queue));
  int qs = v.queues.load(std::memory_order_acquire);
  if (qs < 0) {
    uint64_t expected = 0;
    v.rec_queue.compare_exchange_strong(expected, q, std::memory_order_acq_rel);
    qs = quest_hg::ResolveQueues(v.rec_queue.load(std::memory_order_acquire), v.xr1_queue.load(std::memory_order_acquire),
                                 uint64_t(reinterpret_cast<uintptr_t>(S().xr_queue)));
    if (qs < 0) {
      v.early.fetch_add(1, std::memory_order_relaxed);
      return HgSubmitPlain(queue, count, submits, fence, si, aux, naux);
    }
    int unknown = -1;
    if (v.queues.compare_exchange_strong(unknown, qs, std::memory_order_acq_rel)) {
      char line[320];
      const quest_hg::Cfg snap = HgCfgSnapshot();  // (the pump may be rewriting v.cfg under v.m)
      if (qs != quest_hg::kRefNone) {
        quest_hg::FormatRefused(line, sizeof(line), qs, snap.mode, nullptr);
        QLOG(ANDROID_LOG_ERROR, "%s (recorder 0x%llx xr1 0x%llx xr 0x%llx)", line,
             (unsigned long long)v.rec_queue.load(), (unsigned long long)v.xr1_queue.load(),
             (unsigned long long)uint64_t(reinterpret_cast<uintptr_t>(S().xr_queue)));
        v.armed.store(false, std::memory_order_release);
      } else {
        quest_hg::FormatLaunch(line, sizeof(line), snap, true, true, 1, false, v.d0_outer);
        QLOG(ANDROID_LOG_WARN, "%s", line);
        // Stage B: the tape cuts from the next frame on (a Stage A mode at the launch: the tape stays unlatched)
        std::lock_guard<std::mutex> lock(v.m);
        HgTapeConfigLocked();
      }
    }
    if (qs != quest_hg::kRefNone) return HgSubmitPlain(queue, count, submits, fence, si, aux, naux);
  } else if (qs != quest_hg::kRefNone) {
    return HgSubmitPlain(queue, count, submits, fence, si, aux, naux);
  }
  quest_hg::SubmitShape shape;
  shape.submit_count = count;
  shape.pnext = submits[0].pNext != nullptr;
  shape.waits = submits[0].waitSemaphoreCount;
  shape.signals = submits[0].signalSemaphoreCount;
  shape.cbs = submits[0].commandBufferCount;
  shape.last_is_frame = true;
  if (q != v.rec_queue.load(std::memory_order_relaxed) || count != 1 || si != 0 || shape.pnext || shape.waits ||
      shape.signals || !submits[0].pCommandBuffers || shape.cbs + naux > uint32_t(quest_hg::kMaxCbs)) {
    v.foreign.fetch_add(1, std::memory_order_relaxed);
    quest_stereo::HgTapeNoteForeign();  // (Stage B: no cuts for a while; a no-op while the tape is unlatched)
    return HgSubmitPlain(queue, count, submits, fence, si, aux, naux);
  }
  const VkCommandBuffer frame_cb = submits[0].pCommandBuffers[shape.cbs - 1];
  // the D0 token / pose serial of this frame (D0 on: its begun table still holds the handle; released before ours)
  uint32_t token = 0, serial = 0;
  if (DtOn()) {
    std::lock_guard<std::mutex> lock(DtD().m);
    DtRecFindLocked(frame_cb, &token, &serial);
  }
  const int64_t t0 = HgNow();
  uint64_t g0 = 0;
  int mode = -1;
  const uint32_t nchunks = naux;  // Stage B: the tape's chunk list of L (Stage A modes: 0)
  const int K = int(nchunks) + 1;
  // every plain fallback below is decided under HgDev::m and submitted after the scope: nothing calls the driver
  // with the mutex held (the pump / other submitters never wait for a driver submit)
  bool plain = false;
  {
    std::lock_guard<std::mutex> lock(v.m);
    if (v.disarmed || v.tripped || v.mode_now < 0) {
      plain = true;
    } else {
      mode = v.mode_now;
      if (quest_hg::HasSemaphores(mode)) {
        if (v.pend_count + uint32_t(K) > kHgPending) {
          HgTripLocked(quest_hg::kTripHeld, t0);
          plain = true;
        } else {
          g0 = v.seq.Reserve(uint32_t(K));
        }
      }
    }
  }
  if (plain) return HgSubmitPlain(queue, count, submits, fence, si, aux, naux);
  const quest_hg::Plan plan = quest_hg::BuildBatches(shape, nchunks, g0, mode);
  // the materialised {pre..., a1 .. a(K-1), L} (quest_hg::Materialize: the same order as HgSubmitPlain's)
  uint64_t in[quest_hg::kMaxCbs], mat[quest_hg::kMaxCbs];
  for (uint32_t i = 0; i < shape.cbs; ++i) in[i] = uint64_t(reinterpret_cast<uintptr_t>(submits[0].pCommandBuffers[i]));
  const uint32_t ncb = quest_hg::Materialize(in, shape.cbs, aux, nchunks, mat, uint32_t(quest_hg::kMaxCbs));
  if ((plan.kind != quest_hg::kBuildGate && plan.kind != quest_hg::kBuildPlain) || ncb != plan.cb_total) {
    // (not reachable with the shape tested above; reserved values released by the trip)
    {
      std::lock_guard<std::mutex> lock(v.m);
      HgTripLocked(quest_hg::kTripSubmit, t0);
    }
    return HgSubmitPlain(queue, count, submits, fence, si, aux, naux);
  }
  const bool sem = plan.kind == quest_hg::kBuildGate;
  VkCommandBuffer cbs[quest_hg::kMaxCbs];
  for (uint32_t i = 0; i < ncb; ++i) cbs[i] = reinterpret_cast<VkCommandBuffer>(static_cast<uintptr_t>(mat[i]));
  VkSubmitInfo batch[quest_hg::kMaxBatches];
  VkTimelineSemaphoreSubmitInfo tl[quest_hg::kMaxBatches];
  uint64_t wait_value[quest_hg::kMaxBatches], signal_value[quest_hg::kMaxBatches];
  VkPipelineStageFlags stage[quest_hg::kMaxBatches];
  for (uint32_t k = 0; k < plan.n; ++k) {
    const quest_hg::PlanBatch& b = plan.b[k];
    batch[k] = VkSubmitInfo{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    batch[k].commandBufferCount = b.cb_count;
    batch[k].pCommandBuffers = cbs + b.cb_first;
    if (!sem) continue;  // mode 3: the same batches without semaphores
    wait_value[k] = signal_value[k] = b.g;
    stage[k] = VkPipelineStageFlags(b.stage);
    tl[k] = VkTimelineSemaphoreSubmitInfo{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    tl[k].waitSemaphoreValueCount = 1;
    tl[k].pWaitSemaphoreValues = &wait_value[k];
    tl[k].signalSemaphoreValueCount = 1;
    tl[k].pSignalSemaphoreValues = &signal_value[k];
    batch[k].pNext = &tl[k];
    batch[k].waitSemaphoreCount = 1;
    batch[k].pWaitSemaphores = &v.gate_tl;
    batch[k].pWaitDstStageMask = &stage[k];
    batch[k].signalSemaphoreCount = 1;
    batch[k].pSignalSemaphores = &v.prog_tl;
  }
  const VkResult result = v.real_submit(queue, plan.n, batch, fence);
  const int64_t t1 = HgNow();
  {
    std::lock_guard<std::mutex> lock(v.m);
    if (result != VK_SUCCESS) {
      HgTripLocked(quest_hg::kTripSubmit, t1);  // (the caller aborts on a failed frame submit; nothing stays held)
      return result;
    }
    ++v.win.frames;
    ++v.win.k_samples[std::min(int(plan.n), quest_hg::kKMax)];
    if (plan.n > 1) ++v.win.chunked;
    v.win.k_max = std::max<uint32_t>(v.win.k_max, plan.n);
    v.win.submit_us.Add((t1 - t0) / 1000);
    if (!sem) {
      // mode 3: nothing to release; one kEvHgGate per batch (reason sham, released at the submit) for the D0 proof
      for (uint32_t k = 0; k < plan.n; ++k) {
        HgDev::Entry e{};
        e.h.g = ++v.sham_g;  // (a per-process batch counter, not a gate value - no gate_tl in mode 3)
        e.h.k = int(k) + 1;
        e.h.K = int(plan.n);
        e.token = token;
        e.serial = serial;
        e.submit_ns = t1;
        ++v.win.reasons[quest_hg::kRSham];
        ++v.win.gates;
        HgEmitGate(e, quest_hg::kRSham, t1);
      }
      return result;
    }
    if (v.disarmed || v.tripped) return result;  // (the disarm / trip signalled seq >= every value reserved)
    for (uint32_t k = 0; k < plan.n; ++k) {
      HgDev::Entry& e = v.pend[(v.pend_head + v.pend_count) % kHgPending];
      e = HgDev::Entry{};
      e.h.g = plan.b[k].g;
      e.h.k = int(k) + 1;
      e.h.K = int(plan.n);
      e.h.push_ns = t1;
      e.token = token;
      e.serial = serial;
      e.submit_ns = t1;
      e.q_ns = v.cfg.q_us * quest_hg::kUs;  // (J2 P2: latched per frame; 0 = the depth rule)
      ++v.pend_count;
      v.pred.Pushed(e.h.g, e.h.k, e.h.K, t1);
      v.tok[e.h.g % quest_hg::Pred::kN] = token;
    }
    HgStepLocked(t1);
    // wake the pump: a hold needs its poll / deadline, an in-flight batch its seen end
    if (v.pump_in_vk && v.pend_count) {
      v.pump_in_vk = false;
      VkSemaphoreSignalInfo kick{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
      kick.semaphore = v.kick_tl;
      kick.value = ++v.kick_seq;
      v.SignalSemaphore(v.device, &kick);
    } else if (v.pump_in_cv) {
      v.cv.notify_one();
    }
  }
  return result;
}

// ---- the pump (GtaVkGate) ----

constexpr int kHgProps = 10;  // (J2: + _wait / _q_us; B2: + _b2)
void HgReadProps(char (*out)[PROP_VALUE_MAX]) {
  static const char* const kNames[kHgProps] = {"debug.gta4.xr_hgate",        "debug.gta4.xr_hgate_us",
                                               "debug.gta4.xr_hgate_kmax",   "debug.gta4.xr_hgate_depth",
                                               "debug.gta4.xr_hgate_cap_us", "debug.gta4.xr_hgate_lead_us",
                                               "debug.gta4.xr_hgate_poll_us", "debug.gta4.xr_hgate_wait",
                                               "debug.gta4.xr_hgate_q_us",   "debug.gta4.xr_hgate_b2"};
  for (int i = 0; i < kHgProps; ++i) {
    out[i][0] = 0;
    __system_property_get(kNames[i], out[i]);
  }
  // VR menu PAIR DELIVERY: a gate latched from the menu keeps mode 2 while debug.gta4.xr_hgate stays empty (a set
  // prop wins hot); not from the menu: the prop text unchanged (menu_gate false: today)
  if (HgD().menu_gate && !out[0][0])
    std::snprintf(out[0], PROP_VALUE_MAX, "%s", quest_pair::GateHotText(out[0], true));
}

// J2 P1: the waiter (GtaVkGateW, debug.gta4.xr_hgate_wait 1). Long waits only (quest_hg::kWaiterTimeoutNs, 200 ms) on
// prog_tl >= the oldest released batch it has not seen (quest_hg::WaiterTarget; nothing to wait for / the switch off /
// the waiter off / tripped: parked in HgDev::wcv). A completion stamps every newly done g with the wake time (the
// pump's seen ends: the duration samples, the bubble) and wakes the pump (its cv, or the kick when it sits in its own
// vkWaitSemaphores). quest_hg::WaiterGuard: an error but device lost turns the waiter off for the device (sticky; the
// pump's own wait from then on) - never a trip; device lost (-4) trips. It takes HgDev::m only between waits.
void HgWaiterLoop() {
  pthread_setname_np(pthread_self(), "GtaVkGateW");
  HgDev& v = HgD();
  quest_hg::WaiterGuard guard;
  for (;;) {
    uint64_t target = 0;
    {
      std::unique_lock<std::mutex> lock(v.m);
      for (;;) {
        if (v.stop) return;
        target = quest_hg::WaiterTarget(v.cfg.wait != 0, v.waiter_off, v.tripped, v.w_seen, v.seq.signalled);
        if (target) break;
        v.waiter_in_cv = true;
        v.wcv.wait_for(lock, std::chrono::milliseconds(200));
        v.waiter_in_cv = false;
      }
    }
    VkSemaphoreWaitInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    info.semaphoreCount = 1;
    info.pSemaphores = &v.prog_tl;
    info.pValues = &target;
    const int64_t w0 = HgNow();
    const VkResult wr = v.WaitSemaphores(v.device, &info, uint64_t(quest_hg::kWaiterTimeoutNs));
    const int64_t w1 = HgNow();
    uint64_t counter = 0;
    const bool got = wr == VK_SUCCESS && v.GetCounter(v.device, v.prog_tl, &counter) == VK_SUCCESS;
    const int64_t w2 = HgNow();  // (a g above the target may have ended after w1, before the counter read)
    std::lock_guard<std::mutex> lock(v.m);
    const int act = wr == VK_SUCCESS && !got ? quest_hg::kWaiterOff : guard.Note(int32_t(wr), w1 - w0,
                                                                                 quest_hg::kWaiterTimeoutNs);
    if (wr != VK_SUCCESS && wr != VK_TIMEOUT) ++v.win.w_err;
    if (act == quest_hg::kWaiterTrip) {
      if (!v.stop && !v.tripped) {
        QLOG(ANDROID_LOG_ERROR, "XR hgate waiter: vkWaitSemaphores returned %d (device lost): trip", int(wr));
        HgTripLocked(quest_hg::kTripWait, w1);
      }
      continue;
    }
    if (act == quest_hg::kWaiterOff) {
      if (!v.waiter_off)
        QLOG(ANDROID_LOG_WARN,
             "XR hgate waiter: %s %d after %lld us (target %llu): the waiter is off for the device, the pump's own wait "
             "from now on (no trip)",
             got || wr != VK_SUCCESS ? "vkWaitSemaphores returned" : "vkGetSemaphoreCounterValue failed after",
             int(wr), (long long)((w1 - w0) / 1000), (unsigned long long)target);
      v.waiter_off = true;
      continue;
    }
    if (act != quest_hg::kWaiterOk) continue;
    // every g in (w_seen, counter]: done by w1 up to the target, by w2 above it (the counter read after the wake; fix
    // pass: w1 for all made a batch ending in between seen early); a counter value is a gated batch's g, never above
    // the reserved seq
    const uint64_t upto = std::min(counter, v.seq.seq);
    for (uint64_t g = std::max(v.w_seen + 1, upto > uint64_t(quest_hg::Pred::kN) ? upto - quest_hg::Pred::kN + 1 : 1);
         g <= upto; ++g) {
      v.w_g[g % quest_hg::Pred::kN] = g;
      v.w_ns[g % quest_hg::Pred::kN] = g <= target ? w1 : w2;
    }
    v.w_seen = std::max(v.w_seen, upto);
    ++v.win.wakes;
    if (v.pump_in_cv) {
      v.cv.notify_one();
    } else if (v.pump_in_vk) {
      v.pump_in_vk = false;
      VkSemaphoreSignalInfo kick{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
      kick.semaphore = v.kick_tl;
      kick.value = ++v.kick_seq;
      v.SignalSemaphore(v.device, &kick);
    }
  }
}

void HgPumpLoop() {
  pthread_setname_np(pthread_self(), "GtaVkGate");
  HgDev& v = HgD();
  int64_t next_props = 0, next_report = HgNow() + 5 * quest_hg::kSecNs;
  int64_t win_t0 = HgNow();  // (J2: the window's start, for the waiter's wakes per s)
  int last_refused_mode = -2;
  char props[kHgProps][PROP_VALUE_MAX];
  char line[1536];  // (J2: the 5 s line with the wait / q_us / bubble-gpu suffix)
  quest_hg::WaitGuard wait_guard;  // (probe fix) the pump's wait results
  for (;;) {
    int64_t now = HgNow();
    const bool reread = now >= next_props;
    if (reread) {
      next_props = now + quest_hg::kSecNs;
      HgReadProps(props);  // (outside the mutex)
    }
    bool report = false;
    bool report_tape = false;
    quest_hg::Window w;
    int report_mode = -1;
    uint64_t target = 0;
    int64_t timeout_ns = 0;
    bool use_cv = false;
    bool cv_poll = false;
    {
      std::unique_lock<std::mutex> lock(v.m);
      if (v.stop) break;
      now = HgNow();
      if (reread && !v.tripped) {
        int refused = 0;
        const int mode = quest_hg::HotMode(props[0], v.mode_now, &refused);
        if (refused && mode != last_refused_mode) {
          last_refused_mode = mode;
          int m = -1;
          quest_hg::ParseMode(props[0], &m);
          if (refused == quest_hg::kParseNotBuilt)
            QLOG(ANDROID_LOG_ERROR, "XR hgate refused: mode %d not built (hot; staying at mode %d)", m, v.mode_now);
          else
            QLOG(ANDROID_LOG_ERROR, "XR hgate refused: bad value '%s' (hot; staying at mode %d)", props[0], v.mode_now);
        }
        quest_hg::Cfg c = v.cfg;
        quest_hg::ParseCompanions(&c, props[1], props[2], props[3], props[4], props[5], props[6], props[7], props[8]);
        // B2: debug.gta4.xr_hgate_b2 (0x1 built; the J3 bits refused, one line per distinct text, the bits kept)
        int b2_refused = 0;
        c.b2 = quest_hg::HotB2(props[9], v.cfg.b2, &b2_refused);
        if (!b2_refused) {
          v.b2_refused[0] = 0;
        } else if (std::strcmp(v.b2_refused, props[9]) != 0) {
          std::snprintf(v.b2_refused, sizeof(v.b2_refused), "%s", props[9]);
          char why[256];
          quest_hg::FormatB2Refused(why, sizeof(why), b2_refused, props[9], v.cfg.b2);
          QLOG(ANDROID_LOG_ERROR, "%s", why);
        }
        // J2 P1: the waiter starts the first time the switch is seen on (parked while it is off; joined at the disarm)
        if (c.wait && !v.waiter_started && !v.waiter_off && !v.stop && !v.waiter.joinable()) {
          v.waiter_started = true;
          v.waiter = std::thread(HgWaiterLoop);
          QLOG(ANDROID_LOG_WARN, "XR hgate waiter: started (debug.gta4.xr_hgate_wait 1: 200 ms prog_tl waits, the pump "
                                 "waits in its cv)");
        }
        if (quest_hg::FlushOnChange(v.mode_now, mode)) {
          HgReleaseAllLocked(quest_hg::kRFlush, now);
          v.valve.Reset();
          QLOG(ANDROID_LOG_WARN, "XR hgate: mode %d -> %d (hot; pending gates flushed)", v.mode_now, mode);
          v.mode_now = mode;
          if (mode >= 0) c.mode = mode;
          // Stage B: the tape cuts in 2 / 3 / 4 only (K applies at the next frame's begin)
          if (v.tape_latched || quest_hg::ChunksForMode(mode)) {
            v.cfg = c;
            HgTapeConfigLocked();
          }
        }
        if (!quest_hg::SameCfg(c, v.cfg)) {
          v.cfg = c;
          if (v.tape_latched || quest_hg::ChunksForMode(v.mode_now)) HgTapeConfigLocked();  // (Stage B: hot)
        }
      }
      if (!v.tripped) HgStepLocked(now);
      // rule 6: the watchdog (Stage B: a trickle hold counts from the release of the batch it waits for)
      const int depth_now = quest_hg::EffectiveDepth(v.mode_now, v.cfg.depth);
      if (!v.tripped) {
        const int64_t oldest = v.pend_count ? quest_hg::HeldSince(v.pend[v.pend_head].h, depth_now, v.pred) : 0;
        const bool outstanding = v.seen_upto < v.seq.signalled;
        const int trip = quest_hg::Watchdog(now, oldest, outstanding, v.prog_change_ns);
        if (trip) HgTripLocked(trip, now);
      }
      if (now >= next_report) {
        next_report = now + 5 * quest_hg::kSecNs;
        report = true;
        w = v.win;
        w.xr2_jump = v.xr2_jump.exchange(0, std::memory_order_relaxed);
        w.xr2_opp = v.xr2_opp.exchange(0, std::memory_order_relaxed);
        w.d1_behind = v.d1_behind.exchange(0, std::memory_order_relaxed);
        w.foreign = uint32_t(v.foreign.exchange(0, std::memory_order_relaxed));
        w.wait = v.cfg.wait;  // (J2: the switches as the window ended; the counters are the window's)
        w.w_off = v.waiter_off;
        w.q_us = v.cfg.q_us;
        w.span_ns = now - win_t0;
        win_t0 = now;
        report_mode = v.tripped ? -2 : v.mode_now;
        v.win.Reset();
        report_tape = v.tape_latched;
      }
      // the wait: the oldest released unseen batch, the kick; a hold bounds it. Tripped: the cv only (the trip
      // released everything and seen_upto no longer moves, a prog_tl wait would return at once)
      const quest_hg::PumpWait pw = quest_hg::PumpWaitFor(v.tripped, v.seen_upto, v.seq.signalled, v.pend_count);
      target = pw.prog_target;
      use_cv = pw.use_cv;
      timeout_ns = 200 * quest_hg::kMs;
      if (!use_cv && v.pend_count) {
        int64_t until = v.deadline_ns == quest_hg::kNever ? timeout_ns : v.deadline_ns - now;
        if (v.poll) until = std::min<int64_t>(until, v.cfg.poll_us * quest_hg::kUs);
        until = std::min<int64_t>(until, quest_hg::HeldSince(v.pend[v.pend_head].h, depth_now, v.pred) +
                                             quest_hg::kWatchHeldNs + quest_hg::kMs - now);
        timeout_ns = std::clamp<int64_t>(until, 20 * quest_hg::kUs, timeout_ns);
      }
      // J2 P1: with the waiter running the pump waits in its cv only (the waiter notifies it on every completion)
      const bool waiter = v.cfg.wait != 0 && v.waiter_started && !v.waiter_off && !v.tripped;
      cv_poll = quest_hg::UseCvPoll(use_cv, v.vk_wait_off || waiter, timeout_ns);
      if (use_cv) {
        v.pump_in_cv = true;
        v.cv.wait_for(lock, std::chrono::milliseconds(report ? 1 : 500));
        v.pump_in_cv = false;
      } else if (cv_poll) {  // (probe fix 2) a short wait, or the driver wait off: the cv (the hook notifies it)
        v.pump_in_cv = true;
        v.cv.wait_for(lock, std::chrono::nanoseconds(quest_hg::PumpCvNs(waiter, v.vk_wait_off, timeout_ns)));
        v.pump_in_cv = false;
      } else {
        v.pump_in_vk = true;
      }
      if ((use_cv || cv_poll) && !report) continue;
    }
    if (report) {
      if (report_mode == -2) {
        QLOG(ANDROID_LOG_WARN, "XR hgate: TRIPPED (pass-through)");
      } else {
        // Stage B: the tape's census / no-cut / carry-only counters join the line (all 0 while the tape is unlatched)
        quest_hgs::TapeStats ts{};
        if (report_tape) quest_stereo::HgTapeTakeStats(&ts);
        w.census = ts.census;
        for (int i = 0; i < quest_hg::kNoCutCount; ++i) w.nocut[i] = ts.nocut[i];
        w.carry_only = ts.carry_only;
        quest_hg::FormatLine(line, sizeof(line), report_mode, w);
        char tape[320] = {};
        if (report_tape)
          std::snprintf(tape, sizeof(tape),
                        "; tape frames %u eligible %u cut %u census ok %u plan K max %u chunk max %.3f seal-query %u "
                        "aux-fail %u pass-chunked %u foreign-hold %u query-cut %u",
                        ts.frames, ts.eligible, ts.cut, ts.census_ok, ts.k_plan_max, ts.max_chunk_pm / 1000.0,
                        ts.seal_query, ts.aux_fail, v.pass_chunked.exchange(0, std::memory_order_relaxed),
                        ts.foreign_hold, ts.query_cut);
        QLOG(ANDROID_LOG_WARN, "%s; early %llu overlay %u%s", line, (unsigned long long)v.early.load(),
             v.overlay_submits.exchange(0, std::memory_order_relaxed), tape);
        // (B2, debug.gta4.xr_hgate_b2 0x1: the log-only diagnostics of the window's frames, its own line "XR hgate
        // b2: ..." right after the 5 s line - as a suffix it ran past the 1023-byte logcat line, ~1106 B)
        if (report_tape && (ts.b2 & quest_hgs::kB2BuiltBits)) [[unlikely]] {
          char b2[1024] = {};
          quest_hgs::FormatB2(b2, sizeof(b2), ts.b2, ts.d);
          QLOG(ANDROID_LOG_WARN, "%s", b2);
        }
      }
      // (the one-shot without a D0 GPU time: printed here once the first gate is 5 s old)
      const int64_t rel = v.first_release_ns.load(std::memory_order_acquire);
      // (probe fix) D0 on but that frame's GPU begin never read (D0 samples): print without it after 5 s
      if (rel && !v.first_logged.load(std::memory_order_relaxed) &&
          (!DtOn() || !v.first_token.load() || HgNow() - rel > 5'000'000'000LL) &&
          !v.first_logged.exchange(true)) {
        quest_hg::FormatFirst(line, sizeof(line), v.first_g.load(), (rel - v.first_submit_ns.load()) / 1000, -1);
        QLOG(ANDROID_LOG_WARN, "%s", line);
      }
      if (use_cv || cv_poll) continue;
    }
    // vkWaitSemaphores outside the mutex: prog_tl >= target (if any) OR kick_tl >= the next kick
    uint64_t kick_target = 0;
    {
      std::lock_guard<std::mutex> lock(v.m);
      if (v.stop || !v.pump_in_vk) continue;  // (kicked between / disarmed: decide again; the loop top sees stop)
      kick_target = v.kick_seq + 1;
    }
    VkSemaphore sems[2] = {v.kick_tl, v.prog_tl};
    uint64_t values[2] = {kick_target, target};
    VkSemaphoreWaitInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    info.flags = VK_SEMAPHORE_WAIT_ANY_BIT;
    info.semaphoreCount = target ? 2 : 1;
    info.pSemaphores = sems;
    info.pValues = values;
    const int64_t w0 = HgNow();
    const VkResult wr = v.WaitSemaphores(v.device, &info, uint64_t(timeout_ns));
    const int64_t w1 = HgNow();
    // (probe fix) each distinct non-success code once, with its wait (the driver's expired-wait code)
    if (wr != VK_SUCCESS && wr != VK_TIMEOUT) {
      static std::atomic<int32_t> logged_code{0};
      if (logged_code.exchange(int32_t(wr), std::memory_order_relaxed) != int32_t(wr))
        QLOG(ANDROID_LOG_WARN, "XR hgate pump: vkWaitSemaphores returned %d (count %u, timeout %lld us, after %lld us)",
             int(wr), info.semaphoreCount, (long long)(timeout_ns / 1000), (long long)((w1 - w0) / 1000));
    }
    std::lock_guard<std::mutex> lock(v.m);
    v.pump_in_vk = false;
    // an error return (device lost ...) is immediate: trip (sticky; the pump parks in the cv); (probe fix) a positive
    // code is an expired wait unless it keeps returning early (spin guard)
    if (int32_t(wr) < 0 && int32_t(wr) != quest_hg::kVkDeviceLost) {
      // (probe fix 2) not device lost: the driver wait is unusable here; the pump polls the cv from now on
      if (!v.vk_wait_off)
        QLOG(ANDROID_LOG_WARN, "XR hgate pump: vkWaitSemaphores error %d (timeout %lld us): cv poll every %lld us "
             "from now on", int(wr), (long long)(timeout_ns / 1000), (long long)(quest_hg::kCvPollNs / 1000));
      v.vk_wait_off = true;
    } else if (wait_guard.Note(int32_t(wr), w1 - w0, timeout_ns) && !v.stop && !v.tripped) {
      QLOG(ANDROID_LOG_ERROR, "XR hgate pump: vkWaitSemaphores result %d after %lld us (timeout %lld us): trip", int(wr),
           (long long)((w1 - w0) / 1000), (long long)(timeout_ns / 1000));
      HgTripLocked(quest_hg::kTripWait, HgNow());
    }
  }
}

// ---- install / registration / teardown ----

// DtWrapDevice (the SDK's device creation; HgOn only): the innermost wrapper of the vkQueueSubmit slot, the semaphores,
// the pump. Refused: one line, nothing installed.
void HgInstall(VkDevice device, PFN_vkQueueSubmit* queue_submit, bool d0_outer) {
  HgDev& v = HgD();
  State& s = S();
  if (!queue_submit || !*queue_submit || v.installed.load()) return;
  if (*queue_submit == HgQueueSubmitHook) {
    QLOG(ANDROID_LOG_ERROR, "XR hgate: the SDK table is wrapped already; not wrapped again");
    return;
  }
  const auto fn = [&](const char* a, const char* b) {
    PFN_vkVoidFunction f = s.vk.gdpa && s.device ? s.vk.gdpa(s.device, a) : nullptr;
    if (!f && b && s.vk.gdpa && s.device) f = s.vk.gdpa(s.device, b);
    return f;
  };
  v.CreateSemaphore = reinterpret_cast<PFN_vkCreateSemaphore>(fn("vkCreateSemaphore", nullptr));
  v.DestroySemaphore = reinterpret_cast<PFN_vkDestroySemaphore>(fn("vkDestroySemaphore", nullptr));
  v.SignalSemaphore = reinterpret_cast<PFN_vkSignalSemaphore>(fn("vkSignalSemaphore", "vkSignalSemaphoreKHR"));
  v.WaitSemaphores = reinterpret_cast<PFN_vkWaitSemaphores>(fn("vkWaitSemaphores", "vkWaitSemaphoresKHR"));
  v.GetCounter = reinterpret_cast<PFN_vkGetSemaphoreCounterValue>(
      fn("vkGetSemaphoreCounterValue", "vkGetSemaphoreCounterValueKHR"));
  int why = quest_hg::ResolveDevice(DlD().timeline_feature.load(std::memory_order_acquire),
                                    v.CreateSemaphore && v.DestroySemaphore && v.SignalSemaphore && v.WaitSemaphores &&
                                        v.GetCounter,
                                    s.device && device == s.device);
  if (!why) {
    VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    type.initialValue = 0;
    VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    info.pNext = &type;
    VkSemaphore* sems[3] = {&v.gate_tl, &v.prog_tl, &v.kick_tl};
    for (VkSemaphore* sem : sems)
      if (v.CreateSemaphore(device, &info, nullptr, sem) != VK_SUCCESS || !*sem) why = quest_hg::kRefSemaphore;
    if (why)
      for (VkSemaphore* sem : sems) {
        if (*sem) v.DestroySemaphore(device, *sem, nullptr);
        *sem = VK_NULL_HANDLE;
      }
  }
  if (why) {
    char line[192];
    quest_hg::FormatRefused(line, sizeof(line), why, v.cfg.mode, nullptr);
    QLOG(ANDROID_LOG_ERROR, "%s", line);
    return;
  }
  v.device = device;
  v.d0_outer = d0_outer;
  v.real_submit = *queue_submit;
  *queue_submit = HgQueueSubmitHook;
  {
    std::lock_guard<std::mutex> lock(v.m);
    v.seq = quest_hg::SignalSeq{};
    v.pred = quest_hg::Pred{};
    v.seen_upto = v.prog_last = 0;
    v.prog_change_ns = 0;
    v.pend_head = v.pend_count = 0;
    v.stop = v.disarmed = v.tripped = false;
    v.kick_seq = 0;
    v.tape_mode = v.tape_latched ? 0 : -2;  // (a re-created device: the tape latched stays latched, cutting nothing yet)
    v.host_ok = 0;
    v.vk_wait_off = false;
    // (J2 P1: a re-created device starts without a waiter; the old one was joined by HgDisarm)
    v.waiter_started = v.waiter_in_cv = v.waiter_off = false;
    v.w_seen = 0;
    for (int i = 0; i < quest_hg::Pred::kN; ++i) {
      v.w_g[i] = 0;
      v.w_ns[i] = 0;
    }
    v.b2_refused[0] = 0;
    v.win.Reset();
    v.valve.Reset();
  }
  v.queues.store(-1, std::memory_order_relaxed);
  v.rec_queue.store(0, std::memory_order_relaxed);
  {  // Stage B: the tape's aux pools (the recorder queue's family = the SDK graphics family) and census timestamps
    double period = 0.0;
    const auto properties = s.vk_gipa && s.vk_instance ? reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
                                                             s.vk_gipa(s.vk_instance, "vkGetPhysicalDeviceProperties"))
                                                       : nullptr;
    if (properties && s.physical) {
      VkPhysicalDeviceProperties p{};
      properties(s.physical, &p);
      period = double(p.limits.timestampPeriod);
    }
    quest_stereo::HgTapeDevice(s.family, period);
  }
  v.installed.store(true, std::memory_order_release);
  v.armed.store(true, std::memory_order_release);
  const int mode0 = v.cfg.mode;  // (before the pump starts: its first tick may rewrite v.cfg)
  v.pump = std::thread(HgPumpLoop);
  QLOG(ANDROID_LOG_WARN,
       "XR hgate installed: mode %d (%s), vkQueueSubmit wrapped innermost (D0 outer %s); recorder frames pass "
       "through until the recorder and XR-1 queues are known",
       mode0, quest_hg::ChunksForMode(mode0) ? "Stage B, tape chunks" : "Stage A, K 1",
       d0_outer ? "yes" : "no");
}

// DtRecFrameBegin (the recorder thread): the frame's logical command buffer.
void HgNoteFrame(uint64_t command_buffer) {
  HgDev& v = HgD();
  if (v.installed.load(std::memory_order_relaxed)) v.frames.Note(command_buffer);
}
// EndGuestCopy of a submitted ring copy: XR-1's VkQueue (the "queues same" check).
void HgNoteXr1Queue(uint64_t queue) {
  HgDev& v = HgD();
  if (!queue || v.xr1_queue.load(std::memory_order_relaxed)) return;
  uint64_t expected = 0;
  v.xr1_queue.compare_exchange_strong(expected, queue, std::memory_order_acq_rel);
}
// DtRecTryRead (D0 on): a recorder frame's GPU begin (mapped mono ns). The one-shot line when it is the first gate's.
void HgNoteRecGpu(uint32_t token, int64_t begin_mono) {
  HgDev& v = HgD();
  if (!token || !begin_mono || v.first_logged.load(std::memory_order_relaxed)) return;
  if (token != v.first_token.load(std::memory_order_relaxed)) return;
  const int64_t rel = v.first_release_ns.load(std::memory_order_acquire);
  if (!rel || v.first_logged.exchange(true)) return;
  char line[192];
  quest_hg::FormatFirst(line, sizeof(line), v.first_g.load(), (rel - v.first_submit_ns.load()) / 1000,
                        std::max<int64_t>(0, begin_mono - rel) / 1000);
  QLOG(ANDROID_LOG_WARN, "%s", line);
}

// BeforeDestroyDevice, before the device idle wait: every reserved gate signalled, the pump joined, the hook passes
// everything through from here on.
void HgDisarm(VkDevice device) {
  HgDev& v = HgD();
  if (!v.installed.load(std::memory_order_acquire) || device != v.device) return;
  {
    std::lock_guard<std::mutex> lock(v.m);
    v.armed.store(false, std::memory_order_release);
    v.disarmed = true;
    v.stop = true;
    if (v.tape_latched) HgTapeConfigLocked();  // (Stage B: no cuts; a frame cut already still goes plain)
    HgReleaseAllLocked(quest_hg::kRFlush, HgNow());
    if (v.pump_in_vk) {
      v.pump_in_vk = false;  // the pump's second block must not wait past this kick
      VkSemaphoreSignalInfo kick{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
      kick.semaphore = v.kick_tl;
      kick.value = ++v.kick_seq;
      v.SignalSemaphore(v.device, &kick);
    }
    v.cv.notify_all();
    v.wcv.notify_all();  // (J2 P1: the waiter, parked or back from its <= 200 ms wait, sees stop)
  }
  if (v.pump.joinable()) v.pump.join();
  if (v.waiter.joinable()) v.waiter.join();  // (after the pump: only the pump starts it)
}
// BeforeDestroyDevice, after the idle wait: the semaphores (no batch references them any more).
void HgDeviceDestroyed(VkDevice device) {
  HgDev& v = HgD();
  if (!v.installed.load(std::memory_order_acquire) || device != v.device) return;
  for (VkSemaphore* sem : {&v.gate_tl, &v.prog_tl, &v.kick_tl}) {
    if (*sem && v.DestroySemaphore) v.DestroySemaphore(device, *sem, nullptr);
    *sem = VK_NULL_HANDLE;
  }
  v.frames.Clear();
  v.xr1_queue.store(0, std::memory_order_relaxed);
  if (v.tape_latched) quest_stereo::HgTapeDeviceGone();  // (Stage B: the aux / query pools of this device)
  v.device = VK_NULL_HANDLE;
  v.installed.store(false, std::memory_order_release);  // (a re-created device is wrapped anew by its DtWrapDevice)
}
