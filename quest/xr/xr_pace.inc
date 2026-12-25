// The lockstep pacer, the part outside the XR thread's Presenter (that part: xr_pace_presenter.inc). Pure logic:
// quest/xr/xr_pace_logic.h. Included by quest_xr.cpp inside namespace quest_xr { namespace { right after xr_m29.inc
// (it uses M29MonoNs and g_m29_pace_feed from there), before InitializeXr.
//
// Switches (launch: read once in InitializeXr; empty = off):
//   debug.gta4.pace 0 off (default) / 1 AUTO / 2 lockstep;  debug.gta4.pace_point 0 camera hook (default) / 1 after
//   the title Present;  debug.gta4.pace_regrid 0 / 1 (default) / 2 count only;  debug.gta4.pace_ahead_ms (hot, 1 Hz on
//   the XR thread; empty = auto). pace >= 1 forces debug.gta4.m29_stages on (AUTO needs the M0 stage ring, auto A the
//   M0 chain); debug.gta4.xr_g3 2 refuses the pacer (B1 + lockstep is a later P1 arm).
//   debug.gta4.pace_queue (launch + hot, 1 Hz on the XR thread): gta4_native_max_queued_frames while live: empty = 1
//   (today's cap 1, the default), 0 = keep (the pacer never writes the cvar: the full title / recorder / GPU pipeline
//   under lockstep, RDR1's scheme), 1..4 = that cap.
//   Pace-rules (c): debug.gta4.pace_gate_hold (hot, 1 Hz on the XR thread, PaceGateShared::hold under the pace mutex):
//   empty / 0 = today (T + 4 ms, then a pass with the old pose); 1 = wait up to the stale limit pub + 3 T, an expired
//   hold passes no paced pose.
// Off (debug.gta4.pace unset / 0): g_pace_flags stays 0; the camera hook pays one call + one relaxed load
// (PaceReadHeadPose, then ReadHeadPose into the same return slot), TitleAfterPresent one relaxed load, FramePresented
// nothing (its pace line sits inside the existing m29_stages branch); the XR thread a member bool test per hook; no
// OpenXR / Vulkan call, no cvar write, no log line.
//
// Threads and locks: PaceS().m is a LEAF (never held with another lock; the XR thread takes it after head_mutex is
// released, the game threads hold only it while they wait, released inside pthread_cond_timedwait). g_pace_flags /
// g_pace_presents are atomics. Every wait is bounded on CLOCK_MONOTONIC (pair period + 4 ms; a pthread condvar with
// pthread_condattr_setclock(CLOCK_MONOTONIC) -- std::condition_variable::wait_for on API 28 waits on CLOCK_REALTIME,
// which an NTP step after a wake stretches) and leaving live (session state, AUTO close, Destroy, BeforeDestroyDevice)
// wakes every waiter (broadcast), so a stalled XR thread can only slow frames down (the stale rule: no publication for
// 3 pair periods = no wait at all), never hang the game.

constexpr uint32_t kPaceFlagLaunch = 1u;  // the pacer's XR session exists (feeds, presents); set in PaceSessionCreated
constexpr uint32_t kPaceFlagLive = 2u;    // the pacer is live (lockstep now): gates wait, the camera takes grid poses
constexpr uint32_t kPaceFlagPoint1 = 4u;  // debug.gta4.pace_point 1 (the gate after the title Present)
std::atomic<uint32_t> g_pace_flags{0};
std::atomic<uint64_t> g_pace_presents{0};  // guest presents (FramePresented) while the pacer runs: the orphan source

struct PaceLaunch {
  PaceConfig cfg;
  bool on = false;
};
PaceLaunch& PaceL() {
  static PaceLaunch launch;
  return launch;
}

