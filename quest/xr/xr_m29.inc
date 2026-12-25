// The measurements and the AppSW probe, the part outside the XR thread's Presenter (that part:
// xr_m29_presenter.inc). Pure logic: quest/xr/xr_m29_logic.h. Included by quest_xr.cpp inside namespace quest_xr {
// namespace { (after XrLoad, before InitializeXr). MEASUREMENT / PROBE ONLY, every switch off by default (empty
// props):
//   * debug.gta4.m29_stages 1 (launch): M0 stage ring (update = CommitCamera, title = its captured Present, recorder
//     = RecordNativeFrame, via ThreadRole) and M0 latency (a record per published pose: t_locate -> camera ->
//     FrameCamera -> FramePresented -> TagGuestImage -> XR-1 submit -> XR-1 fence -> latch -> PDT of the first show,
//     CLOCK_MONOTONIC; XrTime via xrConvertTimeToTimespecTimeKHR when XR_KHR_convert_timespec_time is offered, else
//     XrTime is taken as CLOCK_MONOTONIC and the line says conv=assumed);
//   * debug.gta4.xr_perfmetrics 1 (launch): XR_META_performance_metrics, polled at 1 Hz on the XR thread;
//   * debug.gta4.xr_appsw 1 (+ _skip / _topo / _warpsets, launch; _skip re-read at 1 Hz): XR_FB_space_warp with zero
//     motion vectors and far depth (the P0 arms a1..a7, s2).
// Each extension is requested only when its switch is on AND the runtime offers it; otherwise the switch is refused
// with a log line and that part stays off. All props unset: InitializeXr requests exactly today's extensions, no log
// line, no OpenXR / Vulkan call of the earlier version runs, and the hooks cost one relaxed atomic load (or a member test).
// Lock order: M29S().mutex is a leaf (taken under head_mutex, pair_mutex and ring_mutex; never takes another lock).
// Logs (logcat GTA4XR, every ~5 s from the XR thread's report):
//   m29 stage <update|title|recorder>: interval n= p50= p90= p99= max=; cpu ...; busy ...; gaps G thread_changes T
//     merged M (marks < 3 ms after the last one: the same frame; update only in practice)
//   m29 present hist <=13.9:.. ... (title interval histogram)
//   m29 lat shown=N unknown=U conv=<khr|assumed> offset_ms=..: total n= p50= p90= p99= max=; loc>pdt_pub ...; ...
//   m29 wait>pdt n= p50= ... (per XR frame: PDT - xrWaitFrame return); xr_wait_interval ...
//   appsw delta (game camera per frame) dp_m n= p50= p90= p99=; da_deg ...; ddp_m ...; dda_deg ...
//   perf: app_gpu mean .. p50 .. max .. n ..; comp_gpu ...; mtp ...; sw_mode last ..; ...
//   + the "; appsw ..." tail of "XR present" (xr_m29_presenter.inc)

static_assert(kM29FmtD16 == int64_t(VK_FORMAT_D16_UNORM) && kM29FmtX8D24 == int64_t(VK_FORMAT_X8_D24_UNORM_PACK32) &&
              kM29FmtD32F == int64_t(VK_FORMAT_D32_SFLOAT) && kM29FmtD24S8 == int64_t(VK_FORMAT_D24_UNORM_S8_UINT) &&
              kM29FmtD32FS8 == int64_t(VK_FORMAT_D32_SFLOAT_S8_UINT) &&
              kM29FmtRgba16F == int64_t(VK_FORMAT_R16G16B16A16_SFLOAT));
static_assert(kM29PerfAnyValid == XR_PERFORMANCE_METRICS_COUNTER_ANY_VALUE_VALID_BIT_META &&
              kM29PerfUintValid == XR_PERFORMANCE_METRICS_COUNTER_UINT_VALUE_VALID_BIT_META &&
              kM29PerfFloatValid == XR_PERFORMANCE_METRICS_COUNTER_FLOAT_VALUE_VALID_BIT_META);

