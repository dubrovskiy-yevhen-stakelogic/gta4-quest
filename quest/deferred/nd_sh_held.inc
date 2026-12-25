// ============================================================================
// S0 / S1 / S2-A: the sun-shadow census, the held shadow matrices and the staggered atlas build. Part of
// quest/deferred, included by graphics_system.cpp after nd_bcr.inc (inside namespace rex::graphics::gta4_native); the
// std-only logic is nd_sh_held_logic.h (host test tests/nd_sh_held_tests.cpp, run_sh_held_tests.sh), the headset step
// quest/tools/m28/stagger_step.sh. RDR1-level settings reserve: everything here is OFF by default.
//
// Cvars (hot reload; all 0 by default; off: a handful of cvar reads per frame, one bool per command / draw):
//   gta4_quest_shadow_census bits  1 casters (bank c56/c57/c60..c63 per shadow-window draw, groups, a0, the matrix
//                                  decomposition: axis 2 vs the sun, centring, basis change vs yaw change), 2 receivers
//                                  (count, bank sources, A-full members, VS reads, the redraw-frame gate PS == casters),
//                                  4 today's mismatch on held frames (slide at the camera) + the policy simulator,
//                                  8 the title's setters touching c56..c63 (gta4_native_hooks.cpp, logcat GTA4ND
//                                  sh-title), 16 d0's placement still current at the window (CPU check)
//   gta4_quest_shadow_held 0|1|2   S1: 1 check only (counts what would be substituted, the slide), 2 the receivers of
//                                  a frame that keeps the map get their PS bank with c57 / c60..c63 of the map
//   gta4_quest_shadow_held_check   1: every receiver's BOUND PS bank is compared with the matrix its map was rendered
//                                  with (the casters' VS bank of that window): ok / bad / bad_c57
//   gta4_quest_shadow_held_neg     1 the map matrix moved +0,5 m along light x (bad on every substituted receiver),
//                                  2 every second receiver only (bad ~ half with motion), 3 S2-A: later parts' casters
//                                  keep their own matrix (build_bad > 0 with motion)
//   gta4_quest_shadow_stagger N    S2-A (needs held 2): 0 off, 2..4 = a redraw spread over N frames (contiguous
//                                  stencil groups per frame, balanced by the last full window's draws)
//   gta4_quest_shadow_sun_deg      (graphics_system.cpp) the sun threshold, 0,25 = today
//
// S1 (held matrices). On a frame whose map is kept (hold, shadow_interval skip, an S2-A part frame, or the final part
// before its R0), a receiver -- a PS that samples texture slot 15 and reads c57 and c60..c63 of its own bank
// (NativeShader::quest_sh_class, from the stock modules' read masks) -- is bound to a copy of its PS bank prefix with
// those 5 registers replaced by the map's (the first receiver's PS registers after the window that rendered the map
// ended; the casters' VS registers when no receiver was seen). Only receivers after this frame's window ended whose own
// 5 registers equal the frame's reference (the first such receiver: the main sun context) are substituted; a receiver
// before the window ended (`pre_held`) or with another matrix / c57 (`other`) keeps the title's registers. The copy
// goes to the frame's constant arena (identity 0xF5A1 << 48 | serial, room reserved in
// EnsureFrameConstantArenaCapacity), memoized per (version, map epoch); the materialized guest copy is replaced too
// (NdLightCaptureBind and the logs read it). Everything downstream of BindCommonDrawState (push constants, UBO sets,
// the light captures, the stereo tape: both eyes) sees the copy.
// Not covered (counted): A-full live members (they read registers copied by the worker: `af` recorded, `af_skip` drawn
// by the head issue), receivers whose read mask is unknown (`unk`), PS that sample 15 without reading the 5 registers
// (`noread`), shaders whose upload prefix does not reach c63 (`short`).
//
// S2-A (stagger). decides as today; a redraw verdict starts a build of N parts instead of a full redraw. Frame b + k
// draws the stencil groups of part k from ITS OWN stream with the casters' VS c57 / c60..c63 replaced by the build's
// (frame b's) and the cascade table c208..c255 by frame b's table OF THE SAME GROUP (a caster VS reads them or its read
// mask is unknown: the casters index c[208 + a0] dynamically; the tables differ between the groups of one frame). Frame
// b takes every group's table and a0 (c56.y) from each caster's own constant version, kept or dropped (ShHeldAtCommand,
// quest_shh::GroupStartCaster): one table and one a0 per group, checked on every caster; a later part checks every kept
// caster (GroupLaterCaster: its a0 = frame b's of the group, one table per group in that frame) and rebinds each draw
// whose matrix or table differs from frame b's. The other groups are dropped; the title's leading clear of d0 runs on
// every build frame (as on a full redraw); d0 is kept between the frames in a private copy P (d0 -> P after the part, P
// -> d0 before the next part, then d0's content is claimed so the render pass loads it); P0 holds d0 as the title left
// it before the build (after the leading clear), restored when a build is abandoned and the next window of d0 runs
// without its leading clear (with it, the clear alone makes d0 clean). The last part's frame keeps its R0 / smartblit /
// 14 -> 15: 15 publishes the build, the receivers after R0 get the build's matrix (S1). Parts are frames that keep the
// map for everything else (receivers, SH1 T5(b), A-full SH3 not admitted). A build is abandoned (the next frame is a
// full redraw, d0 restored to P0 first) on: camera > move_m or sun > sun_deg since the start, night / no data / a frame
// without the block, another d0, a part without its groups (counted by quad runs vs the plan), a substitution that
// failed, a later part's group whose table frame b did not give (`notable`), two tables in one group (`tablevar`), a
// group's a0 that differs inside a group or from frame b's (`a0`), a caster's table that cannot be read (`tableunk`),
// the cvar turned off. Every abandon outside the
// verdict forces the next frame to a full redraw (`forced`; the age restarted at the build's start, the kept map is
// older).
// Refused (stagger stays off, counted): gta4_native_shadow_min_indices != 0, gta4_quest_m28_title_shskip on,
// gta4_quest_nd_sh bit 4 (SH1(c) pending d0 clear), held != 2, gta4_quest_sh_oracle != 0, d0 multisampled, no full
// window seen yet. The private images P / P0 are released (after the frames in flight) once nothing needs them.
//
// Logs (logcat GTA4ND, every 150 frames while on):
//   sh-held frames= held= redraw= recv/f= subst/f= versions/f= same= ok= bad= bad_c57= rd_ok= rd_bad= rd_c57=
//     pre= pre_held= other= af= af_skip= unk= noread= short= fail= slide_p50/p90/max= dz_max= epoch= src_vs= us/f=
//   sh-stagger n= builds= done= abort=<reasons> forced= part_ok= part_bad= kept/f= dropped/f= build_ok= build_bad=
//     vs_subst/f= vs_us/f= table_diff= (later parts' groups whose title table != frame b's of the same group)
//     table_groups=min/max (over the window's start frames: groups frame b gave a table for; - none) copies=
//     copy_us/f= lead_kept= clean_by_lead= p0_guess= groups= plan=
//   sh-census casters/f= ... table_chg= table_chg_g=[per group: the group's table changed between consecutive caster
//     frames] table_multi= (frames whose groups have different tables: information) table_var= (casters whose table
//     differs from their group's first caster) a0_var= (casters whose a0 differs from their group's first caster)
//     groups=[draws@a0=<c56.y by the shader's rule; ? unreadable; - no caster read it> ...] ... (receivers /
//     slide / d0), sh-sim policy=r/w ...

#include "deferred/nd_sh_held_logic.h"

REXCVAR_DEFINE_UINT32(gta4_quest_shadow_census, 0, "GTA IV/Graphics/Shadows",
                      "S0 sun-shadow census bits (quest/deferred/nd_sh_held.inc, logcat GTA4ND sh-census): 1 "
                      "casters and the matrix, 2 receivers, 4 held-frame mismatch + policy simulator, 8 title setters "
                      "of c56..c63, 16 d0 placement kept. 0 = off")
    .range(0, 31)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_shadow_held, 0, "GTA IV/Graphics/Shadows",
                      "S1 held shadow matrices: on frames that keep the sun shadow map the receivers sample it "
                      "with the matrix it was rendered with. 0 = off, 1 = count only, 2 = substitute")
    .range(0, 2)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_shadow_held_check, 0, "GTA IV/Graphics/Shadows",
                      "S1: 1 = compare every receiver's bound c57 / c60..c63 with the casters' matrix of its map")
    .range(0, 1)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_shadow_held_neg, 0, "GTA IV/Graphics/Shadows",
                      "S1 / S2-A negative controls: 1 map matrix moved 0.5 m, 2 every second receiver only, 3 "
                      "staggered parts keep their own matrix. Wrong shadows while set")
    .range(0, 3)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);
REXCVAR_DEFINE_UINT32(gta4_quest_shadow_stagger, 0, "GTA IV/Graphics/Shadows",
                      "S2-A: a sun-shadow redraw spread over N frames (2..4; needs gta4_quest_shadow_held 2). 0 = "
                      "off")
    .range(0, 4)
    .lifecycle(rex::cvar::Lifecycle::kHotReload);