enum PaceGateWho : int { kPaceGateUpdate = 0, kPaceGateTitle = 1 };
struct PaceShared {
  std::mutex m;  // leaf
  pthread_cond_t cond;  // CLOCK_MONOTONIC, used with m.native_handle()
  bool auto_hold = false;  // under m with g.hold
  PaceGateShared g;     // live, seq, pub_ns, gates, fuse, stats (xr_pace_logic.h)
  HeadPose pose;        // the last publication's pose (display_time = PDT + A)
  HeadPose previous, older;
  int64_t older_ns = 0, bridge_age = 0;
  int64_t previous_ns = 0;
  bool long_lead = false, fixed_origin = false, fourth = false, fourth_pair = false;
  uint32_t recoveries = 0, total_recovered = 0;
  HeadPose gate_pose[2];  // the pose of each gate's last pass (a merged call reuses it)
  PaceShared() {
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_cond_init(&cond, &attr);
    pthread_condattr_destroy(&attr);
  }
};
PaceShared& PaceS() {
  static PaceShared shared;
  return shared;
}

// InitializeXr, before M29Extensions: only parses the props (nothing is switched on here; an InitializeXr failure
// after this leaves no flag set). Returns true when the pacer is on (then m29_stages is forced on in M29Extensions);
// PaceSessionCreated sets the flags once the session exists.
// vr-sw-live item 4: row >= 0 = the SPACEWARP row a live arm reads (SwArm, mid-session); -1 = the row at launch.
bool PaceReadLaunch(int g3_mode, int row = -1) {
  if (row < 0) row = SwSaved();
  PaceLaunch& l = PaceL();
  l = PaceLaunch{};
  char mode[PROP_VALUE_MAX] = {}, point[PROP_VALUE_MAX] = {}, ahead[PROP_VALUE_MAX] = {}, regrid[PROP_VALUE_MAX] = {},
       queue[PROP_VALUE_MAX] = {};
  __system_property_get("debug.gta4.pace", mode);
  __system_property_get("debug.gta4.pace_point", point);
  __system_property_get("debug.gta4.pace_ahead_ms", ahead);
  __system_property_get("debug.gta4.pace_regrid", regrid);
  __system_property_get("debug.gta4.pace_queue", queue);
  // the VR menu's SPACEWARP (LOCK 36) row = lockstep (2) when the prop is EMPTY (a set prop wins, "0" too). C6: ON RDR1
  // (row 2) locks the same way.
  if (!mode[0] && quest_sw::RowLock(row)) {
    mode[0] = '2';
    mode[1] = 0;
    QLOG(ANDROID_LOG_WARN, "pace: VR menu SPACEWARP %s -> lockstep (debug.gta4.pace empty)", quest_sw::RowName(row));
  }
  l.cfg = PaceParse(mode, point, ahead, regrid);
  // an empty prop takes the VR menu's LOCK PREDICTION row (default 139 MS; xr_pace_logic.h PaceResolveAheadMs).
  // menu::Init runs later (Presenter::Create), so here the row is always its fallback (the fixed A);
  // PaceSessionCreated resolves the empty prop again against the saved row and logs it.
  l.cfg.ahead_ms = PaceResolveAheadMs(ahead, quest_sw::AheadMenuRow(menu::Setting("pace_ahead", kPaceAheadMenuFixed),
                                                                     SwRdr1Live()), &l.cfg.refused_ahead,
                                      &l.cfg.ahead_menu);
  l.cfg.queue = PaceParseQueue(queue, &l.cfg.refused_queue);
  if (l.cfg.refused_mode)
    QLOG(ANDROID_LOG_ERROR, "pace refused: debug.gta4.pace '%s' (0 off, 1 auto, 2 lockstep); off", mode);
  if (l.cfg.mode == kPaceOff) return false;
  if (l.cfg.refused_point) QLOG(ANDROID_LOG_ERROR, "pace: debug.gta4.pace_point '%s' -> 0 (camera hook)", point);
  if (l.cfg.refused_regrid) QLOG(ANDROID_LOG_ERROR, "pace: debug.gta4.pace_regrid '%s' -> 1", regrid);
  if (l.cfg.refused_ahead) QLOG(ANDROID_LOG_ERROR, "pace: debug.gta4.pace_ahead_ms '%s' -> auto (1..400 ms)", ahead);
  if (l.cfg.refused_queue)
    QLOG(ANDROID_LOG_ERROR, "pace: debug.gta4.pace_queue '%s' -> %d (0 keep, 1..4 cap)", queue, kPaceQueueDefault);
  if (g3_mode == 2 || g3_mode == 3) {  // G3 mode 3 (srgb) as mode 2: refused at launch (also if it falls back)
    QLOG(ANDROID_LOG_ERROR, "pace refused: xr_g3 %d; B1+lockstep is a later P1 arm (debug.gta4.pace %d -> off)",
         g3_mode, l.cfg.mode);
    l.cfg.mode = kPaceOff;
    return false;
  }
  l.on = true;
  char ahead_text[32];
  if (l.cfg.ahead_ms >= 0.0) {
    std::snprintf(ahead_text, sizeof(ahead_text), "%.1f%s", l.cfg.ahead_ms, l.cfg.ahead_menu ? " (menu)" : "");
  } else {
    std::snprintf(ahead_text, sizeof(ahead_text), "auto");
  }
  QLOG(ANDROID_LOG_WARN,
       "pace: debug.gta4.pace %d (%s) point %s ahead_ms %s regrid %d pace_queue %s; m29_stages forced on (AUTO: M0 "
       "stage ring, auto A: M0 chain)",
       l.cfg.mode, PaceModeName(l.cfg.mode), l.cfg.point ? "title" : "cam", ahead_text, l.cfg.regrid,
       PaceQueueName(l.cfg.queue));
  return true;
}

