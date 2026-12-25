// HIZ CENSUS: the title side. Included by gta4_native_hooks.cpp inside its Android block, right before the
// sub_821BB6D8 hook (it uses that file's LoadU32 / LoadF32 / guest constants / quest_sdc::KeyOf). Measurement
// only: the guest runs every command exactly as before; the census only records, on sampled frames, each G-buffer
// (phase 31) model command's pose / box / DIPs and tests them when the renderer publishes the SAME frame's depth
// pyramid level 0 (quest/hiz/hiz_rec.inc -> quest_xr::HizPublish).
//
// Off (gta4_quest_hiz_census 0, the default): the command hook pays one relaxed load (inside its existing
// `mode == 0` branch), the DIP hook one thread-local pointer test; nothing else runs.

REXCVAR_DEFINE_UINT32(gta4_quest_hiz_census, 0, "GTA IV/Diagnostics",
                      "HIZ CENSUS (measurement only, the picture never changes): N = sample period in frames "
                      "(min 16; 0 = off). On the first 5 frames of every period the renderer builds a conservative "
                      "depth pyramid level 0 of both eyes' opaque depth (822) and the title tests every G-buffer model "
                      "command of that frame against it after the fact; GTA4ND 'hiz-census' line every ~5 s "
                      "while set. Not combined with gta4_quest_sdc / gta4_quest_rage_shadow "
                      "(those own the same hook: the census then records nothing). Hot reload")
    .range(0, 100000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

REXCVAR_DEFINE_UINT32(gta4_quest_hiz_trip_ms, 12, "GTA IV/Diagnostics",
                      "HIZ CENSUS GPU-hang safety: one census pass above this many ms switches the pass off for "
                      "the launch (0 = default 12). Hot reload")
    .range(0, 1000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_hiz_trip_slow_ms, 6, "GTA IV/Diagnostics",
                      "HIZ CENSUS GPU-hang safety: 3 census passes in a row above this many ms switch the pass "
                      "off for the launch (0 = default 6; capped at gta4_quest_hiz_trip_ms). Hot reload")
    .range(0, 1000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// (quest/hiz/hiz_shared.h is included at the top of gta4_native_hooks.cpp: this file sits inside its namespaces.)

namespace {
std::atomic<uint32_t> g_hiz_period{0};  // quest_hiz::PeriodOf(cvar), latched once per present
// HIZ CULL (quest/hiz/hiz_cull_title.inc, included after this file): the live cull mode (0 off) and "the cull
// cvar is set" - latched by HizCullOnPresent BEFORE HizOnPresent; while it is set the census stays silent.
std::atomic<uint32_t> g_hiz_cull{0};
std::atomic<bool> g_hiz_cull_asked{false};

struct HizDipAcc {
  uint32_t key = 0;
  bool in_cmd = false;
  uint32_t cmd_draws = 0, cmd_indices = 0;
  quest_hiz::FrameRec* frame = nullptr;  // the sampled frame being recorded (dips_all / idx_all)
};
thread_local HizDipAcc* t_hiz_dip = nullptr;  // non-null only on the D3D thread while a sampled frame records

struct HizThread {
  quest_hiz::Census census;
  HizDipAcc acc;
  uint32_t key = 0;                        // the frame key of the last command seen
  quest_hiz::FrameRec* cur = nullptr;      // this frame's record (sampled frames only)
  std::unique_ptr<quest_hiz::DepthFrame> depth = std::make_unique<quest_hiz::DepthFrame>();
  std::chrono::steady_clock::time_point window_start{};
};

uint32_t HizFrameKey(uint8_t* base) {
  const uint32_t device = LoadU32(base, kDeferredDeviceGlobal);
  return device ? LoadU32(base, device + kSubmittedFrameOffset) + 1 : 0;
}

// The DIP hook (sub_82A3E348) while t_hiz_dip: every phase-31 DIP of the sampled frame, and those under a command.
void HizDip(uint8_t* base, uint32_t indices) {
  HizDipAcc& a = *t_hiz_dip;
  if (!g_hiz_period.load(std::memory_order_relaxed)) {
    t_hiz_dip = nullptr;
    return;
  }
  if (gta4::gpu_pass::quest_phase != 31 || HizFrameKey(base) != a.key || !a.frame) return;
  ++a.frame->dips_all, a.frame->idx_all += indices;
  if (a.in_cmd) ++a.cmd_draws, a.cmd_indices += indices;
}

// The command's model-space box: the drawable's own AABB (+32 / +48) when it is a sane box inside the LOD models'
// sphere box, else that sphere box (the loads SdcVisTest makes; quest/sdc). False: no bound (the command is still
// counted, as untested).
bool HizBound(uint8_t* base, uint32_t command, quest_hiz::Entry* e) {
  const uint32_t model_info = REX_LOAD_U32(0x82B3A1A0u + 4u * uint32_t(REX_LOAD_U16(command + 48)));
  if (!model_info) return false;
  uint32_t drawable = 0;
  if (const uint32_t holder = REX_LOAD_U32(model_info + 8)) {
    drawable = REX_LOAD_U32(holder + 180);
  } else if (const uint32_t pointer = REX_LOAD_U32(model_info + 12)) {
    drawable = REX_LOAD_U32(pointer);
  }
  const uint32_t lod = drawable ? REX_LOAD_U32(drawable + 64) : 0;
  if (!lod) return false;
  const uint32_t models = REX_LOAD_U32(lod), count = REX_LOAD_U16(lod + 4);
  if (!models || !count || count > 32) return false;
  quest_hiz::Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t model = REX_LOAD_U32(models + 4 * i);
    if (!model) continue;
    const uint32_t sphere = REX_LOAD_U32(model + 12);
    if (!sphere) return false;
    const float x = LoadF32(base, sphere), y = LoadF32(base, sphere + 4), z = LoadF32(base, sphere + 8);
    const float r = LoadF32(base, sphere + 12);
    if (!(r > 0.0f) || !std::isfinite(x + y + z + r)) return false;
    lo = {std::min(lo.x, x - r), std::min(lo.y, y - r), std::min(lo.z, z - r)};
    hi = {std::max(hi.x, x + r), std::max(hi.y, y + r), std::max(hi.z, z + r)};
  }
  if (!(lo.x <= hi.x)) return false;
  quest_hiz::Pose& pose = e->pose;
  pose.qx = LoadF32(base, command + 16), pose.qy = LoadF32(base, command + 20);
  pose.qz = LoadF32(base, command + 24), pose.qw = LoadF32(base, command + 28);
  const float norm = std::sqrt(pose.qx * pose.qx + pose.qy * pose.qy + pose.qz * pose.qz + pose.qw * pose.qw);
  if (!(norm > 1e-6f)) return false;
  pose.qx /= norm, pose.qy /= norm, pose.qz /= norm, pose.qw /= norm;
  pose.pos = {LoadF32(base, command + 32), LoadF32(base, command + 36), LoadF32(base, command + 40)};
  quest_hiz::Vec3 box_lo = {LoadF32(base, drawable + 32), LoadF32(base, drawable + 36), LoadF32(base, drawable + 40)};
  quest_hiz::Vec3 box_hi = {LoadF32(base, drawable + 48), LoadF32(base, drawable + 52), LoadF32(base, drawable + 56)};
  const float slack = 0.05f * (hi.x - lo.x + hi.y - lo.y + hi.z - lo.z) + 0.05f;
  e->aabb = std::isfinite(box_lo.x + box_lo.y + box_lo.z + box_hi.x + box_hi.y + box_hi.z) && box_lo.x < box_hi.x &&
            box_lo.y < box_hi.y && box_lo.z < box_hi.z && box_lo.x >= lo.x - slack && box_lo.y >= lo.y - slack &&
            box_lo.z >= lo.z - slack && box_hi.x <= hi.x + slack && box_hi.y <= hi.y + slack &&
            box_hi.z <= hi.z + slack;
  e->slo = lo, e->shi = hi;
  e->lo = e->aabb ? box_lo : lo;
  e->hi = e->aabb ? box_hi : hi;
  return true;
}

void HizFlush(HizThread& t) {
  const quest_hiz::Counters& c = t.census.c;
  if (!c.sampled) return;
  quest_hiz::RecStats rec;
  quest_xr::HizRecStats(&rec);
  const std::string line = quest_hiz::Line(c, rec, g_hiz_period.load(std::memory_order_relaxed));
  __android_log_write(ANDROID_LOG_WARN, "GTA4ND", line.c_str());
  t.census.c = {};
}

// The first command of a frame (key changed): test the frames whose depth arrived, the 5 s line, this frame's record.
void HizNewFrame(uint8_t* base, HizThread& t, uint32_t key, uint32_t period) {
  const auto t0 = std::chrono::steady_clock::now();
  t.census.ForPending(key, [&](quest_hiz::FrameRec& f) {
    if (quest_xr::HizCopy(f.key, t.depth.get())) t.census.Test(f, *t.depth, key);
  });
  if (t0 - t.window_start >= std::chrono::seconds(5)) {
    HizFlush(t);
    t.window_start = t0;
  }
  t.cur = nullptr;
  t_hiz_dip = nullptr;
  if (quest_hiz::Sampled(key, period)) {
    quest_hiz::Camera cam;
    const uint32_t viewport = LoadU32(base, kCurrentViewportGlobal);
    std::array<float, 16> view{}, projection{};
    if (viewport && LoadFiniteGuestFloats(base, viewport + kViewportViewOffset, view) &&
        LoadFiniteGuestFloats(base, viewport + kViewportProjectionOffset, projection))
      cam = quest_hiz::MakeCamera(view.data(), projection.data(), quest_xr::StereoIpd());
    t.cur = t.census.Begin(key, cam);
    t.acc = HizDipAcc{};
    t.acc.key = key;
    t.acc.frame = t.cur;
    t_hiz_dip = &t.acc;
  }
  t.census.c.cpu_ns += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                    std::chrono::steady_clock::now() - t0).count());
}