constexpr const char* kM29ConvertExtension = "XR_KHR_convert_timespec_time";  // (needs XR_USE_TIMESPEC in the header)
typedef XrResult(XRAPI_PTR* M29PfnConvertTimeToTimespec)(XrInstance instance, XrTime time, struct timespec* out);

// Launch switches (InitializeXr, before the instance; read by every thread after that).
struct M29Launch {
  bool stages = false;    // debug.gta4.m29_stages 1
  bool perf = false;      // debug.gta4.xr_perfmetrics 1 and XR_META_performance_metrics enabled
  bool convert = false;   // XR_KHR_convert_timespec_time enabled (with stages)
  M29AppswConfig appsw;   // mode 1 only with XR_FB_space_warp enabled
  int g3_mode = 0, g3_targets = 0;
  // vr-sw-live item 3 (xr_sw_state_logic.h): debug.gta4.xr_appsw was set at launch / XR_FB_space_warp was wanted and
  // not offered (the SPACEWARP row's " - PROP" / " - UNSUPPORTED").
  bool sw_prop = false, sw_unsupported = false;
  // vr-sw-live item 4 (xr_sw_live_logic.h): the row governs AppSW LIVE - debug.gta4.xr_appsw and debug.gta4.pace both
  // EMPTY, xr_g3 not 2 / 3, XR_FB_space_warp offered (then it is enabled whatever the row, as RDR1
  // engine/GameXr.cpp:5652-5653). sw_cfg: the P2 config a live arm (row OFF at launch, ON later) takes - mode 2 with
  // the debug.gta4.xr_appsw_* props as at launch.
  bool sw_controlled = false;
  M29AppswConfig sw_cfg;
  bool Any() const { return stages || perf || appsw.mode != 0; }
};
M29Launch& M29L() {
  static M29Launch launch;
  return launch;
}
std::atomic<bool> g_m29_stages{false};  // the stage / latency hooks' gate (relaxed)
std::atomic<bool> g_m29_camera{false};  // FrameCamera's camera-delta gate: stages or AppSW (relaxed)
// xr_pace.inc: the stage marks also feed the AUTO gate's per-frame stage costs (debug.gta4.pace >= 1, which forces the
// stages on). Set once in InitializeXr.
std::atomic<bool> g_m29_pace_feed{false};

int64_t M29MonoNs() {
  timespec ts{};
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return int64_t(ts.tv_sec) * 1000000000 + ts.tv_nsec;
}
int64_t M29ThreadCpuNs() {
  timespec ts{};
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
  return int64_t(ts.tv_sec) * 1000000000 + ts.tv_nsec;
}