// Presenter::Create, after the session (XR thread): the launch flags and the stage feed go on now.
void PaceLaunchFlagsOn() {
  const PaceLaunch& l = PaceL();
  {
    PaceShared& p = PaceS();
    std::lock_guard<std::mutex> lock(p.m);
    p.g.regrid = l.cfg.regrid;
  }
  g_m29_pace_feed.store(true, std::memory_order_release);
  g_pace_flags.store(kPaceFlagLaunch | (l.cfg.point == kPacePointTitle ? kPaceFlagPoint1 : 0u),
                     std::memory_order_release);
}

// XR thread: a grid publication (after head_mutex is released). notifyXrViews.
uint32_t PaceNotify(const HeadPose& head, int64_t now, bool long_lead, bool fixed, bool fourth) {
  uint32_t total;
  PaceShared& p = PaceS();
  {
    std::lock_guard<std::mutex> lock(p.m);
    p.older_ns = fourth && p.fourth_pair && p.auto_hold ? p.previous_ns : 0;
    if (p.older_ns) p.older = p.previous;
    p.previous_ns = long_lead && p.long_lead && p.auto_hold ? p.g.pub_ns : 0;
    if (p.previous_ns) p.previous = p.pose;
    p.fourth_pair = fourth && p.fourth;
    p.fourth = fourth;
    p.long_lead = long_lead;
    p.fixed_origin = fixed;
    p.g.Publish(now);
    p.pose = head;
    total = p.total_recovered;
  }
  pthread_cond_broadcast(&p.cond);
  return total;
}

// XR thread (and BeforeDestroyDevice): live on / off (a new epoch: gates re-enter, stale until the first publication).
// Off wakes every waiter.
void PaceSetLive(bool on, int64_t t_pair_ns) {
  PaceShared& p = PaceS();
  {
    std::lock_guard<std::mutex> lock(p.m);
    p.previous_ns = p.older_ns = p.bridge_age = 0;
    p.fourth = p.fourth_pair = false;
    p.long_lead = false;
    p.g.SetLive(on, t_pair_ns);
  }
  if (on) {
    g_pace_flags.fetch_or(kPaceFlagLive, std::memory_order_acq_rel);
  } else {
    g_pace_flags.fetch_and(~kPaceFlagLive, std::memory_order_acq_rel);
  }
  pthread_cond_broadcast(&p.cond);
}

// round 3, N1; round 4, MINOR-3: which camera-hook gate calls are passes. Every update-thread pass is one (a wait with
// the time it waited; a late pass and a stale pass as 0), tagged with its game frame (the guest's GET_FRAME_COUNT
// word); merged calls and calls of another thread are not (the gate after the title Present is the t_gate already). A
// stale gate on a hook called twice in one frame reports twice: PgPair drops the second (dup).
// quest/m61/tests/m61_glue_sim.cpp runs this function verbatim (m61_glue_gen.py copies it from between the markers).
// Off: one relaxed load in M61PaceWait.
// -PACE-RULE-BEGIN
inline void PaceM61Pass(int who, PaceGateAction a, bool waited, int64_t wait_ns, const void* game_frame_be) {
  if (who != kPaceGateUpdate || a == kPaceGateMerged || a == kPaceGateForeign) return;
  M61PaceWait(a != kPaceGateStale && waited ? wait_ns : 0, game_frame_be);
}

