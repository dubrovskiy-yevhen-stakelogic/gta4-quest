// HIZ CULL prototype: the title side. Included by gta4_native_hooks.cpp right after quest/hiz/hiz_title.inc (it uses
// HizFrameKey / HizBound and g_hiz_cull from there, and that file's LoadU8 / LoadU32 / guest constants /
// quest_sdc::KeyOf), before the sub_821BB6D8 hook.
//
// At the command boundary (sub_821BB6D8, D3D thread, phase 31 only): every G-buffer model command is decided against
// the latest published two-channel pyramids of both eyes (quest/hiz/hiz_cull.h Culler: sweep, both eyes, K pyramids,
// guards, oracle). Mode 1 (shadow) decides and counts and ALWAYS runs the command; mode 2 skips a hidden command
// (return without __imp__sub_821BB6D8 - the routine's own "model not loaded" path, as SdcCommand's d.skip); mode 3
// skips only on odd half seconds (blink test for captures). Shadows (phase 21) and reflections (17 / 19) never enter.
//
// Off (gta4_quest_hiz_cull 0, the default): the command hook pays one relaxed load (inside its existing `mode == 0`
// branch), the DIP hook one thread-local pointer test; the renderer one relaxed load per frame; nothing else runs.
// Fail closed: SDC title bits / rage shadow / SR3 own the hook -> not live (a 'title=off' line every ~5 s); every
// Culler refusal (no pyramid, age, cut, dmax, loading, cutscene, two threads, bad camera) shows everything.

REXCVAR_DEFINE_UINT32(gta4_quest_hiz_cull, 0, "GTA IV/Diagnostics",
                      "HIZ CULL prototype: 0 off; 1 shadow (decide + count + oracle, "
                      "never hides); 2 hide G-buffer model commands hidden in both eyes behind a lagged conservative "
                      "depth pyramid (K pyramids in a row, swept for the eye's movement); 3 hide on odd half seconds "
                      "only (blink test). GTA4ND 'hiz-cull' line every ~5 s. The census (gta4_quest_hiz_census) is "
                      "silent while this is set. Not with SDC title bits / rage shadow / SR3. Hot reload")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_hiz_cull_k, 0, "GTA IV/Diagnostics",
                      "HIZ CULL: hidden verdicts on this many distinct pyramids in a row before a command is hidden "
                      "(0 = 4; doubled per oracle false hide of the command, max 64). Hot reload")
    .range(0, 64)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_hiz_cull_zmin_cm, 0, "GTA IV/Diagnostics",
                      "HIZ CULL: a surface nearer than this in the box's rectangle -> visible (0 = 300 cm). Hot "
                      "reload")
    .range(0, 5000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_hiz_cull_bias_pm, 0, "GTA IV/Diagnostics",
                      "HIZ CULL: depth margin beta in per mille (plus a constant 25 cm; 0 = 20). Hot reload")
    .range(0, 1000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_hiz_cull_pad_px, 0, "GTA IV/Diagnostics",
                      "HIZ CULL: pixels added around the box's and the swept rectangle (0 = 4, min 1). Hot reload")
    .range(0, 64)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_hiz_cull_age, 0, "GTA IV/Diagnostics",
                      "HIZ CULL: the oldest usable pyramid in frames (0 = 6, max 8). Hot reload")
    .range(0, 8)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_hiz_cull_dmax_cm, 0, "GTA IV/Diagnostics",
                      "HIZ CULL: the eye's largest move since the pyramid's frame (0 = 800 cm). Hot reload")
    .range(0, 5000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_hiz_cull_min_px, 0, "GTA IV/Diagnostics",
                      "HIZ CULL: rectangles smaller than this (largest side, px) are never hidden (0 = no limit). "
                      "Hot reload")
    .range(0, 4096)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_hiz_cull_trip_us, 0, "GTA IV/Diagnostics",
                      "HIZ CULL GPU-hang safety: one depth pass above this many us, or 3 in a row above half of "
                      "it, switches the pass off for the launch (0 or < 200 = 2000). Hot reload")
    .range(0, 20000)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_hiz_cull_flags, 0, "GTA IV/Diagnostics",
                      "HIZ CULL: 1 the pass renders one eye per frame (both on every 8th); 2 reserved (not built); "
                      "4 mode 1 only: the plain lagged test without the sweep; 16 the pass fetches one pixel per texel "
                      "(its fixed cost; such frames are never used: nothing is decided). Hot reload")
    .range(0, 31)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