// sub_821BB6D8 while gta4_quest_hiz_census is on and no SDC / rage-shadow bit owns the hook.
void HizCommand(PPCContext& ctx, uint8_t* base, uint32_t period) {
  static thread_local std::unique_ptr<HizThread> t_state;
  if (gta4::gpu_pass::quest_phase != 31) {
    __imp__sub_821BB6D8(ctx, base);
    return;
  }
  if (!t_state) t_state = std::make_unique<HizThread>();
  HizThread& t = *t_state;
  const uint32_t key = HizFrameKey(base);
  if (key != t.key) {
    t.key = key;
    HizNewFrame(base, t, key, period);
  }
  if (!t.cur || !key) {
    __imp__sub_821BB6D8(ctx, base);
    return;
  }
  const auto t0 = std::chrono::steady_clock::now();
  const uint32_t command = ctx.r3.u32;
  quest_hiz::Entry e;
  e.key = quest_sdc::KeyOf(GuestPointer(base, command + quest_sdc::kKeyOffset), quest_sdc::PhaseSlot(31));
  const bool bound = HizBound(base, command, &e);
  if (!bound) e.lo = {1, 1, 1}, e.hi = {0, 0, 0};  // (an empty box: quest_hiz::Project calls it bad -> untested)
  t.acc.cmd_draws = t.acc.cmd_indices = 0;
  t.acc.in_cmd = true;
  const auto t1 = std::chrono::steady_clock::now();
  __imp__sub_821BB6D8(ctx, base);
  const auto t2 = std::chrono::steady_clock::now();
  t.acc.in_cmd = false;
  e.draws = t.acc.cmd_draws, e.indices = t.acc.cmd_indices;
  t.cur->e.push_back(e);
  t.census.c.cpu_ns += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>((t1 - t0) +
                                                                                     (std::chrono::steady_clock::now() - t2))
                                    .count());
}