// InitializeXr, after the G3 block: reads the launch props and adds the extensions they need (only those the
// runtime offers). `supported` is InitializeXr's lambda.
// force_stages: debug.gta4.pace >= 1 (P1a, xr_pace.inc) needs the stage ring and the latency chain.
template <typename Supported>
void M29Extensions(const Supported& supported, std::vector<const char*>& enabled, int g3_mode, int g3_targets,
                   bool force_stages = false) {
  M29Launch& l = M29L();
  l = M29Launch{};
  l.g3_mode = g3_mode;
  l.g3_targets = g3_targets;
  char stages[PROP_VALUE_MAX] = {}, perf[PROP_VALUE_MAX] = {}, mode[PROP_VALUE_MAX] = {}, skip[PROP_VALUE_MAX] = {},
       topo[PROP_VALUE_MAX] = {}, sets[PROP_VALUE_MAX] = {};
  __system_property_get("debug.gta4.m29_stages", stages);
  __system_property_get("debug.gta4.xr_perfmetrics", perf);
  __system_property_get("debug.gta4.xr_appsw", mode);
  __system_property_get("debug.gta4.xr_appsw_skip", skip);
  __system_property_get("debug.gta4.xr_appsw_topo", topo);
  __system_property_get("debug.gta4.xr_appsw_warpsets", sets);
  // the VR menu's SPACEWARP (LOCK 36) row = P2 (2) when the prop is EMPTY (a set prop wins, "0" too); not under xr_g3
  // 2 / 3, where PaceReadLaunch refuses the lock (AppSW without the lock is not a mode).
  l.sw_prop = mode[0] != 0;  // (vr-sw-live item 3: before the row fills it)
  char pace[PROP_VALUE_MAX] = {};
  __system_property_get("debug.gta4.pace", pace);
  l.sw_controlled = !mode[0] && !pace[0] && g3_mode != 2 && g3_mode != 3;  // (+ the extension, checked below)
  if (!mode[0] && g3_mode != 2 && g3_mode != 3 && quest_sw::RowLock(SwSaved())) {  // (C6: ON and ON RDR1)
    mode[0] = '2';
    mode[1] = 0;
    QLOG(ANDROID_LOG_WARN, "appsw: VR menu SPACEWARP %s -> P2 (debug.gta4.xr_appsw empty)", quest_sw::RowName(SwSaved()));
  }
  l.stages = stages[0] == '1' || force_stages;
  l.perf = perf[0] == '1';
  l.appsw = M29AppswParse(mode, skip, topo, sets);
  if (l.appsw.refused_mode)
    QLOG(ANDROID_LOG_ERROR, "appsw: debug.gta4.xr_appsw '%s' -> %d (1 probe, 2 P2; P3 not implemented)", mode,
         l.appsw.mode);
  if (l.appsw.mode) {
    const int topo_wanted = l.appsw.topo, sets_wanted = l.appsw.warpsets, mode_wanted = l.appsw.mode;
    l.appsw = M29AppswResolve(l.appsw, g3_mode);
    // Mode 2 is refused to the probe under G3 mode 2; only topo 0 and one set under P2.
    if (mode_wanted == 2 && l.appsw.mode != 2)
      QLOG(ANDROID_LOG_ERROR, "appsw p2 refused: debug.gta4.xr_g3 %d (P2 needs the copy path); mode 1 probe", g3_mode);
    if (l.appsw.mode == 2 && (topo_wanted != 0 || sets_wanted != 1))
      QLOG(ANDROID_LOG_ERROR, "appsw p2: xr_appsw_topo %d / warpsets %d refused -> topo 0, one set", topo_wanted,
           sets_wanted);
    else if (l.appsw.topo != topo_wanted)
      QLOG(ANDROID_LOG_ERROR, "appsw: xr_appsw_topo %d needs debug.gta4.xr_g3 0 (colour per eye = copy path); topo %d",
           topo_wanted, l.appsw.topo);
    // vr-sw-live item 2 (xr_sw_menu_logic.h RowSkip): ON and ON RDR1 = FRAME_SKIP on repeats (RDR1 XrHarness.cpp skip
    // policy 1, its default) while xr_appsw_skip is empty
    {
      const int skip = quest_sw::RowSkip(SwSaved(), l.appsw.mode, l.appsw.skip_set, l.appsw.skip);
      if (skip != l.appsw.skip) {
        l.appsw.skip = skip;
        QLOG(ANDROID_LOG_WARN, "appsw: VR menu SPACEWARP %s -> skip %d (FRAME_SKIP on repeats, RDR1 policy 1; "
             "debug.gta4.xr_appsw_skip empty)", quest_sw::RowName(SwSaved()), l.appsw.skip);
      }
    }
    if (supported(XR_FB_SPACE_WARP_EXTENSION_NAME)) {
      enabled.push_back(XR_FB_SPACE_WARP_EXTENSION_NAME);
      QLOG(ANDROID_LOG_WARN, "appsw ext 1: %s enabled, arm %s (skip %d topo %d warpsets %d; g3 %d targets %d)",
           XR_FB_SPACE_WARP_EXTENSION_NAME, M29ArmName(l.appsw, g3_mode, g3_targets), l.appsw.skip, l.appsw.topo,
           l.appsw.warpsets, g3_mode, g3_targets);
    } else {
      QLOG(ANDROID_LOG_ERROR, "appsw ext 0: %s not offered by the runtime; debug.gta4.xr_appsw refused (off)",
           XR_FB_SPACE_WARP_EXTENSION_NAME);
      l.appsw.mode = 0;
      l.sw_unsupported = true;
    }
  }
  // vr-sw-live item 4: the row governs -> XR_FB_space_warp enabled whatever the row (RDR1 GameXr.cpp:5652-5653), so the
  // row can arm AppSW later in the session (xr_sw_live_presenter.inc SwArm); nothing else is set up for a row OFF.
  if (l.sw_controlled) {
    if (!supported(XR_FB_SPACE_WARP_EXTENSION_NAME)) {
      l.sw_controlled = false;
      l.sw_unsupported = true;
      QLOG(ANDROID_LOG_ERROR, "sw live: %s not offered by the runtime; the SPACEWARP row reads UNSUPPORTED when ON",
           XR_FB_SPACE_WARP_EXTENSION_NAME);
    } else {
      if (l.appsw.mode == 0) enabled.push_back(XR_FB_SPACE_WARP_EXTENSION_NAME);  // (row ON: pushed above)
      l.sw_cfg = M29AppswResolve(M29AppswParse("2", skip, topo, sets), g3_mode);
      QLOG(ANDROID_LOG_WARN, "sw live: the VR menu SPACEWARP row governs AppSW live (row %s at launch; %s enabled)",
           quest_sw::RowName(SwSaved()), XR_FB_SPACE_WARP_EXTENSION_NAME);
    }
  } else if (mode[0] || pace[0]) {
    QLOG(ANDROID_LOG_WARN, "sw live: debug.gta4.xr_appsw '%s' / debug.gta4.pace '%s' set: the props govern AppSW, the "
         "SPACEWARP row does nothing this session (PROP)", mode, pace);
  }
  if (l.perf) {
    if (supported(XR_META_PERFORMANCE_METRICS_EXTENSION_NAME)) {
      enabled.push_back(XR_META_PERFORMANCE_METRICS_EXTENSION_NAME);
      QLOG(ANDROID_LOG_WARN, "perf: %s enabled (debug.gta4.xr_perfmetrics 1)", XR_META_PERFORMANCE_METRICS_EXTENSION_NAME);
    } else {
      QLOG(ANDROID_LOG_ERROR, "perf: %s not offered by the runtime; debug.gta4.xr_perfmetrics refused (off)",
           XR_META_PERFORMANCE_METRICS_EXTENSION_NAME);
      l.perf = false;
    }
  }
  // (vr-sw-live item 4: also when the row governs - a live arm turns the stage ring on mid-session; the conversion
  // extension adds no per-frame work, M29Convert runs only with the stages on)
  if (l.stages || l.sw_controlled) {
    l.convert = supported(kM29ConvertExtension);
    if (l.convert) enabled.push_back(kM29ConvertExtension);
    if (l.stages)
      QLOG(ANDROID_LOG_WARN, "m29: debug.gta4.m29_stages 1 (stage ring + latency); %s %s", kM29ConvertExtension,
           l.convert ? "enabled" : "not offered: XrTime taken as CLOCK_MONOTONIC (conv=assumed)");
  }
  g_m29_stages.store(l.stages, std::memory_order_release);
  g_m29_camera.store(l.stages || l.appsw.mode != 0, std::memory_order_release);
}