// The gate (camera hook: who 0, or after the title Present: who 1). true: *out (if any) = the pose to render with.
// false: no paced pose (not live / stale / another thread): the caller reads ReadHeadPose as before. The decision and
// the pass are PaceGateShared::Begin / Finish (the same code the host simulation runs); only the wait is here.
// game_frame_be: the camera hook's guest GET_FRAME_COUNT word (only; nullptr elsewhere).
bool PaceGate(int who, HeadPose* out, const void* game_frame_be = nullptr) {
  PaceShared& p = PaceS();
  const int tid = int(gettid());
  const int64_t begin = M29MonoNs();
  std::unique_lock<std::mutex> lock(p.m);
  if (!p.g.live) return false;
  uint64_t seen = 0;
  const PaceGateAction a =
      p.g.Begin(who, begin, tid, g_pace_presents.load(std::memory_order_relaxed), &seen);
  if (a == kPaceGateStale || a == kPaceGateForeign) {
    PaceM61Pass(who, a, false, 0, game_frame_be);  // A stale update pass is a pass without a wait
    return false;
  }
  if (a == kPaceGateMerged) {
    if (out) *out = p.gate_pose[who];
    return true;
  }
  const bool waited = PaceGateShared::Waits(a);
  bool woke = false;
  if (waited) {  // the next publication, at most T + 4 ms on CLOCK_MONOTONIC
    // (pace-rules (c): debug.gta4.pace_gate_hold 1 waits up to the stale limit pub + 3 T instead; an expired hold
    // makes Finish return false: no paced pose, ReadHeadPose as for stale)
    const int64_t armed = p.g.WaitDeadlineNs(who, begin);
    const int64_t deadline = quest_sw_distance::Deadline(p.auto_hold,begin,p.g.t_pair_ns,armed,
        who==kPaceGateUpdate && p.fourth_pair && !p.fixed_origin);
    timespec ts{};
    ts.tv_sec = time_t(deadline / kPaceSecNs);
    ts.tv_nsec = long(deadline % kPaceSecNs);
    while (p.g.seq == seen && p.g.live) {
      if (pthread_cond_timedwait(&p.cond, p.m.native_handle(), &ts) == ETIMEDOUT) break;
    }
    woke = p.g.seq != seen;
  }
  const int64_t gate_end = M29MonoNs();
#if defined(__ANDROID__)
  if (who == kPaceGateUpdate && waited) quest_frame_event::gate_ns += gate_end - begin;
#endif
  // EVERY camera-hook gate pass (pace_point 0; a late pass as 0), paired with the guest Present of its game frame
  // (m61::PgPair)
  PaceM61Pass(who, a, waited, gate_end - begin, game_frame_be);
  const bool bridge = a == kPaceGateLate && who == kPaceGateUpdate && p.auto_hold &&
      p.older_ns && p.fourth_pair && !p.fixed_origin &&
      quest_sw_recover::BridgeThree(p.g.gate[who].consumed,p.g.seq,gate_end,p.g.t_pair_ns,
          p.older_ns,p.previous_ns,p.g.pub_ns,p.bridge_age,p.gate_pose[who],p.older,p.previous,p.pose);
  const bool recover = a == kPaceGateLate && who == kPaceGateUpdate && p.auto_hold &&
      quest_sw_recover::CanRecover(p.g.gate[who].consumed, p.g.seq, gate_end, p.previous_ns,
                                  p.g.pub_ns, p.g.t_pair_ns, p.gate_pose[who], p.previous, p.pose, p.fixed_origin, p.fourth_pair);
  if (!p.g.Finish(who, waited, woke, begin, gate_end, tid, g_pace_presents.load(std::memory_order_relaxed)))
    return false;
  if (who == kPaceGateUpdate) p.bridge_age = bridge ? gate_end-p.older_ns : 0;
  if (recover || bridge) {
    // Finish accounts one pass. Leave pending publications available to
    // the next game frame, with no change to the XR clock or slot order.
    p.g.gate[who].consumed = p.g.seq - (bridge ? 2 : 1);
    ++p.recoveries;
    ++p.total_recovered;
  }
  p.gate_pose[who] = bridge ? p.older : recover ? p.previous : p.pose;
  if (out) *out = p.gate_pose[who];
  // xr_dtrace.inc: the release, keyed by the pose it hands out (debug.gta4.xr_dtrace 1 only).
  if (DtOn()) [[unlikely]] DtGate(p.gate_pose[who].serial, begin, gate_end, who, int(a), waited, woke);
  return true;
}