struct Gta4NativeGraphicsSystem::ShHeldState {
  // latched cvars (ShHeldLatch)
  uint32_t census = 0, held = 0, check = 0, neg = 0, stagger = 0;
  uint32_t stagger_refuse = 0;  // why the stagger is off this frame (bit per reason, kRefuse*)
  float move_m = 0.25f, sun_deg = 0.25f;
  quest_shh::Policy base_policy;
  // this frame
  struct Frame {
    bool in = false;  // ShHeldM12 ran: inputs valid, a day frame of the block
    quest_shh::V3 pos{}, fwd{}, sun{};
    int64_t now_ns = 0;
    quest_shh::StAct act = quest_shh::StAct::kNone;
    bool skip = false, off = false, diag = false;
    bool held = false;       // receivers sample a kept map
    bool build = false;      // an S2-A part or final frame
    bool final = false;
    uint32_t frame = 0;
    quest_shh::Mat vs, ps;   // the first caster's VS / the first receiver's PS registers (after the window ended)
    quest_shh::Mat pre;      // the first receiver before the window ended (census: compared with ps at the end)
    bool win_ended = false;  // a non-window draw after the window (receivers from here on hold this frame's map)
    // T-hold (ShHeldThold; logic quest_shh::TholdMark): a hold record's position (the window the title did not
    // capture stood there; SIZE_MAX = none), passed = held_mark (the record loop reached it), a redraw record's
    // serial. NOT window_seen: that is the input of the window automaton, d0, the lead clear, the groups and
    // full_redraw.
    quest_shh::TholdMark thold;
    std::array<quest_shh::Mat, 4> recv_distinct{};
    uint32_t recv_distinct_n = 0, recv_distinct_over = 0;
    // The first caster of each group (ShHeldAtCommand, kept or dropped; census frames whose window runs and build
    // frames): its a0 and its table hash. table0 / table_multi: census information (the groups' tables differ).
    // table_why: the per-group table / a0 verdict that abandons the build (quest_shh::GtStartReason /
    // GtLaterReason: notable, tablevar, a0, tableunk; the first one wins). group_tdiff: a later part's group had a
    // kept caster whose title table != frame b's of the same group (substituted; table_diff counts groups).
    uint64_t table0 = 0;
    bool table_multi = false;
    const char* table_why = nullptr;
    std::array<bool, quest_shh::kMaxGroups> group_tdiff{};
    std::array<quest_shh::Mat, 4> distinct{};
    uint32_t distinct_n = 0, distinct_over = 0;
    uint32_t casters = 0, receivers = 0, odd = 0;
    std::array<uint32_t, quest_shh::kMaxGroups> group_draws{};
    std::array<int32_t, quest_shh::kMaxGroups> group_a0{};
    std::array<uint64_t, quest_shh::kMaxGroups> group_table{};
    std::array<quest_shh::Table, quest_shh::kMaxGroups> group_tw{};  // census: the group's first table (words)
    std::array<bool, quest_shh::kMaxGroups> group_seen{};
    SurfaceDescriptor d0{};
    bool d0_valid = false;
    RenderPhase phase{};
    bool slide_noted = false;
    bool subst_failed = false, build_bad = false;
    quest_shh::WinFrame win;
  } f;
  // the published map: its matrix (receivers' PS / casters' VS of the window that rendered it)
  quest_shh::Mat map_vs, map_ps;
  quest_shh::V3 map_cam{};
  bool map_cam_valid = false;
  quest_shh::TholdMapSerial map_rec;  // T-hold: the redraw record serial of the map's window
  uint64_t epoch = 0;  // changes whenever the map (15) changes owner matrix
  // S2-A
  quest_shh::StaggerState st;
  quest_shh::Plan plan;
  quest_shh::Mat build_vs, build_ps;
  quest_shh::GroupTables build_tables;  // the start frame's table c208..c255 and a0 of each group (held per group)
  quest_shh::GroupOwn group_own;        // a later part's frame: each group's first kept caster's own table
  bool force_redraw = false;     // a build abandoned outside the verdict: the next frame redraws in full
  bool lead_known = false;       // the title's leading clear value (P0 of a d0 whose content was not current)
  float lead_depth = 1.0f;
  uint32_t lead_stencil = 0;
  uint64_t clock = 0;            // ShHeldLatch calls (one per recorded frame)
  std::vector<std::pair<uint64_t, nd_dr::Image>> retired;  // private images waiting for the frames in flight
  quest_shh::V3 build_cam{};
  uint64_t build_epoch = 0;  // the memo identity of the build matrix (distinct from map epochs)
  uint32_t build_mask = 0;   // parts drawn so far (frames that did their part)
  bool dirty = false;        // d0 holds an unpublished build
  SurfaceDescriptor build_d0{};
  bool p0_valid = false;
  VkImageAspectFlags p0_copied = 0;  // aspects P0 copied (the rest: the load-op clear 1,0 / 0)
  nd_dr::Image P, P0;
  // the last full window's groups (the plan's input)
  std::array<uint32_t, quest_shh::kMaxGroups> groups_draws{};
  uint32_t groups = 0;
  bool groups_known = false;
  // memo of substituted banks (one frame)
  struct Memo {
    NativeUploadAllocation allocation{};
    const std::vector<uint8_t>* guest = nullptr;
  };
  std::unordered_map<uint64_t, Memo> memo;
  std::vector<std::unique_ptr<std::vector<uint8_t>>> pool;
  size_t pool_used = 0;
  std::vector<uint8_t> scratch;
  uint64_t serial = 0;
  std::unordered_set<uintptr_t> recv_versions;  // census: distinct receiver PS versions this frame
  // census across frames
  quest_shh::Mat last_redraw_vs;
  float last_redraw_yaw = 0.0f;
  quest_shh::V3 last_redraw_sun{};
  bool last_redraw_valid = false;
  std::array<uint64_t, quest_shh::kMaxGroups> last_tables{};  // census: each group's table on the last caster frame
  std::vector<quest_shh::PolicyState> sim;
  std::vector<quest_shh::Policy> sim_policies;
  // window counters (reset with each log)
  struct Win {
    uint64_t frames = 0, held = 0, redraw = 0, night = 0, build_frames = 0;
    uint64_t recv = 0, subst = 0, versions = 0, same = 0, ok = 0, bad = 0, bad_c57 = 0, rd_ok = 0, rd_bad = 0;
    uint64_t af = 0, unk = 0, short_prefix = 0, fail = 0, src_vs = 0, nomap = 0, would = 0, pre = 0;
    uint64_t pre_held = 0, other_ctx = 0, pre_other = 0, noread = 0, vs_unk = 0, af_skip = 0, rd_c57 = 0;
    uint64_t recv_multi = 0, recv_mats_max = 0, table_diff = 0, table_multi = 0, forced = 0, vs_ns = 0;
    uint64_t lead_kept = 0, clean_by_lead = 0, p0_guess = 0;
    uint64_t ring = 0, arena = 0, replay = 0, temporal = 0, vs60 = 0, recv_versions = 0;
    uint64_t subst_ns = 0, copy_ns = 0, copies = 0;
    uint64_t casters = 0, caster_frames = 0, multi = 0, distinct_max = 0, c57_changes = 0, table_changes = 0;
    uint64_t d0_kept = 0, d0_lost = 0, d0_handles = 0;
    uint64_t builds = 0, done = 0, part_ok = 0, part_bad = 0, kept = 0, dropped = 0, build_ok = 0, build_bad = 0;
    uint64_t vs_subst = 0, restore_clean = 0, refused = 0;
    uint64_t table_var = 0, a0_var = 0;
    uint64_t table_var_regs = 0, table_var_words = 0;  // census: c208+i registers that differ (bit i), words summed
    uint32_t table_groups_min = ~0u, table_groups_max = 0;  // start frames: groups frame b gave a table for
    std::map<std::string, uint64_t> aborts;
    std::array<uint64_t, quest_shh::kMaxGroups> group_draws{}, table_chg_g{};
    std::array<int32_t, quest_shh::kMaxGroups> group_a0{};
    uint32_t group_a0_mask = 0;  // groups whose a0 was seen in the window (else printed `-`)
    uint64_t yaw_pairs = 0, yaw_indep = 0, yaw_dep = 0;
    quest_shh::Dist slide, dz, detach, sun_angle, resid, basis;
    uint32_t d0_handle_last = 0;
  } w;
};

namespace {
constexpr uint32_t kShRefuseMinIdx = 1u, kShRefuseShskip = 2u, kShRefuseSh4 = 4u, kShRefuseHeld = 8u,
                   kShRefuseInterval = 16u, kShRefuseDiag = 32u, kShRefuseOracle = 64u,
                   kShRefuseC1 = 128u;  // C1 (nd_c1_live.inc C1StaggerBlocked): the title may drop casters
// Frames a retired private image waits before it is destroyed: more than the frames in flight (recording frame N
// waits for its slot's fence, so frames before N - slots are complete).
constexpr uint64_t kShRetireFrames = 16;
constexpr uint64_t kShIdentityTag = 0xF5A1ull << 48;
inline uint64_t ShMix(uint64_t h, uint64_t v) {
  uint64_t x = h ^ (v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2));
  x ^= x >> 31;
  x *= 0xBF58476D1CE4E5B9ull;
  return x ^ (x >> 29);
}
int64_t ShNowNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
// The shader's a0 of a bank (c56.y by quest_nd::C1Vs0A0); quest_shh::kA0Unread when the bank does not reach c56 or
// c56.y is not finite.
int32_t ShA0FromBank(const uint8_t* bank, size_t bytes, bool guest) {
  if (!bank || bytes < 57u * 16u) return quest_shh::kA0Unread;
  uint32_t y;
  std::memcpy(&y, bank + 56 * 16 + 4, 4);
  if (guest) y = quest_shh::Bswap32(y);
  float c56y;
  std::memcpy(&c56y, &y, 4);
  return std::isfinite(c56y) ? int32_t(quest_nd::C1Vs0A0(c56y)) : quest_shh::kA0Unread;
}
// A caster's own VS bank as the title captured it -- the draw's constant version: its materialized guest bytes or, with
// gta4_quest_lean 2, the lean ring copy (host order; such a version has no materialized bytes) -- i.e. what is bound
// before any substitution, readable for a draw the record loop drops (nd_af_runs_plan.h NdAfBankFrom, as sh-c1g).
// a0: quest_shh::kA0None when the VS does not read c56, kA0Unread when the source does not reach it. Returns where the
// table came from: kNoRead when the VS does not read c208..c255 (its read mask, or the bound upload prefix does not
// reach c255: ShHeldBind could not patch it either), kUnread when the source does not reach c255. hash false: the
// words only (the start frame's per-caster compare).
// ShHeldBind read c56.y only from the materialized bytes, null on every lean draw, so a0 printed 0 for every group
// while the table (read from the bound ring mapping) was there; sh-c1g (NdAfBankFrom) gave a0 = 0, 1, 2, 3. (a
// template: NativeCommand / NativeShader are Gta4NativeGraphicsSystem's nested types)
template <typename Command, typename Shader>
quest_shh::TableSrc ShCasterBank(const Command& command, const Shader* vs, int32_t& a0, quest_shh::Table& t,
                                 bool hash) {
  t.valid = false;
  const auto* vc = command.shader_state ? command.shader_state->vertex_constants.get() : nullptr;
  a0 = quest_shh::kA0None;
  if (quest_shh::CasterReadsA0(vs->nd_read_regs)) {
    const NdAfBankSrc b = NdAfBankFrom(vc, 57u * 16u);
    a0 = b ? ShA0FromBank(b.guest ? b.guest->data() : b.host, b.bytes, b.guest != nullptr) : quest_shh::kA0Unread;
  }
  if (!quest_shh::CasterReadsTable(vs->nd_read_regs)) return quest_shh::TableSrc::kNoRead;
  if (REXCVAR_GET(gta4_native_partial_constant_upload) &&
      NativeConstantUploadPrefix(vs, kVertexConstantsSize) < quest_shh::kTableBankBytes)
    return quest_shh::TableSrc::kNoRead;
  if (const NdAfBankSrc b = NdAfBankFrom(vc, quest_shh::kTableBankBytes))
    if (quest_shh::TableFromBank(b.guest ? b.guest->data() : b.host, b.bytes, b.guest != nullptr, t, hash))
      return quest_shh::TableSrc::kRead;
  return quest_shh::TableSrc::kUnread;
}
}  // namespace

