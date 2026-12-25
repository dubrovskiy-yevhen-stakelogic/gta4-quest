// OCCL 1224: the title side. Included by gta4_native_hooks.cpp right after quest/hiz/hiz_cull_title.inc (it uses
// HizFrameKey / HizBound and that file's DIP accumulator), before the sub_821BB6D8 hook.
//
// At the command boundary (sub_821BB6D8, the title's render thread, phase 31 = Scene -> G-buffer only): the model's box
// is tested in both eyes against the newest occluder tiles (quest/occl/occl_logic.h). Mode 2 returns without
// __imp__sub_821BB6D8 for a hidden command - the routine's own "model not loaded" path, as SdcCommand's d.skip and HIZ
// CULL -, so no draw of it reaches the capture, the worker, the recorder or the GPU. Mode 1 runs every command and
// checks the verdicts against the frame's own depth when that comes back. Shadows (phase 21), reflections (17 / 19 /
// 20), the mirror, water and lamps are other phases or other commands and never enter.
//
// Off (0): the command hook pays one relaxed load inside its existing `mode == 0` branch, the actor scan hook
// one, the renderer one per frame; the DIP hook nothing new (it shares t_hiz_cull_dip).

REXCVAR_DEFINE_UINT32(gta4_quest_occl, 2, "GTA IV/Diagnostics",
                      "OCCL 1224: 0 off; 1 shadow (decide + count + oracle, never hides); 2 hide "
                      "G-buffer model commands that are behind the depth AppSW wrote 2-6 frames ago, in both eyes. Needs "
                      "AppSW with debug.gta4.xr_appsw_depth822 1. debug.gta4.occl overrides it live. GTA4ND 'occl' line "
                      "every ~5 s. Hot reload")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_occl_eps, 0, "GTA IV/Diagnostics",
                      "OCCL 1224: how much of a silhouette the eye's own movement may open, in 1/100 depth texels (1 texel "
                      "= ~4 eye pixels; 0 = 25). debug.gta4.occl_eps overrides it live. Hot reload")
    .range(0, 800)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_occl_zdyn_cm, 0, "GTA IV/Diagnostics",
                      "OCCL 1224: a surface nearer than this is no occluder (hands, body, weapon; 0 = 80 cm). Hot reload")
    .range(0, 1000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_occl_age, 0, "GTA IV/Diagnostics",
                      "OCCL 1224: the oldest usable depth in frames (0 = 6, max 8). Hot reload")
    .range(0, 8)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_occl_flags, 0, "GTA IV/Diagnostics",
                      "OCCL 1224: 1 boxes outside the eye windows are not hidden; 2 moving vehicles / peds count as static "
                      "occluders (measurement only). Hot reload")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_occl_trip_us, 0, "GTA IV/Diagnostics",
                      "OCCL 1224 GPU safety: one tile pass above this, or 3 in a row above 60 % of it, switches the pass "
                      "off for the launch (0 = 1000). Hot reload")
    .range(0, 20000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
std::atomic<uint32_t> g_occl{0};       // the live mode (latched once per present)
std::atomic<uint32_t> g_occl_eps{0};   // cvar or property
std::atomic<uint64_t> g_occl_owner{0};
std::atomic<uint32_t> g_occl_tags{0};

struct OcclActors {
  std::mutex m;  // leaf
  quest_occl::ActorRing ring;
};
OcclActors& OcclActorsS() {
  static OcclActors s;
  return s;
}
// Title main thread (sub_8267D528, the G-buffer phase's build): this frame's vehicles / peds / held weapon.
void OcclNoteActors(const quest_actors::ActorSet& set, const float cam[3]) {
  static quest_occl::ActorSet s;  // (one thread)
  s.cam = {cam[0], cam[1], cam[2]};
  s.n = std::min<uint32_t>(set.count, uint32_t(std::size(s.a)));
  for (uint32_t i = 0; i < s.n; ++i) {
    const quest_actors::ActorPose& p = set.a[i];
    quest_occl::Actor& a = s.a[i];
    a.id = p.id, a.always = p.kind != quest_actors::kKindVehicle;
    std::copy(std::begin(p.m), std::end(p.m), a.m);
    std::copy(std::begin(p.lo), std::end(p.lo), a.lo);
    std::copy(std::begin(p.hi), std::end(p.hi), a.hi);
  }
  OcclActors& o = OcclActorsS();
  std::lock_guard<std::mutex> lock(o.m);
  o.ring.Push(s);
}

struct OcclModel {  // by model index: the box (re-read every 32 frames) and the draws of its last command that ran
  uint32_t read = 0;
  bool ok = false;
  quest_hiz::Vec3 lo, hi;
  uint32_t draws = 0, indices = 0;
};
struct OcclThread {
  quest_occl::Occl o;
  quest_occl::Params p;
  std::vector<OcclModel> models = std::vector<OcclModel>(65536);
  quest_occl::TruthFrame truth;
  HizCullAcc acc;  // the DIP hook's accumulator (cul stays null: HizCullDip only counts)
  uint32_t key = 0;
  uint32_t viewport = 0, view[4] = {};  // the frame's camera: a command under another one is left alone
  bool timed = false;
  uint64_t other_cam = 0;
  std::chrono::steady_clock::time_point window{};
};

inline void OcclView(uint8_t* base, uint32_t* viewport, uint32_t out[4]) {
  *viewport = LoadU32(base, kCurrentViewportGlobal);
  if (!*viewport) return;
  out[0] = LoadU32(base, *viewport + kViewportViewOffset);
  for (uint32_t i = 0; i < 3; ++i) out[1 + i] = LoadU32(base, *viewport + kViewportViewOffset + 48 + 4 * i);
}

void OcclFlush(OcclThread& t) {
  if (!t.o.c.frames) return;
  quest_hiz::RecStats rec;
  quest_xr::OcclRecStats(&rec);
  std::string line = quest_occl::Line(t.o.c, rec, t.p,
                                      uint32_t(quest_occl::TripOf(quest_xr::OcclTripUs()).once_ns / 1000));
  if (t.other_cam) line += " other_cam=" + std::to_string(t.other_cam);
  // (logcat cuts a message at ~4 kB: the line stays under 2 kB)
  __android_log_write(ANDROID_LOG_WARN, "GTA4ND", line.c_str());
  t.o.c = {};
  t.other_cam = 0;
}

void OcclNewFrame(uint8_t* base, OcclThread& t, uint32_t key, uint32_t mode) {
  const auto now = std::chrono::steady_clock::now();
  if (now - t.window >= std::chrono::seconds(5)) {
    t.o.CloseFrame();
    OcclFlush(t);
    t.window = now;
  }
  static thread_local const uint32_t tag = g_occl_tags.fetch_add(1, std::memory_order_relaxed) + 1;
  const uint64_t was = g_occl_owner.exchange((uint64_t(key) << 32) | tag, std::memory_order_relaxed);
  quest_occl::Guards g;
  g.multi = uint32_t(was >> 32) == key && uint32_t(was) != tag;
  g.load = LoadU8(base, 0x831D5335u) != 0;  // (as HizCullNewFrame)
  g.cutscene = LoadU32(base, 0x82B977F0u) != 0 || LoadU32(base, 0x82B977FCu) != 0;
  quest_hiz_cull::CullCam cam;
  OcclView(base, &t.viewport, t.view);
  std::array<float, 16> view{}, projection{};
  if (t.viewport && LoadFiniteGuestFloats(base, t.viewport + kViewportViewOffset, view) &&
      LoadFiniteGuestFloats(base, t.viewport + kViewportProjectionOffset, projection))
    cam = quest_hiz_cull::MakeCullCam(view.data(), projection.data(), quest_xr::StereoIpd());
  t.p = quest_occl::ParamsOf(mode, g_occl_eps.load(std::memory_order_relaxed), REXCVAR_GET(gta4_quest_occl_zdyn_cm),
                             REXCVAR_GET(gta4_quest_occl_age), REXCVAR_GET(gta4_quest_occl_flags));
  float win[2][4];
  const bool windows = quest_xr::OcclEyeWindows(win);
  t.timed = t.o.BeginFrame(key, cam, t.p, g, windows ? win : nullptr, [] { return quest_xr::OcclTake(); },
                           [](quest_occl::Vec3 at, auto&& mask) {
                             OcclActors& a = OcclActorsS();
                             std::lock_guard<std::mutex> lock(a.m);
                             return a.ring.ForMoving(at, mask);
                           });
  if (mode == 1 && quest_xr::OcclTruthTake(&t.truth)) t.o.Truth(t.truth);
}

// sub_821BB6D8 while the mode is live.
void OcclCommand(PPCContext& ctx, uint8_t* base, uint32_t mode) {
  static thread_local std::unique_ptr<OcclThread> t_state;
  if (gta4::gpu_pass::quest_phase != 31) {
    __imp__sub_821BB6D8(ctx, base);
    return;
  }
  if (!t_state) t_state = std::make_unique<OcclThread>();
  OcclThread& t = *t_state;
  const uint32_t key = HizFrameKey(base);
  if (key != t.key) {
    t.key = key;
    if (key) OcclNewFrame(base, t, key, mode);
  }
  if (!key || !t.o.live()) {
    __imp__sub_821BB6D8(ctx, base);
    return;
  }
  uint32_t viewport = 0, view[4] = {};
  OcclView(base, &viewport, view);
  if (viewport != t.viewport || std::memcmp(view, t.view, sizeof(view))) [[unlikely]] {
    ++t.other_cam;
    __imp__sub_821BB6D8(ctx, base);
    return;
  }
  std::chrono::steady_clock::time_point t0;
  if (t.timed) t0 = std::chrono::steady_clock::now();
  const uint32_t command = ctx.r3.u32;
  const uint32_t model = LoadU16(base, command + 48);
  OcclModel& m = t.models[model];
  if (!m.read || key - m.read >= 32) [[unlikely]] {
    quest_hiz::Entry e;
    m.read = key;
    m.ok = HizBound(base, command, &e);
    m.lo = e.lo, m.hi = e.hi;
  }
  bool hidden = false;
  quest_hiz::Pose pose;
  pose.qx = LoadF32(base, command + 16), pose.qy = LoadF32(base, command + 20);
  pose.qz = LoadF32(base, command + 24), pose.qw = LoadF32(base, command + 28);
  const float norm = pose.qx * pose.qx + pose.qy * pose.qy + pose.qz * pose.qz + pose.qw * pose.qw;
  if (m.ok && std::fabs(norm - 1.0f) < 0.01f) {
    pose.pos = {LoadF32(base, command + 32), LoadF32(base, command + 36), LoadF32(base, command + 40)};
    hidden = t.o.Decide(pose, m.lo, m.hi);
  } else {
    t.o.NoBox();
  }
  if (t.timed) t.o.AddCpu(uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                              std::chrono::steady_clock::now() - t0).count()));
  if (hidden && mode == 2) {
    t.o.Finish(model, m.draws, m.indices);  // (its last known draws: the line's estimate)
    return;
  }
  t.acc.draws = t.acc.indices = 0;
  t.acc.in_cmd = true;
  t_hiz_cull_dip = &t.acc;
  __imp__sub_821BB6D8(ctx, base);
  t.acc.in_cmd = false;
  t_hiz_cull_dip = nullptr;
  m.draws = t.acc.draws, m.indices = t.acc.indices;
  t.o.Finish(model, m.draws, m.indices);
}