// pace_point 1: the camera takes the latest grid pose without waiting (the gate is after the title Present).
bool PaceLatestPose(HeadPose* out) {
  PaceShared& p = PaceS();
  const int64_t now = M29MonoNs();
  std::lock_guard<std::mutex> lock(p.m);
  if (!p.g.live || p.g.pub_ns == 0 || now - p.g.pub_ns > 3 * p.g.t_pair_ns) return false;
  if (out) *out = p.pose;
  return true;
}

// FramePresented (inside its m29_stages branch; pace forces the stages on): one guest present (PaceOrphans).
inline void PaceNotePresent() {
  if (g_pace_flags.load(std::memory_order_relaxed) & kPaceFlagLaunch) [[unlikely]]
    g_pace_presents.fetch_add(1, std::memory_order_relaxed);
}

// gta4_native_max_queued_frames = the pace_queue cap while live (default 1; 0 = never written) (rexgpu-gta4-native is a
// shared plugin: through the cvar registry, as quest_menu.cpp does; the producer reads the cvar per batch). The XR
// thread after xrEndFrame / in PollEvents (not between xrBeginFrame and the head locate), a session exit in Destroy,
// and BeforeDestroyDevice after the join only.
struct PaceQueueState {
  int cap = 0;       // the value the pacer holds now (0: none; the cvar is the game's)
  int rejected = 0;  // A cap the registry refused (not retried every frame until the wanted cap changes)
  std::string prev;  // the value found when the pacer took the cvar
};
PaceQueueState& PaceQ() {
  static PaceQueueState q;
  return q;
}
constexpr const char* kPaceQueueCvar = "gta4_native_max_queued_frames";
// want: PaceQueueWant (0 = release: restore the value found; 1..4 = hold that cap). A change 1 -> 3 while held keeps
// the value found first.
void PaceQueueCap(int want) {
  PaceQueueState& q = PaceQ();
  if (want == q.cap) return;
  if (want > 0) {
    if (want == q.rejected) return;
    const bool had = q.cap > 0;
    if (!had) q.prev = rex::cvar::GetFlagByName(kPaceQueueCvar);
    char value[8];
    std::snprintf(value, sizeof(value), "%d", want);
    const bool ok = rex::cvar::SetFlagByName(kPaceQueueCvar, value);
    QLOG(ANDROID_LOG_WARN, "pace queue cap: %s %d (was '%s'%s)%s", kPaceQueueCvar, want, q.prev.c_str(),
         had ? ", held" : "", ok ? "" : " REJECTED");
    if (ok) {
      q.cap = want;
      q.rejected = 0;
    } else {
      q.rejected = want;
    }
    return;
  }
  q.rejected = 0;
  if (q.cap > 0) {
    const std::string value = q.prev.empty() ? std::string("2") : q.prev;
    const bool ok = rex::cvar::SetFlagByName(kPaceQueueCvar, value);
    QLOG(ANDROID_LOG_WARN, "pace queue cap off: %s %s%s", kPaceQueueCvar, value.c_str(), ok ? "" : " REJECTED");
    q.cap = 0;
  }
}

// BeforeDestroyDevice (after the XR thread joined): nothing stays live, the cvar is restored.
void PaceShutdown() {
  if (!(g_pace_flags.load(std::memory_order_relaxed) & kPaceFlagLaunch)) return;
  PaceSetLive(false, 0);
  PaceQueueCap(0);
}

// kgsl busy % (the same node as quest_menu.cpp's FPS panel; the kernel updates it about once a second). -1: none.
int PaceReadBusyPercent() {
  FILE* f = std::fopen("/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage", "r");
  if (!f) return -1;
  int v = -1;
  if (std::fscanf(f, "%d", &v) != 1) v = -1;
  std::fclose(f);
  return v;
}
