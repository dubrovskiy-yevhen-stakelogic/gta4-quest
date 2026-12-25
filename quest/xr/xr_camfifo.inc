// The camera FIFO that binds a presented frame to the camera (view inverse, P, the head pose the title read for it) it
// was rendered with, instead of "the last FrameCamera call before FramePresented wins". Included by quest_xr.cpp inside
// namespace quest_xr { namespace { after xr_census.inc (it reuses the census' per-call guest counter); pure logic
// xr_camfifo_logic.h (host tests quest/xr/tests/xr_camfifo_tests.cpp, the reasoning in its header).
//
//   debug.gta4.xr_cam_fifo (launch): 0 / unset = HEAD (one relaxed load in FrameCamera, FramePresented, FrameProjection,
//     CensusOn, CensusCameraFrame; nothing created, nothing logged).
//     1 = P2's record of a frame (xr_appsw.inc AppswNotePresented) is the FIFO entry: vi, P and the entry's pose, one
//         camera call (P2's `pending` / camq are not used). The base timewarp pose stays last-wins (an isolating arm:
//         the layer pose then differs from the record's - the target is 2).
//     2 = 1 + the base pose of the frame (FramePresented's presented.pose -> TagGuestImage -> the projection layer's
//         pose, pose age, pose_lead, stamps) is the FIFO entry's pose (quest_camfifo::ChooseBasePose); an unpaired
//         camera keeps the latest commit AT ITS CAMERA CALL (EntryPose; also P2's record in mode 1); an empty FIFO
//         falls back to the latest commit at Present as today.
//   debug.gta4.xr_cam_fifo_lead (launch, 1..3, default 1): max_lead of the ord rule (stale heads are dropped).
//   debug.gta4.xr_cam_fifo_spin_us (launch, 0..20000, default 0; any mode, also 0 = the HEAD positive control): the
//     render thread sleeps this long right before FramePresented (Present later -> more camera lead: HEAD's rc must
//     fail, F1's must not).
// Threads / locks: Camera (title main thread, FrameCamera), Present (render thread, FramePresented) and Proj (title,
// FrameProjection) under State::pair_mutex; the XR thread copies the window counters under it (as it does elsewhere).
// AppswS().m (leaf) is taken under it for a late P only.
// Lines: at launch "cam fifo launch: ..." (only with a prop set); every ~5 s (Run, next to the census) "cam fifo:
// presents .. popped .. empty .. stale .. overflow .. reentry .. same_frame .. nosf .. ambig .. unpaired ..; proj ..
// late_proj .. late_patched .. late_lost .. orphan_proj .. proj_stale .. noproj ..; depth 0:.. 1:.. 2+:.. max ..; bound
// fifo .. fifo_m16 .. last .. m16 .. none ..; spins ..; last mode .. lead .. spin_us .." (counters per window; the
// "; last" tail = settings, not summed by p2_report.py) and "cam fifo OVERFLOW: ..." when the bounded queue dropped a
// camera. proj_stale: a P whose FrameCamera seq was older than kProjMaxNs - an orphan, also counted in orphan_proj.

std::atomic<int> g_cam_fifo{0};             // debug.gta4.xr_cam_fifo (launch): kModeOff / kModeP2 / kModeBase
std::atomic<uint32_t> g_cam_fifo_spin_us{0};  // debug.gta4.xr_cam_fifo_spin_us (launch; positive control)
thread_local uint32_t t_cam_seq = 0;        // FrameCamera -> FrameProjection (same title thread, same hook call)
thread_local int64_t t_cam_ns = 0;          // when t_cam_seq was set (quest_camfifo::ProjSeqOf)
thread_local uint32_t t_act_seq = 0;        // CamFifoNoteCamera -> FrameActors (xr_appsw_actors.inc)
thread_local int64_t t_act_ns = 0;

struct CamFifoShared {
  quest_camfifo::CamFifo<HeadPose> fifo;  // under State::pair_mutex
  quest_camfifo::Pop<HeadPose> last;      // the last Present's pop (FramePresented -> AppswNotePresented, same lock)
  uint64_t last_id = 0;                   // its present id (a late P completes that record)
  int lead = 1;
  // window: where the base pose of each Present came from
  uint32_t bound_fifo = 0, bound_fifo_m16 = 0, bound_last = 0, bound_m16 = 0, bound_none = 0, spins = 0;
  uint32_t late_patched = 0, late_lost = 0;  // late P: the presented record completed / not found
  uint32_t proj_stale = 0;                   // a P whose camera seq was too old (another hook call's): an orphan
};
bool CamFifoOn() { return g_cam_fifo.load(std::memory_order_relaxed) != 0; }  // (xr_appsw.inc AppswNoteView)
CamFifoShared& CamFifoS() {
  static CamFifoShared shared;
  return shared;
}

