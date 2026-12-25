// The sun stagger PHASE 1, LOG ONLY. Included once by gta4_native_hooks.cpp (after the T3 namespace, before the
// cascade hooks). Nothing here writes guest memory, the PPC context or the command stream: every hook runs __imp__
// unchanged and only reads guest memory before / after it. Default 0: the cvar is read every 8th Present into g_sst_on
// (defined next to ShTitleNote); while it is 0 every hook below costs one relaxed load and nothing else runs.
//
// Hooks (new): sub_82273280 (the sun basis, main thread, lr 0x82524610), sub_821BED98 (the clear DLC builder, lr
// 0x82524914 / 0x82524B14), sub_821D6A68 (the per-entity triangle mask, entity+98), sub_82271DE0 (the sun size cull).
// Notes in existing hooks: the cascade begin / end callbacks sub_82272428 / sub_822728D8 (render thread), the three
// draw hooks (DrawPrimitiveUP commit / DrawPrimitive / DrawIndexedPrimitive), the VS / PS constant setters (c60..c63),
// sub_821D6DD0 (the entity of the cull), the Present (sub_82A467D8: window, lines). The new hooks are named by address
// in this file, so tools/direct_calls.py keeps their generated calls indirect (`apply`) and `check` passes.
//
// Lines (logcat tag LibertyRecomp via QuestLogLong, every 150 Presents while on; "sst-id" once per process):
//   sst-id     one-time identities (slot base, mark-triangle constants, the cascade ids, axis norms, first c60 bytes)
//   sst-u7     per cascade id: begins / mark draws / caster draws (max) / end-callback draws / render us, per frame
//   sst-u1     one detail frame per window: every draw inside a begin or end callback (state, ds, vertices) and the
//              first caster of each cascade (state) + casters whose stencil state differs from that first caster
//   sst-u2     loop ids *0x830329E0..*0x82AAA15C, the cascade ids the begin callback compares, *0x82B85394
//   sst-u3     the two clear DLCs (lr 82524914 / 82524B14): fields +0 +4 +8 +12(f) +16 +20/+21/+22
//   sst-u4     c60..c63 uploads per (stage, LR): equal to the consumer / producer slot +128 (raw or transposed)
//   sst-u5     the triangle masks: per-bit / popcount / mask 15 (flag, apex overlap) / the 4 m centre square set
//   sst-l1     the double buffer at sub_82273280 entry / exit and the write sets of the call (L1-L3)
//   sst-u8     camera motion, re-centre rates per threshold (3D and in the light plane), triggers at 2 m, K10 fields
//   sst-u10    the size cull: thresholds, kept / culled, the x2 dry run (all and beyond 30 m) by vehicle / ped / other
//   sst-2a     phase 2a (slice 1 (a)): the host clear (flags / depth_bits / stencil / DS) of the two sun clear DLCs at
//              their execution (the executor sub_821BCA78 -- hooked in gta4_phone_trace_hooks.inc -- keyed by DLC +4),
//              the mask-vs-basis order, cascade 0 split by T-hold's verdict (begin / first caster / submits: the wait
//              site), the producer slot +208 (changes, last value)
// Slice 1 (gta4_sun_stagger.inc, gta4_quest_sun_stagger): the basis hook below also runs the hold after the log's exit
// (the log sees the title's own output).
REXCVAR_DEFINE_UINT32(gta4_quest_sun_stagger_log, 0, "GTA IV/Graphics/Shadows",
                      "A4 sun stagger phase 1: 1 = log-only census of U1-U10 (sst-* lines every 150 frames; "
                      "nothing else). Reads only: rendering and guest state never change")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