// XR thread only: xrConvertTimeToTimespecTimeKHR (loaded at the first use; nullptr without the extension).
M29PfnConvertTimeToTimespec M29Convert() {
  static int state = 0;  // 0 not loaded, 1 loaded, -1 unavailable
  static M29PfnConvertTimeToTimespec fn = nullptr;
  if (state == 0) {
    state = -1;
    if (M29L().convert && XrLoad("xrConvertTimeToTimespecTimeKHR", fn) && fn) state = 1;
  }
  return state > 0 ? fn : nullptr;
}

struct M29Shared {
  std::mutex mutex;  // leaf
  M29StageTrack stage[kM29StageCount];
  M29Hist present_hist;
  M29PoseRing ring;
  M29Window seg[kM29SegCount];
  uint32_t shown = 0, unknown = 0;
  // appsw delta: the game camera per frame (FrameCamera), 4.3 / 6.1 "GTA4XR appsw delta"
  bool cam_have = false, cam_have_dp = false;
  float cam_prev[16] = {};
  double cam_prev_dp[3] = {}, cam_prev_da = 0.0;
  M29Window cam_dp, cam_da, cam_ddp, cam_dda;
  // P1a AUTO (g_m29_pace_feed): per-frame stage cost (ms, the thread's CPU over the frame; the recorder
  // max(CPU, busy)), read by the XR thread every 250 ms.
  PaceStageFeed pace_feed[kM29StageCount];
  double pace_rec_busy_ms = 0.0;  // the recorder's busy of its current frame (M29StageEnd)
};
M29Shared& M29S() {
  static M29Shared shared;
  return shared;
}