// InitializeXr (after CensusReadLaunch): the props; nothing is logged with all of them unset.
void CamFifoReadLaunch() {
  char v[PROP_VALUE_MAX] = {}, lead[PROP_VALUE_MAX] = {}, spin[PROP_VALUE_MAX] = {};
  __system_property_get("debug.gta4.xr_cam_fifo", v);
  __system_property_get("debug.gta4.xr_cam_fifo_lead", lead);
  __system_property_get("debug.gta4.xr_cam_fifo_spin_us", spin);
  char* end = nullptr;
  // Mode 2 (FIFO camera + base pose) is the default; 0 = off.
  long mode = v[0] ? std::strtol(v, &end, 10) : quest_camfifo::kModeBase;
  if (v[0] && (!end || *end || mode < quest_camfifo::kModeOff || mode > quest_camfifo::kModeBase)) {
    QLOG(ANDROID_LOG_ERROR, "cam fifo: debug.gta4.xr_cam_fifo '%s' refused (0, 1 or 2): off", v);
    mode = 0;
  }
  long max_lead = lead[0] ? std::strtol(lead, &end, 10) : 1;
  if (lead[0] && (!end || *end || max_lead < quest_camfifo::kMaxLeadMin || max_lead > quest_camfifo::kMaxLeadMax)) {
    QLOG(ANDROID_LOG_ERROR, "cam fifo: debug.gta4.xr_cam_fifo_lead '%s' refused (1..3): 1", lead);
    max_lead = 1;
  }
  long spin_us = spin[0] ? std::strtol(spin, &end, 10) : 0;
  if (spin[0] && (!end || *end || spin_us < 0 || spin_us > 20000)) {
    QLOG(ANDROID_LOG_ERROR, "cam fifo: debug.gta4.xr_cam_fifo_spin_us '%s' refused (0..20000): 0", spin);
    spin_us = 0;
  }
  {
    std::lock_guard<std::mutex> lock(S().pair_mutex);
    CamFifoShared& f = CamFifoS();
    f.fifo.Reset(int(max_lead));
    f.last = quest_camfifo::Pop<HeadPose>{};
    f.last_id = 0;
    f.lead = f.fifo.max_lead;
    f.bound_fifo = f.bound_fifo_m16 = f.bound_last = f.bound_m16 = f.bound_none = f.spins = 0;
    f.late_patched = f.late_lost = f.proj_stale = 0;
  }
  g_cam_fifo.store(int(mode), std::memory_order_relaxed);
  g_cam_fifo_spin_us.store(uint32_t(spin_us), std::memory_order_relaxed);
  if (!mode && !spin_us) return;
  QLOG(ANDROID_LOG_WARN,
       "cam fifo launch: debug.gta4.xr_cam_fifo %ld (%s) lead %ld spin_us %ld (queue %d; the k-th camera call -> the "
       "k-th Present, stale heads by the ord rule, re-entries apart%s)",
       mode,
       mode == quest_camfifo::kModeBase ? "P2 record + base timewarp pose"
       : mode == quest_camfifo::kModeP2 ? "P2 record only; base pose last-wins"
                                        : "off: spin control only",
       max_lead, spin_us, quest_camfifo::CamFifo<HeadPose>::kCap,
       (mode && AppswL().cfg.camq) ? "; debug.gta4.xr_appsw_camq ignored" : "");
}

// ---- title thread: FrameCamera, after the census (pair_mutex held). The guest counter of this call: the census
// consumed it when D1 / D3 is on (its copy t_census_sf_last*), else it is taken here. latest_commit: the commit at
// this call (nullptr: none yet) - an unpaired camera's pose (EntryPose). ----
void CamFifoNoteCamera(const float view_inverse[16], const HeadPose& frame_pose, const HeadPose* latest_commit) {
  bool sf_valid;
  uint32_t sf, census_seq = 0;
  if (g_census.load(std::memory_order_relaxed)) {
    sf_valid = t_census_sf_last_valid;
    sf = t_census_sf_last;
    census_seq = t_census_seq;
  } else {
    sf_valid = t_census_sf_valid;
    sf = t_census_sf;
    t_census_sf_valid = false;
  }
  const int64_t now = M29MonoNs();
  const quest_camfifo::CameraResult r =
      CamFifoS().fifo.Camera(view_inverse, quest_camfifo::EntryPose(frame_pose, latest_commit), frame_pose.valid,
                             sf_valid, sf, now, census_seq);
  t_cam_seq = r.seq;
  t_cam_ns = now;
  t_act_seq = r.seq;  // FrameActors of this hook call (FrameProjection consumes t_cam_seq)
  t_act_ns = now;
}