// Frame start, before the block (every frame): the cvars; sh_held_on_ = any hook runs this frame.
void Gta4NativeGraphicsSystem::ShHeldLatch(bool diagnostic_frame, bool m28_shskip, uint32_t shadow_interval,
                                          uint32_t shadow_min_indices) {
  const uint32_t census = REXCVAR_GET(gta4_quest_shadow_census) & quest_shh::kCensusKnown;
  const uint32_t held = REXCVAR_GET(gta4_quest_shadow_held);
  const uint32_t stagger = REXCVAR_GET(gta4_quest_shadow_stagger);
  if (!census && !held && !stagger && !sh_held_) [[likely]] {
    sh_held_on_ = false;
    return;
  }
  if (!sh_held_) sh_held_ = std::make_shared<ShHeldState>();
  ShHeldState& s = *sh_held_;
  s.census = census;
  s.held = held;
  s.check = REXCVAR_GET(gta4_quest_shadow_held_check);
  s.neg = REXCVAR_GET(gta4_quest_shadow_held_neg);
  s.move_m = float(REXCVAR_GET(gta4_quest_shadow_move_m));
  s.sun_deg = float(REXCVAR_GET(gta4_quest_shadow_sun_deg));
  s.base_policy.adaptive = REXCVAR_GET(gta4_quest_shadow_adaptive);
  s.base_policy.move_m = s.move_m;
  s.base_policy.turn_deg = float(REXCVAR_GET(gta4_quest_shadow_turn_deg));
  s.base_policy.sun_deg = s.sun_deg;
  s.base_policy.max_ms = REXCVAR_GET(gta4_quest_shadow_max_ms);
  uint32_t refuse = 0;
  if (stagger >= 2) {
    if (shadow_min_indices) refuse |= kShRefuseMinIdx;
    if (m28_shskip) refuse |= kShRefuseShskip;
    if (REXCVAR_GET(gta4_quest_nd_sh) & 4u) refuse |= kShRefuseSh4;
    if (held != 2) refuse |= kShRefuseHeld;
    if (shadow_interval != 1 || REXCVAR_GET(gta4_quest_shadow_update) != 1) refuse |= kShRefuseInterval;
    if (diagnostic_frame) refuse |= kShRefuseDiag;
    // (O-SH's B replays the window without the staggered substitution, a false diff)
    if (REXCVAR_GET(gta4_quest_sh_oracle)) refuse |= kShRefuseOracle;
    // the title tests / drops the casters with the matrix of ITS bank: no substitution while it may drop
    // (gta4_quest_cull_sh 3 now or in the last 16 title frames)
    if (C1StaggerBlocked()) refuse |= kShRefuseC1;
  }
  s.stagger_refuse = refuse;
  s.stagger = stagger >= 2 && !refuse ? stagger : 0;
  if (s.stagger || s.st.building) C1NoteStagger();  // The title vetoes its candidates (no C1 block: one load)
  if (refuse) ++s.w.refused;
  // A state with nothing on and nothing pending (no build, d0 clean) costs nothing: the hooks stay off. A refused
  // stagger keeps them on so its log says why.
  const bool pending = s.st.building || s.dirty || s.force_redraw;
  sh_held_on_ = census || held || s.stagger || pending || stagger >= 2;
  s.f = ShHeldState::Frame{};
  s.f.diag = diagnostic_frame;
  s.group_own.mask = 0;
  sh_held_win_draw_ = false;
  sh_held_cmd_ = nullptr;
  ++s.clock;
  ShHeldRetire(false);
}

// The private images: retired ones are destroyed after the frames in flight; P / P0 retire once nothing needs them
// (stagger off, no build, d0 clean). all (shutdown, the device idle): everything now.
void Gta4NativeGraphicsSystem::ShHeldRetire(bool all) {
  ShHeldState& s = *sh_held_;
  const bool idle = all || (!s.stagger && !s.st.building && !s.dirty);
  if (!all && s.retired.empty() && !(idle && (s.P.image || s.P0.image))) [[likely]]
    return;
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (!device) return;
  if (idle) {
    for (nd_dr::Image* image : {&s.P, &s.P0}) {
      if (!image->image) continue;
      s.retired.emplace_back(s.clock, *image);
      *image = nd_dr::Image{};
    }
    s.p0_valid = false;
    s.p0_copied = 0;
  }
  for (size_t i = 0; i < s.retired.size();) {
    if (all || s.clock >= s.retired[i].first + kShRetireFrames) {
      nd_dr::DestroyImage(device, s.retired[i].second);
      s.retired[i] = std::move(s.retired.back());
      s.retired.pop_back();
    } else {
      ++i;
    }
  }
}

// Shutdown (after the device is idle).
void Gta4NativeGraphicsSystem::ShHeldRelease() {
  if (!sh_held_) return;
  ShHeldRetire(true);
}

// The block (a day frame with valid inputs): the stagger owns the verdict while it builds. Returns the
// quest_shh::kM12Restart / kM12Hold flags (kNone: today's).
uint8_t Gta4NativeGraphicsSystem::ShHeldM12(const float* position, const float* forward, const float* sun,
                                           bool m12_redraw, int64_t now_ns) {
  ShHeldState& s = *sh_held_;
  ShHeldState::Frame& f = s.f;
  f.in = true;
  f.pos = {position[0], position[1], position[2]};
  f.fwd = {forward[0], forward[1], forward[2]};
  f.sun = {sun[0], sun[1], sun[2]};
  f.now_ns = now_ns;
  if (s.force_redraw) {
    // a build abandoned outside the verdict: the age / position restarted at its start, so the kept map is older
    // than thinks -- this frame redraws in full (no hold)
    s.force_redraw = false;
    s.st.building = false;
    ++s.w.forced;
    f.act = quest_shh::StAct::kAbort;
    return quest_shh::kM12Restart;
  }
  quest_shh::StaggerParams p;
  // (no full window seen yet: groups unknown, the first redraw is a full one and gives them)
  p.parts = s.stagger && s.groups_known && s.groups >= 2 && !s.dirty ? s.stagger : (s.st.building ? s.st.n : 1u);
  p.move_m = s.move_m;
  p.sun_deg = s.sun_deg;
  if (!s.stagger && s.st.building) {  // turned off (or refused) mid-build: abandon it, this frame redraws in full
    s.st.building = false;
    ++s.w.aborts["off"];
    f.act = quest_shh::StAct::kAbort;
  } else {
    f.act = quest_shh::StaggerDecide(s.st, p, m12_redraw, f.pos, f.sun);
    if (f.act == quest_shh::StAct::kAbort)
      ++s.w.aborts[quest_shh::Dist3(f.pos, s.st.pos0) > p.move_m ? "move" : "sun"];
  }
  return quest_shh::M12Flags(f.act, m12_redraw);
}

// After skip_shadows / shadows_off (before NdAfShFrame): the frame's mode. Returns a non-zero "min indices" for
// NdAfShFrame on a build frame (A-full SH3 must not take a window whose draws are partly dropped).
uint32_t Gta4NativeGraphicsSystem::ShHeldFrameBegin(uint32_t submitted_frame, bool skip_shadows, bool shadows_off,
                                                   bool diagnostic_frame) {
  ShHeldState& s = *sh_held_;
  ShHeldState::Frame& f = s.f;
  f.frame = submitted_frame;
  f.skip = skip_shadows;
  f.off = shadows_off;
  f.diag = diagnostic_frame;
  ++s.w.frames;
  if (shadows_off) ++s.w.night;
  // A build frame needs this frame's decision; anything else abandons the build (night, no data, diagnostic, ...).
  const bool decided = f.act == quest_shh::StAct::kStart || f.act == quest_shh::StAct::kContinue ||
                       f.act == quest_shh::StAct::kFinal;
  if (s.st.building && !decided) {
    s.st.building = false;
    s.force_redraw = true;
    ++s.w.aborts[shadows_off ? "night" : !f.in ? "nodata" : "frame"];
  }
  if (f.act == quest_shh::StAct::kStart) {
    ++s.w.builds;
    s.build_mask = 0;
    s.plan = quest_shh::PlanParts(s.groups_draws.data(), s.groups, s.st.n);
    s.st.n = std::max<uint32_t>(2, s.plan.parts);  // (fewer groups than N: one part per group; >= 2 by the gate)
    s.build_vs = s.build_ps = {};
    s.build_tables = {};
    s.build_cam = f.pos;
    s.build_epoch = (0x5ull << 60) | ++s.serial;
  }
  f.build = decided && !shadows_off;
  f.final = f.act == quest_shh::StAct::kFinal;
  if (f.build) ++s.w.build_frames;
  f.held = skip_shadows && !shadows_off;
  if (f.held) ++s.w.held;
  if (!skip_shadows && !shadows_off && !f.build) ++s.w.redraw;
  // the window protocol (WinStep): a part / final frame, or d0 dirty and the window runs
  const quest_shh::WinMode mode = !f.build ? quest_shh::WinMode::kNone
                                  : f.final ? quest_shh::WinMode::kFinal
                                            : quest_shh::WinMode::kPart;
  quest_shh::WinBegin(f.win, mode, f.build ? s.st.k : 0u, f.build ? s.st.n : 0u, s.plan, s.dirty,
                      !skip_shadows || f.build);
  // the memo is per frame (its allocations live in this frame's arena slot)
  s.memo.clear();
  s.pool_used = 0;
  s.recv_versions.clear();
  return f.build ? 1u : 0u;
}

// ---- d0 copies (outside any rendering scope) ------------------------------------------------------------------
namespace {
template <typename Functions>
void ShImageToTransfer(const Functions& dfn, VkCommandBuffer cb, nd_dr::Image& image, bool dst) {
  const VkImageLayout to = dst ? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  if (image.layout == to) {
    // (still a dependency on the previous copy of this image)
    NdLaBarrier(dfn, cb, image.image, image.aspect, to, to, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                dst ? VK_ACCESS_TRANSFER_WRITE_BIT : VK_ACCESS_TRANSFER_READ_BIT);
    return;
  }
  NdLaBarrier(dfn, cb, image.image, image.aspect, image.layout, to, VK_PIPELINE_STAGE_TRANSFER_BIT,
              image.layout == VK_IMAGE_LAYOUT_UNDEFINED ? 0u : VkAccessFlags(VK_ACCESS_TRANSFER_WRITE_BIT),
              VK_PIPELINE_STAGE_TRANSFER_BIT, dst ? VK_ACCESS_TRANSFER_WRITE_BIT : VK_ACCESS_TRANSFER_READ_BIT);
  image.layout = to;
}
}  // namespace