namespace {
struct HizCullAcc {
  uint32_t key = 0;
  bool in_cmd = false;
  uint32_t draws = 0, indices = 0;
  quest_hiz_cull::Culler* cul = nullptr;
};
thread_local HizCullAcc* t_hiz_cull_dip = nullptr;  // non-null only on the culling thread while the cull is live

struct HizCullThread {
  quest_hiz_cull::Culler cul;
  HizCullAcc acc;
  uint32_t key = 0;  // the frame key of the last command seen
  std::chrono::steady_clock::time_point window_start{};
};
std::atomic<uint64_t> g_hiz_cull_owner{0};       // (frame key << 32) | thread tag of the frame's first culling thread
std::atomic<uint32_t> g_hiz_cull_thread_tags{0};

// The DIP hook (sub_82A3E348) while t_hiz_cull_dip: every phase-31 DIP of the frame, and those under a command.
void HizCullDip(uint8_t* base, uint32_t indices) {
  HizCullAcc& a = *t_hiz_cull_dip;
  if (!a.cul) {  // OCCL 1224 (quest/occl/occl_title.inc): the draws of the command that runs now
    if (a.in_cmd) ++a.draws, a.indices += indices;
    return;
  }
  if (!g_hiz_cull.load(std::memory_order_relaxed)) {
    t_hiz_cull_dip = nullptr;
    return;
  }
  if (gta4::gpu_pass::quest_phase != 31 || HizFrameKey(base) != a.key) return;
  a.cul->AddDip(indices);
  if (a.in_cmd) ++a.draws, a.indices += indices;
}

void HizCullFlush(HizCullThread& t) {
  if (!t.cul.c.frames) return;
  quest_hiz::RecStats rec;
  quest_xr::HizCullRecStats(&rec);
  const uint32_t trip_us = uint32_t(quest_hiz_cull::CullTripOf(quest_xr::HizCullTripUs()).once_ns / 1000);
  const std::string line = quest_hiz_cull::Line(t.cul.c, rec, t.cul.params(), trip_us);
  __android_log_write(ANDROID_LOG_WARN, "GTA4ND", line.c_str());
  t.cul.c = {};
}

// The first phase-31 command of a frame: the 5 s line, guards, camera, new pyramids (+ oracle), the frame verdict.
void HizCullNewFrame(uint8_t* base, HizCullThread& t, uint32_t key, uint32_t mode) {
  const auto t0 = std::chrono::steady_clock::now();
  if (t0 - t.window_start >= std::chrono::seconds(5)) {
    HizCullFlush(t);
    t.window_start = t0;
  }
  static thread_local const uint32_t thread_tag = g_hiz_cull_thread_tags.fetch_add(1, std::memory_order_relaxed) + 1;
  const uint64_t mine = (uint64_t(key) << 32) | thread_tag;
  const uint64_t was = g_hiz_cull_owner.exchange(mine, std::memory_order_relaxed);
  quest_hiz_cull::Guards g;
  g.multi = uint32_t(was >> 32) == key && uint32_t(was) != thread_tag;
  // (as input/context_touch_context.cpp: loading 0x831D5335 u8, cutscene 0x82B977F0 / preparation 0x82B977FC u32)
  g.load = LoadU8(base, 0x831D5335u) != 0;
  g.cutscene = LoadU32(base, 0x82B977F0u) != 0 || LoadU32(base, 0x82B977FCu) != 0;
  quest_hiz_cull::CullCam cam;
  const uint32_t viewport = LoadU32(base, kCurrentViewportGlobal);
  std::array<float, 16> view{}, projection{};
  if (viewport && LoadFiniteGuestFloats(base, viewport + kViewportViewOffset, view) &&
      LoadFiniteGuestFloats(base, viewport + kViewportProjectionOffset, projection))
    cam = quest_hiz_cull::MakeCullCam(view.data(), projection.data(), quest_xr::StereoIpd());
  const quest_hiz_cull::Params p = quest_hiz_cull::ParamsOf(
      mode, REXCVAR_GET(gta4_quest_hiz_cull_k), REXCVAR_GET(gta4_quest_hiz_cull_zmin_cm),
      REXCVAR_GET(gta4_quest_hiz_cull_bias_pm), REXCVAR_GET(gta4_quest_hiz_cull_pad_px),
      REXCVAR_GET(gta4_quest_hiz_cull_age), REXCVAR_GET(gta4_quest_hiz_cull_dmax_cm),
      REXCVAR_GET(gta4_quest_hiz_cull_min_px), REXCVAR_GET(gta4_quest_hiz_cull_flags));
  const bool odd = (std::chrono::duration_cast<std::chrono::milliseconds>(t0.time_since_epoch()).count() / 500) & 1;
  const auto t1 = std::chrono::steady_clock::now();
  t.cul.BeginFrame(key, cam, p, g, odd, [](uint32_t after, quest_hiz_cull::CullDepth* out) {
    return quest_xr::HizCullCopyNewer(after, out);
  });  // (BeginFrame adds its own time: cpu_ns without the oracle, orc_ns)
  t.cul.c.cpu_ns += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
  t.acc = HizCullAcc{};
  t.acc.key = key;
  t.acc.cul = &t.cul;
  t_hiz_cull_dip = &t.acc;
}

// sub_821BB6D8 while gta4_quest_hiz_cull is live (no SDC title bit / rage shadow / SR3).
void HizCullCommand(PPCContext& ctx, uint8_t* base, uint32_t mode) {
  static thread_local std::unique_ptr<HizCullThread> t_state;
  if (gta4::gpu_pass::quest_phase != 31 || g_sr3_mode.load(std::memory_order_relaxed)) {
    __imp__sub_821BB6D8(ctx, base);
    return;
  }
  if (!t_state) t_state = std::make_unique<HizCullThread>();
  HizCullThread& t = *t_state;
  const uint32_t key = HizFrameKey(base);
  if (key != t.key) {
    t.key = key;
    HizCullNewFrame(base, t, key, mode);
  }
  if (!key) {
    __imp__sub_821BB6D8(ctx, base);
    return;
  }
  const auto t0 = std::chrono::steady_clock::now();
  const uint32_t command = ctx.r3.u32;
  const uint64_t entry_key =
      quest_sdc::KeyOf(GuestPointer(base, command + quest_sdc::kKeyOffset), quest_sdc::PhaseSlot(31));
  const quest_hiz_cull::Cmd r = t.cul.Command(entry_key, [&](quest_hiz::Pose* pose, quest_hiz::Vec3* lo,
                                                             quest_hiz::Vec3* hi) {
    quest_hiz::Entry e;
    if (!HizBound(base, command, &e)) return false;
    *pose = e.pose, *lo = e.lo, *hi = e.hi;
    return true;
  });
  if (r.hide) [[unlikely]] {
    // mode 2 / 3: the routine's own "model not loaded" path (loc_821BB888; SdcCommand's d.skip): nothing is set,
    // nothing is drawn; the next commands do not depend on it
    t.cul.Finish(r, false, 0, 0);
    t.cul.c.cpu_ns += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                   std::chrono::steady_clock::now() - t0).count());
    return;
  }
  t.acc.draws = t.acc.indices = 0;
  t.acc.in_cmd = true;
  const auto t1 = std::chrono::steady_clock::now();
  __imp__sub_821BB6D8(ctx, base);
  const auto t2 = std::chrono::steady_clock::now();
  t.acc.in_cmd = false;
  t.cul.Finish(r, true, t.acc.draws, t.acc.indices);
  t.cul.c.cpu_ns += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                 (t1 - t0) + (std::chrono::steady_clock::now() - t2)).count());
}