// ---- hooks (each one behind g_m29_stages; the caller tests it) ----

// ThreadRole: the title's captured Present and the recorder's RecordNativeFrame start a frame of their stage.
void M29RoleMark(const char* role) {
  const int stage = std::strcmp(role, "title") == 0 ? kM29StageTitle
                    : std::strcmp(role, "recorder") == 0 ? kM29StageRecorder
                                                         : -1;
  if (stage < 0) return;
  const int64_t wall = M29MonoNs(), cpu = M29ThreadCpuNs();
  const int tid = int(gettid());
  M29Shared& m = M29S();
  std::lock_guard<std::mutex> lock(m.mutex);
  M29StageTrack& t = m.stage[stage];
  if (stage == kM29StageTitle && t.last_wall && t.tid == tid && wall > t.last_wall)
    m.present_hist.Add(double(wall - t.last_wall) * 1e-6);
  // The finished frame's cost (same guards as the track's samples), before Mark moves the track on.
  if (g_m29_pace_feed.load(std::memory_order_relaxed) && t.last_wall && t.tid == tid && wall > t.last_wall &&
      wall - t.last_wall <= M29StageTrack::kMaxNs) [[unlikely]] {
    double ms = double(std::max<int64_t>(cpu - t.last_cpu, 0)) * 1e-6;
    static quest_sw_script::CutPressure pressure;
    // A single slow title followed by a slow recorder evades the existing
    // two-title rule. Feed the same bounded CPU reserve once per relocation.
    static quest_sw_script::CutBurst burst;
    static const bool detect_burst = [] {
      char value[PROP_VALUE_MAX]{};
      return __system_property_get("ro.product.model", value) > 0 && !std::strcmp(value, "Quest 3") &&
             !(__system_property_get("debug.gta4.xr_cut_burst", value) == 1 && value[0] == '0');
    }();
    if (detect_burst && (stage == kM29StageTitle || stage == kM29StageRecorder) &&
        quest_cutscene::g_active.load(std::memory_order_relaxed) &&
        quest_sw_distance::percent.load(std::memory_order_relaxed)) {
      const auto cut = quest_sw_script::relocated_ms.load(std::memory_order_relaxed);
      const int64_t start = t.last_wall/1000000, end = wall/1000000;
      if (cut && pressure.fired != cut) {
        if (stage == kM29StageTitle) {
          burst.Title(cut, start, end, ms);
        } else if (burst.Recorder(cut, start, end, ms)) {
          pressure.fired = cut;
          quest_sw_script::cut_pressure_ms.store(end, std::memory_order_relaxed);
          QLOG(ANDROID_LOG_WARN, "appsw cut burst: age=%lldms recorder=%.2f",
               (long long)(end-cut), ms);
        }
      }
    }
    if (stage == kM29StageRecorder) {
      if (quest_cutscene::g_active.load(std::memory_order_relaxed) &&
          quest_sw_distance::percent.load(std::memory_order_relaxed))
        pressure.Recorder(wall/1000000, t.last_wall/1000000,
            quest_sw_script::relocated_ms.load(std::memory_order_relaxed), ms);
      ms = std::max(ms, m.pace_rec_busy_ms);
    }
    m.pace_feed[stage].Add(wall, ms);
    if (stage == kM29StageTitle) {
      // Already serialized by m.mutex. Use the measured CPU delta,
      // never wall time spent waiting on XR or a queue.
      const auto cut = quest_sw_script::relocated_ms.load(std::memory_order_relaxed);
      if (cut && quest_cutscene::g_active.load(std::memory_order_relaxed) &&
          quest_sw_distance::percent.load(std::memory_order_relaxed) &&
          pressure.Sample(wall/1000000, t.last_wall/1000000, cut,
              quest_sw_distance::dense_ms.load(std::memory_order_relaxed), ms)) {
        quest_sw_script::cut_pressure_ms.store(wall/1000000, std::memory_order_relaxed);
        if (pressure.by_recorder)
          QLOG(ANDROID_LOG_WARN, "appsw recorder overrun after cut: age=%lldms",
               (long long)(wall/1000000-cut));
      }
    }
  }
  if (stage == kM29StageRecorder) m.pace_rec_busy_ms = 0.0;
  t.Mark(tid, wall, cpu);
}
// M29StageEnd (optional hook in the renderer: the end of the stage's frame work).
void M29RoleEnd(const char* role) {
  const int stage = std::strcmp(role, "update") == 0     ? kM29StageUpdate
                    : std::strcmp(role, "title") == 0    ? kM29StageTitle
                    : std::strcmp(role, "recorder") == 0 ? kM29StageRecorder
                                                         : -1;
  if (stage < 0) return;
  const int64_t wall = M29MonoNs();
  M29Shared& m = M29S();
  std::lock_guard<std::mutex> lock(m.mutex);
  M29StageTrack& t = m.stage[stage];
  const int64_t start = t.last_wall;
  if (t.End(int(gettid()), wall) && stage == kM29StageRecorder) m.pace_rec_busy_ms = double(wall - start) * 1e-6;
}
// CommitCamera (update thread). The hook may run more than once per game frame: marks closer than
// kM29UpdateMinGapNs belong to the same frame ("merged" in the line). Not by the pose serial (under AppSW the poses
// are published at 36 Hz, so two game frames of a 33-36 fps game often share one serial).
constexpr int64_t kM29UpdateMinGapNs = 3000000;  // 3 ms
void M29CommitMark(const HeadPose& pose) {
  const int64_t wall = M29MonoNs(), cpu = M29ThreadCpuNs();
  const int tid = int(gettid());
  M29Shared& m = M29S();
  std::lock_guard<std::mutex> lock(m.mutex);
  M29StageTrack& t = m.stage[kM29StageUpdate];
  const int64_t last_wall = t.last_wall, last_cpu = t.last_cpu;
  const int last_tid = t.tid;
  if (t.MarkMinGap(tid, wall, cpu, kM29UpdateMinGapNs) && g_m29_pace_feed.load(std::memory_order_relaxed) &&
      last_wall && last_tid == tid && wall > last_wall && wall - last_wall <= M29StageTrack::kMaxNs) [[unlikely]]
    m.pace_feed[kM29StageUpdate].Add(wall, double(std::max<int64_t>(cpu - last_cpu, 0)) * 1e-6);
  if (pose.serial) m.ring.Note(pose.serial, kM29TCam, wall);  // first sight wins
  if (pose.serial && DtOn()) [[unlikely]] DtStamp(pose.serial, kM29TCam, wall);
}
// Returns the stamp's time (0: serial 0, nothing stamped). The trace gets the very same time.
int64_t M29Stamp(uint32_t serial, int stamp) {
  if (serial == 0) return 0;
  const int64_t now = M29MonoNs();
  M29Shared& m = M29S();
  std::lock_guard<std::mutex> lock(m.mutex);
  m.ring.Note(serial, stamp, now);
  if (DtOn()) [[unlikely]] DtStamp(serial, stamp, now);
  return now;
}
// FrameCamera (g_m29_camera): the title stamp of the paired pose (stages) and the game camera's change since the
// last frame.
void M29FrameCameraMark(const float view_inverse[16], uint32_t serial) {
  const int64_t now = M29MonoNs();
  M29Shared& m = M29S();
  std::lock_guard<std::mutex> lock(m.mutex);
  if (serial && g_m29_stages.load(std::memory_order_relaxed)) {
    m.ring.Note(serial, kM29TTitle, now);
    if (DtOn()) [[unlikely]] DtStamp(serial, kM29TTitle, now);
  }
  if (m.cam_have) {
    double dp = 0.0, da = 0.0, v[3] = {};
    M29CameraDelta(m.cam_prev, view_inverse, &dp, &da, v);
    m.cam_dp.Add(dp);
    m.cam_da.Add(da);
    if (m.cam_have_dp) {
      const double ex = v[0] - m.cam_prev_dp[0], ey = v[1] - m.cam_prev_dp[1], ez = v[2] - m.cam_prev_dp[2];
      m.cam_ddp.Add(std::sqrt(ex * ex + ey * ey + ez * ez));
      m.cam_dda.Add(std::fabs(da - m.cam_prev_da));
    }
    std::memcpy(m.cam_prev_dp, v, sizeof(v));
    m.cam_prev_da = da;
    m.cam_have_dp = true;
  }
  std::memcpy(m.cam_prev, view_inverse, sizeof(m.cam_prev));
  m.cam_have = true;
}
// PublishHead (XR thread, head_mutex held): the record of a new pose. Times already CLOCK_MONOTONIC.
void M29Publish(uint32_t serial, int64_t t_locate, int64_t t_wait, int64_t pdt_pub, int64_t target) {
  M29Shared& m = M29S();
  std::lock_guard<std::mutex> lock(m.mutex);
  m.ring.Publish(serial, t_locate, t_wait, pdt_pub, target);
  if (DtOn()) [[unlikely]] DtPublish(serial, t_locate, t_wait, pdt_pub, target);
}
// The XR frame that first shows the pose of `serial` (XR thread). *chain_ms (P1a auto A, optional): t_locate -> XR-1
// fence seen of that pose, -1 when unknown. *submit_ms (D1, optional): t_locate -> XR-1 submit (kM29TXr1), -1 when
// unknown.
void M29Latch(uint32_t serial, int64_t t_latch, int64_t pdt_show, double* chain_ms = nullptr,
              double* submit_ms = nullptr, int64_t* cm326_locate_ns = nullptr) {
  if (cm326_locate_ns) *cm326_locate_ns = 0;
  if (chain_ms) *chain_ms = -1.0;
  if (submit_ms) *submit_ms = -1.0;
  M29Shared& m = M29S();
  std::lock_guard<std::mutex> lock(m.mutex);
  const M29PoseRec* r = m.ring.Find(serial);
  if (!r) {
    ++m.unknown;
    return;
  }
  if (cm326_locate_ns) *cm326_locate_ns = r->t_locate;
  if (chain_ms && r->t_locate && r->t[kM29TGpu] > r->t_locate) *chain_ms = double(r->t[kM29TGpu] - r->t_locate) * 1e-6;
  if (submit_ms && r->t_locate && r->t[kM29TXr1] > r->t_locate)
    *submit_ms = double(r->t[kM29TXr1] - r->t_locate) * 1e-6;
  double ms[kM29SegCount] = {};
  bool ok[kM29SegCount] = {};
  M29Segments(*r, t_latch, pdt_show, ms, ok);
  for (int i = 0; i < kM29SegCount; ++i)
    if (ok[i]) m.seg[i].Add(ms[i]);
  ++m.shown;
}