// Once per present (QuestStatsOnPresent), after HizOnPresent: latch the mode, tell the renderer. Returns "live" (the
// phase observation).
bool OcclOnPresent() {
  static uint32_t presents = 0;
  static int prop = -1, prop_eps = -1;
  if ((presents++ & 31) == 0) {
    const auto read = [](const char* name, long limit) {
      char v[PROP_VALUE_MAX] = {};
      if (__system_property_get(name, v) <= 0) return -1;
      char* end = nullptr;
      const long n = std::strtol(v, &end, 10);
      return end == v || *end || n < 0 || n > limit ? -1 : int(n);
    };
    prop = read("debug.gta4.occl", 2);
    prop_eps = read("debug.gta4.occl_eps", 800);
  }
  const uint32_t mode = prop >= 0 ? uint32_t(prop) : std::min<uint32_t>(REXCVAR_GET(gta4_quest_occl), 2u);
  const uint32_t was = g_occl.load(std::memory_order_relaxed);
  if (!mode && !was) [[likely]] return false;
  g_occl_eps.store(prop_eps >= 0 ? uint32_t(prop_eps) : REXCVAR_GET(gta4_quest_occl_eps), std::memory_order_relaxed);
  // (the other owners of the command hook: SDC title bits, the rage shadow, SR3, census / cull)
  const uint32_t sdc = g_sdc_mode.load(std::memory_order_relaxed), rs = g_rage_shadow_mode.load(std::memory_order_relaxed);
  const uint32_t sr3 = g_sr3_mode.load(std::memory_order_relaxed);
  const uint32_t hiz = g_hiz_cull.load(std::memory_order_relaxed) | g_hiz_period.load(std::memory_order_relaxed);
  const uint32_t live = sdc || rs || sr3 || hiz ? 0u : mode;
  quest_xr::OcclWant(live, REXCVAR_GET(gta4_quest_occl_trip_us));
  g_occl.store(live, std::memory_order_relaxed);
  if (live != was) {
    const std::string line = fmt::format("occl: mode {} -> {} (asked {}; sdc={} rage_shadow={} sr3={} hiz={})", was, live,
                                         mode, sdc, rs, sr3, hiz);
    __android_log_write(ANDROID_LOG_WARN, "GTA4ND", line.c_str());
  }
  return live != 0;
}
}  // namespace