// Once per present (QuestStatsOnPresent), BEFORE HizOnPresent: latch the mode, tell the renderer. Returns "live"
// (the phase observation).
bool HizCullOnPresent() {
  const uint32_t mode = REXCVAR_GET(gta4_quest_hiz_cull);
  const uint32_t sdc = g_sdc_mode.load(std::memory_order_relaxed);
  const uint32_t rs = g_rage_shadow_mode.load(std::memory_order_relaxed);
  const uint32_t sr3 = g_sr3_mode.load(std::memory_order_relaxed);
  const uint32_t live = (sdc || rs || sr3) ? 0u : mode;
  g_hiz_cull_asked.store(mode != 0, std::memory_order_relaxed);
  g_hiz_cull.store(live, std::memory_order_relaxed);
  const uint32_t pass =
      live ? (quest_hiz_cull::kPassOn | (REXCVAR_GET(gta4_quest_hiz_cull_flags) & quest_hiz_cull::kPassFlags)) : 0u;
  static uint32_t was = 0;
  if (pass != was) quest_xr::HizCullWant(was = pass);
  if (mode) [[unlikely]]
    quest_xr::HizCullTripWant(REXCVAR_GET(gta4_quest_hiz_cull_trip_us));
  static std::chrono::steady_clock::time_point last{};
  if (mode && !live) [[unlikely]] {  // say why every ~5 s
    const auto now = std::chrono::steady_clock::now();
    if (now - last >= std::chrono::seconds(5)) {
      last = now;
      quest_hiz::RecStats rec;
      quest_xr::HizCullRecStats(&rec);
      char head[112];
      std::snprintf(head, sizeof(head), "hiz-cull title=off(sdc=%u rage_shadow=%u sr3=%u) ", sdc, rs, sr3);
      const std::string line =
          head + quest_hiz_cull::Line(quest_hiz_cull::Counters{}, rec, quest_hiz_cull::Params{}, 0);
      __android_log_write(ANDROID_LOG_WARN, "GTA4ND", line.c_str());
    }
  }
  return live != 0;
}
}  // namespace