// XR thread, every ~5 s: the stage and latency lines (stages) and the camera-delta line (stages or AppSW); resets
// the windows. The windows are moved out under the leaf lock (a copy of the kept samples) and the percentiles /
// text are made outside it, so the game-thread hooks never wait for nth_element / snprintf.
struct M29Snapshot {  // XR thread only
  M29Window stage[kM29StageCount][3];  // interval, cpu, busy
  uint32_t gaps[kM29StageCount] = {}, changes[kM29StageCount] = {}, merged[kM29StageCount] = {};
  M29Hist hist;
  M29Window seg[kM29SegCount];
  uint32_t shown = 0, unknown = 0;
  M29Window cam[4];  // dp, da, ddp, dda
};
void M29ReportShared(bool convert, double offset_ms) {
  const bool stages = g_m29_stages.load(std::memory_order_relaxed);
  if (!stages && !g_m29_camera.load(std::memory_order_relaxed)) return;
  M29Shared& m = M29S();
  static M29Snapshot snap;
  {
    std::lock_guard<std::mutex> lock(m.mutex);
    for (int i = 0; i < kM29StageCount; ++i) {
      M29StageTrack& t = m.stage[i];
      t.interval.MoveTo(snap.stage[i][0]);
      t.cpu.MoveTo(snap.stage[i][1]);
      t.busy.MoveTo(snap.stage[i][2]);
      snap.gaps[i] = t.gaps;
      snap.changes[i] = t.thread_changes;
      snap.merged[i] = t.merged;
      t.ResetWindows();
    }
    snap.hist = m.present_hist;
    m.present_hist.Reset();
    for (int i = 0; i < kM29SegCount; ++i) m.seg[i].MoveTo(snap.seg[i]);
    snap.shown = m.shown;
    snap.unknown = m.unknown;
    m.shown = m.unknown = 0;
    m.cam_dp.MoveTo(snap.cam[0]);
    m.cam_da.MoveTo(snap.cam[1]);
    m.cam_ddp.MoveTo(snap.cam[2]);
    m.cam_dda.MoveTo(snap.cam[3]);
  }
  char a[200], b[200], c[200];
  if (stages) {
    for (int i = 0; i < kM29StageCount; ++i) {
      M29FormatPct(a, sizeof(a), "interval", snap.stage[i][0]);
      M29FormatPct(b, sizeof(b), "cpu", snap.stage[i][1]);
      M29FormatPct(c, sizeof(c), "busy", snap.stage[i][2]);
      QLOG(ANDROID_LOG_WARN, "m29 stage %s: %s; %s; %s; gaps %u thread_changes %u merged %u", M29StageName(i), a, b, c,
           snap.gaps[i], snap.changes[i], snap.merged[i]);
    }
    char h[200];
    M29FormatHist(h, sizeof(h), snap.hist);
    QLOG(ANDROID_LOG_WARN, "m29 present %s", h);
    char head[160];
    std::snprintf(head, sizeof(head), "m29 lat shown=%u unknown=%u conv=%s offset_ms=%.3f:", snap.shown, snap.unknown,
                  convert ? "khr" : "assumed", offset_ms);
    std::string lat = head;
    for (int i = 0; i < kM29SegCount; ++i) {
      M29FormatPct(a, sizeof(a), M29SegmentName(i), snap.seg[i]);
      lat += (i ? "; " : " ");
      lat += a;
    }
    QLOG(ANDROID_LOG_WARN, "%s", lat.c_str());
  }
  M29FormatPct(a, sizeof(a), "dp_m", snap.cam[0]);
  M29FormatPct(b, sizeof(b), "da_deg", snap.cam[1]);
  std::string delta = std::string("appsw delta (game camera per frame) ") + a + "; " + b;
  M29FormatPct(a, sizeof(a), "ddp_m", snap.cam[2]);
  M29FormatPct(b, sizeof(b), "dda_deg", snap.cam[3]);
  delta += std::string("; ") + a + "; " + b;
  QLOG(ANDROID_LOG_WARN, "%s", delta.c_str());
}