// Once per present (QuestStatsOnPresent): latch the cvar, tell the renderer. Returns "on" (the phase observation).
bool HizOnPresent() {
  const uint32_t period = g_hiz_cull_asked.load(std::memory_order_relaxed)
                              ? 0u  // HIZ CULL owns the hook and the pass
                              : quest_hiz::PeriodOf(REXCVAR_GET(gta4_quest_hiz_census));
  // With an SDC / rage-shadow bit (STATIC CACHE ON is the menu default) the hook records nothing (HizFlush prints
  // nothing): the renderer's pass is not wanted either (follow-up: it ran and could trip for nothing).
  const uint32_t sdc = g_sdc_mode.load(std::memory_order_relaxed);
  const uint32_t rs = g_rage_shadow_mode.load(std::memory_order_relaxed);
  const uint32_t live = (sdc || rs) ? 0u : period;
  static uint32_t was = 0;
  if (live != was) quest_xr::HizWant(was = live);
  // The trip limits also guard the occ-split depth / P8-source passes (quest/hiz/hiz_rec.inc HizTripCvars), which run
  // WITHOUT the census: publish them on every change, census or not (with the census off the occ-split depth pass kept
  // the 12 / 6 ms defaults although the lap set 16 / 10). Off it costs two cvar loads and two compares per present.
  {
    static uint32_t t_once = 0, t_slow = 0;
    const uint32_t once = REXCVAR_GET(gta4_quest_hiz_trip_ms), slow = REXCVAR_GET(gta4_quest_hiz_trip_slow_ms);
    if (once != t_once || slow != t_slow) [[unlikely]] {
      quest_xr::HizTripWant(t_once = once, t_slow = slow);
      const std::string line = fmt::format("hiz: trip limits published: gta4_quest_hiz_trip_ms {} / "
                                           "gta4_quest_hiz_trip_slow_ms {} (0 = default 12 / 6; census, occ-split "
                                           "depth and P8-source passes)", once, slow);
      __android_log_write(ANDROID_LOG_WARN, "GTA4ND", line.c_str());
    }
  }
  g_hiz_period.store(live, std::memory_order_relaxed);
  // Title off: say so every ~5 s with the renderer's counters (no pass: only what was in flight at the switch).
  static std::chrono::steady_clock::time_point last{};
  if (period && !live) [[unlikely]] {
    const auto now = std::chrono::steady_clock::now();
    if (now - last >= std::chrono::seconds(5)) {
      last = now;
      quest_hiz::RecStats rec;
      quest_xr::HizRecStats(&rec);
      char head[96];
      std::snprintf(head, sizeof(head), "hiz-census title=off(sdc=%u rage_shadow=%u) ", sdc, rs);
      const std::string line = head + quest_hiz::Line(quest_hiz::Counters{}, rec, period);
      __android_log_write(ANDROID_LOG_WARN, "GTA4ND", line.c_str());
    }
  }
  return live != 0;
}
}  // namespace