// A4 far-caster cull (small far casters may lose their sun shadow, RDR1 level): a caster the title's own size cull
// KEPT is culled when it is not a vehicle or ped (entity+40 type 2 / 3), lies beyond _m metres from the camera, and
// its radius / distance ratio is below factor x the title's threshold. 0 = off. Line `shadow-far-cull` every 300
// Presents.
// Default 3: shadows of far casters are dropped.
REXCVAR_DEFINE_DOUBLE(gta4_quest_shadow_far_cull, 3.0, "GTA IV/Graphics/Shadows",
                      "Sun shadow far-caster cull: cull kept casters (not vehicles / peds) beyond "
                      "gta4_quest_shadow_far_cull_m whose screen size is below this factor x the title's threshold "
                      "(0 = off, 2 = RDR1-like)")
    .range(0.0, 4.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_shadow_far_cull_m, 30.0, "GTA IV/Graphics/Shadows",
                      "Sun shadow far-caster cull: minimum camera distance in metres")
    .range(0.0, 1000.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// quest/vr/gta4_vr_carshadow_logic.h: Default 2: a held map made the shadows on cars flicker while driving.
// debug.gta4.car_shadow 0..4, when set, wins (1 = OWN CAR OFF, 0 = the game) ; debug.gta4.car_shadow_log 1 = one
// `car-shadow-log` line per decided frame.
REXCVAR_DEFINE_UINT32(gta4_quest_shadow_moving, 2, "GTA IV/Graphics/Shadows",
                      "Casters left out of a sun atlas that can be held (their shadow would lag and flicker): 0 = none "
                      "(the game), 1 = the player's occupied vehicle and the peds in it, 2 = also every moving vehicle "
                      "and the peds in it, 3 = also moving peds on foot; nothing with SUN SHADOWS EVERY FRAME. 4 = no "
                      "vehicle casts a sun shadow at all")
    .range(0, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
// quest/vr/gta4_vr_carblob_logic.h; the renderer's pass: quest/vr/gta4_vr_carblob.inc: 1 = a blob sun shadow under the
// casters gta4_quest_shadow_moving leaves out of the held atlas. The title collects them at the sun size cull below
// (ScsDropCaster -> CarBlobCollect) and hands each frame's list to the renderer at the first cascade begin
// (CarBlobEmit, QuestShadowDecisionCommand op kOpCarBlob; k / lmax / sun_ref ride in every part: the renderer is
// another .so). 0 or shadow_moving 0 / 4: nothing runs beyond a relaxed load in the cull, the cascade begin and the
// Present. Default 1, with shadow_moving 2 (a moving car keeps a shadow under it).
REXCVAR_DEFINE_UINT32(gta4_quest_car_blob, 1, "GTA IV/Graphics/Shadows",
                      "S1 step 2: 1 = a simple blob sun shadow under the casters gta4_quest_shadow_moving leaves out of "
                      "the held sun atlas (never lags: this frame's matrix, this frame's depth). 0 = off. Needs "
                      "gta4_quest_shadow_moving 1..3; lines car-blob (300 Presents) / car-blob-render")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_car_blob_k, 0.55, "GTA IV/Graphics/Shadows",
                      "S1 step 2: the blob's darkening at full sun (HDR x (1 - k mask))")
    .range(0.0, 1.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_car_blob_lmax_m, 6.0, "GTA IV/Graphics/Shadows",
                      "S1 step 2: the longest throw of the blob along the sun direction, metres (a low sun)")
    .range(0.5, 30.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_DOUBLE(gta4_quest_car_blob_sun_ref, 1.0, "GTA IV/Graphics/Shadows",
                      "S1 step 2: the sun luminance (ps0 c18.rgb x c18.w) at which the blob reaches k; below it the "
                      "blob fades in proportion (overcast, dusk). The car-blob-render line prints the measured sun_y_avg")
    .range(0.001, 100.0)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

#if defined(__ANDROID__)
namespace {
// far-caster cull state (latched every 8th Present with the stagger log's cvar)
std::atomic<float> g_sfc_factor{0.0f}, g_sfc_far_m{30.0f};
// The level (latched as g_sfc_factor), the phase under test, the counters of the 300-Present line.
std::atomic<uint32_t> g_scs_level{0};
std::atomic<uint64_t> g_scs_own{0}, g_scs_ped{0}, g_scs_phase{0}, g_scs_mveh{0}, g_scs_mped{0};
uint32_t g_scs_log_countdown = 300;     // the Present thread
std::atomic<bool> g_scs_can_hold{true};  // gta4_vr_carshadow::CanHold (SUN SHADOWS EVERY FRAME / OFF: false)
std::atomic<uint64_t> g_scs_unknown{0};  // left out for want of a second look (no blob on that frame)
// the flicker log (debug.gta4.car_shadow_log 1)
std::atomic<bool> g_scs_flog{false};
std::atomic<uint8_t*> g_scs_base{nullptr};
gta4_vr_carshadow::FlickerLog g_scs_flicker;
thread_local uint32_t t_scs_phase = 0;  // sub_821D6DD0's phase (set by its hook while the level is on)
// gta4_quest_car_blob: latched with g_scs_level (on = car_blob and shadow_moving both set); the render frame's list
// went out (reset at the Present); the emission sequence; the per-frame lists of the culls.
std::atomic<bool> g_cb_on{false}, g_cb_emitted{false};
std::atomic<uint32_t> g_cb_seq{0};
gta4_vr_carblob::Collector g_cb_collector;
gta4_vr_carblob::NightGate g_cb_night;  // the Present thread (CarBlobEmit)
std::atomic<uint64_t> g_sfc_tests{0}, g_sfc_kept{0}, g_sfc_dropped{0}, g_sfc_noentity{0};
uint32_t g_sfc_log_countdown = 300;
// ---- guest addresses (A4; G = generated/gta4_recomp.N.cpp) ----
// The basis slot: 0x82C595C0 + *0x82B307A0 * 256 (G11:23322-23326 and G37:8396-8402: lis -32058, addi -27200 = 0x82C595C0;
// not 0x82C59AC0). Receivers pick *0x82B307A4 or *0x82B307A0 by a thread bit (G11 sub_82275068).
constexpr uint32_t kSstSlotBase = 0x82C595C0u, kSstSlotStride = 256u;
constexpr uint32_t kSstProducerIndex = 0x82B307A0u, kSstConsumerIndex = 0x82B307A4u;
constexpr uint32_t kSstApex = 0x82C58C30u;      // the mask's 2D apex (x, y in the diagonal-axis space; G5:43090-43110)
constexpr uint32_t kSstAxes = 0x82C5D560u;      // the mask's diagonal axes: A at +0..+8, B at +16..+24
constexpr uint32_t kSstSplitCache = 0x82C5D550u, kSstSplitCacheSize = 0xB0u;  // 0x82C5D550..0x82C5D5FF (L2)
constexpr uint32_t kSstCullRef = 0x82C58C80u, kSstCullScale = 0x82A988A8u;  // sub_82271DE0's threshold factors
constexpr uint32_t kSstCamera = 0x82C5D470u;    // sub_82271DE0's camera position
constexpr uint32_t kSstLoopFirst = 0x830329E0u, kSstLoopEnd = 0x82AAA15Cu, kSstAllFlag = 0x82B85394u;
// the cascade ids the begin callback sub_82272428 compares r3 with (G11:20624-20900: 0x82C65E80, then 0x82A988B4..)
constexpr std::array<uint32_t, 4> kSstCascadeIds = {0x82C65E80u, 0x82A988B4u, 0x82A988B0u, 0x82A988ACu};
// the begin callback's vertex constants (f31 = 0x82000A34, f30 = 0x82000D48, f29 = 0x820AECF4)
constexpr std::array<uint32_t, 3> kSstMarkConsts = {0x82000A34u, 0x82000D48u, 0x820AECF4u};
constexpr uint32_t kSstBasisLr = 0x82524610u;
constexpr std::array<uint32_t, 2> kSstClearLr = {0x82524914u, 0x82524B14u};
constexpr std::array<uint32_t, 2> kSstRecvLr = {0x828DFFC4u, 0x828E0254u};
constexpr uint32_t kSstWindow = 150;
constexpr uint32_t kSstSlots = 8;  // cascade ids 0..6, 7 = any other

float SstF(uint8_t* base, uint32_t a) { return LoadF32(base, a); }
uint64_t SstHash(uint8_t* base, uint32_t a, uint32_t n) { return XXH3_64bits(GuestPointer(base, a), n); }
uint32_t SstSlot(uint32_t index) { return kSstSlotBase + (index & 1u) * kSstSlotStride; }
int64_t SstNowNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// ---- render side (U1, U7): the cascade callbacks and the draws between them ----
struct SstState {  // the guest device's draw state (core/draw_state.h DecodeFixedState offsets)
  uint32_t ds_packed = 0, z_en = 0, st_en = 0, cwm = 0, cull = 0, ds_surface = 0;
  uint8_t ref = 0, mask = 0, wmask = 0, bref = 0, bmask = 0, bwmask = 0;
  bool operator==(const SstState&) const = default;
};
SstState SstReadState(uint8_t* base, uint32_t device) {
  SstState s;
  s.ds_packed = LoadU32(base, device + 10548);
  s.z_en = LoadU32(base, device + 11868);
  s.st_en = LoadU32(base, device + 11872);
  s.cwm = LoadU32(base, device + 10460) & 0xFFFFu;
  s.cull = LoadU32(base, device + 10568) & 7u;
  s.ds_surface = LoadU32(base, device + kDepthStencilOffset);
  s.ref = LoadU8(base, device + 10499);
  s.mask = LoadU8(base, device + 10498);
  s.wmask = LoadU8(base, device + 10497);
  s.bref = LoadU8(base, device + 10495);
  s.bmask = LoadU8(base, device + 10494);
  s.bwmask = LoadU8(base, device + 10493);
  return s;
}
// st=<en>:<func>/<fail>/<zfail>/<pass> ref/mask/wmask, ccw=<func>/<fail>/<zfail>/<pass> bref/bmask/bwmask (two-sided),
// z=<en>/<func>/<write>, cull, cwm, ds (D3DCMP: 0 never .. 7 always; ops: 0 keep 1 zero 2 replace ..)
std::string SstStateText(const SstState& s) {
  const uint32_t d = s.ds_packed;
  return fmt::format("st={}:{}/{}/{}/{} r{:02X}/m{:02X}/w{:02X} ccw{}={}/{}/{}/{} r{:02X}/m{:02X}/w{:02X} z={}/{}/{} "
                     "cull={} cwm={:X} ds={:08X}",
                     s.st_en, (d >> 8) & 7, (d >> 11) & 7, (d >> 17) & 7, (d >> 14) & 7, s.ref, s.mask, s.wmask,
                     (d >> 7) & 1, (d >> 20) & 7, (d >> 23) & 7, (d >> 29) & 7, (d >> 26) & 7, s.bref, s.bmask,
                     s.bwmask, s.z_en, (d >> 4) & 7, (d >> 2) & 1, s.cull, s.cwm, s.ds_surface);
}
uint64_t SstStencilKey(const SstState& s) {  // what separates the caster groups (func, ops, ref, masks)
  return uint64_t(s.ds_packed & 0xFFFFFF80u) << 32 | uint64_t(s.ref) | uint64_t(s.mask) << 8 |
         uint64_t(s.wmask) << 16 | uint64_t(s.st_en & 0xFFu) << 24;
}
struct SstDrawRec {
  int32_t cascade = -1;
  uint8_t stage = 0;  // 1 inside the begin callback, 3 inside the end callback
  uint8_t kind = 0;   // 0 DrawPrimitiveUP, 1 DrawPrimitive, 2 DrawIndexedPrimitive
  uint32_t prim = 0, count = 0, stride = 0;
  SstState st;
  std::array<std::array<float, 3>, 6> v{};
  uint32_t nv = 0;
};
struct SstCascadeAcc {
  uint64_t begins = 0, marks = 0, casters = 0, ends = 0, ns = 0, unmatched = 0;
  uint32_t casters_max = 0;
};
struct SstGroupDetail {
  bool have = false;
  SstState first;
  uint32_t casters = 0, st_diff = 0, prim = 0, kind = 0;
};
struct SstRender {  // g_sst_render_mutex
  uint32_t frames = 0, pass_frames = 0;
  std::array<SstCascadeAcc, kSstSlots> acc{};
  std::array<SstCascadeAcc, kSstSlots> frame{};  // this frame
  bool detail_armed = true, detail_taken = false;
  std::vector<SstDrawRec> detail;
  std::array<SstGroupDetail, kSstSlots> groups{};
  uint64_t window = 0;
};
std::mutex g_sst_render_mutex;
SstRender g_sst_render;

// ---- phase 2a (slice 1 (a); log only) ----
// sst-2a: (1) the host clear of the sun's two D+S clear DLCs at their EXECUTION (sub_821BCA78, r3 = the DLC, matched to
// the builder call by (DLC, +4): the 14-bit per-DLC counter of +4, C8) -- depth_bits / DS / flags / stencil of the
// device Clear sub_82A457B0 inside it (C2: f1 = 1 - (+12) when 0x82B0B469 == 0 and 0x82B0B494 == 0x1A220197);
// (2) the order of the triangle masks (sub_821D6A68, worker threads) against the frame's basis call: masks per basis
// interval, the first mask after the basis exit and the last mask before the next basis entry (ms), masks that ran
// while the basis call (and the hold's overwrite) was in flight (race); (3) cascade 0 split by T-hold's verdict of the
// frame (hold / redraw / other): the begin callback, begin exit -> first caster note, the first caster's submit, every
// submit inside c0 (SubmitNativeCommand: the wait site), the rest; (4) the producer slot +208 (an input of the basis
// call, C5): changes per call, its last 4 floats.
struct SstHostClear {
  uint64_t execs = 0, host = 0, submitted = 0, changed = 0, multi = 0;
  uint32_t dlc = 0, w4 = 0, flags = 0, ds = 0, stencil = 0, dlc_clear = 0;
  uint64_t depth_bits = 0;
};
struct SstC0 {  // per verdict: frames and summed ns (sub: after the begin callback; begin_sub: inside it)
  uint64_t n = 0, total = 0, begin = 0, gap = 0, gap_n = 0, first_sub = 0, first_n = 0, sub = 0, sub_n = 0, casters = 0;
  uint64_t begin_sub = 0, begin_sub_n = 0;
  uint64_t sub_max = 0, total_max = 0;
};
struct Sst2a {  // g_sst_2a_mutex
  std::array<SstHostClear, 2> clr{};
  uint64_t exec_unknown = 0;  // sun clear keys seen at the builder that never executed (ring overwritten)
  // (2) the mask order
  uint64_t intervals = 0, masks = 0, race = 0, with_masks = 0;
  double first_sum = 0, first_min = 1e30, first_max = 0, last_sum = 0, last_min = 1e30, last_max = 0, ival_sum = 0;
  // (3) c0 by verdict: 0 hold, 1 redraw, 2 other / undecided / another thread
  std::array<SstC0, 3> c0{};
  // (4) +208
  uint64_t s208_chg = 0;
  std::array<float, 4> s208{};
};
std::mutex g_sst_2a_mutex;
Sst2a g_sst_2a;
struct SstClearKey {
  uint32_t dlc = 0, w4 = 0;
  uint8_t idx = 0;
  bool valid = false;
  bool executed = false;
};
std::array<SstClearKey, 16> g_sst_clear_keys{};  // g_sst_2a_mutex: the builder's recent sun clear DLCs
uint32_t g_sst_clear_key_next = 0;
thread_local int8_t t_sst_clr = -1;  // the sun clear (0 / 1) whose DLC executes on this thread, -1 none
thread_local uint32_t t_sst_clr_dlc = 0;
thread_local uint32_t t_sst_clr_hosts = 0;
// (2): the basis call in flight (entry .. after the hold): g_sst_basis_seq is odd while it runs (+1 at the entry, +1
// after the hold); its last exit, the masks since then (any thread)
std::atomic<uint32_t> g_sst_basis_seq{0};
std::atomic<int64_t> g_sst_basis_exit_ns{0}, g_sst_basis_entry_ns{0};
std::atomic<uint64_t> g_sst_ord_masks{0}, g_sst_ord_race{0};
std::atomic<int64_t> g_sst_ord_first{0}, g_sst_ord_last{0};

// the executing cascade on this thread (the callbacks and the draws run on the render thread)
struct SstCur {
  int32_t cascade = -1;
  uint8_t stage = 0;  // 0 none, 1 begin callback, 2 casters, 3 end callback
  uint32_t marks = 0, casters = 0, ends = 0;
  int64_t t0 = 0;
  int64_t begin_exit = 0, begin_ns = 0, gap_first = -1;  // (2a (3))
  uint64_t begin_sub_ns = 0, begin_sub_n = 0;  // (2a (3)) the submissions inside the begin callback (the U1 marks...)
  bool detail = false;
  std::vector<SstDrawRec> recs;
  SstGroupDetail group;
  uint64_t first_key = 0;
  bool orphan = false;  // an end callback without a begin on this thread
};
thread_local SstCur t_sst;
uint32_t SstSlotOf(int32_t cascade) { return uint32_t(cascade) < kSstSlots - 1 ? uint32_t(cascade) : kSstSlots - 1; }

// (2a (3)) T-hold's verdict of this frame on the render (Present) thread: 0 hold, 1 redraw, 2 other / unknown.
uint32_t SstVerdictIndex() {
  if (!t_m28_present_thread || !g_thold_title.decided) return 2;
  return g_thold_title.verdict == quest_thold::Verdict::kHold     ? 0
         : g_thold_title.verdict == quest_thold::Verdict::kRedraw ? 1
                                                                   : 2;
}
// (2a (3)) cascade 0 of this thread ended (or was cut by the next begin): its split by the frame's verdict.
GTA4_HOOK_COLD void SstCommitC0(const SstCur& c, int64_t ns, bool matched) {
  t_sst_time_submit = false;
  t_sst_first_pending = false;
  if (!matched || c.orphan || !c.begin_exit) return;
  const uint32_t vi = SstVerdictIndex();
  std::lock_guard lock(g_sst_2a_mutex);
  SstC0& r = g_sst_2a.c0[vi];
  ++r.n;
  r.total += uint64_t(std::max<int64_t>(ns, 0));
  r.total_max = std::max<uint64_t>(r.total_max, uint64_t(std::max<int64_t>(ns, 0)));
  r.begin += uint64_t(std::max<int64_t>(c.begin_ns, 0));
  if (c.gap_first >= 0) {
    r.gap += uint64_t(c.gap_first);
    ++r.gap_n;
  }
  // the first caster's submit: redraw frames only (on hold frames the casters are dropped, so the next submission
  // after the first caster note is some later non-caster command)
  if (t_sst_submit_first && vi == 1) {
    r.first_sub += t_sst_submit_first;
    ++r.first_n;
  }
  r.begin_sub += c.begin_sub_ns;
  r.begin_sub_n += c.begin_sub_n;
  r.sub += t_sst_submit_ns;
  r.sub_n += t_sst_submit_n;
  r.sub_max = std::max(r.sub_max, t_sst_submit_max);
  r.casters += c.casters;
}
GTA4_HOOK_COLD void SstCommitCascade(bool matched) {
  auto& c = t_sst;
  if (c.cascade < 0 && !c.stage) return;
  const int64_t ns = c.t0 ? SstNowNs() - c.t0 : 0;
  if (c.cascade == 0) SstCommitC0(c, ns, matched);
  std::lock_guard lock(g_sst_render_mutex);
  auto& f = g_sst_render.frame[SstSlotOf(c.cascade)];
  ++f.begins;
  f.marks += c.marks;
  f.casters += c.casters;
  f.ends += c.ends;
  f.ns += uint64_t(std::max<int64_t>(ns, 0));
  if (!matched) ++f.unmatched;
  if (c.detail) {
    for (const SstDrawRec& r : c.recs)
      if (g_sst_render.detail.size() < 48) g_sst_render.detail.push_back(r);
    auto& g = g_sst_render.groups[SstSlotOf(c.cascade)];
    if (!g.have && c.group.have) g = c.group;
  }
  c = {};
}
GTA4_HOOK_COLD void SstBeginEnter(int32_t cascade) {
  if (t_sst.stage) SstCommitCascade(false);  // a begin without the previous end
  bool detail = false;
  {
    std::lock_guard lock(g_sst_render_mutex);
    detail = g_sst_render.detail_armed && !g_sst_render.detail_taken;
  }
  t_sst.cascade = cascade;
  t_sst.stage = 1;
  t_sst.t0 = SstNowNs();
  t_sst.detail = detail;
  if (cascade == 0) {  // (2a (3)) time this cascade's submissions (SstTimedSubmit)
    t_sst_submit_ns = t_sst_submit_n = t_sst_submit_max = t_sst_submit_first = 0;
    t_sst_first_pending = false;
    t_sst_time_submit = true;
  }
}
GTA4_HOOK_COLD void SstBeginExit() {
  if (t_sst.stage != 1) return;
  t_sst.stage = 2;
  t_sst.begin_exit = SstNowNs();
  t_sst.begin_ns = t_sst.begin_exit - t_sst.t0;
  if (t_sst.cascade == 0) {  // (2a (3)) the begin callback's own submissions (the U1 marks, T-hold's record when it
                             // decides there) go apart: sub_us counts only the submissions after the callback
                             // (they were in both begin_us and sub_us, so rest_us came out too low)
    t_sst.begin_sub_ns = t_sst_submit_ns;
    t_sst.begin_sub_n = t_sst_submit_n;
    t_sst_submit_ns = t_sst_submit_n = t_sst_submit_max = t_sst_submit_first = 0;
    t_sst_first_pending = false;
  }
}
GTA4_HOOK_COLD void SstEndEnter(int32_t cascade) {
  if (!t_sst.stage) {  // an end without a begin on this thread
    t_sst.cascade = cascade;
    t_sst.t0 = SstNowNs();
    t_sst.orphan = true;
  }
  t_sst.stage = 3;
}
GTA4_HOOK_COLD void SstEndExit() { SstCommitCascade(!t_sst.orphan); }

GTA4_HOOK_COLD void SstDrawNoteBody(uint8_t* base, uint32_t device, uint32_t kind, uint32_t prim, uint32_t count,
                                    uint32_t up_data, uint32_t up_stride) {
  auto& c = t_sst;
  if (c.stage == 2) {
    ++c.casters;
    if (c.casters <= 2 && c.cascade == 0) [[unlikely]] {  // (2a (3)) the first caster: its gap and its submit
      if (c.casters == 1) {
        c.gap_first = SstNowNs() - c.begin_exit;
        t_sst_first_pending = true;  // (SstTimedSubmit: the next submission, unless the draw was dropped)
      } else {
        t_sst_first_pending = false;
      }
    }
    if (!c.detail || !device) return;
    const SstState s = SstReadState(base, device);
    const uint64_t key = SstStencilKey(s);
    if (!c.group.have) {
      c.group.have = true;
      c.group.first = s;
      c.group.prim = prim;
      c.group.kind = kind;
      c.first_key = key;
    } else if (key != c.first_key) {
      ++c.group.st_diff;
    }
    c.group.casters = c.casters;
    return;
  }
  if (c.stage == 1) ++c.marks;
  else ++c.ends;
  if (!c.detail || !device || c.recs.size() >= 12) return;
  SstDrawRec r;
  r.cascade = c.cascade;
  r.stage = c.stage;
  r.kind = uint8_t(kind);
  r.prim = prim;
  r.count = count;
  r.stride = up_stride;
  r.st = SstReadState(base, device);
  if (up_data && up_stride >= 12) {
    r.nv = std::min<uint32_t>(count, uint32_t(r.v.size()));
    for (uint32_t i = 0; i < r.nv; ++i)
      for (uint32_t k = 0; k < 3; ++k) r.v[i][k] = SstF(base, up_data + i * up_stride + 4 * k);
  }
  c.recs.push_back(r);
}
void SspDrawNote();  // (gta4_sun_stagger.inc: the spread dry run's caster count)
// The draw hooks. Off: one relaxed load (two with the spread's); on, outside a sun cascade: one thread_local load more.
inline void SstDrawNote(uint8_t* base, uint32_t device, uint32_t kind, uint32_t prim, uint32_t count,
                        uint32_t up_data = 0, uint32_t up_stride = 0) {
  if (g_ssp_mode.load(std::memory_order_relaxed)) [[unlikely]] SspDrawNote();
  if (!g_sst_on.load(std::memory_order_relaxed)) [[likely]] return;
  if (!t_sst.stage) return;
  SstDrawNoteBody(base, device, kind, prim, count, up_data, up_stride);
}

// ---- main thread: the basis (L1-L3, U2, U8, K10) and the clear DLCs (U3) ----
struct SstClearRow {
  uint64_t n = 0, changed = 0;
  uint32_t dlc = 0, w0 = 0, w4 = 0, w8 = 0, w16 = 0;
  float clear = 0;
  uint8_t b20 = 0, b21 = 0, b22 = 0;
};
struct SstHeld {
  bool have = false;
  std::array<float, 3> cam{};
  std::array<std::array<float, 3>, 3> rows{};
  std::array<float, 5> f{};
};
constexpr std::array<uint32_t, 5> kSstK10 = {16, 20, 24, 44, 52};
constexpr std::array<float, 4> kSstRecentreM = {1.0f, 2.0f, 3.0f, 4.0f};
struct SstMain {  // g_sst_main_mutex
  // L3 / L1
  uint64_t calls = 0, other_lr = 0, p_eq_c = 0, flips = 0, entry_eq_own = 0, entry_eq_prev = 0, call_changed = 0,
           cons_eq_prev = 0;
  uint32_t last_other_lr = 0;
  // L2: 0 apex 16 B, 1 split cache 0x82C5D550..5FF, 2 cull ref 4 B, 3 camera 16 B
  std::array<uint64_t, 4> by_call{}, vs_prev{};
  // U2
  int32_t first_min = INT32_MAX, first_max = INT32_MIN, end_min = INT32_MAX, end_max = INT32_MIN;
  std::array<int32_t, 4> ids{};
  uint64_t all_flag = 0;
  // K10 fields +16 +20 +24 +44 +52
  std::array<float, 5> fmin{}, fmax{};
  std::array<uint64_t, 5> fchg{};
  bool fhave = false;
  // the basis rows +64 / +80 / +96: frames changed, the largest per-frame angle (deg)
  std::array<uint64_t, 3> row_chg{};
  std::array<double, 3> row_deg_max{};
  // U8
  double move_sum = 0, move_max = 0, apex_off_sum = 0, apex_off_max = 0, lz_dev_max = 0;
  uint64_t moves = 0, cuts = 0;
  std::array<uint64_t, 4> rec3d{}, rec2d{};
  std::array<uint64_t, 5> trig{};  // at 2 m: cut, move, rot, range (+20/+24/+44/+52), (unused)
  // U3
  std::array<SstClearRow, 2> clears{};
};
// across windows (the previous frame / the simulated held bases)
struct SstMainCarry {
  std::array<uint64_t, 2> slot_hash{};
  std::array<bool, 2> slot_have{};
  uint64_t prev_exit = 0;
  bool prev_have = false;
  uint32_t prev_p = 0;
  std::array<uint64_t, 4> reg_prev{};
  bool reg_have = false;
  std::array<float, 5> f_prev{};
  std::array<std::array<float, 3>, 3> rows_prev{};
  bool rows_have = false;
  std::array<float, 3> cam_prev{};
  bool cam_have = false;
  std::array<std::array<float, 3>, 4> held3d{}, held2d{};
  bool held_have = false;
  SstHeld held;  // the 2 m trigger simulation
  uint64_t s208_prev = 0;  // (2a (4)) the producer slot +208 at the previous call's exit
  bool s208_have = false;
};
std::mutex g_sst_main_mutex;
SstMain g_sst_main;
SstMainCarry g_sst_carry;

std::array<float, 3> SstVec3(uint8_t* base, uint32_t a) { return {SstF(base, a), SstF(base, a + 4), SstF(base, a + 8)}; }
double SstLen(const std::array<float, 3>& v) { return std::sqrt(double(v[0]) * v[0] + double(v[1]) * v[1] + double(v[2]) * v[2]); }
std::array<float, 3> SstSub(const std::array<float, 3>& a, const std::array<float, 3>& b) {
  return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
double SstDot(const std::array<float, 3>& a, const std::array<float, 3>& b) {
  return double(a[0]) * b[0] + double(a[1]) * b[1] + double(a[2]) * b[2];
}
double SstAngleDeg(const std::array<float, 3>& a, const std::array<float, 3>& b) {
  const double la = SstLen(a), lb = SstLen(b);
  if (!(la > 0) || !(lb > 0)) return 0;
  return std::acos(std::clamp(SstDot(a, b) / (la * lb), -1.0, 1.0)) * (180.0 / 3.14159265358979323846);
}
bool SstFinite3(const std::array<float, 3>& v) {
  return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
}
std::array<uint64_t, 4> SstRegions(uint8_t* base) {
  return {SstHash(base, kSstApex, 16), SstHash(base, kSstSplitCache, kSstSplitCacheSize), SstHash(base, kSstCullRef, 4),
          SstHash(base, kSstCamera, 16)};
}
struct SstBasisEntry {
  uint32_t lr = 0, p = 0, c = 0;
  uint64_t p_hash = 0;
  std::array<uint64_t, 4> regions{};
};
GTA4_HOOK_COLD void SstBasisEnter(uint8_t* base, uint32_t lr, SstBasisEntry& e) {
  e.lr = lr;
  e.p = LoadU32(base, kSstProducerIndex);
  e.c = LoadU32(base, kSstConsumerIndex);
  e.p_hash = SstHash(base, SstSlot(e.p) + 16, 176);
  e.regions = SstRegions(base);
}
GTA4_HOOK_COLD void SstBasisExit(uint8_t* base, const SstBasisEntry& e) {
  const uint32_t slot = SstSlot(e.p);
  const uint64_t exit_hash = SstHash(base, slot + 16, 176);
  const uint64_t cons_hash = SstHash(base, SstSlot(e.c) + 16, 176);
  const std::array<uint64_t, 4> regions = SstRegions(base);
  std::array<float, 5> f{};
  for (size_t i = 0; i < f.size(); ++i) f[i] = SstF(base, slot + kSstK10[i]);
  std::array<std::array<float, 3>, 3> rows{};
  for (uint32_t r = 0; r < 3; ++r) rows[r] = SstVec3(base, slot + 64 + 16 * r);
  const std::array<float, 3> cam = SstVec3(base, kSstCamera);
  const std::array<float, 3> axis_a = SstVec3(base, kSstAxes), axis_b = SstVec3(base, kSstAxes + 16);
  const float apex_x = SstF(base, kSstApex), apex_y = SstF(base, kSstApex + 4);
  const int32_t first = int32_t(LoadU32(base, kSstLoopFirst)), end = int32_t(LoadU32(base, kSstLoopEnd));
  std::array<int32_t, 4> ids{};
  for (size_t i = 0; i < ids.size(); ++i) ids[i] = int32_t(LoadU32(base, kSstCascadeIds[i]));
  const bool all_flag = LoadU32(base, kSstAllFlag) == 1;
  // (2a (4)) slot +208 (16 B: lvx128 v13,r31,208), an input of the call
  const uint64_t s208 = SstHash(base, slot + 208, 16);
  std::array<float, 4> s208f{};
  for (uint32_t i = 0; i < 4; ++i) s208f[i] = SstF(base, slot + 208 + 4 * i);

  std::lock_guard lock(g_sst_main_mutex);
  auto& m = g_sst_main;
  auto& k = g_sst_carry;
  {
    std::lock_guard lock2a(g_sst_2a_mutex);  // (order: main, then 2a; nothing takes them the other way round)
    if (k.s208_have && s208 != k.s208_prev) ++g_sst_2a.s208_chg;
    g_sst_2a.s208 = s208f;
  }
  k.s208_prev = s208;
  k.s208_have = true;
  ++m.calls;
  if (e.lr != kSstBasisLr) {
    ++m.other_lr;
    m.last_other_lr = e.lr;
  }
  // L1: the double buffer
  if (e.p == e.c) ++m.p_eq_c;
  if (k.prev_have && e.p != k.prev_p) ++m.flips;
  k.prev_p = e.p;
  const uint32_t pi = e.p & 1u;
  if (k.slot_have[pi] && e.p_hash == k.slot_hash[pi]) ++m.entry_eq_own;  // untouched since this call wrote it
  if (k.prev_have && e.p_hash == k.prev_exit) ++m.entry_eq_prev;         // copied at the flip
  if (exit_hash != e.p_hash) ++m.call_changed;
  if (k.prev_have && cons_hash == k.prev_exit) ++m.cons_eq_prev;         // the consumer slot = last call's output
  k.slot_hash[pi] = exit_hash;
  k.slot_have[pi] = true;
  k.prev_exit = exit_hash;
  k.prev_have = true;
  // L2: what this call writes, what changes frame to frame
  for (size_t i = 0; i < regions.size(); ++i) {
    if (regions[i] != e.regions[i]) ++m.by_call[i];
    if (k.reg_have && regions[i] != k.reg_prev[i]) ++m.vs_prev[i];
  }
  k.reg_prev = regions;
  k.reg_have = true;
  // U2
  m.first_min = std::min(m.first_min, first);
  m.first_max = std::max(m.first_max, first);
  m.end_min = std::min(m.end_min, end);
  m.end_max = std::max(m.end_max, end);
  m.ids = ids;
  if (all_flag) ++m.all_flag;
  // K10
  for (size_t i = 0; i < f.size(); ++i) {
    if (!m.fhave) {
      m.fmin[i] = m.fmax[i] = f[i];
    } else {
      m.fmin[i] = std::min(m.fmin[i], f[i]);
      m.fmax[i] = std::max(m.fmax[i], f[i]);
    }
    if (k.rows_have && std::bit_cast<uint32_t>(f[i]) != std::bit_cast<uint32_t>(k.f_prev[i])) ++m.fchg[i];
  }
  m.fhave = true;
  for (uint32_t r = 0; r < 3; ++r) {
    if (!k.rows_have) continue;
    if (std::memcmp(rows[r].data(), k.rows_prev[r].data(), sizeof(rows[r])) != 0) ++m.row_chg[r];
    m.row_deg_max[r] = std::max(m.row_deg_max[r], SstAngleDeg(rows[r], k.rows_prev[r]));
  }
  k.f_prev = f;
  k.rows_prev = rows;
  k.rows_have = true;
  // U8: the camera, the apex, the simulated re-centres
  if (SstFinite3(cam)) {
    const double proj_a = SstDot(cam, axis_a) - apex_x, proj_b = SstDot(cam, axis_b) - apex_y;
    const double apex_off = std::sqrt(proj_a * proj_a + proj_b * proj_b);
    if (std::isfinite(apex_off)) {
      m.apex_off_sum += apex_off;
      m.apex_off_max = std::max(m.apex_off_max, apex_off);
    }
    double move = 0;
    if (k.cam_have) {
      move = SstLen(SstSub(cam, k.cam_prev));
      ++m.moves;
      m.move_sum += move;
      m.move_max = std::max(m.move_max, move);
      if (move > 5.0) ++m.cuts;
    }
    k.cam_prev = cam;
    k.cam_have = true;
    for (size_t t = 0; t < kSstRecentreM.size(); ++t) {
      if (!k.held_have) {
        k.held3d[t] = k.held2d[t] = cam;
        continue;
      }
      if (SstLen(SstSub(cam, k.held3d[t])) > kSstRecentreM[t]) {
        ++m.rec3d[t];
        k.held3d[t] = cam;
      }
      const std::array<float, 3> d = SstSub(cam, k.held2d[t]);
      const double da = SstDot(d, axis_a), db = SstDot(d, axis_b);
      if (std::sqrt(da * da + db * db) > kSstRecentreM[t]) {
        ++m.rec2d[t];
        k.held2d[t] = cam;
      }
    }
    k.held_have = true;
    // the 2 m trigger order: cut, move, basis rotation > 1 degree, range fields changed (K10); +16 only measured (K2)
    auto& h = k.held;
    if (!h.have) {
      h = {true, cam, rows, f};
    } else {
      int why = -1;
      if (move > 5.0) why = 0;
      else if (SstLen(SstSub(cam, h.cam)) > 2.0) why = 1;
      else {
        for (uint32_t r = 0; r < 3 && why < 0; ++r)
          if (SstAngleDeg(rows[r], h.rows[r]) > 1.0) why = 2;
        for (size_t i = 1; i < f.size() && why < 0; ++i)
          if (std::bit_cast<uint32_t>(f[i]) != std::bit_cast<uint32_t>(h.f[i])) why = 3;
      }
      if (std::isfinite(f[0]) && std::isfinite(h.f[0]))
        m.lz_dev_max = std::max(m.lz_dev_max, std::fabs(double(f[0]) - double(h.f[0])));
      if (why >= 0) {
        ++m.trig[size_t(why)];
        h = {true, cam, rows, f};
      }
    }
  }
}
GTA4_HOOK_COLD void SstNoteClear(uint8_t* base, uint32_t lr, uint32_t dlc) {
  if (!dlc) return;
  const uint32_t w0 = LoadU32(base, dlc), w4 = LoadU32(base, dlc + 4), w8 = LoadU32(base, dlc + 8),
                 w16 = LoadU32(base, dlc + 16);
  const float clear = SstF(base, dlc + 12);
  const uint8_t b20 = LoadU8(base, dlc + 20), b21 = LoadU8(base, dlc + 21), b22 = LoadU8(base, dlc + 22);
  {  // (2a (1)) the key its execution is matched by
    std::lock_guard lock(g_sst_2a_mutex);
    SstClearKey& k = g_sst_clear_keys[g_sst_clear_key_next++ % g_sst_clear_keys.size()];
    if (k.valid && !k.executed) ++g_sst_2a.exec_unknown;
    k = {dlc, w4, uint8_t(lr == kSstClearLr[1] ? 1 : 0), true, false};
  }
  std::lock_guard lock(g_sst_main_mutex);
  SstClearRow& r = g_sst_main.clears[lr == kSstClearLr[1] ? 1 : 0];
  if (r.n && (r.w0 != w0 || r.w8 != w8 || r.w16 != w16 || std::bit_cast<uint32_t>(r.clear) != std::bit_cast<uint32_t>(clear) ||
              r.b20 != b20 || r.b21 != b21 || r.b22 != b22))
    ++r.changed;
  ++r.n;
  r.dlc = dlc;
  r.w0 = w0;
  r.w4 = w4;
  r.w8 = w8;
  r.w16 = w16;
  r.clear = clear;
  r.b20 = b20;
  r.b21 = b21;
  r.b22 = b22;
}
// (2a (1)) The clear DLC executor sub_821BCA78 (render thread; the hook is in gta4_phone_trace_hooks.inc): a DLC the
// builder made at one of the sun's two clear LRs, matched by (address, +4).
GTA4_HOOK_COLD bool SstClearExecEnterBody(uint8_t* base, uint32_t dlc) {
  if (!dlc) return false;
  const uint32_t w4 = LoadU32(base, dlc + 4);
  std::lock_guard lock(g_sst_2a_mutex);
  for (SstClearKey& k : g_sst_clear_keys) {
    if (!k.valid || k.dlc != dlc || k.w4 != w4) continue;
    k.executed = true;
    SstHostClear& c = g_sst_2a.clr[k.idx];
    ++c.execs;
    c.dlc = dlc;
    c.w4 = w4;
    c.dlc_clear = LoadU32(base, dlc + 12);
    t_sst_clr = int8_t(k.idx);
    t_sst_clr_dlc = dlc;
    t_sst_clr_hosts = 0;
    return true;
  }
  return false;
}
inline bool SstClearExecEnter(uint8_t* base, uint32_t dlc) {
  if (!g_sst_on.load(std::memory_order_relaxed)) [[likely]] return false;
  return SstClearExecEnterBody(base, dlc);
}
GTA4_HOOK_COLD void SstClearExecExit() {
  if (t_sst_clr_hosts > 1) {
    std::lock_guard lock(g_sst_2a_mutex);
    ++g_sst_2a.clr[uint32_t(t_sst_clr) & 1u].multi;
  }
  t_sst_clr = -1;
  t_sst_clr_dlc = 0;
  t_sst_clr_hosts = 0;
}
// (2a (1)) The device Clear sub_82A457B0 inside a sun clear DLC: what the host is asked to clear d0 / its stencil to.
GTA4_HOOK_COLD void SstNoteHostClearBody(uint8_t* base, uint32_t device, uint32_t flags, uint64_t depth_bits,
                                         uint32_t stencil, bool submitted) {
  ++t_sst_clr_hosts;
  const uint32_t ds = device ? LoadU32(base, device + kDepthStencilOffset) : 0;
  std::lock_guard lock(g_sst_2a_mutex);
  SstHostClear& c = g_sst_2a.clr[uint32_t(t_sst_clr) & 1u];
  if (c.host && (c.flags != flags || c.depth_bits != depth_bits || c.stencil != stencil || c.ds != ds)) ++c.changed;
  ++c.host;
  if (submitted) ++c.submitted;
  c.flags = flags;
  c.depth_bits = depth_bits;
  c.stencil = stencil;
  c.ds = ds;
}
inline void SstNoteHostClear(uint8_t* base, uint32_t device, uint32_t flags, uint64_t depth_bits, uint32_t stencil,
                             bool submitted) {
  if (!g_sst_on.load(std::memory_order_relaxed)) [[likely]] return;
  if (t_sst_clr < 0) return;
  SstNoteHostClearBody(base, device, flags, depth_bits, stencil, submitted);
}
// (2a (2)) A triangle mask call (any thread), before its __imp__: its place against the basis call. Returns the basis
// sequence for SstNoteMaskOrderAfter.
inline uint32_t SstNoteMaskOrder() {
  const int64_t now = SstNowNs();
  g_sst_ord_masks.fetch_add(1, std::memory_order_relaxed);
  int64_t zero = 0;
  g_sst_ord_first.compare_exchange_strong(zero, now, std::memory_order_relaxed);
  g_sst_ord_last.store(now, std::memory_order_relaxed);
  return g_sst_basis_seq.load(std::memory_order_relaxed);
}
// (2a (2)) After the mask's __imp__: a race when the basis call (or the hold's overwrite) was in flight at the mask's
// entry, or started / ended while the mask read the apex / axes (the entry sample alone missed a mask that was still
// reading during the overwrite).
inline void SstNoteMaskOrderAfter(uint32_t seq0) {
  if ((seq0 & 1u) || g_sst_basis_seq.load(std::memory_order_relaxed) != seq0)
    g_sst_ord_race.fetch_add(1, std::memory_order_relaxed);
}
// (2a (2)) The basis call's entry (main thread): the masks of the interval since the previous call's exit.
GTA4_HOOK_COLD void SstOrderAtBasisEntry() {
  const int64_t now = SstNowNs();
  const uint64_t masks = g_sst_ord_masks.exchange(0, std::memory_order_relaxed);
  const uint64_t race = g_sst_ord_race.exchange(0, std::memory_order_relaxed);
  const int64_t first = g_sst_ord_first.exchange(0, std::memory_order_relaxed);
  const int64_t last = g_sst_ord_last.exchange(0, std::memory_order_relaxed);
  const int64_t exit_prev = g_sst_basis_exit_ns.load(std::memory_order_relaxed);
  const int64_t entry_prev = g_sst_basis_entry_ns.exchange(now, std::memory_order_relaxed);
  if (!(g_sst_basis_seq.load(std::memory_order_relaxed) & 1u)) g_sst_basis_seq.fetch_add(1, std::memory_order_relaxed);
  if (!exit_prev || !entry_prev) return;
  std::lock_guard lock(g_sst_2a_mutex);
  auto& a = g_sst_2a;
  ++a.intervals;
  a.masks += masks;
  a.race += race;
  a.ival_sum += double(now - entry_prev) * 1e-6;
  if (!masks || !first || !last) return;
  ++a.with_masks;
  const double f = double(first - exit_prev) * 1e-6, l = double(now - last) * 1e-6;
  a.first_sum += f;
  a.first_min = std::min(a.first_min, f);
  a.first_max = std::max(a.first_max, f);
  a.last_sum += l;
  a.last_min = std::min(a.last_min, l);
  a.last_max = std::max(a.last_max, l);
}
// Slice 1 with the log on (main thread, after SstgBasis): the producer slot as the hold left it becomes the carry's
// "this call's output", so L1's entry_eq_own / cons_eq_prev compare against what the consumer really reads (against the
// title's pre-hold output they dropped to 0 on hold calls, a fake broken double buffer). call_changed stays the title's
// own change.
GTA4_HOOK_COLD void SstBasisAfterHold(uint8_t* base, const SstBasisEntry& e) {
  const uint64_t held_hash = SstHash(base, SstSlot(e.p) + 16, 176);
  std::lock_guard lock(g_sst_main_mutex);
  auto& k = g_sst_carry;
  k.slot_hash[e.p & 1u] = held_hash;
  k.prev_exit = held_hash;
}
// (2a (2)) After the basis call and the hold's overwrite (main thread).
inline void SstOrderAtBasisDone() {
  g_sst_basis_exit_ns.store(SstNowNs(), std::memory_order_relaxed);
  if (g_sst_basis_seq.load(std::memory_order_relaxed) & 1u) g_sst_basis_seq.fetch_add(1, std::memory_order_relaxed);
}

// ---- the scan (any thread): the triangle masks (U5, L4) and the size cull (U10, K12) ----
thread_local uint32_t t_sst_entity = 0;  // sub_821D6DD0's entity (set by its hook while on)
struct SstScan {
  std::atomic<uint64_t> masks{0}, mask_bad{0}, m15{0}, m15_flag{0}, m15_overlap{0}, m15_other{0}, square{0};
  std::array<std::atomic<uint64_t>, 4> bit{}, pop{};
  std::atomic<uint64_t> culls{0}, culled{0}, model_bad{0};
  // [class]: 0 vehicle (entity type 2), 1 ped (3), 2 other; kept / x2 would drop / x2 would drop beyond 30 m
  std::array<std::atomic<uint64_t>, 3> kept{}, x2{}, x2_far{};
  std::atomic<uint32_t> thr_min{0x7F800000u}, thr_max{0}, scale_bits{0}, ref_bits{0};
};
SstScan g_sst_scan;
void SstAtomicMinMax(std::atomic<uint32_t>& lo, std::atomic<uint32_t>& hi, float v) {
  if (!(v >= 0) || !std::isfinite(v)) return;  // non-negative floats order as their bits
  const uint32_t b = std::bit_cast<uint32_t>(v);
  uint32_t cur = lo.load(std::memory_order_relaxed);
  while (b < cur && !lo.compare_exchange_weak(cur, b, std::memory_order_relaxed)) {
  }
  cur = hi.load(std::memory_order_relaxed);
  while (b > cur && !hi.compare_exchange_weak(cur, b, std::memory_order_relaxed)) {
  }
}
// After sub_821D6A68: the mask byte it stored, and the bound it used -- the center its vfunc +76 wrote to r1+80 of its
// frame (= entry r1 - 32, intact after the return) and the radius its vfunc +84 left in f1 (only read after that).
GTA4_HOOK_COLD void SstNoteMask(uint8_t* base, uint32_t entity, uint32_t sp, double radius) {
  auto& s = g_sst_scan;
  if (!entity) return;
  const uint32_t mask = LoadU8(base, entity + 98);
  s.masks.fetch_add(1, std::memory_order_relaxed);
  if (!mask || mask > 15) {
    s.mask_bad.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  for (uint32_t i = 0; i < 4; ++i)
    if (mask & (1u << i)) s.bit[i].fetch_add(1, std::memory_order_relaxed);
  s.pop[std::popcount(mask) - 1].fetch_add(1, std::memory_order_relaxed);
  const std::array<float, 3> c = SstVec3(base, sp - 32);
  const std::array<float, 3> a = SstVec3(base, kSstAxes), b = SstVec3(base, kSstAxes + 16);
  const double d1 = SstDot(a, c) - SstF(base, kSstApex), d2 = SstDot(b, c) - SstF(base, kSstApex + 4);
  const bool geo = SstFinite3(c) && std::isfinite(d1) && std::isfinite(d2) && std::isfinite(radius);
  if (mask == 15) {
    s.m15.fetch_add(1, std::memory_order_relaxed);
    if (LoadU32(base, kSstAllFlag) == 1) s.m15_flag.fetch_add(1, std::memory_order_relaxed);
    else if (geo && d1 * d1 + d2 * d2 < radius * radius) s.m15_overlap.fetch_add(1, std::memory_order_relaxed);
    else s.m15_other.fetch_add(1, std::memory_order_relaxed);
  }
  // mode 6's centre square (live_m 4): light-plane X, Y = (d1 +- d2) / sqrt 2 if A, B are unit right +- up
  if (geo) {
    const double x = (d1 + d2) * 0.70710678118654752, y = (d1 - d2) * 0.70710678118654752;
    if (std::max(std::fabs(x), std::fabs(y)) <= 4.0 + radius) s.square.fetch_add(1, std::memory_order_relaxed);
  }
}
// After sub_82271DE0 (r3 = the bound center, 16-byte aligned by its lvx; f1 = the radius; returns 1 = culled).
GTA4_HOOK_COLD void SstNoteCull(uint8_t* base, uint32_t center, double radius, bool culled) {
  auto& s = g_sst_scan;
  s.culls.fetch_add(1, std::memory_order_relaxed);
  if (culled) s.culled.fetch_add(1, std::memory_order_relaxed);
  const std::array<float, 3> c = SstVec3(base, center & ~0xFu), cam = SstVec3(base, kSstCamera);
  const float scale = SstF(base, kSstCullScale), ref = SstF(base, kSstCullRef);
  const float thr = float(double(scale) * double(ref));
  s.scale_bits.store(std::bit_cast<uint32_t>(scale), std::memory_order_relaxed);
  s.ref_bits.store(std::bit_cast<uint32_t>(ref), std::memory_order_relaxed);
  SstAtomicMinMax(s.thr_min, s.thr_max, thr);
  const std::array<float, 3> d = SstSub(cam, c);  // the title's vsubfp (camera - center)
  const double dist = SstLen(d);
  if (!(dist > 0) || !std::isfinite(dist) || !std::isfinite(radius)) return;
  const double ratio = radius / dist;
  // The model check in the title's own single-precision steps (G11:19637-19673: vsubfp, fmuls, fmadds, fsqrts, fdivs),
  // so a ratio within a float ULP of the threshold does not count as model_bad.
  float sq = float(double(d[0]) * double(d[0]));
  sq = float(std::fma(double(d[1]), double(d[1]), double(sq)));
  sq = float(std::fma(double(d[2]), double(d[2]), double(sq)));
  const float fratio = float(radius / double(float(std::sqrt(double(sq)))));
  if ((double(fratio) < double(thr)) != culled) s.model_bad.fetch_add(1, std::memory_order_relaxed);
  if (culled) return;
  const uint32_t entity = t_sst_entity;
  const uint32_t type = entity ? (LoadU32(base, entity + 40) >> 22) & 0xFu : 0u;
  const size_t cls = type == 2 ? 0 : type == 3 ? 1 : 2;
  s.kept[cls].fetch_add(1, std::memory_order_relaxed);
  if (ratio < 2.0 * thr) {
    s.x2[cls].fetch_add(1, std::memory_order_relaxed);
    if (dist > 30.0) s.x2_far[cls].fetch_add(1, std::memory_order_relaxed);
  }
}

// ---- the receivers (U4): c60..c63 uploads against the slots' +128 ----
struct SstRecvRow {
  uint32_t lr = 0, calls = 0, eq_c = 0, eq_p = 0, eq_ct = 0, eq_pt = 0, none = 0, t15 = 0, t16 = 0, t19 = 0;
  uint8_t stage = 0;
};
struct SstRecv {  // g_sst_recv_mutex
  std::array<SstRecvRow, 16> rows{};
  uint32_t over = 0;
  std::array<uint64_t, 32> frame_set{};  // distinct c60 sets this frame
  uint32_t frame_n = 0, frame_over = 0;
  uint64_t mats_sum = 0;
  uint32_t mats_max = 0;
  bool first_have = false;
  std::array<float, 4> first_c60{}, first_cons{}, first_prod{};
  uint32_t first_lr = 0;
};
std::mutex g_sst_recv_mutex;
SstRecv g_sst_recv;
std::array<uint8_t, 64> SstTranspose(const uint8_t* m) {
  std::array<uint8_t, 64> t{};
  for (uint32_t r = 0; r < 4; ++r)
    for (uint32_t c = 0; c < 4; ++c) std::memcpy(&t[(c * 4 + r) * 4], m + (r * 4 + c) * 4, 4);
  return t;
}

// The VS / PS constant setters (declared next to ShTitleNote): an upload covering c60..c63.
GTA4_HOOK_COLD void SstNoteSetter(uint8_t stage, uint32_t first, uint32_t count, uint32_t source, uint32_t device,
                                  uint32_t lr, uint8_t* base) {
  if (!source || first > 60 || uint64_t(first) + count < 64) return;
  const uint8_t* c60 = GuestPointer(base, source + (60 - first) * 16);
  const uint8_t* cons = GuestPointer(base, SstSlot(LoadU32(base, kSstConsumerIndex)) + 128);
  const uint8_t* prod = GuestPointer(base, SstSlot(LoadU32(base, kSstProducerIndex)) + 128);
  const std::array<uint8_t, 64> c60t = SstTranspose(c60);
  const bool eq_c = std::memcmp(c60, cons, 64) == 0, eq_p = std::memcmp(c60, prod, 64) == 0;
  const bool eq_ct = std::memcmp(c60t.data(), cons, 64) == 0, eq_pt = std::memcmp(c60t.data(), prod, 64) == 0;
  const uint64_t h = XXH3_64bits(c60, 64);
  const uint32_t t15 = device ? LoadU32(base, device + kTextureHandleBase + 15 * 4) : 0;
  const uint32_t t16 = device ? LoadU32(base, device + kTextureHandleBase + 16 * 4) : 0;
  const uint32_t t19 = device ? LoadU32(base, device + kTextureHandleBase + 19 * 4) : 0;
  std::array<float, 4> v{}, vc{}, vp{};
  for (uint32_t i = 0; i < 4; ++i) {
    v[i] = SstF(base, source + (60 - first) * 16 + 4 * i);
    vc[i] = SstF(base, SstSlot(LoadU32(base, kSstConsumerIndex)) + 128 + 4 * i);
    vp[i] = SstF(base, SstSlot(LoadU32(base, kSstProducerIndex)) + 128 + 4 * i);
  }
  std::lock_guard lock(g_sst_recv_mutex);
  auto& u = g_sst_recv;
  bool seen = false;
  for (uint32_t i = 0; i < u.frame_n; ++i)
    if (u.frame_set[i] == h) seen = true;
  if (!seen) {
    if (u.frame_n < u.frame_set.size()) u.frame_set[u.frame_n++] = h;
    else ++u.frame_over;
  }
  const bool known = lr == kSstRecvLr[0] || lr == kSstRecvLr[1];
  if (known && !u.first_have) {
    u.first_have = true;
    u.first_c60 = v;
    u.first_cons = vc;
    u.first_prod = vp;
    u.first_lr = lr;
  }
  SstRecvRow* row = nullptr;
  for (SstRecvRow& r : u.rows) {
    if (r.calls && r.lr == lr && r.stage == stage) {
      row = &r;
      break;
    }
    if (!r.calls) {
      r.lr = lr;
      r.stage = stage;
      row = &r;
      break;
    }
  }
  if (!row) {
    ++u.over;
    return;
  }
  ++row->calls;
  row->eq_c += eq_c;
  row->eq_p += eq_p;
  row->eq_ct += eq_ct;
  row->eq_pt += eq_pt;
  row->none += !(eq_c || eq_p || eq_ct || eq_pt);
  row->t15 = t15;
  row->t16 = t16;
  row->t19 = t19;
}

// ---- the Present: the cvar latch, the frame, the window lines ----
uint32_t g_sst_countdown = 0;  // the Present thread
bool g_sst_id_logged = false;
GTA4_HOOK_COLD void SstLogIdentities(uint8_t* base) {
  std::string s = fmt::format("slot={:08X}+idx*256 P={} C={} marks f31/f30/f29={}/{}/{} ids=", kSstSlotBase,
                              LoadU32(base, kSstProducerIndex), LoadU32(base, kSstConsumerIndex),
                              SstF(base, kSstMarkConsts[0]), SstF(base, kSstMarkConsts[1]), SstF(base, kSstMarkConsts[2]));
  for (uint32_t a : kSstCascadeIds) s += fmt::format("{:08X}:{} ", a, int32_t(LoadU32(base, a)));
  const std::array<float, 3> a = SstVec3(base, kSstAxes), b = SstVec3(base, kSstAxes + 16);
  s += fmt::format("axes |A|={:.4f} |B|={:.4f} A.B={:.4f} A=({:.3f},{:.3f},{:.3f}) B=({:.3f},{:.3f},{:.3f}) "
                   "cull scale={} ref={}",
                   SstLen(a), SstLen(b), SstDot(a, b), a[0], a[1], a[2], b[0], b[1], b[2], SstF(base, kSstCullScale),
                   SstF(base, kSstCullRef));
  {
    std::lock_guard lock(g_sst_recv_mutex);
    const auto& u = g_sst_recv;
    if (u.first_have)
      s += fmt::format(" c60@{:08X}=({},{},{},{}) cons+128=({},{},{},{}) prod+128=({},{},{},{})", u.first_lr,
                       u.first_c60[0], u.first_c60[1], u.first_c60[2], u.first_c60[3], u.first_cons[0],
                       u.first_cons[1], u.first_cons[2], u.first_cons[3], u.first_prod[0], u.first_prod[1],
                       u.first_prod[2], u.first_prod[3]);
    else
      s += " c60@known-LR=none-yet";
  }
  QuestLogLong("sst-id ", s);
}
GTA4_HOOK_COLD void SstLogWindow(uint8_t* base) {
  auto& r = g_sst_render;
  const uint64_t w = ++r.window;
  const double per = 1.0 / double(std::max<uint32_t>(r.frames, 1));
  // U7
  std::string u7 = fmt::format("w={} frames={} pass_frames={}", w, r.frames, r.pass_frames);
  for (uint32_t i = 0; i < kSstSlots; ++i) {
    const auto& a = r.acc[i];
    if (!a.begins) continue;
    u7 += fmt::format(" c{}: begins/f={:.2f} marks/f={:.2f} casters/f={:.1f}(max {}) end/f={:.2f} us/f={:.0f}"
                      " unmatched={}",
                      i == kSstSlots - 1 ? std::string("?") : std::to_string(i), a.begins * per, a.marks * per,
                      a.casters * per, a.casters_max, a.ends * per, double(a.ns) * per * 1e-3, a.unmatched);
  }
  QuestLogLong("sst-u7 ", u7);
  // U1
  std::string u1 = fmt::format("w={} detail={}", w, r.detail_taken ? 1 : 0);
  for (const SstDrawRec& d : r.detail) {
    u1 += fmt::format(" [k{} {} {} prim={} n={} stride={} {}", d.cascade, d.stage == 1 ? "begin" : "end",
                      d.kind == 0 ? "up" : d.kind == 1 ? "dp" : "dip", d.prim, d.count, d.stride, SstStateText(d.st));
    for (uint32_t i = 0; i < d.nv; ++i) u1 += fmt::format(" v({:.3f},{:.3f},{:.4f})", d.v[i][0], d.v[i][1], d.v[i][2]);
    u1 += "]";
  }
  for (uint32_t i = 0; i < kSstSlots; ++i) {
    const auto& g = r.groups[i];
    if (!g.have) continue;
    u1 += fmt::format(" [g{} casters={} st_diff={} first {} prim={} {}]", i, g.casters, g.st_diff,
                      g.kind == 0 ? "up" : g.kind == 1 ? "dp" : "dip", g.prim, SstStateText(g.first));
  }
  QuestLogLong("sst-u1 ", u1);
  // main thread
  SstMain m;
  {
    std::lock_guard lock(g_sst_main_mutex);
    m = g_sst_main;
    g_sst_main = {};
  }
  const double mper = 1.0 / double(std::max<uint64_t>(m.calls, 1));
  QuestLogLong("sst-u2 ", fmt::format("w={} basis_calls={} loop first=[{},{}] end=[{},{}) ids {:08X}={} {:08X}={} "
                                      "{:08X}={} {:08X}={} all_flag(82B85394==1)={}",
                                      w, m.calls, m.first_min, m.first_max, m.end_min, m.end_max, kSstCascadeIds[0],
                                      m.ids[0], kSstCascadeIds[1], m.ids[1], kSstCascadeIds[2], m.ids[2],
                                      kSstCascadeIds[3], m.ids[3], m.all_flag));
  std::string u3 = fmt::format("w={}", w);
  for (size_t i = 0; i < m.clears.size(); ++i) {
    const SstClearRow& c = m.clears[i];
    u3 += fmt::format(" clr@{:08X}: n/f={:.2f} changed={} dlc={:08X} +0={:08X} +4={:08X} +8={:08X} +12(clear)={} "
                      "+16={:08X} +20/21/22={}/{}/{}",
                      kSstClearLr[i], c.n * mper, c.changed, c.dlc, c.w0, c.w4, c.w8, c.clear, c.w16, c.b20, c.b21,
                      c.b22);
  }
  QuestLogLong("sst-u3 ", u3);
  QuestLogLong("sst-l1 ", fmt::format("w={} calls={} other_lr={}(last {:08X}) P==C={} flips={} entry_eq_own={} "
                                      "entry_eq_prev={} call_changed={} cons_eq_prev={} by_call apex/split/cullref/"
                                      "cam={}/{}/{}/{} vs_prev={}/{}/{}/{}",
                                      w, m.calls, m.other_lr, m.last_other_lr, m.p_eq_c, m.flips, m.entry_eq_own,
                                      m.entry_eq_prev, m.call_changed, m.cons_eq_prev, m.by_call[0], m.by_call[1],
                                      m.by_call[2], m.by_call[3], m.vs_prev[0], m.vs_prev[1], m.vs_prev[2],
                                      m.vs_prev[3]));
  std::string u8 = fmt::format(
      "w={} frames={} move m/f mean={:.3f} max={:.3f} cuts(>5m)={} apex_off mean={:.3f} max={:.3f} rec3d 1/2/3/4m="
      "{:.3f}/{:.3f}/{:.3f}/{:.3f} rec2d={:.3f}/{:.3f}/{:.3f}/{:.3f} trig@2m cut/move/rot/range={}/{}/{}/{} "
      "lz(+16)_dev_max={:.4f}",
      w, m.calls, m.moves ? m.move_sum / double(m.moves) : 0.0, m.move_max, m.cuts, m.apex_off_sum * mper,
      m.apex_off_max, m.rec3d[0] * mper, m.rec3d[1] * mper, m.rec3d[2] * mper, m.rec3d[3] * mper, m.rec2d[0] * mper,
      m.rec2d[1] * mper, m.rec2d[2] * mper, m.rec2d[3] * mper, m.trig[0], m.trig[1], m.trig[2], m.trig[3],
      m.lz_dev_max);
  for (size_t i = 0; i < kSstK10.size(); ++i)
    u8 += fmt::format(" +{}=[{},{}] chg={}", kSstK10[i], m.fmin[i], m.fmax[i], m.fchg[i]);
  for (uint32_t i = 0; i < 3; ++i)
    u8 += fmt::format(" row+{} chg={} maxdeg={:.3f}", 64 + 16 * i, m.row_chg[i], m.row_deg_max[i]);
  QuestLogLong("sst-u8 ", u8);
  // scan
  auto& s = g_sst_scan;
  const auto take = [](std::atomic<uint64_t>& a) { return a.exchange(0, std::memory_order_relaxed); };
  const uint64_t masks = take(s.masks), mask_bad = take(s.mask_bad), m15 = take(s.m15), m15f = take(s.m15_flag),
                 m15o = take(s.m15_overlap), m15x = take(s.m15_other), square = take(s.square);
  std::array<uint64_t, 4> bit{}, pop{};
  for (uint32_t i = 0; i < 4; ++i) {
    bit[i] = take(s.bit[i]);
    pop[i] = take(s.pop[i]);
  }
  QuestLogLong("sst-u5 ", fmt::format("w={} masks/f={:.1f} bad={} bit0/1/2/3/f={:.1f}/{:.1f}/{:.1f}/{:.1f} "
                                      "pop1/2/3/4/f={:.1f}/{:.1f}/{:.1f}/{:.1f} m15/f={:.1f} (flag {} overlap {} other "
                                      "{}) square4m/f={:.1f}",
                                      w, masks * mper, mask_bad, bit[0] * mper, bit[1] * mper, bit[2] * mper,
                                      bit[3] * mper, pop[0] * mper, pop[1] * mper, pop[2] * mper, pop[3] * mper,
                                      m15 * mper, m15f, m15o, m15x, square * mper));
  const uint64_t culls = take(s.culls), culled = take(s.culled), model_bad = take(s.model_bad);
  std::array<uint64_t, 3> kept{}, x2{}, far{};
  for (uint32_t i = 0; i < 3; ++i) {
    kept[i] = take(s.kept[i]);
    x2[i] = take(s.x2[i]);
    far[i] = take(s.x2_far[i]);
  }
  const float thr_lo = std::bit_cast<float>(s.thr_min.exchange(0x7F800000u, std::memory_order_relaxed));
  const float thr_hi = std::bit_cast<float>(s.thr_max.exchange(0, std::memory_order_relaxed));
  QuestLogLong("sst-u10 ", fmt::format("w={} tests/f={:.1f} culled/f={:.1f} model_bad={} scale(82A988A8)={} "
                                       "ref(82C58C80)={} thr=[{},{}] kept/f veh/ped/oth={:.1f}/{:.1f}/{:.1f} "
                                       "x2_drop/f={:.1f}/{:.1f}/{:.1f} x2_drop_beyond30m/f={:.1f}/{:.1f}/{:.1f}",
                                       w, culls * mper, culled * mper, model_bad,
                                       std::bit_cast<float>(s.scale_bits.load(std::memory_order_relaxed)),
                                       std::bit_cast<float>(s.ref_bits.load(std::memory_order_relaxed)), thr_lo, thr_hi,
                                       kept[0] * mper, kept[1] * mper, kept[2] * mper, x2[0] * mper, x2[1] * mper,
                                       x2[2] * mper, far[0] * mper, far[1] * mper, far[2] * mper));
  // U4
  std::string u4 = fmt::format("w={}", w);
  {
    std::lock_guard lock(g_sst_recv_mutex);
    auto& u = g_sst_recv;
    u4 += fmt::format(" recv_mats/f mean={:.2f} max={} over={}", double(u.mats_sum) * per, u.mats_max, u.over);
    for (SstRecvRow& row : u.rows) {
      if (!row.calls) break;
      const bool known = row.lr == kSstRecvLr[0] || row.lr == kSstRecvLr[1];
      u4 += fmt::format(" {}:{:08X}{} calls/f={:.2f} cons={} prod={} consT={} prodT={} none={} tex15/16/19={:08X}/"
                        "{:08X}/{:08X}",
                        row.stage ? "ps" : "vs", row.lr, known ? "*" : "", row.calls * per, row.eq_c, row.eq_p,
                        row.eq_ct, row.eq_pt, row.none, row.t15, row.t16, row.t19);
      row = {};
    }
    u.over = 0;
    u.mats_sum = 0;
    u.mats_max = 0;
  }
  QuestLogLong("sst-u4 ", u4);
  // phase 2a (slice 1 (a))
  Sst2a a;
  {
    std::lock_guard lock(g_sst_2a_mutex);
    a = g_sst_2a;
    g_sst_2a = {};
  }
  std::string s2a = fmt::format("w={}", w);
  for (size_t i = 0; i < a.clr.size(); ++i) {
    const SstHostClear& c = a.clr[i];
    s2a += fmt::format(" exec@{:08X}: execs/f={:.2f} host/f={:.2f} submitted={} multi={} changed={} dlc={:08X} "
                       "+4={:08X} +12={:08X}({}) flags={:X} depth_bits={:016X}(d={} f={}) stencil={} ds={:08X}",
                       kSstClearLr[i], c.execs * mper, c.host * mper, c.submitted, c.multi, c.changed, c.dlc, c.w4,
                       c.dlc_clear, std::bit_cast<float>(c.dlc_clear), c.flags, c.depth_bits,
                       std::bit_cast<double>(c.depth_bits), float(std::bit_cast<double>(c.depth_bits)), c.stencil,
                       c.ds);
  }
  s2a += fmt::format(" exec_unknown={}", a.exec_unknown);
  const double wm = a.with_masks ? 1.0 / double(a.with_masks) : 0.0;
  s2a += fmt::format(" order: intervals={} ival_ms={:.2f} masks/ival={:.1f} race={} with_masks={} first_after_exit_ms "
                     "mean/min/max={:.2f}/{:.2f}/{:.2f} last_before_entry_ms={:.2f}/{:.2f}/{:.2f}",
                     a.intervals, a.intervals ? a.ival_sum / double(a.intervals) : 0.0,
                     a.intervals ? double(a.masks) / double(a.intervals) : 0.0, a.race, a.with_masks,
                     a.first_sum * wm, a.with_masks ? a.first_min : 0.0, a.first_max, a.last_sum * wm,
                     a.with_masks ? a.last_min : 0.0, a.last_max);
  static constexpr const char* kC0Names[3] = {"hold", "redraw", "other"};
  for (size_t i = 0; i < a.c0.size(); ++i) {
    const SstC0& c = a.c0[i];
    if (!c.n) continue;
    const double n = double(c.n);
    const double total = double(c.total) / n * 1e-3, begin = double(c.begin) / n * 1e-3,
                 sub = double(c.sub) / n * 1e-3;
    // begin_us includes begin_sub_us (the callback's own submissions); sub_us / subs/f / sub_max_us are the
    // submissions after the callback, so rest_us = total - begin - sub counts each submission once
    s2a += fmt::format(" c0[{}]: n={} total_us={:.0f}(max {:.0f}) begin_us={:.0f} begin_sub_us={:.0f}(subs/f {:.1f}) "
                       "gap_first_us={:.0f} first_sub_us={:.0f}(n {}) sub_us={:.0f} subs/f={:.1f} sub_max_us={:.0f} "
                       "rest_us={:.0f} casters/f={:.1f}",
                       kC0Names[i], c.n, total, double(c.total_max) * 1e-3, begin, double(c.begin_sub) / n * 1e-3,
                       double(c.begin_sub_n) / n, c.gap_n ? double(c.gap) / double(c.gap_n) * 1e-3 : 0.0,
                       c.first_n ? double(c.first_sub) / double(c.first_n) * 1e-3 : 0.0, c.first_n, sub,
                       double(c.sub_n) / n, double(c.sub_max) * 1e-3, total - begin - sub, double(c.casters) / n);
  }
  s2a += fmt::format(" slot+208 chg={} last=({},{},{},{})", a.s208_chg, a.s208[0], a.s208[1], a.s208[2], a.s208[3]);
  QuestLogLong("sst-2a ", s2a);
  r.frames = r.pass_frames = 0;
  r.acc = {};
  r.detail.clear();
  r.groups = {};
  r.detail_armed = true;
  r.detail_taken = false;
}

// Switched off -- drop the partial window on every side AND the main thread's carry (previous camera, simulated
// held bases, slot hashes), so a later re-enable does not log a stale "move" / cut / re-centre against the camera
// of the last session or mix two sessions into one window. sst-id's first c60 is kept.
GTA4_HOOK_COLD void SstResetAll() {
  {
    std::lock_guard lock(g_sst_render_mutex);
    g_sst_render.frames = g_sst_render.pass_frames = 0;
    g_sst_render.acc = {};
    g_sst_render.frame = {};
    g_sst_render.detail.clear();
    g_sst_render.groups = {};
    g_sst_render.detail_armed = true;
    g_sst_render.detail_taken = false;
  }
  {
    std::lock_guard lock(g_sst_main_mutex);
    g_sst_main = {};
    g_sst_carry = {};
  }
  {
    std::lock_guard lock(g_sst_recv_mutex);
    auto& u = g_sst_recv;
    u.rows = {};
    u.over = u.frame_n = u.frame_over = u.mats_max = 0;
    u.mats_sum = 0;
  }
  auto& s = g_sst_scan;
  for (std::atomic<uint64_t>* a : {&s.masks, &s.mask_bad, &s.m15, &s.m15_flag, &s.m15_overlap, &s.m15_other,
                                   &s.square, &s.culls, &s.culled, &s.model_bad})
    a->store(0, std::memory_order_relaxed);
  for (uint32_t i = 0; i < 4; ++i) {
    s.bit[i].store(0, std::memory_order_relaxed);
    s.pop[i].store(0, std::memory_order_relaxed);
  }
  for (uint32_t i = 0; i < 3; ++i) {
    s.kept[i].store(0, std::memory_order_relaxed);
    s.x2[i].store(0, std::memory_order_relaxed);
    s.x2_far[i].store(0, std::memory_order_relaxed);
  }
  s.thr_min.store(0x7F800000u, std::memory_order_relaxed);
  s.thr_max.store(0, std::memory_order_relaxed);
  {  // phase 2a
    std::lock_guard lock(g_sst_2a_mutex);
    g_sst_2a = {};
    g_sst_clear_keys = {};
    g_sst_clear_key_next = 0;
  }
  g_sst_basis_exit_ns.store(0, std::memory_order_relaxed);
  g_sst_basis_entry_ns.store(0, std::memory_order_relaxed);
  g_sst_ord_masks.store(0, std::memory_order_relaxed);
  g_sst_ord_race.store(0, std::memory_order_relaxed);
  g_sst_ord_first.store(0, std::memory_order_relaxed);
  g_sst_ord_last.store(0, std::memory_order_relaxed);
}
bool g_sst_was_on = false;  // the Present thread

void SstgLatch(uint8_t* base);      // (gta4_sun_stagger.inc: slice 1's cvars, every 8th Present)
void SstgOnPresent(uint8_t* base);  // (gta4_sun_stagger.inc: the fps EMA, the frame, the sstg line; mode != 0)
void SspLatch();                    // (gta4_sun_stagger.inc: the spread's cvar)
void SspOnPresent();                // (gta4_sun_stagger.inc: the spread dry run's frame and line; mode != 0)
void CarBlobLog();                  // (below: S1 step 2 v1, the car-blob line)
bool SstgHoldOwned();               // (gta4_sun_stagger.inc: T-hold owned its last decision)
void SstOnPresent(uint8_t* base) {
  if (g_sst_countdown == 0) {
    g_sst_countdown = 8;
    g_sst_on.store(REXCVAR_GET(gta4_quest_sun_stagger_log) != 0, std::memory_order_relaxed);
    g_sfc_factor.store(float(REXCVAR_GET(gta4_quest_shadow_far_cull)), std::memory_order_relaxed);
    g_sfc_far_m.store(float(REXCVAR_GET(gta4_quest_shadow_far_cull_m)), std::memory_order_relaxed);
    {
      namespace cs = gta4_vr_carshadow;
      char prop[PROP_VALUE_MAX] = {}, log[PROP_VALUE_MAX] = {};
      __system_property_get("debug.gta4.car_shadow", prop);
      __system_property_get("debug.gta4.car_shadow_log", log);
      const uint32_t level = cs::LevelOf(prop, REXCVAR_GET(gta4_quest_shadow_moving));
      g_scs_can_hold.store(cs::CanHold(rex::cvar::Query<uint32_t>("gta4_quest_shadow_update"),
                                       rex::cvar::Query<uint32_t>("gta4_native_shadow_interval")),
                           std::memory_order_relaxed);
      g_scs_level.store(level, std::memory_order_relaxed);
      g_cb_on.store(cs::BlobOn(level, REXCVAR_GET(gta4_quest_car_blob) != 0), std::memory_order_relaxed);
      g_scs_base.store(base, std::memory_order_relaxed);
      g_scs_flog.store(log[0] == '1', std::memory_order_relaxed);
    }
    SstgLatch(base);
    SspLatch();
  }
  if (g_ssp_mode.load(std::memory_order_relaxed)) [[unlikely]] SspOnPresent();  // (after TholdOnPresent's decision)
  --g_sst_countdown;
  gta4_vr_carshadow::g_own_vehicle.OnPresent();
  gta4_vr_carshadow::g_motion_frame.fetch_add(1, std::memory_order_relaxed);
  if (g_scs_level.load(std::memory_order_relaxed) && --g_scs_log_countdown == 0) [[unlikely]] {
    g_scs_log_countdown = 300;
    __android_log_print(ANDROID_LOG_WARN, "gta4-quest",
                        "shadow-moving: level=%u own_vehicle=%08X hold_owned=%d per 300 presents: own=%llu peds=%llu "
                        "other_phase=%llu moving_vehicles=%llu moving_peds=%llu table_full=%llu can_hold=%d unknown=%llu",
                        g_scs_level.load(), gta4_vr_carshadow::g_own_vehicle.Get(), int(SstgHoldOwned()),
                        (unsigned long long)g_scs_own.exchange(0), (unsigned long long)g_scs_ped.exchange(0),
                        (unsigned long long)g_scs_phase.exchange(0), (unsigned long long)g_scs_mveh.exchange(0),
                        (unsigned long long)g_scs_mped.exchange(0),
                        (unsigned long long)gta4_vr_carshadow::g_motion.TakeFull(), int(g_scs_can_hold.load()),
                        (unsigned long long)g_scs_unknown.exchange(0));
    if (g_cb_on.load(std::memory_order_relaxed)) CarBlobLog();  // (the same 300-Present window)
  }
  if (g_cb_on.load(std::memory_order_relaxed)) [[unlikely]] {  // S1 step 2: a render frame without a cascade begin
    if (!g_cb_emitted.load(std::memory_order_relaxed))
      gta4_vr_carblob::g_title_stats.no_cascade.fetch_add(1, std::memory_order_relaxed);
    g_cb_emitted.store(false, std::memory_order_relaxed);
  }
  if (g_sfc_factor.load(std::memory_order_relaxed) > 0.0f && --g_sfc_log_countdown == 0) [[unlikely]] {
    g_sfc_log_countdown = 300;
    const uint64_t tests = g_sfc_tests.exchange(0), kept = g_sfc_kept.exchange(0), dropped = g_sfc_dropped.exchange(0),
                   noent = g_sfc_noentity.exchange(0);
    __android_log_print(ANDROID_LOG_WARN, "gta4-quest",
                        "shadow-far-cull: factor=%.2f far_m=%.0f per_frame tests=%.1f kept=%.1f dropped=%.1f "
                        "(%.1f %% of kept) no_entity=%.1f",
                        double(g_sfc_factor.load()), double(g_sfc_far_m.load()), tests / 300.0, kept / 300.0,
                        dropped / 300.0, kept ? 100.0 * double(dropped) / double(kept) : 0.0, noent / 300.0);
  }
  if (g_sstg_mode.load(std::memory_order_relaxed)) [[unlikely]] SstgOnPresent(base);
  if (!g_sst_on.load(std::memory_order_relaxed)) [[likely]] {
    if (g_sst_was_on) [[unlikely]] {  // switched off: drop the partial window and the carry (once, on the edge)
      g_sst_was_on = false;
      SstResetAll();
    }
    return;
  }
  g_sst_was_on = true;
  {
    std::lock_guard lock(g_sst_recv_mutex);
    auto& u = g_sst_recv;
    const uint32_t n = u.frame_n + u.frame_over;
    u.mats_sum += n;
    u.mats_max = std::max(u.mats_max, n);
    u.frame_n = u.frame_over = 0;
  }
  std::lock_guard lock(g_sst_render_mutex);
  auto& r = g_sst_render;
  ++r.frames;
  bool pass = false;
  for (uint32_t i = 0; i < kSstSlots; ++i) {
    auto& f = r.frame[i];
    if (!f.begins) continue;
    pass = true;
    auto& a = r.acc[i];
    a.begins += f.begins;
    a.marks += f.marks;
    a.casters += f.casters;
    a.ends += f.ends;
    a.ns += f.ns;
    a.unmatched += f.unmatched;
    a.casters_max = std::max<uint32_t>(a.casters_max, uint32_t(f.casters));
    f = {};
  }
  if (pass) {
    ++r.pass_frames;
    if (r.detail_armed && !r.detail_taken) r.detail_taken = true;  // one detail frame per window
  }
  if (r.frames < kSstWindow) return;
  if (!g_sst_id_logged) {
    g_sst_id_logged = true;
    SstLogIdentities(base);
  }
  SstLogWindow(base);
}
// gta4_sun_stagger.inc: after __imp__ (and after the log's exit, which sees the title's own output): the hold -- the
// producer slot's +16..+19 / +64..+191, the apex 8 B and 0x82C5D550..57F overwritten with the held copy, or a
// re-centre. p / c: the slot indices at the call's entry.
void SstgBasis(uint8_t* base, uint32_t lr, uint32_t p, uint32_t c);
}  // namespace

// ---- the new hooks (A4, log only: __imp__ always runs unchanged) ----
// The sun basis (one direct caller, G37:8416, lr 0x82524610, context -1): the double buffer and the write sets at entry
// and exit (L1-L3), the loop ids (U2), the camera / re-centre data (U8) and the K10 fields. Phase 2a: the mask order
// (entry / done), slot +208 (exit). Slice 1 (gta4_quest_sun_stagger 1): the hold AFTER __imp__ (K1: run, then
// overwrite; skipping __imp__ would serve 2-frame-old data).
extern "C" void sub_82273280(PPCContext& ctx, uint8_t* base) {
  const bool log = g_sst_on.load(std::memory_order_relaxed);
  const uint32_t mode = g_sstg_mode.load(std::memory_order_relaxed);
  if (!log && !mode) [[likely]] {
    __imp__sub_82273280(ctx, base);
    return;
  }
  const uint32_t lr = uint32_t(ctx.lr);
  const uint32_t p = LoadU32(base, kSstProducerIndex), c = LoadU32(base, kSstConsumerIndex);
  // the camera viewport the call builds the caster planes from (phase+1184; r3 is clobbered by the call): the
  // split's turn trigger source
  const uint32_t view = ctx.r3.u32;
  SstBasisEntry entry;
  if (log) {
    SstOrderAtBasisEntry();
    SstBasisEnter(base, lr, entry);
  }
  __imp__sub_82273280(ctx, base);
  if (log) SstBasisExit(base, entry);
  if (mode) {
    SstgBasis(base, lr, p, c);
    // Split (quest/m53/m53_split_title.inc; off: one relaxed load): this main frame's plan word
    if (g_m53_split.load(std::memory_order_relaxed)) [[unlikely]] M53SplitAtBasis(base, p, view, lr);
    if (log) SstBasisAfterHold(base, entry);
  }
  if (log) SstOrderAtBasisDone();
}
// The clear DLC builder (many callers; only lr 0x82524914 / 0x82524B14 are the sun's two D+S clears): its fields (U3).
extern "C" void sub_821BED98(PPCContext& ctx, uint8_t* base) {
  if (!g_sst_on.load(std::memory_order_relaxed)) [[likely]] {
    __imp__sub_821BED98(ctx, base);
    return;
  }
  const uint32_t lr = uint32_t(ctx.lr), dlc = ctx.r3.u32;
  __imp__sub_821BED98(ctx, base);
  if (lr == kSstClearLr[0] || lr == kSstClearLr[1]) SstNoteClear(base, lr, dlc);
}
// The triangle mask (one direct caller, sub_821D6DD0 G5:43719): entity+98 and the bound it was computed from (U5).
extern "C" void sub_821D6A68(PPCContext& ctx, uint8_t* base) {
  if (!g_sst_on.load(std::memory_order_relaxed)) [[likely]] {
    const uint32_t car = g_scs_flog.load(std::memory_order_relaxed) ? ctx.r3.u32 : 0u;
    __imp__sub_821D6A68(ctx, base);
    if (car) [[unlikely]] g_scs_flicker.Mask(LoadU32(base, kSstProducerIndex), car, LoadU8(base, car + 98));
    return;
  }
  const uint32_t entity = ctx.r3.u32, sp = ctx.r1.u32;
  const uint32_t seq0 = SstNoteMaskOrder();  // (2a (2): before the call, while it reads the apex / axes)
  __imp__sub_821D6A68(ctx, base);
  SstNoteMaskOrderAfter(seq0);
  SstNoteMask(base, entity, sp, ctx.f1.f64);
}
// The sun size cull (one direct caller, sub_821D6DD0 G5:43707): thresholds and the x2 dry run (U10, K12).
// The far-caster cull (gta4_quest_shadow_far_cull): after the title kept the caster, the same distance in the
// title's single-precision steps (as SstNoteCull's model check) against factor x its threshold.
void SfcMaybeCull(PPCContext& ctx, uint8_t* base, uint32_t center, double radius, float factor) {
  g_sfc_kept.fetch_add(1, std::memory_order_relaxed);
  const uint32_t entity = t_sst_entity;
  if (!entity) {
    g_sfc_noentity.fetch_add(1, std::memory_order_relaxed);
    return;  // unknown type: never culled
  }
  const uint32_t type = (LoadU32(base, entity + 40) >> 22) & 0xFu;
  if (type == 2 || type == 3) return;  // vehicles and peds keep their shadows
  const std::array<float, 3> c = SstVec3(base, center & ~0xFu), cam = SstVec3(base, kSstCamera);
  const std::array<float, 3> d = SstSub(cam, c);
  float sq = float(double(d[0]) * double(d[0]));
  sq = float(std::fma(double(d[1]), double(d[1]), double(sq)));
  sq = float(std::fma(double(d[2]), double(d[2]), double(sq)));
  const double dist = double(float(std::sqrt(double(sq))));
  if (!(dist > double(g_sfc_far_m.load(std::memory_order_relaxed))) || !std::isfinite(dist) ||
      !std::isfinite(radius))
    return;
  const float thr = float(double(SstF(base, kSstCullScale)) * double(SstF(base, kSstCullRef)));
  if (!(std::isfinite(thr) && thr > 0.0f)) return;
  if (double(float(radius / dist)) < double(factor) * double(thr)) {
    ctx.r3.u64 = 1;  // culled (the title's return: 1)
    g_sfc_dropped.fetch_add(1, std::memory_order_relaxed);
  }
}
namespace {  // (the anonymous namespace again: CarBlobLog is declared in it, above)
// gta4_quest_car_blob, quest/vr/gta4_vr_carblob_logic.h: a caster S1 just dropped goes to this main frame's list (the
// producer index's): its matrix rows from *(entity+32) as PlayerAnchor reads them (never sub_8217DA38, which builds
// the pointer lazily: 0 or outside the guest heap range = no blob, MatrixPtrOk), the cull's bound centre and radius. A
// ped sitting in a vehicle (ped_vehicle != 0) gets no blob (BlobCaster: the car's covers the ground). Any cull thread;
// a short spin lock in the Collector.
GTA4_HOOK_COLD void CarBlobCollect(uint8_t* base, uint32_t entity, bool ped, uint32_t ped_vehicle, bool own,
                                   uint32_t center, double radius) {
  auto& st = gta4_vr_carblob::g_title_stats;
  st.drops.fetch_add(1, std::memory_order_relaxed);
  if (!gta4_vr_carblob::BlobCaster(ped, ped_vehicle)) {
    st.in_vehicle.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  const uint32_t m = LoadU32(base, entity + 32);
  if (!gta4_vr_carblob::MatrixPtrOk(m)) {
    st.bad_matrix.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  float r[3], f[3], u[3];
  for (uint32_t i = 0; i < 3; ++i) {
    r[i] = LoadF32(base, m + 4 * i);
    f[i] = LoadF32(base, m + 16 + 4 * i);
    u[i] = LoadF32(base, m + 32 + 4 * i);
  }
  const std::array<float, 3> c = SstVec3(base, center & ~0xFu);
  gta4_vr_carblob::Entry e;
  if (!gta4_vr_carblob::MakeEntry(r, f, u, c.data(), float(radius), ped, own, e)) {
    st.bad_entry.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  const uint32_t parity = LoadU32(base, kSstProducerIndex);
  using Col = gta4_vr_carblob::Collector;
  // the nearest casters keep the list when it is full (the own car always)
  const std::array<float, 3> to_cam = SstSub(c, SstVec3(base, kSstCamera));
  const float d2 = own ? 0.0f : to_cam[0] * to_cam[0] + to_cam[1] * to_cam[1] + to_cam[2] * to_cam[2];
  const Col::AddResult res =
      g_cb_collector.Add(parity, gta4_vr_carshadow::g_motion_frame.load(std::memory_order_relaxed), entity, e, d2);
  (res == Col::kAdded ? st.entries : res == Col::kAddFull ? st.full : st.other_frame)
      .fetch_add(1, std::memory_order_relaxed);
}
// The render thread at the first cascade begin of its frame (sub_82272428): the list of the main frame whose basis the
// render frame consumes (the consumer index; P == C counted), packed cb::kPerCmd (2) entries per
// QuestShadowDecisionCommand (op kOpCarBlob; up to 8 commands a frame; the worker keeps it in the frame's metadata,
// gta4_vr_carblob.inc). Only on the Present thread (as SstgPassCheck / TholdGateSlow; others counted), not while a
// cached list is built, not at night (T-hold kNight, NightGate: the title draws no sun shadows, ps0 may be the moon).
GTA4_HOOK_COLD void CarBlobEmit(uint8_t* base) {
  namespace cb = gta4_vr_carblob;
  auto& st = cb::g_title_stats;
  if (!t_m28_present_thread) {
    st.other_thread.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  g_cb_emitted.store(true, std::memory_order_relaxed);
  if (NativeCaptureActive()) {
    st.capture.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  if (g_cb_night.Night(g_thold_title.decided, g_thold_title.verdict == quest_thold::Verdict::kNight)) {
    st.night.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  const uint32_t device = g_thold_title.present_device;
  if (!device) {
    st.no_device.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  const uint32_t c = LoadU32(base, kSstConsumerIndex) & 1u, p = LoadU32(base, kSstProducerIndex) & 1u;
  if (c == p) st.peqc.fetch_add(1, std::memory_order_relaxed);
  cb::Entry list[cb::kMaxEntries];
  cb::TakeWhy why = cb::kTakeOk;
  const uint32_t n =
      g_cb_collector.Take(c, gta4_vr_carshadow::g_motion_frame.load(std::memory_order_relaxed), list, why);
  if (why == cb::kTakeStale) st.stale.fetch_add(1, std::memory_order_relaxed);
  if (why == cb::kTakeEmpty) st.empty.fetch_add(1, std::memory_order_relaxed);
  if (!n) return;
  const uint32_t seq = g_cb_seq.fetch_add(1, std::memory_order_relaxed) + 1;
  cb::Params prm;
  prm.k = float(REXCVAR_GET(gta4_quest_car_blob_k));
  prm.lmax = float(REXCVAR_GET(gta4_quest_car_blob_lmax_m));
  prm.sun_ref = float(REXCVAR_GET(gta4_quest_car_blob_sun_ref));
  static_assert(sizeof(QuestShadowDecisionCommand::record) == cb::kRecordWords * 4, "the record holds one part");
  for (uint32_t first = 0; first < n;) {
    QuestShadowDecisionCommand cmd{};
    cmd.device = device;
    cmd.op = cb::kOpCarBlob;
    const uint32_t k = cb::PackPart(list, n, first, seq, prm, cmd.record);
    if (!k) break;
    SubmitNativeCommand(cmd);
    st.emit_cmds.fetch_add(1, std::memory_order_relaxed);
    first += k;
  }
  st.emit_frames.fetch_add(1, std::memory_order_relaxed);
  st.emit_entries.fetch_add(n, std::memory_order_relaxed);
}
// The line (the Present thread, the shadow-moving line's window): `drops` = that line's own + peds + moving_vehicles +
// moving_peds; the title's collection / emission (the renderer's draw / refusals: its car-blob-render line).
GTA4_HOOK_COLD void CarBlobLog() {
  namespace cb = gta4_vr_carblob;
  auto& st = cb::g_title_stats;
  using ull = unsigned long long;
  const auto x = [](std::atomic<uint64_t>& a) { return (ull)a.exchange(0, std::memory_order_relaxed); };
  const ull drops = x(st.drops), entries = x(st.entries), full = x(st.full), bad_m = x(st.bad_matrix),
            bad_e = x(st.bad_entry), in_veh = x(st.in_vehicle), other_fr = x(st.other_frame),
            flips = g_cb_collector.TakeFlips();
  const ull ef = x(st.emit_frames), ee = x(st.emit_entries), ec = x(st.emit_cmds), stale = x(st.stale),
            empty = x(st.empty), peqc = x(st.peqc), nodev = x(st.no_device), cap = x(st.capture),
            nocas = x(st.no_cascade), night = x(st.night), other_th = x(st.other_thread);
  const std::string line = fmt::format(
      "car-blob: on=1 level={} k={:.2f} lmax_m={:.1f} sun_ref={:.2f} per 300 presents: drops={} collected={} full={} "
      "bad_matrix={} bad_entry={} in_vehicle={} other_frame={} flips={} | emit frames={} entries={} cmds={} "
      "stale={} empty={} peqc={} no_device={} capture={} no_cascade={} night={} other_thread={}",
      g_scs_level.load(std::memory_order_relaxed), REXCVAR_GET(gta4_quest_car_blob_k),
      REXCVAR_GET(gta4_quest_car_blob_lmax_m), REXCVAR_GET(gta4_quest_car_blob_sun_ref), drops, entries, full, bad_m,
      bad_e, in_veh, other_fr, flips, ef, ee, ec, stale, empty, peqc, nodev, cap, nocas, night, other_th);
  __android_log_write(ANDROID_LOG_WARN, "gta4-quest", line.c_str());
}
}  // namespace
// gta4_quest_shadow_moving: the kept caster is the player's car or a ped in it (level 1), or a moving vehicle / ped
// (levels 2-3), and a map can be held; or any vehicle (4). `center` is the cull's bound centre (motion, levels 2-3).
bool ScsDropCaster(uint8_t* base, uint32_t level, uint32_t center, double radius) {
  const uint32_t entity = t_sst_entity;
  gta4_vr_carshadow::Query q;
  q.own_vehicle = gta4_vr_carshadow::g_own_vehicle.Get();
  if (!entity || (!q.own_vehicle && level < gta4_vr_carshadow::kLevelMovingCars)) return false;
  q.level = level;
  q.entity = entity;
  q.type = (LoadU32(base, entity + 40) >> 22) & 0xFu;
  if (q.type != gta4_vr_carshadow::kTypeVehicle && q.type != gta4_vr_carshadow::kTypePed) return false;
  if (q.type == gta4_vr_carshadow::kTypePed)
    q.ped_vehicle = gta4_vr_carshadow::OccupiedVehicle(LoadU32(base, entity + 572), LoadU32(base, entity + 2688));
  q.sun_phase = t_scs_phase && LoadU32(base, t_scs_phase) == gta4_vr_carshadow::kSunPhaseVtable;
  if (!q.sun_phase) {
    g_scs_phase.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  using gta4_vr_carshadow::Motion;
  Motion motion = Motion::kStill;
  if (level >= gta4_vr_carshadow::kLevelMovingCars && level <= gta4_vr_carshadow::kLevelMovingAll && center) {
    const std::array<float, 3> c = SstVec3(base, center & ~0xFu);  // tracked every frame, held or not
    const uint32_t frame = gta4_vr_carshadow::g_motion_frame.load(std::memory_order_relaxed);
    if (std::isfinite(c[0]) && std::isfinite(c[1]) && std::isfinite(c[2]))
      motion = gta4_vr_carshadow::g_motion.Look(entity, c[0], c[1], c[2], frame);
    if (motion != Motion::kMoving && q.ped_vehicle) {  // the people in a car go with the car
      const Motion car = gta4_vr_carshadow::g_motion.Peek(q.ped_vehicle, frame);
      if (car != Motion::kStill) motion = car;
    }
  }
  q.moving = motion != Motion::kStill;
  q.can_hold = g_scs_can_hold.load(std::memory_order_relaxed);
  if (!gta4_vr_carshadow::Drop(q)) return false;
  const bool own =
      q.own_vehicle && (q.type == gta4_vr_carshadow::kTypeVehicle ? q.entity : q.ped_vehicle) == q.own_vehicle;
  if (own)
    (q.type == gta4_vr_carshadow::kTypeVehicle ? g_scs_own : g_scs_ped).fetch_add(1, std::memory_order_relaxed);
  else
    (q.type == gta4_vr_carshadow::kTypeVehicle ? g_scs_mveh : g_scs_mped).fetch_add(1, std::memory_order_relaxed);
  // no blob before the second look: a parked car that comes into view must not flash one
  if (motion == Motion::kUnknown && !own) {
    g_scs_unknown.fetch_add(1, std::memory_order_relaxed);
    return true;
  }
  // The dropped caster's blob (off: one relaxed load)
  if (g_cb_on.load(std::memory_order_relaxed)) [[unlikely]]
    CarBlobCollect(base, entity, q.type == gta4_vr_carshadow::kTypePed, q.ped_vehicle, own, center, radius);
  return true;
}
// The flicker log's look (debug.gta4.car_shadow_log 1): every vehicle the title's sun cull kept, and whether it became a
// caster of this frame's list. The title tests only what the view frustum sees: these are also the receivers on screen.
GTA4_HOOK_COLD void ScsFlickerLook(uint8_t* base, uint32_t center, bool kept) {
  namespace cs = gta4_vr_carshadow;
  const uint32_t entity = t_sst_entity, phase = t_scs_phase;
  if (!entity || !phase || !center || LoadU32(base, phase) != cs::kSunPhaseVtable) return;
  const uint32_t frame = cs::g_motion_frame.load(std::memory_order_relaxed);
  g_scs_flicker.NoteFrame(LoadU32(base, kSstProducerIndex), frame);  // (a new main frame starts empty, cars or not)
  if (((LoadU32(base, entity + 40) >> 22) & 0xFu) != cs::kTypeVehicle) return;
  const std::array<float, 3> c = SstVec3(base, center & ~0xFu);
  if (!SstFinite3(c)) return;
  cs::LogCar car;
  car.entity = entity;
  car.x = c[0], car.y = c[1], car.z = c[2];
  car.kept = kept;
  car.motion = cs::g_motion.Look(entity, c[0], c[1], c[2], frame);  // (a second look of the frame changes nothing)
  g_scs_flicker.Look(LoadU32(base, kSstProducerIndex), frame, car);
}
// T-hold's decision of a frame (TholdDecide, the Present thread): the line, and a 300-frame summary. stale = vehicles
// whose silhouette in the sampled atlas is more than 5 cm from where they are now: that IS the flicker; 0 = fixed.
GTA4_HOOK_COLD void ScsFlickerDecision(quest_thold::FrameState drop, bool late, int64_t now_ns) {
  namespace cs = gta4_vr_carshadow;
  using quest_thold::FrameState;
  uint8_t* base = g_scs_base.load(std::memory_order_relaxed);
  if (!base || late) return;  // (late: no shadow command of the frame reached the hooks)
  const bool every = !g_scs_can_hold.load(std::memory_order_relaxed);
  const bool redraw = drop == FrameState::kRedraw || (every && drop == FrameState::kNotOwned);
  const bool map = redraw || drop == FrameState::kHold;
  // T-hold passes the frame through while a map can be held: whether the renderer redrew it is not known here
  const bool unowned = !every && drop == FrameState::kNotOwned;
  const cs::LogFrame f = g_scs_flicker.Decide(LoadU32(base, kSstConsumerIndex), redraw, map, now_ns);
  static uint32_t frames = 0, held = 0, bad = 0, streak = 0, streak_max = 0;  // the Present thread
  static float worst = 0.0f;
  __android_log_print(ANDROID_LOG_WARN, "gta4-quest",
                      "car-shadow-log: %s level=%u age_ms=%.0f cars seen=%u kept=%u(moving %u) dropped=%u unknown=%u "
                      "cascades=%u/%u/%u/%u in_map=%u stale=%u worst=%.2fm car=%08X c=%X lost=%u",
                      redraw ? "REDRAW" : drop == FrameState::kHold ? "hold" : unowned ? "UNOWNED(not measured)" : "nomap",
                      g_scs_level.load(std::memory_order_relaxed), f.age_ms, f.seen, f.kept, f.kept_moving, f.dropped,
                      f.unknown, f.cascade[0], f.cascade[1], f.cascade[2], f.cascade[3], f.in_map, f.stale,
                      double(f.worst_m), f.worst, f.worst_cascades, f.lost);
  ++frames;
  held += drop == FrameState::kHold ? 1u : 0u;
  bad += f.stale ? 1u : 0u;
  streak = f.stale ? streak + 1 : 0;
  streak_max = std::max(streak_max, streak);
  worst = std::max(worst, f.worst_m);
  if (frames < 300) return;
  __android_log_print(ANDROID_LOG_WARN, "gta4-quest",
                      "car-shadow-sum: level=%u frames=%u held=%u FLICKER_FRAMES=%u longest=%u worst=%.2fm",
                      g_scs_level.load(std::memory_order_relaxed), frames, held, bad, streak_max, double(worst));
  frames = held = bad = streak_max = 0;
  worst = 0.0f;
}
namespace {  // (declared in the anonymous namespace of gta4_native_hooks.cpp)
void CarShadowLogDecision(const quest_thold::Decision& d, bool late, int64_t now_ns) {
  if (g_scs_flog.load(std::memory_order_relaxed)) [[unlikely]] ScsFlickerDecision(d.drop, late, now_ns);
}
}  // namespace
extern "C" void sub_82271DE0(PPCContext& ctx, uint8_t* base) {
  const float factor = g_sfc_factor.load(std::memory_order_relaxed);
  const bool flog = g_scs_flog.load(std::memory_order_relaxed);
  const uint32_t scs = g_scs_level.load(std::memory_order_relaxed);
  if (!g_sst_on.load(std::memory_order_relaxed) && !(factor > 0.0f) && !scs && !flog) [[likely]] {
    __imp__sub_82271DE0(ctx, base);
    return;
  }
  const uint32_t center = ctx.r3.u32;
  const double radius = ctx.f1.f64;
  __imp__sub_82271DE0(ctx, base);
  const bool culled = (ctx.r3.u32 & 0xFFu) == 1;
  if (g_sst_on.load(std::memory_order_relaxed)) SstNoteCull(base, center, radius, culled);  // the title's own verdict
  // Any cull of a new main frame (the producer index flipped) starts its blob list empty
  if (scs && g_cb_on.load(std::memory_order_relaxed)) [[unlikely]]
    g_cb_collector.NoteFrame(LoadU32(base, kSstProducerIndex),
                             gta4_vr_carshadow::g_motion_frame.load(std::memory_order_relaxed));
  // (split mode 2: S1 / the car blob yield on the scans of a run frame, M53SplitS1Ok)
  if (scs && !culled && M53SplitS1Ok(base) && ScsDropCaster(base, scs, center, radius)) [[unlikely]] {
    ctx.r3.u64 = 1;  // left out of the held map (the title's return: 1)
    if (flog) [[unlikely]] ScsFlickerLook(base, center, false);
    return;
  }
  if (flog && !culled) [[unlikely]] ScsFlickerLook(base, center, true);
  if (factor > 0.0f) {
    g_sfc_tests.fetch_add(1, std::memory_order_relaxed);
    if (!culled) SfcMaybeCull(ctx, base, center, radius, factor);
  }
}
#else
inline void SstDrawNote(uint8_t*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t = 0, uint32_t = 0) {}
inline void SstOnPresent(uint8_t*) {}
inline bool SstClearExecEnter(uint8_t*, uint32_t) { return false; }
inline void SstClearExecExit() {}
inline void SstNoteHostClear(uint8_t*, uint32_t, uint32_t, uint64_t, uint32_t, bool) {}
#endif