// ---- render thread: FramePresented (pair_mutex held): this frame's camera (have false: none) ----
const quest_camfifo::Pop<HeadPose>* CamFifoNotePresented(uint64_t present_id) {
  CamFifoShared& f = CamFifoS();
  f.last = f.fifo.Present();
  f.last_id = present_id;
  return &f.last;
}
// The base pose's source of this Present (pair_mutex held; quest_camfifo::ChooseBasePose). bound: the pose is valid.
void CamFifoNoteBound(quest_camfifo::BaseSrc src, bool bound) {
  CamFifoShared& f = CamFifoS();
  switch (src) {
    case quest_camfifo::BaseSrc::kFifo: ++f.bound_fifo; break;
    case quest_camfifo::BaseSrc::kFifoM16: ++f.bound_fifo_m16; break;
    case quest_camfifo::BaseSrc::kLast: ++f.bound_last; break;
    case quest_camfifo::BaseSrc::kM16: ++(bound ? f.bound_m16 : f.bound_none); break;
    case quest_camfifo::BaseSrc::kNone: ++f.bound_none; break;
  }
}
// Render thread, right before FramePresented takes pair_mutex (debug.gta4.xr_cam_fifo_spin_us > 0 only).
void CamFifoSpin(uint32_t us) {
  std::this_thread::sleep_for(std::chrono::microseconds(us));
  std::lock_guard<std::mutex> lock(S().pair_mutex);
  ++CamFifoS().spins;
}

// ---- title thread: FrameProjection with P2 live (xr_appsw_exports.inc) ----
void AppswLateProjection(uint64_t present_id, uint32_t cam_seq, const float P[16], bool* patched);  // xr_appsw.inc
void CamFifoNoteProjection(const float projection[16]) {
  bool stale = false;  // a seq left by another hook call (its P failed to load) is not this P's camera
  const uint32_t seq = quest_camfifo::ProjSeqOf(t_cam_seq, t_cam_ns, M29MonoNs(), &stale);
  t_cam_seq = 0;  // (a P of a later call without its FrameCamera is an orphan, never this camera's)
  std::lock_guard<std::mutex> lock(S().pair_mutex);
  CamFifoShared& f = CamFifoS();
  if (stale) ++f.proj_stale;
  if (f.fifo.Proj(seq, projection) == quest_camfifo::ProjAt::kLate) {
    bool patched = false;
    AppswLateProjection(f.last_id, seq, projection, &patched);  // AppswS().m: a leaf under pair_mutex
    ++(patched ? f.late_patched : f.late_lost);
  }
}

// ---- XR thread: the 5 s line (Run, next to CensusReport). Copied and reset under pair_mutex, logged after it. ----
void CamFifoReport() {
  const int mode = g_cam_fifo.load(std::memory_order_relaxed);
  const uint32_t spin_us = g_cam_fifo_spin_us.load(std::memory_order_relaxed);
  if (!mode && !spin_us) [[likely]] return;
  quest_camfifo::Counters c;
  uint32_t bf, bfm, bl, bm, bn, spins, lp, ll, ps;
  int n, lead;
  {
    std::lock_guard<std::mutex> lock(S().pair_mutex);
    CamFifoShared& f = CamFifoS();
    c = f.fifo.c;
    n = f.fifo.n;
    lead = f.lead;
    bf = f.bound_fifo, bfm = f.bound_fifo_m16, bl = f.bound_last, bm = f.bound_m16, bn = f.bound_none;
    spins = f.spins, lp = f.late_patched, ll = f.late_lost, ps = f.proj_stale;
    f.fifo.ResetWindow();
    f.bound_fifo = f.bound_fifo_m16 = f.bound_last = f.bound_m16 = f.bound_none = f.spins = 0;
    f.late_patched = f.late_lost = f.proj_stale = 0;
  }
  char text[1000];
  std::snprintf(text, sizeof(text),
                "cam fifo: presents %u popped %u empty %u stale %u overflow %u reentry %u same_frame %u nosf %u "
                "ambig %u unpaired %u; proj %u late_proj %u late_patched %u late_lost %u orphan_proj %u proj_stale %u "
                "noproj %u; depth 0:%u 1:%u 2+:%u max %u; bound fifo %u fifo_m16 %u last %u m16 %u none %u; spins %u; "
                "last mode %d lead %d spin_us %u queue %d",
                c.presents, c.popped, c.empty, c.stale, c.overflow, c.reentry, c.same_frame, c.nosf, c.ambig,
                c.unpaired, c.proj, c.late_proj, lp, ll, c.orphan_proj, ps, c.noproj, c.depth[0], c.depth[1],
                c.depth[2], c.depth_max, bf, bfm, bl, bm, bn, spins, mode, lead, spin_us, n);
  QLOG(ANDROID_LOG_WARN, "%s", text);
  if (c.overflow)
    QLOG(ANDROID_LOG_ERROR,
         "cam fifo OVERFLOW: %u camera calls dropped (the oldest; queue %d full without Presents - a title rendering "
         "scenes it never presents, or a stalled render thread)",
         c.overflow, quest_camfifo::CamFifo<HeadPose>::kCap);
}