// One copy between d0 and a private image (to_private: d0 -> image). False: nothing recorded (counted).
bool Gta4NativeGraphicsSystem::ShHeldCopy(VkCommandBuffer command_buffer, const SurfaceDescriptor& d0_desc,
                                         bool to_private, bool clean_image, VkImageAspectFlags copy_aspects,
                                         VkImageAspectFlags clear_aspects) {
  ShHeldState& s = *sh_held_;
  NativeSurfaceImage* d0 = GetOrCreateSurfaceImage(d0_desc, true, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false);
  if (!d0 || !d0->resource.image || !(d0->aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ||
      d0->samples != VK_SAMPLE_COUNT_1_BIT) {
    ++s.w.aborts["d0img"];
    return false;
  }
  auto* vulkan_provider = static_cast<ui::vulkan::VulkanProvider*>(provider_.get());
  const ui::vulkan::VulkanDevice* device = vulkan_provider ? vulkan_provider->vulkan_device() : nullptr;
  if (!device) return false;
  nd_dr::Image& image = clean_image ? s.P0 : s.P;
  if (image.image && (image.format != d0->format || image.width != d0->width || image.height != d0->height ||
                      image.aspect != d0->aspect)) {
    // (d0 changed shape: a new private image; the old one may still be in use by the frames in flight: retired)
    s.retired.emplace_back(s.clock, image);
    image = nd_dr::Image{};
    if (clean_image) s.p0_valid = false;
  }
  if (!image.image) {
    if (!nd_dr::CreateImage(device, d0->format, d0->aspect, d0->width, d0->height, image)) {
      ++s.w.aborts["alloc"];
      return false;
    }
    if (!to_private) {
      // a fresh private image holds nothing: a build cannot be restored from it; a clean restore falls back to
      // the clear value (P0's guess)
      if (!clean_image) {
        ++s.w.aborts["fresh"];
        return false;
      }
      clear_aspects |= copy_aspects;
      copy_aspects = 0;
    }
  }
  const auto& dfn = device->functions();
  const int64_t t0 = ShNowNs();
  const VkImageLayout from = d0->layout;
  const VkImageLayout back =
      from == VK_IMAGE_LAYOUT_UNDEFINED ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : from;
  const NativeImageLayoutSynchronization sync = ImageLayoutSynchronization(from, d0->aspect);
  const NativeImageLayoutSynchronization after = ImageLayoutSynchronization(back, d0->aspect);
  const VkImageLayout d0_transfer =
      to_private ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  NdLaBarrier(dfn, command_buffer, d0->resource.image, d0->aspect, from, d0_transfer,
              sync.stages | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, sync.access, VK_PIPELINE_STAGE_TRANSFER_BIT,
              to_private ? VK_ACCESS_TRANSFER_READ_BIT : VK_ACCESS_TRANSFER_WRITE_BIT);
  ShImageToTransfer(dfn, command_buffer, image, to_private);
  copy_aspects &= d0->aspect;
  std::array<VkImageCopy, 2> regions{};
  uint32_t count = 0;
  for (const VkImageAspectFlags a : {VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT),
                                     VkImageAspectFlags(VK_IMAGE_ASPECT_STENCIL_BIT)}) {
    if (!(copy_aspects & a)) continue;
    VkImageCopy& r = regions[count++];
    r.srcSubresource = {a, 0, 0, 1};
    r.dstSubresource = {a, 0, 0, 1};
    r.extent = {d0->width, d0->height, 1};
  }
  if (count) {
    if (to_private)
      dfn.vkCmdCopyImage(command_buffer, d0->resource.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image.image,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, count, regions.data());
    else
      dfn.vkCmdCopyImage(command_buffer, image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, d0->resource.image,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, count, regions.data());
  }
  clear_aspects &= d0->aspect;
  if (!to_private && clear_aspects) {
    // P0 of a d0 whose content was not current: the title's leading clear value (the attachment load-op clear
    // 1,0 / 0 would fail every GEQUAL caster), 1,0 / 0 only before any leading clear was seen
    VkClearDepthStencilValue value{1.0f, 0};
    if (s.lead_known) value = {s.lead_depth, s.lead_stencil};
    else ++s.w.p0_guess;
    const VkImageSubresourceRange range{clear_aspects, 0, 1, 0, 1};
    if (count)
      NdLaBarrier(dfn, command_buffer, d0->resource.image, d0->aspect, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    dfn.vkCmdClearDepthStencilImage(command_buffer, d0->resource.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &value,
                                    1, &range);
  }
  NdLaBarrier(dfn, command_buffer, d0->resource.image, d0->aspect, d0_transfer, back,
              VK_PIPELINE_STAGE_TRANSFER_BIT,
              to_private ? VkAccessFlags(VK_ACCESS_TRANSFER_READ_BIT) : VkAccessFlags(VK_ACCESS_TRANSFER_WRITE_BIT),
              after.stages | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                  VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
              after.access | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                  VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT |
                  VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT);
  d0->layout = back;
  if (!to_private) {
    // d0 now holds what the copy wrote: the next render pass on it loads (not the load-op clear)
    ClaimSurfaceContent(*d0, d0_desc, true, s.f.frame, s.f.phase, NativePlacementOwner::WriteKind::kDrawDepth,
                        d0->aspect);
  }
  ++s.w.copies;
  s.w.copy_ns += uint64_t(ShNowNs() - t0);
  return true;
}

// The ops of one command (ShHeldAtCommand), in the protocol's order.
void Gta4NativeGraphicsSystem::ShHeldOutside(VkCommandBuffer command_buffer, uint32_t ops) {
  ShHeldState& s = *sh_held_;
  ShHeldState::Frame& f = s.f;
  constexpr VkImageAspectFlags kDS = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
  bool ok = true;
  if (ops & quest_shh::kOpRestoreClean) {
    // the dirty d0 is the build's (another d0 now: the build's is still the one to clean)
    if (s.p0_valid) ok = ShHeldCopy(command_buffer, s.build_d0, false, true, s.p0_copied, kDS & ~s.p0_copied);
    else ok = ShHeldCopy(command_buffer, s.build_d0, false, true, 0, kDS);
    s.dirty = false;
    ++s.w.restore_clean;
  }
  if (ops & quest_shh::kOpSaveClean) {
    // P0 = d0 as the title has it now (only the aspects whose placement content is current: the rest would be the
    // render pass's load-op clear)
    s.build_d0 = f.d0;
    NativeSurfaceImage* d0 = GetOrCreateSurfaceImage(f.d0, true, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false);
    VkImageAspectFlags current = 0;
    if (d0 && HasCurrentPlacementContent(*d0, f.d0, true, f.frame)) {
      if (d0->aspect_content.Has(VK_IMAGE_ASPECT_DEPTH_BIT)) current |= VK_IMAGE_ASPECT_DEPTH_BIT;
      if (d0->aspect_content.Has(VK_IMAGE_ASPECT_STENCIL_BIT)) current |= VK_IMAGE_ASPECT_STENCIL_BIT;
    }
    s.p0_copied = current;
    s.p0_valid = true;
    if (current) ok = ShHeldCopy(command_buffer, f.d0, true, true, current, 0) && ok;
  }
  if (ops & quest_shh::kOpRestoreBuild) ok = ShHeldCopy(command_buffer, s.build_d0, false, false, kDS, 0) && ok;
  if (ops & quest_shh::kOpSaveBuild) ok = ShHeldCopy(command_buffer, s.build_d0, true, false, kDS, 0) && ok;
  if (!ok) {
    f.build_bad = true;
    f.win.bad = true;  // (the final part's R0 must not publish a build whose copy failed)
  }
}

// The record loop, every command while on (in the shadow-window block, after SH1's hook, before the window's
// drops). Returns quest_shh::kOp* bits (copies: the caller ends the scope and calls ShHeldOutside).
uint32_t Gta4NativeGraphicsSystem::ShHeldAtCommand(const NativeCommand& command, size_t index, bool draw,
                                                  bool shadow_window) {
  ShHeldState& s = *sh_held_;
  ShHeldState::Frame& f = s.f;
  const NativePipelineState* state = command.pipeline_state.get();
  const bool window_draw = draw && shadow_window;
  sh_held_win_draw_ = window_draw;
  sh_held_cmd_ = window_draw ? &command : nullptr;  // (ShHeldBind treats only this command as a caster)
  f.phase = command.render_phase;
  quest_shh::TholdS1At(f.thold, index);  // T-hold (ShHeldThold): held_mark
  if (quest_shh::TholdWinEnded(draw, shadow_window, f.win.window_seen, f.thold.passed)) f.win_ended = true;
  const bool quad = window_draw && state && state->vertex_shader_resource &&
                    state->vertex_shader_resource->hash == quest_shh::kQuadVs;
  bool d0_same = true;
  if (window_draw && !f.win.window_seen && state) {
    f.d0 = state->depth_stencil;
    f.d0_valid = true;
    if (s.census & quest_shh::kCensusD0) {
      NativeSurfaceImage* d0 = GetOrCreateSurfaceImage(f.d0, true, VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM, false);
      if (d0 && HasCurrentPlacementContent(*d0, f.d0, true, f.frame) &&
          d0->aspect_content.Has(VK_IMAGE_ASPECT_DEPTH_BIT))
        ++s.w.d0_kept;
      else
        ++s.w.d0_lost;
      if (f.d0.handle != s.w.d0_handle_last) {
        ++s.w.d0_handles;
        s.w.d0_handle_last = f.d0.handle;
      }
    }
    if (f.build || s.dirty) {
      const SurfaceDescriptor& b = s.build_d0;
      // (part 0 sets build_d0 at its SaveClean / RestoreClean; until then any d0 is the build's)
      const bool known = f.build ? s.st.k > 0 || s.dirty : s.dirty;
      d0_same = !known || (f.d0.handle == b.handle && f.d0.address == b.address && f.d0.width == b.width &&
                           f.d0.height == b.height);
      if (f.build && state->depth_stencil.width && !d0_same) ++s.w.aborts["d0"];
    }
  }
  // The title's leading clear of the shadow target (before the window): kept on a build frame, its value remembered
  // for P0; when it clears all of the build's d0 a pending clean restore is not needed.
  uint32_t lead_ops = 0;
  if (command.type == CommandType::kClear && !shadow_window && !f.win.window_seen &&
      command.bytes.size() >= sizeof(ClearCommand)) {
    const SurfaceDescriptor& ds = command.snapshot_depth_stencil;
    if (command.snapshot_render_targets[0].width == 0 && ds.handle && ds.width >= 512 && ds.width == ds.height) {
      ClearCommand clear{};
      std::memcpy(&clear, command.bytes.data(), sizeof(clear));
      const bool full_ds = (clear.flags & 0x30u) == 0x30u && clear.left <= 0 && clear.top <= 0 &&
                           clear.right >= int32_t(ds.width) && clear.bottom >= int32_t(ds.height);
      const SurfaceDescriptor& b = s.build_d0;
      const bool known = f.build ? s.st.k > 0 || s.dirty : s.dirty;  // (build_d0 names the d0 to clean)
      const bool same = !known || (ds.handle == b.handle && ds.address == b.address && ds.width == b.width &&
                                   ds.height == b.height);
      lead_ops = quest_shh::WinLeadClear(f.win, full_ds && same);
      if (full_ds && ((lead_ops & quest_shh::kOpKeep) || !f.skip)) {
        s.lead_known = true;
        s.lead_depth = float(std::bit_cast<double>(clear.depth_bits));
        s.lead_stencil = clear.stencil;
      }
      if (lead_ops & quest_shh::kOpKeep) ++s.w.lead_kept;
    }
  }
  const bool resolve_or_clear = command.type == CommandType::kResolve || command.type == CommandType::kClear;
  const bool complete_before = s.build_mask == (1u << s.st.k) - 1u;
  const bool was_seen = f.win.window_seen;
  const bool dirty_before = f.win.dirty;
  const uint32_t ops = quest_shh::WinStep(f.win, draw, shadow_window, quad, resolve_or_clear, d0_same,
                                          f.final ? complete_before : true) |
                       lead_ops;
  if (dirty_before && !f.win.dirty && !(ops & quest_shh::kOpRestoreClean)) {
    ++s.w.clean_by_lead;  // (the leading clear made the dirty d0 clean)
    s.dirty = false;
  }
  if (window_draw) {
    const int32_t g = std::min<int32_t>(f.win.group, int32_t(quest_shh::kMaxGroups) - 1);
    if (g >= 0) ++f.group_draws[uint32_t(g)];
    if (ops & quest_shh::kOpKeep) ++s.w.kept;
    if ((ops & quest_shh::kOpDrop) && f.build) ++s.w.dropped;
  }
  if (!was_seen && f.win.d0_mismatch && f.build) {
    // another d0: the build is abandoned at this frame (the protocol switched to kNone and restores the old d0)
    f.build = false;
    s.st.building = false;
    s.force_redraw = true;
  }
  // The casters' a0 and cascade table from each draw's own constant version (ShCasterBank), kept or dropped (the
  // start frame drops the later parts' groups before ShHeldBind sees them).
  //  * the first caster of each group (census frames whose window runs, build frames): a0 and the table hash
  //    (census information: per-group tables, table_multi);
  //  * S2-A start frame: EVERY caster (GroupStartCaster): the first caster of a group gives the held table and a0,
  //    every later one must match them (words compared, no hash), else the build is abandoned (tablevar / a0 /
  //    tableunk). A later part's kept casters are checked in ShHeldBind (bound bank).
  if (window_draw && !quad && !f.off && f.win.group >= 0 && state && state->vertex_shader_resource &&
      quest_shh::CasterReadsMatrix(state->vertex_shader_resource->nd_read_regs)) {
    const uint32_t g = quest_shh::GroupSlot(f.win.group);
    const bool first = !f.group_seen[g] && (f.build || ((s.census & quest_shh::kCensusCasters) && !f.skip));
    const bool start = f.build && s.st.k == 0;
    if (first || start) {
      int32_t a0;
      quest_shh::Table t;
      const quest_shh::TableSrc src = ShCasterBank(command, state->vertex_shader_resource, a0, t, first);
      if (first) {
        f.group_seen[g] = true;
        f.group_a0[g] = a0;
        f.group_table[g] = t.valid ? t.hash : 0;
        if (t.valid && (s.census & quest_shh::kCensusCasters)) f.group_tw[g] = t;
        if (t.valid) {
          if (!f.table0) f.table0 = t.hash;
          else if (t.hash != f.table0) f.table_multi = true;  // (information: the groups' tables differ)
        }
      }
      if (start) {
        if (const char* why = quest_shh::GtStartReason(
                quest_shh::GroupStartCaster(s.build_tables, f.win.group, src, t, a0))) {
          if (!f.table_why) f.table_why = why;  // frame b's group is not one table / one a0: cannot be held
          f.build_bad = true;
          f.win.bad = true;
        }
      }
    }
  }
  if (ops & quest_shh::kOpPublish) {
    // R0 of the final part: from here on 15 is the build (the receivers after this point get its matrix)
    s.map_rec.valid = false;  // (S2-A is refused while T-hold decides; a build's map has no record serial)
    s.map_vs = s.build_vs;
    s.map_ps = s.build_ps;
    s.map_cam = s.build_cam;
    s.map_cam_valid = true;
    s.epoch = s.build_epoch;
  }
  // (the copies run in ShHeldOutside right after this, with build_d0 as it is now: a RestoreClean cleans the d0 the
  // abandoned build dirtied, a SaveClean sets build_d0 to this window's d0)
  return ops;
}

// T-hold slice 1 (quest/m28/m28_thold.inc TholdShHeld; logic quest_shh::TholdS1Begin, host test
// quest/m28/tests/m28_thold_tests.cpp), after ShHeldFrameBegin: on a hold record the window was not captured, so
// win_ended comes from held_mark (the record loop passing the record's position, `mark`, then a non-window draw); the
// receivers after it get the map's matrix only when S1's map is the one the record keeps (its redraw serial). kSkip
// (S1's map has no record serial) / kBad (another record's map): S1 off this frame; the caller counts s1_serial_skip /
// s1_serial_bad (force once on kBad). A redraw record names the serial of the map its window draws. Returns
// quest_shh::TholdS1.
uint8_t Gta4NativeGraphicsSystem::ShHeldThold(bool hold, bool redraw, uint32_t serial, size_t mark) {
  ShHeldState& s = *sh_held_;
  ShHeldState::Frame& f = s.f;
  const quest_shh::TholdS1 r = quest_shh::TholdS1Begin(f.thold, s.map_rec, hold, redraw, serial, mark, f.held,
                                                       s.map_vs.valid || s.map_ps.valid);
  if (r != quest_shh::TholdS1::kOk) f.held = false;  // the receivers keep the title's registers this frame
  return uint8_t(r);
}

// A copy of the draw's bank prefix in the frame's arena with the 5 registers replaced by *target (null: a plain copy,
// for the other bank of a ring draw: the UBO set binds ONE buffer for both banks). False: nothing changed.
bool Gta4NativeGraphicsSystem::ShHeldSubstitute(bool vertex, const NativeShader* shader, uintptr_t version_key,
                                               const std::vector<uint8_t>* guest,
                                               const NativeUploadAllocation& in, const void* target_ptr,
                                               uint64_t target_id, const void* table_ptr,
                                               NativeUploadAllocation& out, const std::vector<uint8_t>*& out_guest) {
  ShHeldState& s = *sh_held_;
  const quest_shh::Mat* target = static_cast<const quest_shh::Mat*>(target_ptr);
  const quest_shh::Table* table = target ? static_cast<const quest_shh::Table*>(table_ptr) : nullptr;
  const uint32_t bank = vertex ? kVertexConstantsSize : kPixelConstantsSize;
  const uint32_t prefix = REXCVAR_GET(gta4_native_partial_constant_upload) ? NativeConstantUploadPrefix(shader, bank)
                                                                           : bank;
  if (target && prefix < quest_shh::kMinBankBytes) {
    ++s.w.short_prefix;
    return false;
  }
  const uint64_t key = ShMix(
      ShMix(ShMix(ShMix(uint64_t(version_key), target ? target_id : 0xC0B1ull), prefix), vertex ? 1 : 2),
      table ? table->hash : 0);
  if (const auto hit = s.memo.find(key); hit != s.memo.end()) {
    out = hit->second.allocation;
    out_guest = hit->second.guest;
    return true;
  }
  const int64_t t0 = ShNowNs();
  bool guest_order = false;
  std::span<const uint8_t> bytes;
  const std::vector<uint8_t>* keep_guest = nullptr;
  if (guest && guest->size() >= bank) {
    std::vector<uint8_t>* copy = nullptr;
    if (target && !vertex && s.pool_used < 4096) {  // the PS guest copy stays alive for the frame (downstream readers)
      if (s.pool_used == s.pool.size()) s.pool.push_back(std::make_unique<std::vector<uint8_t>>());
      copy = s.pool[s.pool_used++].get();
    } else {
      copy = &s.scratch;
    }
    copy->assign(guest->begin(), guest->begin() + bank);
    if (target) quest_shh::PatchBank(copy->data(), prefix, true, *target);
    if (table) quest_shh::PatchTable(copy->data(), prefix, true, *table);
    bytes = {copy->data(), prefix};
    guest_order = true;
    if (copy != &s.scratch) keep_guest = copy;
  } else {
    const uint8_t* host = in.host_data ? in.host_data : in.mapping;
    if (!host) return false;
    s.scratch.assign(host, host + prefix);
    if (target) quest_shh::PatchBank(s.scratch.data(), prefix, false, *target);
    if (table) quest_shh::PatchTable(s.scratch.data(), prefix, false, *table);
    bytes = {s.scratch.data(), prefix};
  }
  NativeUploadAllocation allocation{};
  const uint64_t identity = kShIdentityTag | (++s.serial & 0xFFFFFFFFFFFFull);
  if (!GetOrCreateFrameConstantBuffer(vertex ? NativeConstantBufferKind::kVertex : NativeConstantBufferKind::kPixel,
                                      identity, bytes, guest_order, allocation, bank)) {
    ++s.w.fail;
    return false;
  }
  out = allocation;
  out_guest = keep_guest;
  s.memo.emplace(key, ShHeldState::Memo{allocation, keep_guest});
  ++s.w.versions;
  const uint64_t ns = uint64_t(ShNowNs() - t0);
  s.w.subst_ns += ns;
  if (vertex && target) s.w.vs_ns += ns;
  return true;
}

// BindCommonDrawState after the banks are bound (ring or arena), before anything reads them.
void Gta4NativeGraphicsSystem::ShHeldBind(const NativeCommand& command, NativeUploadAllocation& vertex_allocation,
                                         NativeUploadAllocation& pixel_allocation,
                                         const std::vector<uint8_t>*& vertex_constants,
                                         const std::vector<uint8_t>*& pixel_constants, bool ring, bool temporal) {
  ShHeldState& s = *sh_held_;
  ShHeldState::Frame& f = s.f;
  const NativePipelineState* state = command.pipeline_state.get();
  if (!state) return;
  const NativeShader* vs = state->vertex_shader_resource;
  const NativeShader* ps = state->pixel_shader_resource;
  const auto mat_of = [](const std::vector<uint8_t>* guest, const NativeUploadAllocation& a, uint32_t prefix,
                         quest_shh::Mat& m) {
    if (prefix < quest_shh::kMinBankBytes) return false;
    if (guest && guest->size() >= quest_shh::kMinBankBytes)
      return quest_shh::MatFromBank(guest->data(), guest->size(), true, m);
    const uint8_t* host = a.host_data ? a.host_data : a.mapping;
    return host && quest_shh::MatFromBank(host, prefix, false, m);
  };
  const auto table_of = [](const std::vector<uint8_t>* guest, const NativeUploadAllocation& a, uint32_t prefix,
                           quest_shh::Table& t, bool hash) {
    if (prefix < quest_shh::kTableBankBytes) return false;
    if (guest && guest->size() >= quest_shh::kTableBankBytes)
      return quest_shh::TableFromBank(guest->data(), guest->size(), true, t, hash);
    const uint8_t* host = a.host_data ? a.host_data : a.mapping;
    return host && quest_shh::TableFromBank(host, prefix, false, t, hash);
  };
  // c56.y of the bound bank (a caster: mat_of already showed the prefix reaches c63)
  const auto a0_of = [](const std::vector<uint8_t>* guest, const NativeUploadAllocation& a, uint32_t prefix) {
    if (guest && guest->size() >= quest_shh::kMinBankBytes) return ShA0FromBank(guest->data(), guest->size(), true);
    const uint8_t* host = a.host_data ? a.host_data : a.mapping;
    return ShA0FromBank(host, prefix, false);
  };
  const bool partial = REXCVAR_GET(gta4_native_partial_constant_upload);
  const uintptr_t vkey = uintptr_t(command.shader_state->vertex_constants.get());
  const uintptr_t pkey = uintptr_t(command.shader_state->pixel_constants.get());
  // One bank to *target (and, for a caster, the cascade table); on the ring path the other bank moves to the arena
  // too (BindUboConstantBanks binds one buffer for both banks: a ring + arena pair would reject the draw). All or
  // nothing.
  const auto rebind = [&](bool vertex_side, const quest_shh::Mat* target, uint64_t target_id,
                          const quest_shh::Table* table) {
    NativeUploadAllocation v = vertex_allocation, p = pixel_allocation;
    const std::vector<uint8_t>* pg = pixel_constants;
    const std::vector<uint8_t>* unused = nullptr;
    const std::vector<uint8_t>* sub_guest = nullptr;
    if (vertex_side) {
      if (!ShHeldSubstitute(true, vs, vkey, vertex_constants, vertex_allocation, target, target_id, table, v, unused))
        return false;
      if (ring &&
          !ShHeldSubstitute(false, ps, pkey, pixel_constants, pixel_allocation, nullptr, 0, nullptr, p, unused))
        return false;
    } else {
      if (!ShHeldSubstitute(false, ps, pkey, pixel_constants, pixel_allocation, target, target_id, nullptr, p,
                            sub_guest))
        return false;
      if (pixel_constants) pg = sub_guest;  // (null when the pool is full: its readers skip a null bank)
      if (ring &&
          !ShHeldSubstitute(true, vs, vkey, vertex_constants, vertex_allocation, nullptr, 0, nullptr, v, unused))
        return false;
    }
    vertex_allocation = v;
    pixel_allocation = p;
    pixel_constants = pg;
    return true;
  };
  // ---- shadow-window draws (casters): only the record loop's current command (an oracle / probe replay or an
  // A-full flush while a window draw is current is never taken for a caster) ----
  if (sh_held_win_draw_ && &command == sh_held_cmd_) {
    // (the casters' read mask is all bits -- c[208 + a0] with a possibly negative low bound)
    if (!vs || !quest_shh::CasterReadsMatrix(vs->nd_read_regs)) return;
    const uint32_t prefix = partial ? NativeConstantUploadPrefix(vs, kVertexConstantsSize) : kVertexConstantsSize;
    quest_shh::Mat m;
    if (!mat_of(vertex_constants, vertex_allocation, prefix, m)) {
      if (f.build && s.st.k > 0) {  // a later part's kept caster that cannot be substituted / checked: never published
        f.build_bad = true;
        f.subst_failed = true;
        f.win.bad = true;
      }
      return;
    }
    ++f.casters;
    if (!f.vs.valid) f.vs = m;
    if (s.census & quest_shh::kCensusCasters) {
      bool known = false;
      for (uint32_t i = 0; i < f.distinct_n; ++i) known = known || quest_shh::MatSame(f.distinct[i], m);
      if (!known) {
        if (f.distinct_n < f.distinct.size()) f.distinct[f.distinct_n++] = m;
        else ++f.distinct_over;
      }
    }
    // (the first caster of each group -- a0 and the table -- is taken in ShHeldAtCommand, kept or dropped)
    const int32_t group = f.win.group;
    const uint32_t g = quest_shh::GroupSlot(group);
    const bool reads_a0 = quest_shh::CasterReadsA0(vs->nd_read_regs);
    const bool reads_table = quest_shh::CasterReadsTable(vs->nd_read_regs);
    if ((s.census & quest_shh::kCensusCasters) && group >= 0 && f.group_seen[g]) {
      // census: a caster whose table / a0 differs from its group's first caster's (the per-group hold assumes one
      // table and one a0 per group; a build abandons on either, `tablevar` / `a0`; this counts them on any frame)
      quest_shh::Table t;
      if (reads_table && f.group_table[g] && table_of(vertex_constants, vertex_allocation, prefix, t, true) &&
          t.hash != f.group_table[g]) {
        ++s.w.table_var;
        const quest_shh::Table& t0 = f.group_tw[g];
        if (t0.valid)
          for (uint32_t i = 0; i < t.w.size(); ++i)
            if (t.w[i] != t0.w[i]) {
              s.w.table_var_regs |= uint64_t(1) << (i / 4);
              ++s.w.table_var_words;
            }
      }
      if (reads_a0 && f.group_a0[g] != quest_shh::kA0None &&
          a0_of(vertex_constants, vertex_allocation, prefix) != f.group_a0[g])
        ++s.w.a0_var;
    }
    // S2-A: a later part's kept draw is drawn with the build's matrix and frame b's table of its group. Every kept
    // caster is checked (GroupLaterCaster: frame b's table of the group exists, its a0 = frame b's, one table per group
    // in this frame) and rebound when its matrix OR its own table differs from frame b's (per draw: a static matrix
    // with a moved table).
    if (f.build && s.st.k > 0 && s.build_vs.valid) {
      quest_shh::Table own;
      const quest_shh::TableSrc src =
          !reads_table || prefix < quest_shh::kTableBankBytes ? quest_shh::TableSrc::kNoRead
          : table_of(vertex_constants, vertex_allocation, prefix, own, false) ? quest_shh::TableSrc::kRead
                                                                              : quest_shh::TableSrc::kUnread;
      const int32_t a0 = reads_a0 ? a0_of(vertex_constants, vertex_allocation, prefix) : quest_shh::kA0None;
      const quest_shh::GtLater act = quest_shh::GroupLaterCaster(s.build_tables, s.group_own, group, src, own, a0);
      if (const char* why = quest_shh::GtLaterReason(act)) {
        if (!f.table_why) f.table_why = why;  // abandoned at the frame end, never published
        f.build_bad = true;
        f.win.bad = true;
      } else if (act == quest_shh::GtLater::kSubst && !f.group_tdiff[g]) {
        f.group_tdiff[g] = true;
        ++s.w.table_diff;  // the title's table of the group moved since the start: substituted
      }
      const quest_shh::Table* table = quest_shh::GroupTableFor(s.build_tables, group);
      if (s.neg != quest_shh::kNegBuild && (!quest_shh::MatSame(m, s.build_vs) || act == quest_shh::GtLater::kSubst)) {
        if (rebind(true, &s.build_vs, s.build_epoch, table)) {
          ++s.w.vs_subst;
        } else {
          f.build_bad = true;  // drawn with its own matrix: abandoned at the frame end, never published
          f.subst_failed = true;
          f.win.bad = true;    // (the final part's R0 must not publish it)
        }
      }
      // the bound bank (what the GPU reads): the build's 5 registers, and its table when checking
      quest_shh::Mat bound;
      const uint8_t* host = vertex_allocation.host_data ? vertex_allocation.host_data : vertex_allocation.mapping;
      bool ok = host && quest_shh::MatFromBank(host, prefix, false, bound) && quest_shh::MatSame(bound, s.build_vs);
      if (ok && table && s.check && src != quest_shh::TableSrc::kNoRead) {  // (the table of the SAME group of frame b)
        quest_shh::Table bound_table;
        ok = quest_shh::TableFromBank(host, prefix, false, bound_table, false) &&
             quest_shh::GroupTableBoundOk(s.build_tables, group, bound_table);
      }
      if (ok) {
        ++s.w.build_ok;
      } else {
        ++s.w.build_bad;
        if (s.neg != quest_shh::kNegBuild) {
          f.build_bad = true;
          f.win.bad = true;
        }
      }
    }
    return;
  }
  // ---- receivers ----
  if (!ps) return;
  const uint32_t texture_mask = ps->used_texture_mask | ps->override_used_texture_mask;
  if (!ps->quest_sh_class || ps->quest_sh_mask != texture_mask) {  // (re-classified when the override mask changes)
    ps->quest_sh_class = quest_shh::ReceiverClass(true, ps->nd_read_regs, texture_mask);
    ps->quest_sh_mask = texture_mask;
  }
  if (ps->quest_sh_class == quest_shh::kRecvNo) return;
  if (s.census & quest_shh::kCensusReceivers) {
    // a draw that samples 15 with a VS reading c60..c63 (shadow coordinates in the VS: not covered by the PS bank)
    if (vs && quest_shh::AllOnes(vs->nd_read_regs)) ++s.w.vs_unk;
    else if (vs && quest_shh::ReadsAny(vs->nd_read_regs, 60, 4)) ++s.w.vs60;
  }
  if (ps->quest_sh_class == quest_shh::kRecvNoRead) {
    ++s.w.noread;  // samples 15 without reading the 5 registers: never substituted
    return;
  }
  ++f.receivers;
  ++s.w.recv;
  if (ps->quest_sh_class == quest_shh::kRecvUnknown) {
    ++s.w.unk;
    return;
  }
  if (s.census & quest_shh::kCensusReceivers) {
    (ring ? s.w.ring : s.w.arena) += 1;
    if (temporal) ++s.w.temporal;
    if (s.recv_versions.insert(uintptr_t(command.shader_state->pixel_constants.get())).second) ++s.w.recv_versions;
    if (command.type == CommandType::kDrawIndexedPrimitive && command.bytes.size() >= sizeof(DrawIndexedPrimitiveCommand)) {
      DrawIndexedPrimitiveCommand d{};
      std::memcpy(&d, command.bytes.data(), sizeof(d));
      if (d.origin_flags & kDrawCommandOriginCachedReplay) ++s.w.replay;
    }
  }
  // an A-full live member: the merged draw reads the registers the worker copied, not this bank -- neither
  // substituted nor checked
  const bool af_member = nd_af_live_open_ && nd_af_mp_ && nd_af_mp_->run.next < nd_af_mp_->run.predicted.size() &&
                         nd_af_mp_->run.predicted[nd_af_mp_->run.next] == &command;
  if (af_member) {
    ++s.w.af;
    return;
  }
  const uint32_t prefix = partial ? NativeConstantUploadPrefix(ps, kPixelConstantsSize) : kPixelConstantsSize;
  quest_shh::Mat orig;
  if (!mat_of(pixel_constants, pixel_allocation, prefix, orig)) {
    ++s.w.short_prefix;
    return;
  }
  if (s.census & quest_shh::kCensusReceivers) {  // distinct receiver matrices (c57 + c60..c63) of the frame
    bool known = false;
    for (uint32_t i = 0; i < f.recv_distinct_n; ++i) known = known || quest_shh::MatSame(f.recv_distinct[i], orig);
    if (!known) {
      if (f.recv_distinct_n < f.recv_distinct.size()) f.recv_distinct[f.recv_distinct_n++] = orig;
      else ++f.recv_distinct_over;
    }
  }
  // the frame's reference: the first receiver after the window ended (a receiver before the window samples the
  // previous map and may carry older registers)
  if (f.win_ended) {
    if (!f.ps.valid) f.ps = orig;
  } else if (!f.pre.valid) {
    f.pre = orig;
  }
  // which map 15 holds at this draw: the published one on a held frame and on the final part before its R0; the
  // build on the final part after R0; this frame's own on a full redraw (no substitution)
  const bool sees_map = f.held || (f.final && !f.win.published);
  const bool sees_build = f.final && f.win.published;
  if (!sees_map && !sees_build) {
    if (s.check || (s.census & quest_shh::kCensusReceivers)) {
      if (!f.win_ended || !f.vs.valid) ++s.w.pre;  // (before the window ended / no casters seen)
      else if (!quest_shh::MatSameMatrix(orig, f.vs)) ++s.w.rd_bad;
      else {
        ++s.w.rd_ok;
        // (c57 of the PS bank vs the casters' VS bank: information only -- the VS c57.z scales the cascade, the PS
        // reads its own; S1 substitutes the PS c57 of the map's own receivers)
        if (!quest_shh::MatSameParam(orig, f.vs)) ++s.w.rd_c57;
      }
    }
    return;
  }
  // only this frame's main-context receivers after the window: the rest keep the title's registers
  if (!f.win_ended) {
    ++s.w.pre_held;
    return;
  }
  if (!quest_shh::RecvEligible(orig, f.ps)) {
    ++s.w.other_ctx;
    return;
  }
  const quest_shh::Mat& map_ps = sees_build ? s.build_ps : s.map_ps;
  const quest_shh::Mat& map_vs = sees_build ? s.build_vs : s.map_vs;
  const uint64_t map_id = sees_build ? s.build_epoch : s.epoch;
  const quest_shh::Mat* target = map_ps.valid ? &map_ps : map_vs.valid ? &map_vs : nullptr;
  if (!target) {
    ++s.w.nomap;
    return;
  }
  if (!map_ps.valid) ++s.w.src_vs;
  if ((s.census & quest_shh::kCensusSlide) && !f.slide_noted && f.in && map_vs.valid) {
    f.slide_noted = true;
    const quest_shh::Slide sl = quest_shh::SlideAt(orig, map_vs, f.pos.data());
    s.w.slide.Add(sl.xy);
    s.w.dz.Add(sl.z);
    if (s.map_cam_valid) s.w.detach.Add(quest_shh::Dist3(f.pos, s.map_cam));
  }
  quest_shh::Mat shifted;
  if (s.neg == quest_shh::kNegShift) {
    shifted = quest_shh::Shifted(*target, quest_shh::kNegShiftM);
    target = &shifted;
  }
  const bool equal = quest_shh::MatSame(orig, *target);
  if (equal) ++s.w.same;
  else ++s.w.would;
  if (s.held == 2 && !equal && !(s.neg == quest_shh::kNegHalf && (f.odd++ & 1u))) {
    const uint64_t id = s.neg == quest_shh::kNegShift ? ShMix(map_id, 0x5E6) : map_id;
    if (rebind(false, target, id, nullptr)) ++s.w.subst;
  }
  if (s.check && map_vs.valid) {
    quest_shh::Mat bound;
    const uint8_t* host = pixel_allocation.host_data ? pixel_allocation.host_data : pixel_allocation.mapping;
    if (!host || !quest_shh::MatFromBank(host, prefix, false, bound)) {
      ++s.w.bad;
    } else if (!quest_shh::MatSameMatrix(bound, map_vs)) {
      ++s.w.bad;
    } else if (!quest_shh::MatSameParam(bound, map_ps.valid ? map_ps : map_vs)) {
      ++s.w.bad_c57;
    } else {
      ++s.w.ok;
    }
  }
}

// The A-full head issue drew a member without its own record (NdAfLiveLoopTop): a receiver among them is not covered.
void Gta4NativeGraphicsSystem::ShHeldNoteAfSkip(const NativeCommand& command) {
  const NativePipelineState* state = command.pipeline_state.get();
  const NativeShader* ps = state ? state->pixel_shader_resource : nullptr;
  if (!ps) return;
  const uint32_t texture_mask = ps->used_texture_mask | ps->override_used_texture_mask;
  if (!ps->quest_sh_class || ps->quest_sh_mask != texture_mask) {
    ps->quest_sh_class = quest_shh::ReceiverClass(true, ps->nd_read_regs, texture_mask);
    ps->quest_sh_mask = texture_mask;
  }
  if (ps->quest_sh_class == quest_shh::kRecvYes) ++sh_held_->w.af_skip;
}

// EnsureFrameConstantArenaCapacity: room for the substituted copies (bounded by the free room, like E4's).
std::pair<uint32_t, uint32_t> Gta4NativeGraphicsSystem::ShHeldArenaBanks(size_t draw_count, VkDeviceSize room) {
  const uint32_t held = REXCVAR_GET(gta4_quest_shadow_held);
  const uint32_t stagger = REXCVAR_GET(gta4_quest_shadow_stagger);
  if (held != 2 && stagger < 2) return {0u, 0u};
  const VkDeviceSize alignment = NativeConstantArenaAlignment();
  room = room > kNativeConstantArenaGrowthGranularity ? room - kNativeConstantArenaGrowthGranularity : 0;
  uint64_t ps = held == 2 ? std::min<uint64_t>(draw_count, 1024) : 0;
  // (a held receiver on the ring path moves its VS bank to the arena too)
  uint64_t vs = (held == 2 ? std::min<uint64_t>(draw_count, 1024) : 0) +
                (stagger >= 2 ? std::min<uint64_t>(draw_count, 1600) : 0);
  const VkDeviceSize ps_bytes = kPixelConstantsSize + alignment, vs_bytes = kVertexConstantsSize + alignment;
  if (ps * ps_bytes > room) ps = room / ps_bytes;
  room -= ps * ps_bytes;
  if (vs * vs_bytes > room) vs = room / vs_bytes;
  return {uint32_t(vs), uint32_t(ps)};
}

void Gta4NativeGraphicsSystem::ShHeldEndFrame() {
  ShHeldState& s = *sh_held_;
  ShHeldState::Frame& f = s.f;
  sh_held_win_draw_ = false;
  // the census of the window's groups (the plan's input): any frame whose stream had a window
  if (f.win.window_seen && f.win.group >= 0) {
    const uint32_t groups = std::min<uint32_t>(uint32_t(f.win.group + 1), quest_shh::kMaxGroups);
    if (!f.build) {  // (a build frame drops draws but counts all of them too; the full frames are the reference)
      s.groups = groups;
      for (uint32_t g = 0; g < quest_shh::kMaxGroups; ++g) s.groups_draws[g] = g < groups ? f.group_draws[g] : 0;
      s.groups_known = true;
    }
    for (uint32_t g = 0; g < groups; ++g) {
      s.w.group_draws[g] += f.group_draws[g];
      if (f.group_seen[g] && f.group_a0[g] != quest_shh::kA0None) {
        s.w.group_a0[g] = f.group_a0[g];
        s.w.group_a0_mask |= 1u << g;
      }
    }
  }
  // the map after this frame
  const bool full_redraw = !f.skip && !f.off && !f.build && f.win.window_seen;
  if (f.off) {
    s.map_vs = s.map_ps = {};
    s.map_cam_valid = false;
    ++s.epoch;
  } else if (full_redraw) {
    s.map_vs = f.vs;
    s.map_ps = f.ps;
    s.map_cam = f.pos;
    s.map_cam_valid = f.in;
    s.epoch = (s.epoch & ~(0xFull << 60)) + 1;
  }
  // T-hold: the map's record serial (none: not checkable; a late redraw without a window keeps it)
  quest_shh::TholdS1End(s.map_rec, f.thold, f.off, full_redraw, f.skip, f.build, f.win.window_seen);
  // S2-A
  if (f.act == quest_shh::StAct::kStart && f.build) {
    s.build_vs = f.vs;
    s.build_ps = f.ps;
  }
  if (f.build) {
    const bool ok = quest_shh::WinOk(f.win) && !f.build_bad && (s.st.k > 0 || f.vs.valid);
    s.dirty = quest_shh::WinDirtyAfter(f.win);
    if (s.st.k == 0) {  // the groups frame b gave a table for (per start frame)
      const uint32_t n = uint32_t(std::popcount(s.build_tables.mask));
      s.w.table_groups_min = std::min(s.w.table_groups_min, n);
      s.w.table_groups_max = std::max(s.w.table_groups_max, n);
    }
    // (the reason: a substitution failed; the per-group table / a0 verdict -- notable, tablevar, a0, tableunk; the
    // start frame saw no caster; nothing kept; the final part not published; a bound bank / copy check; the group
    // count)
    const char* why = f.subst_failed                 ? "subst"
                      : f.table_why                  ? f.table_why
                      : s.st.k == 0 && !f.vs.valid   ? "novs"
                      : !f.win.kept                  ? "nopart"
                      : f.final                      ? "final"
                      : f.build_bad                  ? "bad"
                                                     : "groups";
    if (f.final) {
      if (ok) {
        ++s.w.done;
      } else {
        ++s.w.aborts[why];
        s.force_redraw = true;  // (the age restarted at the start; the kept map is older)
      }
    } else if (ok) {
      ++s.w.part_ok;
      s.build_mask |= f.win.parts_mask;
    } else {
      ++s.w.part_bad;
      ++s.w.aborts[why];
      s.st.building = false;  // abandoned: the next frame redraws in full (d0 restored first)
      s.force_redraw = true;
    }
  } else {
    s.dirty = quest_shh::WinDirtyAfter(f.win) && s.dirty;
  }
  // census: the casters' matrix
  if ((s.census & quest_shh::kCensusCasters) && f.vs.valid) {
    ++s.w.caster_frames;
    s.w.casters += f.casters;
    s.w.distinct_max = std::max<uint64_t>(s.w.distinct_max, f.distinct_n + f.distinct_over);
    if (f.distinct_n + f.distinct_over >= 2) ++s.w.multi;
    if (f.in) {
      s.w.sun_angle.Add(quest_shh::SunAngleDeg(f.vs, f.sun.data()));
      const quest_shh::V3 r = quest_shh::Residual(f.vs, f.pos.data());
      s.w.resid.Add(std::sqrt(r[0] * r[0] + r[1] * r[1]));
    }
    if (full_redraw && f.in) {
      const float yaw = quest_shh::YawDeg(f.fwd.data());
      if (s.last_redraw_valid) {
        const float basis = quest_shh::BasisDeltaDeg(f.vs, s.last_redraw_vs);
        s.w.basis.Add(basis);
        if (!quest_shh::MatSameParam(f.vs, s.last_redraw_vs)) ++s.w.c57_changes;
        const float dyaw = quest_shh::YawDeltaDeg(yaw, s.last_redraw_yaw);
        const float dsun = quest_shh::AngleDeg(f.sun, s.last_redraw_sun);
        if (dyaw > 5.0f) {
          ++s.w.yaw_pairs;
          if (basis < 0.05f) ++s.w.yaw_indep;
          else if (dsun < 0.01f) ++s.w.yaw_dep;
        }
      }
      s.last_redraw_vs = f.vs;
      s.last_redraw_yaw = yaw;
      s.last_redraw_sun = f.sun;
      s.last_redraw_valid = true;
    }
    // each group's table between consecutive caster frames (the same group; the groups differ from each other)
    for (uint32_t g = 0; g < quest_shh::kMaxGroups; ++g) {
      if (!f.group_seen[g] || !f.group_table[g]) continue;
      if (s.last_tables[g] && s.last_tables[g] != f.group_table[g]) {
        ++s.w.table_changes;
        ++s.w.table_chg_g[g];
      }
      s.last_tables[g] = f.group_table[g];
    }
  }
  // census: the policy simulator (inputs of this frame)
  if (s.census & quest_shh::kCensusSlide) {
    if (s.sim_policies.empty() || s.sim_policies[0].max_ms != s.base_policy.max_ms ||
        s.sim_policies[0].turn_deg != s.base_policy.turn_deg || s.sim_policies[0].move_m != s.base_policy.move_m ||
        s.sim_policies[0].adaptive != s.base_policy.adaptive || s.sim_policies[0].sun_deg != s.base_policy.sun_deg) {
      s.sim_policies = quest_shh::CensusPolicies(s.base_policy);
      s.sim.assign(s.sim_policies.size(), {});
    }
    quest_shh::SimInput in;
    in.valid = f.in || f.off;
    in.night = f.off;
    in.pos = f.pos;
    in.fwd = f.fwd;
    in.sun = f.sun;
    in.now_ns = f.now_ns;
    if (!f.diag)
      for (size_t i = 0; i < s.sim.size(); ++i) quest_shh::PolicyStep(s.sim[i], s.sim_policies[i], in);
  }
  if (s.census & quest_shh::kCensusReceivers) {
    const uint32_t mats = f.recv_distinct_n + f.recv_distinct_over;
    s.w.recv_mats_max = std::max<uint64_t>(s.w.recv_mats_max, mats);
    if (mats >= 2) ++s.w.recv_multi;
    if (f.pre.valid && f.ps.valid && !quest_shh::MatSame(f.pre, f.ps)) ++s.w.pre_other;
  }
  if (f.table_multi) ++s.w.table_multi;
  if (s.w.frames < 150) return;
  // ---- log ----
  ShHeldState::Win& w = s.w;
  const double per = 1.0 / double(w.frames);
  if (s.held || s.check || (s.census & quest_shh::kCensusReceivers) || s.stagger) {
    NdLog(fmt::format(
        "sh-held mode={} check={} neg={} frames={} held={} redraw={} night={} recv/f={:.1f} subst/f={:.1f} "
        "versions/f={:.1f} would/f={:.1f} same/f={:.1f} ok={} bad={} bad_c57={} rd_ok={} rd_bad={} rd_c57={} "
        "pre={} pre_held={} other={} af={} af_skip={} unk={} noread={} short={} fail={} nomap={} src_vs={} "
        "slide_p50={:.3f} "
        "p90={:.3f} max={:.3f} dz_max={:.3f} detach_p90={:.3f} epoch={} us/f={:.1f}",
        s.held, s.check, s.neg, w.frames, w.held, w.redraw, w.night, double(w.recv) * per, double(w.subst) * per,
        double(w.versions) * per, double(w.would) * per, double(w.same) * per, w.ok, w.bad, w.bad_c57, w.rd_ok,
        w.rd_bad, w.rd_c57, w.pre, w.pre_held, w.other_ctx, w.af, w.af_skip, w.unk, w.noread, w.short_prefix,
        w.fail, w.nomap, w.src_vs, w.slide.Pct(0.5), w.slide.Pct(0.9), w.slide.max, w.dz.max, w.detach.Pct(0.9),
        s.epoch & 0xFFFFFFFFull, double(w.subst_ns) * per * 1e-3));
  }
  if (s.stagger || w.builds || w.refused || s.dirty || w.forced) {
    std::string aborts;
    for (const auto& [why, n] : w.aborts) aborts += fmt::format("{}{}:{}", aborts.empty() ? "" : ",", why, n);
    std::string plan;
    for (uint32_t g = 0; g < s.plan.groups; ++g) plan += fmt::format("{}{}", g ? "," : "", s.plan.part[g]);
    NdLog(fmt::format(
        "sh-stagger n={} refuse={:#x} builds={} done={} abort={} forced={} part_ok={} part_bad={} build_frames={} "
        "kept/f={:.1f} dropped/f={:.1f} build_ok={} build_bad={} vs_subst/f={:.1f} vs_us/f={:.1f} table_diff={} "
        "table_groups={} copies={} copy_us/f={:.1f} restore_clean={} clean_by_lead={} lead_kept={} p0_guess={} "
        "dirty={} groups={} plan={} refused_frames={} retired={}",
        s.stagger, s.stagger_refuse, w.builds, w.done, aborts.empty() ? "-" : aborts, w.forced, w.part_ok,
        w.part_bad, w.build_frames, double(w.kept) * per, double(w.dropped) * per, w.build_ok, w.build_bad,
        double(w.vs_subst) * per, double(w.vs_ns) * per * 1e-3, w.table_diff,
        w.table_groups_max ? fmt::format("{}/{}", w.table_groups_min, w.table_groups_max) : std::string("-"),
        w.copies,
        double(w.copy_ns) * per * 1e-3, w.restore_clean, w.clean_by_lead, w.lead_kept, w.p0_guess, s.dirty ? 1 : 0,
        s.groups, plan.empty() ? "-" : plan, w.refused, s.retired.size()));
  }
  if (s.census & (quest_shh::kCensusCasters | quest_shh::kCensusD0)) {
    std::string groups, chg;
    for (uint32_t g = 0; g < s.groups; ++g) {
      const int32_t a0 = w.group_a0[g];
      groups += fmt::format("{}{:.0f}@a0={}", g ? "," : "", double(w.group_draws[g]) * per,
                            !(w.group_a0_mask & (1u << g)) ? std::string("-")
                            : a0 == quest_shh::kA0Unread   ? std::string("?")
                                                           : std::to_string(a0));
      chg += fmt::format("{}{}", g ? "," : "", w.table_chg_g[g]);
    }
    NdLog(fmt::format(
        "sh-census casters/f={:.1f} caster_frames={} multi={} distinct_max={} c57_chg={} table_chg={} "
        "table_chg_g=[{}] table_multi={} table_var={} table_var_regs={:#x} table_var_words/var={:.1f} a0_var={} groups=[{}] "
        "sun_angle_p50={:.3f} max={:.3f} resid_p50={:.3f} max={:.3f} basis_p50={:.4f} max={:.4f} yaw_pairs={} "
        "yaw_indep={} yaw_dep={} d0_kept={} d0_lost={} d0_handles={}",
        w.caster_frames ? double(w.casters) / double(w.caster_frames) : 0.0, w.caster_frames, w.multi, w.distinct_max,
        w.c57_changes, w.table_changes, chg, w.table_multi, w.table_var, w.table_var_regs,
        w.table_var ? double(w.table_var_words) / double(w.table_var) : 0.0, w.a0_var, groups, w.sun_angle.Pct(0.5),
        w.sun_angle.max,
        w.resid.Pct(0.5), w.resid.max,
        w.basis.Pct(0.5), w.basis.max, w.yaw_pairs, w.yaw_indep, w.yaw_dep, w.d0_kept, w.d0_lost, w.d0_handles));
  }
  if (s.census & quest_shh::kCensusReceivers) {
    NdLog(fmt::format("sh-census-recv recv/f={:.1f} versions/f={:.1f} ring={} arena={} af={} af_skip={} replay={} "
                      "temporal={} vs60={} vs_unk={} unk={} noread={} rd_ok={} rd_bad={} rd_c57={} pre={} "
                      "pre_other={} recv_multi={} recv_mats_max={} other={}",
                      double(w.recv) * per, double(w.recv_versions) * per, w.ring, w.arena, w.af, w.af_skip, w.replay,
                      w.temporal, w.vs60, w.vs_unk, w.unk, w.noread, w.rd_ok, w.rd_bad, w.rd_c57, w.pre,
                      w.pre_other, w.recv_multi, w.recv_mats_max, w.other_ctx));
  }
  if ((s.census & quest_shh::kCensusSlide) && !s.sim.empty()) {
    std::string body;
    for (size_t i = 0; i < s.sim.size(); ++i) {
      const quest_shh::PolicyState& p = s.sim[i];
      body += fmt::format(" {}={:.3f}/{:.3f}", s.sim_policies[i].name,
                          p.day ? double(p.starts) / double(p.day) : 0.0, p.day ? p.work / double(p.day) : 0.0);
      if (p.aborts) body += fmt::format("(ab{})", p.aborts);
    }
    NdLog(fmt::format("sh-sim day={} (policy=r/work per day frame){} slide_p50={:.3f} p90={:.3f} max={:.3f} "
                      "detach_p50={:.3f} p90={:.3f}",
                      s.sim[0].day, body, w.slide.Pct(0.5), w.slide.Pct(0.9), w.slide.max, w.detach.Pct(0.5),
                      w.detach.Pct(0.9)));
    for (auto& p : s.sim) p.ResetCounts();
  }
  s.w = ShHeldState::Win{};
}
